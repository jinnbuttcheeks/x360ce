// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// Runs the built program against a second virtual controller that stands in for the real one, and measures it.
// Needs the ViGEmBus driver and two free XInput places. Do not run it while a game is open, or touch a controller.
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <random>
#include <vector>
#include "../src/xinput_pads.h"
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

static double cpu_ms(HANDLE process) {
	FILETIME created, exited, kernel, user;
	GetProcessTimes(process, &created, &exited, &kernel, &user);
	const auto ms = [](FILETIME t) { return (uint64_t{ t.dwHighDateTime } << 32 | t.dwLowDateTime) / 10'000.0; };
	return ms(kernel) + ms(user);
}

// Percent of one core over the time given, while something is done every millisecond.
template <class F> static double cpu_percent(HANDLE process, int milliseconds, F each) {
	const double cpu = cpu_ms(process);
	const double start = now_ms();
	while (now_ms() - start < milliseconds)
		each();
	return (cpu_ms(process) - cpu) * 100 / (now_ms() - start);
}

static wchar_t folder[MAX_PATH];
static wchar_t ini[MAX_PATH];

static void write_ini(int hip, int ads, int enabled) {
	FILE* file;
	if (_wfopen_s(&file, ini, L"w") == 0) {
		std::fprintf(file, "[Lite]\nHip=%d\nAds=%d\nEnabled=%d\n", hip, ads, enabled);
		std::fclose(file);
	}
}

static PROCESS_INFORMATION start_program() {
	wchar_t command[MAX_PATH * 3];
	swprintf_s(command, L"\"%sx360ce-lite.exe\" --ini \"%s\"", folder, ini);
	STARTUPINFOW startup{ .cb = sizeof(startup), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_SHOWMINNOACTIVE };
	PROCESS_INFORMATION process{};
	CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process);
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

static void test_unchanged() {
	std::mt19937 random(1);
	int wrong = 0;
	for (int i = 0; i < 200; i++) {
		const auto stick = [&] { return static_cast<int16_t>(random()); };
		const Report in{ static_cast<uint16_t>(random() & 0xF7FF), static_cast<uint8_t>(random()), static_cast<uint8_t>(random()), stick(), stick(), stick(), stick() };
		send(in);
		wrong += !shows(in);
	}
	send({});
	check(wrong == 0, "at 100 % and 100 % the output equals the input, 200 random states");
}

static void measure(HANDLE process) {
	std::vector<double> delays;
	for (int i = 0; i < 1000; i++) {
		const Report in{ .rx = static_cast<int16_t>(i % 2 ? 10000 + i : -10000 - i) };
		PadState state;
		const double start = now_ms();
		send(in);
		// The time the change takes to reach a reader of the stand-in itself is the driver's, not the program's.
		while (!(xinput.read(fakeSlot, state) && state.report.rx == in.rx) && now_ms() - start < 100) {}
		const double arrived = now_ms();
		while (!(xinput.read(output, state) && state.report.rx == in.rx) && now_ms() - start < 100) {}
		delays.push_back(now_ms() - arrived);
		Sleep(2 + i % 3);
	}
	std::sort(delays.begin(), delays.end());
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
		close_program(process);
	} else
		check(false, "the program plugs in its virtual controller");

	write_ini(100, 100, 1);
	if (start_and_find(process) && choose_fake()) {
		test_unchanged();
		measure(process.hProcess);
		close_program(process);
	} else
		check(false, "the program starts again");

	write_ini(100, 100, 0);
	const unsigned before = connected();
	process = start_program();
	Sleep(2000);
	check(connected() == before, "switched off, it plugs in nothing");
	const double off = cpu_percent(process.hProcess, 5000, [] { Sleep(100); });
	std::printf("        processor while off: %.2f %%\n", off);
	output = 0;
	PostMessageW(window_of(process), WM_CLOSE, 0, 0);
	if (WaitForSingleObject(process.hProcess, 5000) != WAIT_OBJECT_0) {
		check(false, "switched off, it closes");
		TerminateProcess(process.hProcess, 1);
	}

	unplug_fake();
	v.vigem_disconnect(client);
	v.vigem_free(client);
	DeleteFileW(ini);
	std::printf(failures ? "%d checks failed\n" : "lite_e2e: all passed\n", failures);
	return failures;
}
