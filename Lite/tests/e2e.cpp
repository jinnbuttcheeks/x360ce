// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// Runs the built program against a second virtual controller that stands in for the real one, and measures it.
// Needs the ViGEmBus driver and two free XInput places. Do not run it while a game is open, or touch a controller.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <random>
#include <utility>
#include <vector>
#include "../src/xinput_pads.h"
#include "../src/resource.h"
#include <commctrl.h>
#include <intrin.h>
#include <psapi.h>

using lite::Report;

static ViGEm v;
static XInput xinput;
static PVIGEM_CLIENT client;
static PVIGEM_TARGET fake;
static int fakeSlot = -1;
static int output = -1;
static volatile LONG largeMotor = -1;
static int failures;
static HANDLE job; // Ends the program with this test, however the test ends.

static void check(bool passed, const char* what) {
	std::printf("%s  %s\n", passed ? "ok    " : "FAILED", what);
	failures += !passed;
}

static double now_ms() {
	LARGE_INTEGER count, frequency;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&frequency);
	return count.QuadPart * 1000.0 / frequency.QuadPart;
}

template <class F> static bool wait_for(F condition, int timeoutMs) {
	const double end = now_ms() + timeoutMs;
	do {
		if (condition())
			return true;
		Sleep(1);
	} while (now_ms() < end);
	return false;
}

static unsigned connected() {
	unsigned mask = 0;
	PadState state;
	for (int slot = 0; slot < lite::SlotCount; slot++)
		if (xinput.read(slot, state))
			mask |= 1u << slot;
	return mask;
}

static void send(const Report& report) { v.vigem_target_x360_update(client, fake, report); }

static bool shows(const Report& expected, int timeoutMs = 100) {
	return wait_for([&] {
		PadState state;
		return xinput.read(output, state) && state.report == expected;
	}, timeoutMs);
}

static void on_rumble(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large, uint8_t, uint8_t) { InterlockedExchange(&largeMotor, large); }

static bool plug_fake() {
	fake = v.vigem_target_x360_alloc();
	if (!fake || v.vigem_target_add(client, fake) != VIGEM_ERROR_NONE)
		return false;
	fakeSlot = find_own_slot(v, client, fake, xinput, nullptr, 3000);
	return fakeSlot >= 0 && v.vigem_target_x360_register_notification(client, fake, on_rumble) == VIGEM_ERROR_NONE;
}

static void unplug_fake() {
	if (!fake)
		return;
	v.vigem_target_x360_unregister_notification(fake);
	v.vigem_target_remove(client, fake);
	v.vigem_target_free(fake);
	fake = nullptr;
}

// By processor cycles: GetProcessTimes counts in steps of 15.6 ms, too coarse for a program that uses next to nothing.
template <class F> static double cpu_percent(HANDLE process, int milliseconds, F each) {
	ULONG64 before = 0, after = 0;
	QueryProcessCycleTime(process, &before);
	const ULONG64 clock = __rdtsc();
	const double start = now_ms();
	while (now_ms() - start < milliseconds)
		each();
	const ULONG64 elapsed = __rdtsc() - clock;
	QueryProcessCycleTime(process, &after);
	return static_cast<double>(after - before) * 100 / static_cast<double>(elapsed);
}

static wchar_t folder[MAX_PATH];
static wchar_t ini[MAX_PATH];

static void write_ini(int hip, int ads, int enabled) {
	FILE* file;
	if (_wfopen_s(&file, ini, L"w") == 0) {
		std::fprintf(file, "[Lite]\nHip=%d\nAds=%d\nEnabled=%d\nHide=0\n", hip, ads, enabled);
		std::fclose(file);
	}
}

static PROCESS_INFORMATION start_program() {
	wchar_t command[MAX_PATH * 3];
	swprintf_s(command, L"\"%sx360ce-lite.exe\" --ini \"%s\"", folder, ini);
	STARTUPINFOW startup{ .cb = sizeof(startup), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_SHOWMINNOACTIVE };
	PROCESS_INFORMATION process{};
	if (CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &process)) {
		AssignProcessToJobObject(job, process.hProcess);
		ResumeThread(process.hThread);
	}
	return process;
}

static HWND window_of(const PROCESS_INFORMATION& process) {
	struct Search { DWORD thread; HWND found; } search{ process.dwThreadId, nullptr };
	EnumThreadWindows(search.thread, [](HWND window, LPARAM parameter) -> BOOL {
		wchar_t text[32];
		GetWindowTextW(window, text, 32);
		if (wcscmp(text, L"x360ce Lite") != 0)
			return TRUE;
		reinterpret_cast<Search*>(parameter)->found = window;
		return FALSE;
	}, reinterpret_cast<LPARAM>(&search));
	return search.found;
}

