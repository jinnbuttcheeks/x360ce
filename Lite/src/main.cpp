// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

#include <windows.h>
#include <commctrl.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cwchar>
#include "pad_loop.h"
#include "hidhide.h"
#include "resource.h"
#include "sens.h"

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 2;
constexpr wchar_t MutexName[] = L"Local\\x360ce.Lite";

std::atomic<uint64_t> settingsWord;
lite::Settings settings;
lite::Settings saved; // As the file holds them.
wchar_t iniPath[MAX_PATH];
UINT showMessage;
UINT taskbarCreated;
bool inTray;
bool hideController = true;
bool showOnly; // Started with --show: only undo what an earlier run hid.

// ---- Settings file ----

void find_ini() noexcept {
	int count = 0;
	wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
	if (arguments && count == 3 && wcscmp(arguments[1], L"--ini") == 0)
		GetFullPathNameW(arguments[2], MAX_PATH, iniPath, nullptr);
	showOnly = arguments && count == 2 && wcscmp(arguments[1], L"--show") == 0;
	LocalFree(arguments);
	if (iniPath[0])
		return;
	wchar_t folder[MAX_PATH];
	if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, folder)))
		return;
	swprintf_s(iniPath, L"%s\\x360ce-lite", folder);
	CreateDirectoryW(iniPath, nullptr);
	swprintf_s(iniPath, L"%s\\x360ce-lite\\settings.ini", folder);
}

int read_number(const wchar_t* key, int fallback) noexcept {
	return static_cast<int>(GetPrivateProfileIntW(L"Lite", key, fallback, iniPath));
}

void write_number(const wchar_t* key, int value) noexcept {
	wchar_t text[16];
	swprintf_s(text, L"%d", value);
	WritePrivateProfileStringW(L"Lite", key, text, iniPath);
}

void load_settings() noexcept {
	settings.hip = static_cast<uint8_t>(lite::clamp_percent(read_number(L"Hip", settings.hip)));
	settings.ads = static_cast<uint8_t>(lite::clamp_percent(read_number(L"Ads", settings.ads)));
	settings.deadZone = static_cast<uint8_t>(lite::clamp_dead_zone(read_number(L"DeadZone", 0)));
	settings.recoil = static_cast<uint8_t>(lite::clamp_recoil(read_number(L"Recoil", 0)));
	settings.enabled = read_number(L"Enabled", 1) != 0;
	hideController = read_number(L"Hide", 1) != 0;
	const int on = read_number(L"AdsOn", settings.adsOn);
	const int off = read_number(L"AdsOff", settings.adsOff);
	if (off >= 0 && off < on && on <= 255) {
		settings.adsOn = static_cast<uint8_t>(on);
		settings.adsOff = static_cast<uint8_t>(off);
	}
	saved = settings;
	settingsWord = lite::pack(settings);
}

void save_settings() noexcept {
	if (saved == settings)
		return;
	saved = settings;
	write_number(L"Hip", settings.hip);
	write_number(L"Ads", settings.ads);
	write_number(L"DeadZone", settings.deadZone);
	write_number(L"Recoil", settings.recoil);
	write_number(L"Enabled", settings.enabled);
}

void apply_settings() noexcept {
	settingsWord = lite::pack(settings);
	padloop_settings_changed();
}

// ---- Texts ----

