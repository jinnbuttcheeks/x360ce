// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// The thread that reads the real controller and feeds the virtual one.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>

enum class LoopState : uint8_t { Off, Problem, Probing, NoSource, Active, Idle };
enum class Problem : uint8_t { None, XInputMissing, LibraryMissing, BusNotFound, NoFreeSlot, NotIdentified, NoTimer, Other };

struct LoopStatus {
	LoopState state = LoopState::Off;
	Problem problem = Problem::None;
	int8_t source = -1; // XInput places, counted from 0.
	int8_t own = -1;
	bool aiming = false;
	uint8_t unused[3]{}; // Eight bytes, so that it is stored and read in one step.
	bool operator==(const LoopStatus&) const = default;
};
static_assert(std::atomic<LoopStatus>::is_always_lock_free);

// Posted to the window when the status changes.
inline constexpr UINT WM_APP_STATUS = WM_APP + 1;

// The settings word is lite::pack's. The window writes it and the thread reads it, so neither waits for the other.
bool padloop_start(HWND notify, const std::atomic<uint64_t>& settings) noexcept;
void padloop_settings_changed() noexcept;
void padloop_devices_changed() noexcept;
LoopStatus padloop_status() noexcept;
uint32_t padloop_last_error() noexcept;
// Unplugs the virtual controller and waits for the thread to end.
void padloop_stop() noexcept;