static void end_failed(PROCESS_INFORMATION& process, const char* what) {
	check(false, what);
	if (process.hProcess) {
		TerminateProcess(process.hProcess, 1);
		WaitForSingleObject(process.hProcess, 5000);
	}
}

static void close_program(PROCESS_INFORMATION& process) {
	const unsigned before = connected();
	PostMessageW(window_of(process), WM_CLOSE, 0, 0);
	DWORD code = 1;
	const bool ended = WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0;
	GetExitCodeProcess(process.hProcess, &code);
	check(ended && code == 0, "closing ends the program with exit code 0");
	check(wait_for([&] { return connected() == (before & ~(1u << output)); }, 2000), "closing unplugs the virtual controller");
	if (!ended)
		TerminateProcess(process.hProcess, 1);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	process = {};
}

// The stand-in presses A until the output shows it, as somebody choosing between several controllers would.
static bool choose_fake() {
	Report press{ .buttons = 0x1000 };
	send(press);
	const bool chosen = shows(press, 3000);
	send({});
	return shows({}) && chosen;
}

static bool start_and_find(PROCESS_INFORMATION& process) {
	const unsigned before = connected();
	process = start_program();
	if (!process.hProcess)
		return false;
	unsigned added = 0;
	if (!wait_for([&] { return (added = connected() & ~before) != 0; }, 5000))
		return false;
	for (output = 0; !(added >> output & 1); output++) {}
	return true;
}

static void test_scaling() {
	check(choose_fake(), "the controller in use is found and passed on");
	Report in{ .rx = 20000, .ry = -10000 };
	send(in);
	check(shows({ .rx = 10000, .ry = -5000 }), "hip fire 50 % halves the right stick");
	in.lt = 255;
	send(in);
	check(shows({ .lt = 255, .rx = 5000, .ry = -2500 }), "ADS 25 % applies while the left trigger is held");
	in.lt = 30;
	send(in);
	check(shows({ .lt = 30, .rx = 5000, .ry = -2500 }), "ADS stays on between its two limits");
	in.lt = 10;
	send(in);
	check(shows({ .lt = 10, .rx = 10000, .ry = -5000 }), "hip fire is back once the trigger is let go");
	const Report others{ .buttons = 0xF7FF, .lt = 0, .rt = 200, .lx = -30000, .ly = 12345 };
	send(others);
	check(shows(others), "all buttons with Guide, the right trigger and the left stick pass unchanged");
	send({});
}

static void test_rumble() {
	XINPUT_VIBRATION vibration{ 65535, 0 };
	xinput.set(static_cast<DWORD>(output), &vibration);
	check(wait_for([] { return largeMotor == 255; }, 200), "vibration reaches the real controller");
	vibration = {};
	xinput.set(static_cast<DWORD>(output), &vibration);
	check(wait_for([] { return largeMotor == 0; }, 200), "vibration stops");
}

static void test_reconnect() {
	send({ .buttons = 0x1000, .rx = 20000 });
	check(shows({ .buttons = 0x1000, .rx = 10000 }), "a button is held");
	unplug_fake();
	check(shows({}, 1000), "a controller that drops out lets everything go");
	check(plug_fake() && fakeSlot != output && choose_fake(), "it works again after it comes back");
}

// Moves the sliders and the box as a person does, and looks at the output and at the file.
static void test_window(const PROCESS_INFORMATION& process) {
	const HWND window = window_of(process);
	const HWND hip = GetDlgItem(window, IDC_HIP);
	const Report in{ .rx = 20000 };
	send(in);
	check(shows({ .rx = 10000 }), "the old value applies before a slider moves");
	SendMessageW(hip, TBM_SETPOS, TRUE, 80);
	SendMessageW(window, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(hip));
	check(shows({ .rx = 16000 }), "a moved slider applies while the stick is held still");
	check(GetPrivateProfileIntW(L"Lite", L"Hip", 0, ini) == 80, "the first change is saved");

	const HWND recoil = GetDlgItem(window, IDC_RECOIL);
	SendMessageW(recoil, TBM_SETPOS, TRUE, 25);
	SendMessageW(window, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(recoil));
	send({ .rt = 255 });
	check(shows({ .rt = 255 }), "recoil control does nothing with the right trigger alone");
	send({ .lt = 255, .rt = 255 });
	check(shows({ .lt = 255, .rt = 255, .ry = -8192 }), "recoil control 25 % pulls down while aiming and firing");
	send({ .lt = 255 });
	check(shows({ .lt = 255 }), "and stops with the fire trigger");
	check(GetPrivateProfileIntW(L"Lite", L"Recoil", 0, ini) == 25, "recoil control is saved");

	XINPUT_VIBRATION vibration{ 65535, 0 };
	xinput.set(static_cast<DWORD>(output), &vibration);
	wait_for([] { return largeMotor == 255; }, 200);
	send({ .buttons = 0x1000, .rx = 20000 });
	SendMessageW(GetDlgItem(window, IDC_ENABLED), BM_CLICK, 0, 0);
	check(wait_for([] { return !(connected() >> output & 1); }, 2000), "switching off unplugs the virtual controller, held button and all");
	check(wait_for([] { return largeMotor == 0; }, 200), "switching off stops the vibration");
	check(GetPrivateProfileIntW(L"Lite", L"Enabled", 1, ini) == 0, "switched off is saved");
	const unsigned before = connected();
	SendMessageW(GetDlgItem(window, IDC_ENABLED), BM_CLICK, 0, 0);
	unsigned added = 0;
	check(wait_for([&] { return (added = connected() & ~before) != 0; }, 5000), "switching on plugs it in again");
	for (output = 0; output < 3 && !(added >> output & 1); output++) {}
	check(shows({ .buttons = 0x1000, .rx = 16000 }, 3000) || choose_fake(), "and it works");
	send({});
}

