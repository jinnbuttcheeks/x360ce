// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// Windows' XInput, and which of its four places a virtual controller holds.
#pragma once
#include <windows.h>
#include <xinput.h>
#include "sens.h"
#include "vigem.h"

struct PadState {
	DWORD packet;
	lite::Report report;
};
static_assert(sizeof(PadState) == sizeof(XINPUT_STATE));

struct XInput {
	// Function 100 has no name. It is XInputGetState with the Guide button, on bit 0x0400.
	DWORD (WINAPI* get)(DWORD slot, PadState* state);
	DWORD (WINAPI* set)(DWORD slot, XINPUT_VIBRATION* vibration);

	bool load() noexcept {
		const HMODULE dll = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!dll)
			return false;
		void* state = reinterpret_cast<void*>(GetProcAddress(dll, MAKEINTRESOURCEA(100)));
		if (!state)
			state = reinterpret_cast<void*>(GetProcAddress(dll, "XInputGetState"));
		get = reinterpret_cast<decltype(get)>(state);
		set = reinterpret_cast<decltype(set)>(reinterpret_cast<void*>(GetProcAddress(dll, "XInputSetState")));
		return get && set;
	}

	bool read(int slot, PadState& state) const noexcept {
		return get(static_cast<DWORD>(slot), &state) == ERROR_SUCCESS;
	}
};

// The bus does not say which place Windows gave a virtual controller. Two small left stick positions are sent
// and looked for, both within 2 % of the centre, which no game takes for movement. Returns -1 when no place
// shows them within the time, or when the stop event is set.
inline int find_own_slot(const ViGEm& v, PVIGEM_CLIENT client, PVIGEM_TARGET target, const XInput& xinput, HANDLE stop, int timeoutMs) noexcept {
	constexpr lite::Report probes[] = { { .lx = 257, .ly = -129 }, { .lx = -513, .ly = 385 } };
	const ULONGLONG end = GetTickCount64() + timeoutMs;
	int step = 0;
	int candidate = -1;
	while (candidate < 0 || step < 2) {
		if (GetTickCount64() > end || (stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0)) {
			candidate = -1;
			break;
		}
		v.vigem_target_x360_update(client, target, probes[step]);
		Sleep(10);
		PadState state;
		if (step == 1) {
			if (xinput.read(candidate, state) && state.report == probes[1])
				step = 2;
			continue;
		}
		for (int slot = 0; slot < lite::SlotCount; slot++)
			if (xinput.read(slot, state) && state.report == probes[0]) {
				candidate = slot;
				step = 1;
				break;
			}
	}
	v.vigem_target_x360_update(client, target, {});
	return candidate;
}
