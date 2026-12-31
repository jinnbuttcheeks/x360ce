// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

#include "pad_loop.h"
#include "xinput_pads.h"

using lite::Report;
using lite::Settings;

namespace {

constexpr LONG ActivePeriodMs = 1;
constexpr LONG IdlePeriodMs = 8;
constexpr LONG SearchPeriodMs = 50;
constexpr ULONGLONG IdleAfterMs = 10'000;
constexpr ULONGLONG RescanMs = 2'000;
constexpr DWORD RetryMs = 5'000;
constexpr int ProbeMs = 3'000;

HWND window;
const std::atomic<uint64_t>* settingsWord;
HANDLE thread;
HANDLE stopEvent;
HANDLE settingsEvent;
std::atomic<bool> devicesChanged;
std::atomic<LoopStatus> status;
std::atomic<uint32_t> lastError;

XInput xinput;
// The slot vibration goes to. The bus calls back on a thread of its own.
std::atomic<int> rumbleSlot{ -1 };

void set_status(const LoopStatus& now) noexcept {
	if (status.exchange(now) != now)
		PostMessageW(window, WM_APP_STATUS, 0, 0);
}

void on_rumble(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large, uint8_t small_, uint8_t) {
	const int slot = rumbleSlot.load();
	if (slot < 0)
		return;
	XINPUT_VIBRATION vibration{ static_cast<WORD>(large * 257), static_cast<WORD>(small_ * 257) };
	xinput.set(static_cast<DWORD>(slot), &vibration);
}

class Loop {
public:
	void run() noexcept {
		timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		if (!timer)
			timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
		const HANDLE events[] = { stopEvent, settingsEvent, timer };
		for (;;) {
			const uint64_t word = settingsWord->load();
			// Off, and after a failure, there is nothing to time: only the events are waited for. Windows announces
			// a device each time a controller is plugged in, this program's included, so that never cuts a retry short.
			DWORD count = 2;
			DWORD timeout = INFINITE;
			if (!lite::unpack(word).enabled) {
				unplug();
				set_status({});
			} else if (!target && !plug()) {
				timeout = RetryMs;
			} else {
				count = 3;
				tick(word);
				if (!target) {
					count = 2;
					timeout = RetryMs;
				}
			}
			if (WaitForMultipleObjects(count, events, FALSE, timeout) == WAIT_OBJECT_0)
				break;
		}
		unplug();
		CloseHandle(timer);
	}

private:
	ViGEm v{};
	PVIGEM_CLIENT client = nullptr;
	PVIGEM_TARGET target = nullptr;
	HANDLE timer = nullptr;
	LONG period = 0;
	int own = -1;
	int source = -1;
	unsigned connected = 0;
	bool aiming = false;
	DWORD lastPacket = 0;
	uint64_t lastWord = 0;
	bool readOnce = false;
	Report lastSent{};
	ULONGLONG lastChange = 0;
	ULONGLONG lastScan = 0;

	bool fail(Problem problem, uint32_t error = 0) noexcept {
		lastError = error;
		unplug();
		set_status({ .state = LoopState::Problem, .problem = problem });
		return false;
	}

	bool refused(VIGEM_ERROR error) noexcept {
		return fail(error == VIGEM_ERROR_BUS_NOT_FOUND ? Problem::BusNotFound
			: error == VIGEM_ERROR_NO_FREE_SLOT ? Problem::NoFreeSlot : Problem::Other, error);
	}

	bool plug() noexcept {
		if (!xinput.get && !xinput.load())
			return fail(Problem::XInputMissing);
		if (!v.vigem_alloc && !vigem_load(v)) {
			v = {};
			return fail(Problem::LibraryMissing);
		}
		set_status({ .state = LoopState::Probing });
		client = v.vigem_alloc();
		if (!client)
			return fail(Problem::Other);
		VIGEM_ERROR error = v.vigem_connect(client);
		if (error != VIGEM_ERROR_NONE) {
			v.vigem_free(client);
			client = nullptr;
			return refused(error);
		}
		const PVIGEM_TARGET added = v.vigem_target_x360_alloc();
		if (!added)
			return fail(Problem::Other);
		error = v.vigem_target_add(client, added);
		if (error != VIGEM_ERROR_NONE) {
			v.vigem_target_free(added);
			return refused(error);
		}
		target = added;
		own = find_own_slot(v, client, target, xinput, stopEvent, ProbeMs);
		if (own < 0)
			return fail(Problem::NotIdentified);
		// Without vibration the controller still works, so a refusal is no reason to stop.
		v.vigem_target_x360_register_notification(client, target, on_rumble);
		lastSent = {};
		search();
		return true;
	}