void status_text(wchar_t (&text)[128]) noexcept {
	const LoopStatus now = padloop_status();
	const wchar_t* fixed = L"";
	switch (now.state) {
	case LoopState::Off: fixed = L"Off. The virtual controller is unplugged."; break;
	case LoopState::Probing: fixed = L"Starting the virtual controller..."; break;
	case LoopState::NoSource: fixed = L"Waiting for a controller. With several, press a button on the one to use."; break;
	case LoopState::Active:
	case LoopState::Idle:
		swprintf_s(text, L"Working: controller %d to virtual controller %d%s", now.source + 1, now.own + 1, now.aiming ? L" (ADS)" : L"");
		return;
	case LoopState::Problem:
		switch (now.problem) {
		case Problem::XInputMissing: fixed = L"Windows' XInput is missing."; break;
		case Problem::LibraryMissing: fixed = L"ViGEmClient.dll is missing beside the program, or cannot be loaded."; break;
		case Problem::BusNotFound: fixed = L"The ViGEmBus driver is not installed or not running."; break;
		case Problem::NoFreeSlot: fixed = L"The virtual controller driver has no free place."; break;
		case Problem::NotIdentified: fixed = L"The virtual controller did not appear. Windows allows four controllers."; break;
		case Problem::NoTimer: fixed = L"Windows gave no precise timer. Windows 10 version 1803 or later is needed."; break;
		default:
			swprintf_s(text, L"The virtual controller driver answered error 0x%08X.", padloop_last_error());
			return;
		}
	}
	wcscpy_s(text, fixed);
}

void show_values(HWND window) noexcept {
	wchar_t text[16];
	swprintf_s(text, L"%d %%", settings.hip);
	SetDlgItemTextW(window, IDC_HIP_VALUE, text);
	swprintf_s(text, L"%d %%", settings.ads);
	SetDlgItemTextW(window, IDC_ADS_VALUE, text);
	swprintf_s(text, L"%d %%", settings.deadZone);
	SetDlgItemTextW(window, IDC_DEAD_ZONE_VALUE, text);
	swprintf_s(text, L"%d %%", settings.recoil);
	SetDlgItemTextW(window, IDC_RECOIL_VALUE, text);
}

// ---- Hiding the real controller ----

constexpr UINT_PTR HideTimer = 1;

void show_hiding(HWND window, HideState state) noexcept {
	const wchar_t* text = L"";
	switch (state) {
	case HideState::Off: text = L"Hiding is OFF: games also see your real controller."; break;
	case HideState::NotInstalled: text = L"Hiding is OFF: HidHide is not installed, so games also see your real controller."; break;
	case HideState::Hidden: text = L"Hiding is ON: only this program sees your real controller. Start the game after this."; break;
	case HideState::Busy: text = L"HidHide does not answer. Close its own window; this program tries again by itself."; break;
	case HideState::Inverse: text = L"Hiding is OFF: HidHide's \"inverse application cloak\" is on. Turn it off there first."; break;
	case HideState::OthersListed: text = L"Hiding is OFF: HidHide is off but lists other devices, which would vanish too. Turn it on or clear the list there."; break;
	case HideState::NotFound: text = L"Hiding is OFF: this controller is virtual, or two alike are connected."; break;
	case HideState::Failed: text = L"Hiding failed: HidHide refused the change."; break;
	}
	SetDlgItemTextW(window, IDC_NOTE, text);
}

// Hides or shows the real controller, whichever the window and the controller in use now ask for. While switched on,
// a controller that drops out stays hidden, so that a game does not grab it when it comes back.
void update_hiding(HWND window) noexcept {
	static HideState state = HideState::Off;
	const LoopStatus now = padloop_status();
	KillTimer(window, HideTimer);
	if (!settings.enabled || !hideController)
		state = hidhide_show() ? HideState::Off : HideState::Busy;
	else if (now.source >= 0)
		state = hidhide_hide(now.source);
	show_hiding(window, state);
	if (state == HideState::Busy)
		SetTimer(window, HideTimer, 2000, nullptr);
}

// ---- Tray ----

bool tray(HWND window, DWORD message) noexcept {
	NOTIFYICONDATAW data{ .cbSize = sizeof(data), .hWnd = window, .uID = 1, .uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP,
		.uCallbackMessage = WM_APP_TRAY, .hIcon = LoadIconW(nullptr, IDI_APPLICATION) };
	swprintf_s(data.szTip, L"x360ce Lite%s\nHip fire %d %%, ADS %d %%", settings.enabled ? L"" : L" (off)", settings.hip, settings.ads);
	if (!Shell_NotifyIconW(message, &data))
		return false;
	if (message == NIM_ADD) {
		data.uVersion = NOTIFYICON_VERSION_4;
		Shell_NotifyIconW(NIM_SETVERSION, &data);
	}
	return true;
}

