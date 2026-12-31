// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// ViGEmClient.dll, bound while the program runs: the repository carries the library without its header.
#pragma once
#include <windows.h>
#include "sens.h"

using PVIGEM_CLIENT = void*;
using PVIGEM_TARGET = void*;

// The answers the program tells apart. The rest are in App.v4/ViGEm/Client/Enums/VIGEM_ERROR.cs.
using VIGEM_ERROR = uint32_t;
inline constexpr VIGEM_ERROR VIGEM_ERROR_NONE = 0x20000000;
inline constexpr VIGEM_ERROR VIGEM_ERROR_BUS_NOT_FOUND = 0xE0000001;
inline constexpr VIGEM_ERROR VIGEM_ERROR_NO_FREE_SLOT = 0xE0000002;

using X360Notification = void (*)(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large, uint8_t small_, uint8_t led);

struct ViGEm {
	PVIGEM_CLIENT (*vigem_alloc)();
	void (*vigem_free)(PVIGEM_CLIENT);
	VIGEM_ERROR (*vigem_connect)(PVIGEM_CLIENT);
	void (*vigem_disconnect)(PVIGEM_CLIENT);
	PVIGEM_TARGET (*vigem_target_x360_alloc)();
	void (*vigem_target_free)(PVIGEM_TARGET);
	VIGEM_ERROR (*vigem_target_add)(PVIGEM_CLIENT, PVIGEM_TARGET);
	VIGEM_ERROR (*vigem_target_remove)(PVIGEM_CLIENT, PVIGEM_TARGET);
	VIGEM_ERROR (*vigem_target_x360_update)(PVIGEM_CLIENT, PVIGEM_TARGET, lite::Report);
	VIGEM_ERROR (*vigem_target_x360_register_notification)(PVIGEM_CLIENT, PVIGEM_TARGET, X360Notification);
	void (*vigem_target_x360_unregister_notification)(PVIGEM_TARGET);
};

// Loads the library that lies beside the program, and no other. False when it or a function of it is missing.
inline bool vigem_load(ViGEm& v) noexcept {
	wchar_t path[MAX_PATH];
	const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
	wchar_t* name = length > 0 && length < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
	if (!name || wcscpy_s(name + 1, MAX_PATH - (name + 1 - path), L"ViGEmClient.dll") != 0)
		return false;
	const HMODULE dll = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!dll)
		return false;
	bool found = true;
	const auto bind = [&](auto& function, const char* export_) {
		function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(reinterpret_cast<void*>(GetProcAddress(dll, export_)));
		found = found && function;
	};
#define BIND(function) bind(v.function, #function)
	BIND(vigem_alloc);
	BIND(vigem_free);
	BIND(vigem_connect);
	BIND(vigem_disconnect);
	BIND(vigem_target_x360_alloc);
	BIND(vigem_target_free);
	BIND(vigem_target_add);
	BIND(vigem_target_remove);
	BIND(vigem_target_x360_update);
	BIND(vigem_target_x360_register_notification);
	BIND(vigem_target_x360_unregister_notification);
#undef BIND
	return found;
}