	void unplug() noexcept {
		release_source();
		if (target) {
			v.vigem_target_x360_unregister_notification(target);
			v.vigem_target_x360_update(client, target, {});
			v.vigem_target_remove(client, target);
			v.vigem_target_free(target);
			target = nullptr;
		}
		if (client) {
			v.vigem_disconnect(client);
			v.vigem_free(client);
			client = nullptr;
		}
		own = -1;
		if (period != 0) {
			CancelWaitableTimer(timer);
			period = 0;
		}
	}

	void set_period(LONG milliseconds) noexcept {
		if (period == milliseconds)
			return;
		period = milliseconds;
		const LARGE_INTEGER due{ .QuadPart = -10'000LL * milliseconds };
		SetWaitableTimer(timer, &due, milliseconds, nullptr, nullptr, FALSE);
	}

	void release_source() noexcept {
		const int slot = rumbleSlot.exchange(-1);
		if (slot >= 0) {
			XINPUT_VIBRATION none{};
			xinput.set(static_cast<DWORD>(slot), &none);
		}
		source = -1;
		aiming = false;
	}

	void search() noexcept {
		release_source();
		connected = 0;
		lastScan = 0;
		set_period(SearchPeriodMs);
		set_status({ .state = LoopState::NoSource, .own = static_cast<int8_t>(own) });
	}

	void send(const Report& report) noexcept {
		if (report == lastSent)
			return;
		const VIGEM_ERROR error = v.vigem_target_x360_update(client, target, report);
		if (error == VIGEM_ERROR_NONE)
			lastSent = report;
		else
			refused(error);
	}

	void tick(uint64_t word) noexcept {
		if (source < 0) {
			find_source();
			if (source < 0)
				return;
		}
		PadState state;
		if (!xinput.read(source, state)) {
			search();
			send({});
			return;
		}
		const ULONGLONG now = GetTickCount64();
		if (readOnce && state.packet == lastPacket && word == lastWord) {
			if (period == ActivePeriodMs && now - lastChange > IdleAfterMs) {
				set_period(IdlePeriodMs);
				show(LoopState::Idle);
			}
			return;
		}
		readOnce = true;
		lastPacket = state.packet;
		lastWord = word;
		lastChange = now;
		set_period(ActivePeriodMs);
		send(lite::map_report(state.report, lite::unpack(word), aiming));
		if (target)
			show(LoopState::Active);
	}

	void show(LoopState state) noexcept {
		set_status({ .state = state, .source = static_cast<int8_t>(source), .own = static_cast<int8_t>(own), .aiming = aiming });
	}

	// Asking an empty place is slow, so all four are asked only now and then.
	void find_source() noexcept {
		const ULONGLONG now = GetTickCount64();
		const bool all = devicesChanged.exchange(false) || lastScan == 0 || now - lastScan > RescanMs;
		if (all)
			lastScan = now;
		unsigned found = 0;
		unsigned active = 0;
		for (int slot = 0; slot < lite::SlotCount; slot++) {
			PadState state;
			if (slot == own || !(all || (connected >> slot & 1)) || !xinput.read(slot, state))
				continue;
			found |= 1u << slot;
			if (lite::is_active(state.report))
				active |= 1u << slot;
		}
		connected = found;
		source = lite::pick_source(connected, active, own, -1);
		if (source >= 0) {
			readOnce = false;
			rumbleSlot = source;
		}
	}
};

DWORD WINAPI thread_main(void*) {
	Loop{}.run();
	return 0;
}

}

bool padloop_start(HWND notify, const std::atomic<uint64_t>& settings) noexcept {
	window = notify;
	settingsWord = &settings;
	stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	settingsEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!stopEvent || !settingsEvent)
		return false;
	thread = CreateThread(nullptr, 0, thread_main, nullptr, 0, nullptr);
	if (thread)
		SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL);
	return thread != nullptr;
}

void padloop_settings_changed() noexcept { SetEvent(settingsEvent); }
void padloop_devices_changed() noexcept { devicesChanged = true; }
LoopStatus padloop_status() noexcept { return status.load(); }
uint32_t padloop_last_error() noexcept { return lastError.load(); }

void padloop_stop() noexcept {
	if (!thread)
		return;
	SetEvent(stopEvent);
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
	thread = nullptr;
}