void hide_to_tray(HWND window) noexcept {
	inTray = tray(window, NIM_ADD);
	// Without an icon to bring it back, the window stays on the taskbar.
	ShowWindow(window, inTray ? SW_HIDE : SW_MINIMIZE);
}

void restore(HWND window) noexcept {
	ShowWindow(window, SW_SHOWNORMAL);
	SetForegroundWindow(window);
	if (inTray)
		tray(window, NIM_DELETE);
	inTray = false;
}

void set_enabled(HWND window, bool enabled) noexcept {
	settings.enabled = enabled;
	CheckDlgButton(window, IDC_ENABLED, enabled ? BST_CHECKED : BST_UNCHECKED);
	apply_settings();
	save_settings();
	update_hiding(window);
	if (inTray)
		tray(window, NIM_MODIFY);
}

void tray_menu(HWND window, int x, int y) noexcept {
	const HMENU menu = CreatePopupMenu();
	AppendMenuW(menu, MF_STRING, IDM_OPEN, L"&Open");
	AppendMenuW(menu, MF_STRING | (settings.enabled ? MF_CHECKED : 0), IDM_ENABLED, L"&Enabled");
	AppendMenuW(menu, MF_STRING, IDM_EXIT, L"E&xit");
	SetMenuDefaultItem(menu, IDM_OPEN, FALSE);
	SetForegroundWindow(window); // Or a click elsewhere would not close the menu.
	const int chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, x, y, window, nullptr);
	DestroyMenu(menu);
	if (chosen == IDM_OPEN)
		restore(window);
	else if (chosen == IDM_ENABLED)
		set_enabled(window, !settings.enabled);
	else if (chosen == IDM_EXIT)
		DestroyWindow(window);
}

// ---- Window ----

void setup_slider(HWND window, int id, int value, int from = lite::MinPercent, int to = lite::MaxPercent) noexcept {
	SendDlgItemMessageW(window, id, TBM_SETRANGE, FALSE, MAKELPARAM(from, to));
	SendDlgItemMessageW(window, id, TBM_SETPAGESIZE, 0, 10);
	SendDlgItemMessageW(window, id, TBM_SETPOS, TRUE, value);
}

