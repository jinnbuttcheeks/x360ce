// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// The whole of what the program decides, with no Windows calls, so that it can be tested alone.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace lite {

// The same fields in the same order as XINPUT_GAMEPAD and the bus's XUSB_REPORT.
struct Report {
	uint16_t buttons;
	uint8_t lt, rt;
	int16_t lx, ly, rx, ry;
	bool operator==(const Report&) const = default;
};
static_assert(sizeof(Report) == 12);

struct Stick {
	int16_t x, y;
	bool operator==(const Stick&) const = default;
};

inline constexpr int MinPercent = 10;
inline constexpr int MaxPercent = 200;
inline constexpr int DefaultPercent = 100;
inline constexpr int MaxDeadZone = 70;
inline constexpr int MaxRecoil = 60;
inline constexpr int SlotCount = 4;

struct Settings {
	uint8_t hip = DefaultPercent;
	uint8_t ads = DefaultPercent;
	// The left trigger aims from adsOn up, and stops aiming at adsOff and below. The right one fires at the same limits.
	uint8_t adsOn = 40;
	uint8_t adsOff = 24;
	// How much of the stick's way the game ignores, in percent.
	uint8_t deadZone = 0;
	// How fast the view is pulled down while aiming and firing, in percent of the full turning speed.
	uint8_t recoil = 0;
	bool enabled = true;
	bool operator==(const Settings&) const = default;
};

// A percentage that cannot be right leaves the stick unchanged.
constexpr int clamp_percent(int percent) noexcept {
	return percent < MinPercent || percent > MaxPercent ? DefaultPercent : percent;
}

constexpr int clamp_dead_zone(int percent) noexcept { return percent < 0 || percent > MaxDeadZone ? 0 : percent; }

constexpr int clamp_recoil(int percent) noexcept { return percent < 0 || percent > MaxRecoil ? 0 : percent; }

constexpr uint64_t pack(const Settings& s) noexcept {
	return uint64_t{ s.hip } | uint64_t{ s.ads } << 8 | uint64_t{ s.adsOn } << 16 | uint64_t{ s.adsOff } << 24
		| uint64_t{ s.enabled } << 32 | uint64_t{ s.deadZone } << 40 | uint64_t{ s.recoil } << 48;
}

constexpr Settings unpack(uint64_t word) noexcept {
	return { static_cast<uint8_t>(word), static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word >> 16),
		static_cast<uint8_t>(word >> 24), static_cast<uint8_t>(word >> 40), static_cast<uint8_t>(word >> 48),
		(word >> 32 & 1) != 0 };
}

// Both axes are scaled by one factor, which is lowered when the longer axis would pass the end of its range.
// Cutting off each axis alone would turn the direction towards a diagonal.
// Only the way beyond the game's dead zone is scaled: scaling all of it would leave a low percentage inside the dead
// zone, where the game ignores the stick altogether. Within the dead zone the stick stays as it is.
constexpr Stick scale_stick(Stick in, int percent, int deadZone = 0) noexcept {
	const int longest = std::max(std::abs(int{ in.x }), std::abs(int{ in.y }));
	const double ignored = deadZone * 32768 / 100.0;
	if (percent == DefaultPercent || longest <= ignored)
		return in;
	const double wanted = ignored + (longest - ignored) * percent / 100.0;
	const double factor = std::min(wanted, 32768.0) / longest;
	const auto scale = [factor](int value) {
		const double scaled = value * factor;
		const int rounded = static_cast<int>(scaled < 0 ? scaled - 0.5 : scaled + 0.5);
		return static_cast<int16_t>(std::clamp(rounded, -32768, 32767));
	};
	return { scale(in.x), scale(in.y) };
}

// Adds a steady downward pull to the stick. The pull is added to what the game makes of the stick, not to the stick
// itself: a small pull alone would stay inside the game's dead zone and do nothing.
constexpr Stick pull_down(Stick in, int percent, int deadZone = 0) noexcept {
	if (percent == 0)
		return in;
	const double ignored = deadZone * 32768 / 100.0;
	const double range = 32768 - ignored;
	const int longest = std::max(std::abs(int{ in.x }), std::abs(int{ in.y }));
	const double seen = longest > ignored ? (longest - ignored) / longest : 0;
	const double x = in.x * seen;
	const double y = in.y * seen - range * percent / 100.0;
	const double wanted = std::max(x < 0 ? -x : x, y < 0 ? -y : y);
	if (wanted < 0.5)
		return {};
	const double factor = (ignored + std::min(wanted, range)) / wanted;
	const auto place = [factor](double value) {
		const double scaled = value * factor;
		const int rounded = static_cast<int>(scaled < 0 ? scaled - 0.5 : scaled + 0.5);
		return static_cast<int16_t>(std::clamp(rounded, -32768, 32767));
	};
	return { place(x), place(y) };
}

// Between the two limits the answer stays as it was, so a trigger resting on a limit does not flicker.
constexpr bool update_trigger(bool wasHeld, uint8_t trigger, uint8_t on, uint8_t off) noexcept {
	return trigger >= on || (wasHeld && trigger > off);
}

struct Held {
	bool aiming = false;
	bool firing = false;
	bool operator==(const Held&) const = default;
};

// The pull needs both triggers: the right one alone is the accelerator in many games, where it would drag the view down.
constexpr Report map_report(const Report& in, const Settings& s, Held& held) noexcept {
	held.aiming = update_trigger(held.aiming, in.lt, s.adsOn, s.adsOff);
	held.firing = update_trigger(held.firing, in.rt, s.adsOn, s.adsOff);
	Stick right = scale_stick({ in.rx, in.ry }, held.aiming ? s.ads : s.hip, s.deadZone);
	if (held.aiming && held.firing)
		right = pull_down(right, s.recoil, s.deadZone);
	Report out = in;
	out.rx = right.x;
	out.ry = right.y;
	return out;
}

// Whether somebody is using the controller. The stick limit is above what a worn stick rests at.
constexpr bool is_active(const Report& r) noexcept {
	constexpr int stick = 8000;
	return r.buttons != 0 || r.lt > 30 || r.rt > 30 || std::abs(int{ r.lx }) > stick || std::abs(int{ r.ly }) > stick
		|| std::abs(int{ r.rx }) > stick || std::abs(int{ r.ry }) > stick;
}

// The slot to read, or -1. The one in use is kept while it stays connected; a single controller is taken at
// once, and among several the first one somebody uses. Never the slot of the program's own virtual controller.
constexpr int pick_source(unsigned connected, unsigned active, int own, int current) noexcept {
	if (own >= 0)
		connected &= ~(1u << own);
	if (current >= 0 && (connected >> current & 1))
		return current;
	const bool single = connected != 0 && (connected & (connected - 1)) == 0;
	const unsigned candidates = single ? connected : connected & active;
	for (int slot = 0; slot < SlotCount; slot++)
		if (candidates >> slot & 1)
			return slot;
	return -1;
}

}