// Windows adds Guide to Start and Back held together, but only for the program whose window is in front. A game in
// front never gets that from this program, which is then behind it.
static uint16_t as_read_by(HWND window, uint16_t buttons) {
	constexpr uint16_t startAndBack = 0x0030, guide = 0x0400;
	const bool chord = (buttons & startAndBack) == startAndBack && GetForegroundWindow() == window;
	return chord ? static_cast<uint16_t>(buttons | guide) : buttons;
}

static void test_unchanged(HWND window) {
	std::mt19937 random(1);
	int wrong = 0;
	for (int i = 0; i < 200; i++) {
		const auto stick = [&] { return static_cast<int16_t>(random()); };
		const Report in{ static_cast<uint16_t>(random() & 0xF7FF), static_cast<uint8_t>(random()), static_cast<uint8_t>(random()), stick(), stick(), stick(), stick() };
		send(in);
		Report expected = in;
		expected.buttons = as_read_by(window, in.buttons);
		if (shows(expected))
			continue;
		wrong++;
		PadState real{}, out{};
		xinput.read(fakeSlot, real);
		xinput.read(output, out);
		for (const auto& [name, r] : { std::pair{ "sent", in }, std::pair{ "real", real.report }, std::pair{ "output", out.report } })
			std::printf("        %-6s %04X %3d %3d %6d %6d %6d %6d\n", name, r.buttons, r.lt, r.rt, r.lx, r.ly, r.rx, r.ry);
	}
	send({});
	check(wrong == 0, "at 100 % and 100 % the output equals the input, 200 random states");
}

static std::atomic<bool> busy;

static DWORD WINAPI keep_busy(void*) {
	while (busy)
		YieldProcessor();
	return 0;
}

// A game may fill every core at raised priority. The controller must not wait for it.
static void test_under_load() {
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	const HANDLE self = GetCurrentProcess();
	SetPriorityClass(self, HIGH_PRIORITY_CLASS);
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	busy = true;
	std::vector<HANDLE> threads;
	for (DWORD i = 0; i < system.dwNumberOfProcessors; i++)
		threads.push_back(CreateThread(nullptr, 0, keep_busy, nullptr, 0, nullptr));
	double longest = 0;
	for (int i = 1; i <= 500; i++) {
		const auto rx = static_cast<int16_t>(i * 7);
		PadState state;
		const double start = now_ms();
		send({ .rx = rx });
		while (!(xinput.read(output, state) && state.report.rx == rx) && now_ms() - start < 200) {}
		longest = std::max(longest, now_ms() - start);
		Sleep(4);
	}
	busy = false;
	for (const HANDLE thread : threads) {
		WaitForSingleObject(thread, INFINITE);
		CloseHandle(thread);
	}
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
	SetPriorityClass(self, NORMAL_PRIORITY_CLASS);
	send({});
	std::printf("        with every core busy: longest %.2f ms from the real controller's driver to the game\n", longest);
	check(longest < 20, "a busy processor does not hold the controller up");
}

