// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

#include "hidhide.h"
#include <winioctl.h>
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <xinput.h>
#include "hide_plan.h"

using lite::HideRecord;
using lite::HideSettings;
using lite::Texts;

namespace {

// From HidHide's Shared/HidHideIoctlContract.h (MIT licence).
constexpr DWORD control_code(DWORD function) noexcept { return CTL_CODE(32769, function, METHOD_BUFFERED, FILE_READ_DATA); }
constexpr DWORD GetPrograms = control_code(2048), SetPrograms = control_code(2049);
constexpr DWORD GetDevices = control_code(2050), SetDevices = control_code(2051);
constexpr DWORD GetActive = control_code(2052), SetActive = control_code(2053);
constexpr DWORD GetInverse = control_code(2054);

// The part of an Xbox 360 controller that XInput opens. Hiding only its HID part would leave XInput games seeing it.
constexpr GUID XusbInterface = { 0xEC87F1E3, 0xC13B, 0x4100, { 0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB } };

constexpr wchar_t Section[] = L"HidHide";

const wchar_t* ini;
HideRecord record;

// ---- Settings file ----

void write_record() noexcept {
	WritePrivateProfileStringW(Section, nullptr, nullptr, ini);
	if (record.empty())
		return;
	WritePrivateProfileStringW(Section, L"Program", record.program.c_str(), ini);
	WritePrivateProfileStringW(Section, L"Active", record.active ? L"1" : L"0", ini);
	for (size_t i = 0; i < record.devices.size(); i++)
		WritePrivateProfileStringW(Section, (L"Device" + std::to_wstring(i)).c_str(), record.devices[i].c_str(), ini);
}

void read_record() noexcept {
	record = {};
	wchar_t program[MAX_PATH * 2];
	GetPrivateProfileStringW(Section, L"Program", L"", program, ARRAYSIZE(program), ini);
	record.program = program;
	record.active = GetPrivateProfileIntW(Section, L"Active", 0, ini) == 1;
	for (int i = 0;; i++) {
		wchar_t text[MAX_DEVICE_ID_LEN];
		if (GetPrivateProfileStringW(Section, (L"Device" + std::to_wstring(i)).c_str(), L"", text, MAX_DEVICE_ID_LEN, ini) == 0)
			return;
		record.devices.emplace_back(text);
	}
}

// ---- Driver ----

class Driver {
public:
	// Only one program at a time may have it open, so a busy one is tried again for a moment.
	Driver() noexcept {
		for (int i = 0; i < 10; i++) {
			handle = CreateFileW(L"\\\\.\\HidHide", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
			if (handle != INVALID_HANDLE_VALUE)
				return;
			missing = GetLastError() == ERROR_FILE_NOT_FOUND;
			if (missing)
				return;
			Sleep(20);
		}
	}
	~Driver() {
		if (handle != INVALID_HANDLE_VALUE)
			CloseHandle(handle);
	}
	Driver(const Driver&) = delete;
	Driver& operator=(const Driver&) = delete;

	bool open() const noexcept { return handle != INVALID_HANDLE_VALUE; }
	bool installed() const noexcept { return !missing; }

	bool read(HideSettings& settings) const noexcept {
		return get(GetDevices, settings.devices) && get(GetPrograms, settings.programs)
			&& get(GetActive, settings.active) && get(GetInverse, settings.inverse);
	}
	bool set_programs(const HideSettings& settings) const noexcept { return set(SetPrograms, settings.programs); }
	bool set_devices(const HideSettings& settings) const noexcept { return set(SetDevices, settings.devices); }
	bool set_active(const HideSettings& settings) const noexcept {
		BOOLEAN value = settings.active;
		DWORD done;
		return DeviceIoControl(handle, SetActive, &value, sizeof(value), nullptr, 0, &done, nullptr);
	}

private:
	HANDLE handle = INVALID_HANDLE_VALUE;
	bool missing = false;

	bool get(DWORD code, bool& value) const noexcept {
		BOOLEAN answer = FALSE;
		DWORD done;
		if (!DeviceIoControl(handle, code, nullptr, 0, &answer, sizeof(answer), &done, nullptr))
			return false;
		value = answer != FALSE;
		return true;
	}
	bool get(DWORD code, Texts& list) const noexcept {
		DWORD bytes = 0;
		if (!DeviceIoControl(handle, code, nullptr, 0, nullptr, 0, &bytes, nullptr))
			return false;
		std::wstring data(bytes / sizeof(wchar_t), L'\0');
		if (bytes && !DeviceIoControl(handle, code, nullptr, 0, data.data(), bytes, &bytes, nullptr))
			return false;
		list = lite::split_multi(data);
		return true;
	}
	bool set(DWORD code, const Texts& list) const noexcept {
		std::wstring data = lite::join_multi(list);
		DWORD done;
		return DeviceIoControl(handle, code, data.data(), static_cast<DWORD>(data.size() * sizeof(wchar_t)), nullptr, 0, &done, nullptr);
	}
};

// The form HidHide names programs in: \Device\HarddiskVolume3\...
std::wstring own_path() noexcept {
	wchar_t path[MAX_PATH * 2];
	DWORD length = ARRAYSIZE(path);
	return QueryFullProcessImageNameW(GetCurrentProcess(), PROCESS_NAME_NATIVE, path, &length) ? std::wstring(path, length) : std::wstring();
}

// ---- Which device an XInput place is ----

std::wstring device_id(DEVINST device) noexcept {
	wchar_t id[MAX_DEVICE_ID_LEN];
	return CM_Get_Device_IDW(device, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS ? id : L"";
}

bool is_virtual(DEVINST device) noexcept {
	do {
		wchar_t service[64];
		ULONG size = sizeof(service);
		DEVPROPTYPE type;
		if (CM_Get_DevNode_PropertyW(device, &DEVPKEY_Device_Service, &type, reinterpret_cast<BYTE*>(service), &size, 0) == CR_SUCCESS
			&& lite::same_text(service, L"ViGEmBus"))
			return true;
	} while (CM_Get_Parent(&device, device, 0) == CR_SUCCESS);
	return false;
}

void add_with_children(DEVINST device, Texts& list) noexcept {
	list.push_back(device_id(device));
	DEVINST child;
	if (CM_Get_Child(&child, device, 0) != CR_SUCCESS)
		return;
	do
		add_with_children(child, list);
	while (CM_Get_Sibling(&child, child, 0) == CR_SUCCESS);
}

// XInput tells maker and product of a place, not the device. Two alike cannot be told apart, and hiding the wrong
// one would be worse than hiding none.
Texts devices_of(int slot) noexcept {
	struct Capabilities {
		XINPUT_CAPABILITIES basic;
		WORD vendor, product, version, unused;
		DWORD unused2;
	} capabilities{};
	using Get = DWORD(WINAPI*)(DWORD, DWORD, DWORD, Capabilities*);
	const HMODULE dll = GetModuleHandleW(L"xinput1_4.dll");
	const auto get = dll ? reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(dll, MAKEINTRESOURCEA(108)))) : nullptr;
	if (!get || get(1, static_cast<DWORD>(slot), 0, &capabilities) != ERROR_SUCCESS)
		return {};
	wchar_t wanted[32];
	swprintf_s(wanted, L"VID_%04X&PID_%04X", capabilities.vendor, capabilities.product);