INT_PTR CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
	switch (message) {
	case WM_INITDIALOG:
		CheckDlgButton(window, IDC_ENABLED, settings.enabled ? BST_CHECKED : BST_UNCHECKED);
		setup_slider(window, IDC_HIP, settings.hip);
		setup_slider(window, IDC_ADS, settings.ads);
		setup_slider(window, IDC_DEAD_ZONE, settings.deadZone, 0, lite::MaxDeadZone);
		setup_slider(window, IDC_RECOIL, settings.recoil, 0, lite::MaxRecoil);
		show_values(window);
		CheckDlgButton(window, IDC_HIDE, hideController ? BST_CHECKED : BST_UNCHECKED);
		show_hiding(window, HideState::Off);
		return TRUE;
	case WM_HSCROLL:
		settings.hip = static_cast<uint8_t>(SendDlgItemMessageW(window, IDC_HIP, TBM_GETPOS, 0, 0));
		settings.ads = static_cast<uint8_t>(SendDlgItemMessageW(window, IDC_ADS, TBM_GETPOS, 0, 0));
		settings.deadZone = static_cast<uint8_t>(SendDlgItemMessageW(window, IDC_DEAD_ZONE, TBM_GETPOS, 0, 0));
		settings.recoil = static_cast<uint8_t>(SendDlgItemMessageW(window, IDC_RECOIL, TBM_GETPOS, 0, 0));
		show_values(window);
		apply_settings();
		if (LOWORD(wParam) == TB_ENDTRACK)
			save_settings();
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_ENABLED)
			set_enabled(window, IsDlgButtonChecked(window, IDC_ENABLED) == BST_CHECKED);
		else if (LOWORD(wParam) == IDC_HIDE) {
			hideController = IsDlgButtonChecked(window, IDC_HIDE) == BST_CHECKED;
			write_number(L"Hide", hideController);
			update_hiding(window);
		}
		return TRUE;
	case WM_SYSCOMMAND:
		if ((wParam & 0xFFF0) != SC_MINIMIZE)
			return FALSE;
		hide_to_tray(window);
		return TRUE;
	case WM_APP_STATUS: {
		wchar_t text[128];
		status_text(text);
		SetDlgItemTextW(window, IDC_STATUS, text);
		static int lastSource = -1;
		if (const int source = padloop_status().source; source != lastSource) {
			lastSource = source;
			update_hiding(window);
		}
		return TRUE;
	}
	case WM_APP_TRAY:
		if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT)
			restore(window);
		else if (LOWORD(lParam) == WM_CONTEXTMENU)
			tray_menu(window, static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam)));
		return TRUE;
	case WM_DEVICECHANGE:
		if (wParam == DBT_DEVNODES_CHANGED)
			padloop_devices_changed();
		return TRUE;
	case WM_TIMER:
		update_hiding(window);
		return TRUE;
	case WM_CLOSE:
		DestroyWindow(window);
		return TRUE;
	case WM_ENDSESSION:
		if (wParam) {
			save_settings();
			padloop_stop();
			hidhide_show();
		}
		return TRUE;
	case WM_DESTROY:
		if (inTray)
			tray(window, NIM_DELETE);
		save_settings();
		padloop_stop();
		while (!hidhide_show())
			if (MessageBoxW(nullptr, L"Your controller is still hidden, because HidHide does not answer. Close HidHide's own window, then "
				L"choose Retry. After Cancel, starting x360ce Lite again shows it.", L"x360ce Lite", MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY)
				break;
		PostQuitMessage(0);
		return TRUE;
	}
	if (message == showMessage)
		restore(window);
	else if (message == taskbarCreated && inTray)
		tray(window, NIM_ADD);
	else
		return FALSE;
	return TRUE;
}

// Windows slows the timers of a program whose window is hidden. This one works while hidden.
void keep_timer_speed() noexcept {
	PROCESS_POWER_THROTTLING_STATE state{ .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
		.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, .StateMask = 0 };
	if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)))
		return;
	// Windows 10 knows only the first of the two.
	state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
	SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t*, int) {
	showMessage = RegisterWindowMessageW(L"x360ce.Lite.Show");
	const HANDLE mutex = CreateMutexW(nullptr, FALSE, MutexName);
	if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
		AllowSetForegroundWindow(ASFW_ANY);
		PostMessageW(HWND_BROADCAST, showMessage, 0, 0);
		return 0;
	}
	taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
	keep_timer_speed();
	find_ini();
	load_settings();
	const bool shown = hidhide_recover(iniPath);
	if (showOnly) {
		MessageBoxW(nullptr, shown ? L"x360ce Lite hides no controller now."
			: L"HidHide does not answer. Close its own window and try again.", L"x360ce Lite", MB_OK);
		return !shown;
	}
	const INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
	InitCommonControlsEx(&controls);
	const HWND window = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, window_proc, 0);
	if (!window || !padloop_start(window, settingsWord))
		return 1;
	SendMessageW(window, WM_APP_STATUS, 0, 0);
	ShowWindow(window, SW_SHOWNORMAL);
	MSG message;
	while (GetMessageW(&message, nullptr, 0, 0) > 0)
		if (!IsDialogMessageW(window, &message)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	return 0;
}