static void measure(HANDLE process) {
	std::vector<double> delays, totals;
	std::mt19937 random(2);
	for (int i = 0; i < 1000; i++) {
		const Report in{ .rx = static_cast<int16_t>(i % 2 ? 10000 + i : -10000 - i) };
		PadState state;
		// At any moment between two reads of the program, not always the same one.
		const double sendAt = now_ms() + (random() % 1000) / 1000.0;
		while (now_ms() < sendAt) {}
		const double start = now_ms();
		send(in);
		// The time the change takes to reach a reader of the stand-in itself is the driver's, not the program's.
		while (!(xinput.read(fakeSlot, state) && state.report.rx == in.rx) && now_ms() - start < 100) {}
		const double arrived = now_ms();
		while (!(xinput.read(output, state) && state.report.rx == in.rx) && now_ms() - start < 100) {}
		delays.push_back(now_ms() - arrived);
		totals.push_back(now_ms() - start);
		Sleep(2 + i % 3);
	}
	std::sort(delays.begin(), delays.end());
	std::sort(totals.begin(), totals.end());
	std::printf("        from the real controller's driver to the game: median %.2f ms, 99 %% under %.2f ms\n", totals[500], totals[990]);
	std::printf("        added delay: median %.2f ms, 99 %% under %.2f ms, longest %.2f ms\n", delays[500], delays[990], delays[999]);
	check(delays[500] <= 1.0 && delays[990] <= 2.5, "added delay is within its target");

	int step = 0;
	const double moving = cpu_percent(process, 15'000, [&] {
		send({ .rx = static_cast<int16_t>(++step % 20000) });
		Sleep(1);
	});
	send({});
	Sleep(11'000); // The program slows down after ten seconds without a change.
	const double still = cpu_percent(process, 15'000, [] { Sleep(100); });
	PROCESS_MEMORY_COUNTERS_EX memory{ .cb = sizeof(memory) };
	GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
	std::printf("        processor: moving %.2f %%, still %.2f %% of one core; private memory %.1f MB\n", moving, still, memory.PrivateUsage / 1048576.0);
	check(moving <= 2 && still <= 0.3, "processor use is within its target");
	const Report wake{ .rx = 12345 };
	send(wake);
	check(shows(wake), "the first movement after a rest is passed on");
	send({});
}

int wmain(int count, wchar_t** arguments) {
	if (count != 2 || wcscmp(arguments[1], L"--run") != 0) {
		std::puts("Plugs in two virtual controllers and starts x360ce-lite.exe. Close every game first, then run: lite_e2e --run");
		return 2;
	}
	if (const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\x360ce.Lite")) {
		CloseHandle(mutex);
		std::puts("x360ce Lite is running. Close it first.");
		return 2;
	}
	if (!xinput.load() || !vigem_load(v)) {
		std::puts("XInput or ViGEmClient.dll is missing.");
		return 2;
	}
	GetModuleFileNameW(nullptr, folder, MAX_PATH);
	*(wcsrchr(folder, L'\\') + 1) = 0;
	swprintf_s(ini, L"%se2e.ini", folder);
	client = v.vigem_alloc();
	if (!client || v.vigem_connect(client) != VIGEM_ERROR_NONE) {
		std::puts("The ViGEmBus driver does not answer.");
		return 2;
	}
	const unsigned present = connected();
	if (__popcnt(present) > 2) {
		std::puts("Two free XInput places are needed. Disconnect a controller.");
		return 2;
	}
	job = CreateJobObjectW(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
	if (!plug_fake()) {
		std::puts("The stand-in controller did not appear.");
		unplug_fake();
		return 2;
	}
	std::printf("XInput places in use before: 0x%X; the stand-in holds place %d\n", present, fakeSlot + 1);

	PROCESS_INFORMATION process{};
	write_ini(50, 25, 1);
	if (start_and_find(process)) {
		test_scaling();
		test_rumble();
		test_reconnect();
		test_window(process);
		close_program(process);
	} else
		end_failed(process, "the program plugs in its virtual controller and passes input on");

	write_ini(100, 100, 1);
	if (start_and_find(process) && choose_fake()) {
		test_unchanged(window_of(process));
		test_under_load();
		measure(process.hProcess);
		close_program(process);
	} else
		end_failed(process, "the program starts again");

	write_ini(100, 100, 0);
	const unsigned before = connected();
	process = start_program();
	if (!process.hProcess)
		return 1;
	Sleep(2000);
	check(connected() == before, "switched off, it plugs in nothing");
	const double off = cpu_percent(process.hProcess, 5000, [] { Sleep(100); });
	std::printf("        processor while off: %.2f %%\n", off);
	output = 0;
	PostMessageW(window_of(process), WM_CLOSE, 0, 0);
	DWORD code = 1;
	WaitForSingleObject(process.hProcess, 5000);
	GetExitCodeProcess(process.hProcess, &code);
	check(code == 0, "switched off, it closes with exit code 0");

	unplug_fake();
	v.vigem_disconnect(client);
	v.vigem_free(client);
	DeleteFileW(ini);
	std::printf(failures ? "%d checks failed\n" : "lite_e2e: all passed\n", failures);
	return failures;
}