	GUID xusb = XusbInterface;
	ULONG length = 0;
	if (CM_Get_Device_Interface_List_SizeW(&length, &xusb, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || length == 0)
		return {};
	std::wstring data(length, L'\0');
	if (CM_Get_Device_Interface_ListW(&xusb, nullptr, data.data(), length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
		return {};
	Texts found;
	for (const auto& path : lite::split_multi(data)) {
		wchar_t id[MAX_DEVICE_ID_LEN];
		ULONG size = sizeof(id);
		DEVPROPTYPE type;
		DEVINST device;
		if (CM_Get_Device_Interface_PropertyW(path.c_str(), &DEVPKEY_Device_InstanceId, &type, reinterpret_cast<BYTE*>(id), &size, 0) != CR_SUCCESS
			|| CM_Locate_DevNodeW(&device, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS
			|| !wcsstr(id, wanted))
			continue;
		if (is_virtual(device) || !found.empty())
			return {};
		add_with_children(device, found);
	}
	return found;
}

}

bool hidhide_recover(const wchar_t* iniPath) noexcept {
	ini = iniPath;
	read_record();
	return hidhide_show();
}

HideState hidhide_hide(int slot) noexcept {
	const Driver driver;
	if (!driver.installed())
		return HideState::NotInstalled;
	if (!driver.open())
		return HideState::Busy;
	const Texts devices = devices_of(slot);
	const std::wstring program = own_path();
	if (devices.empty() || program.empty())
		return HideState::NotFound;
	HideSettings settings;
	if (!driver.read(settings))
		return HideState::Failed;
	const HideSettings before = settings;
	switch (lite::plan_hide(settings, record, devices, program)) {
	case lite::HidePlan::Inverse: return HideState::Inverse;
	case lite::HidePlan::OthersListed: return HideState::OthersListed;
	case lite::HidePlan::Ready: break;
	}
	if (settings == before)
		return HideState::Hidden;
	// Written down before it is done, and this program is let in before the controller is hidden.
	write_record();
	return driver.set_programs(settings) && driver.set_devices(settings) && driver.set_active(settings)
		? HideState::Hidden : HideState::Failed;
}

bool hidhide_show() noexcept {
	if (record.empty())
		return true;
	const Driver driver;
	if (driver.installed()) {
		HideSettings settings;
		if (!driver.open() || !driver.read(settings))
			return false;
		lite::plan_show(settings, record);
		if (!driver.set_devices(settings) || !driver.set_active(settings) || !driver.set_programs(settings))
			return false;
	}
	record = {};
	write_record();
	return true;
}
