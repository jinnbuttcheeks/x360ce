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
// The slot vibration goes to. The bus calls back on a thread of its own, so both threads hold the lock from reading
// the slot to writing the vibration: otherwise a late call could start the motors after they were stopped.
SRWLOCK rumbleLock = SRWLOCK_INIT;
int rumbleSlot = -1;

void set_status(const LoopStatus& now) noexcept {
	if (status.exchange(now) != now)
		PostMessageW(window, WM_APP_STATUS, 0, 0);
}

void on_rumble(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large, uint8_t small_, uint8_t) {
	XINPUT_VIBRATION vibration{ static_cast<WORD>(large * 257), static_cast<WORD>(small_ * 257) };
	AcquireSRWLockExclusive(&rumbleLock);
	if (rumbleSlot >= 0)
		xinput.set(static_cast<DWORD>(rumbleSlot), &vibration);
	ReleaseSRWLockExclusive(&rumbleLock);
}

void move_rumble(int slot) noexcept {
	AcquireSRWLockExclusive(&rumbleLock);
	if (rumbleSlot >= 0) {
		XINPUT_VIBRATION none{};
		xinput.set(static_cast<DWORD>(rumbleSlot), &none);
	}
	rumbleSlot = slot;
	ReleaseSRWLockExclusive(&rumbleLock);
}

class Loop {
public:
	void run() noexcept {
		timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		if (!timer) {
			fail(Problem::NoTimer, GetLastError());
			return;
		}
		const HANDLE events[] = { stopEvent, settingsEvent, timer };
		for (;;) {
			const uint64_t word = settingsWord->load();
			if (!lite::unpack(word).enabled) {
				unplug();
				set_status({});
				retryAt = 0;
			} else if (target)
				tick(word);
			else if (GetTickCount64() >= retryAt)
				plug();
			// Off, and after a failure, there is nothing to time: only the events are waited for. Neither a moved slider
			// nor a device Windows announces, this program's own included, makes the next try come sooner.
			const DWORD count = target ? 3 : 2;
			DWORD timeout = INFINITE;
			if (!target && lite::unpack(word).enabled) {
				const ULONGLONG now = GetTickCount64();
				timeout = retryAt > now ? static_cast<DWORD>(retryAt - now) : 0;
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
	Report lastRead{};
	uint64_t lastWord = 0;
	bool readOnce = false;
	Report lastSent{};
	ULONGLONG lastChange = 0;
	ULONGLONG lastScan = 0;
	ULONGLONG retryAt = 0;

	bool fail(Problem problem, uint32_t error = 0) noexcept {
		lastError = error;
		unplug();
		retryAt = GetTickCount64() + RetryMs;
		set_status({ .state = LoopState::Problem, .problem = problem });
		return false;
	}

	bool refused(VIGEM_ERROR error) noexcept {
		return fail(error == VIGEM_ERROR_BUS_NOT_FOUND ? Problem::BusNotFound
			: error == VIGEM_ERROR_NO_FREE_SLOT ? Problem::NoFreeSlot : Problem::Other, error);
	}

	bool plug() noexcept {
		if ((!xinput.get || !xinput.set) && !xinput.load())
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
		if (target)
			v.vigem_target_x360_unregister_notification(target);
		release_source();
		if (target) {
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
		move_rumble(-1);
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
		PadState state;
		if (source < 0) {
			find_source();
			if (source < 0)
				return;
		}
		if (!xinput.read(source, state)) {
			// When both went, as after sleep, they may come back in each other's place: the own one is found again.
			PadState unused;
			if (!xinput.read(own, unused)) {
				unplug();
				return;
			}
			search();
			send({});
			return;
		}
		const ULONGLONG now = GetTickCount64();
		// The report itself is compared, not its packet number: what counts is whether there is anything new to send.
		if (readOnce && state.report == lastRead && word == lastWord) {
			if (period == ActivePeriodMs && now - lastChange > IdleAfterMs) {
				set_period(IdlePeriodMs);
				show(LoopState::Idle);
			}
			return;
		}
		readOnce = true;
		lastRead = state.report;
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
		if (all) {
			lastScan = now;
			PadState unused;
			if (!xinput.read(own, unused)) {
				unplug();
				return;
			}
		}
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
			move_rumble(source);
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
	// A game that fills the processor at raised priority kept a lower thread waiting for up to 200 ms. This one runs
	// for a few microseconds at a time, so it takes nothing noticeable from the game.
	if (thread)
		SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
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
