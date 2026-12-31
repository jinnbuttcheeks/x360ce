// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

#include "../src/sens.h"
#include "../src/hide_plan.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace lite;

static int failures;
#define CHECK(condition) do { if (!(condition)) { failures++; std::printf("FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

static void unchanged_at_100() {
	for (Stick s : { Stick{ 12345, -6789 }, Stick{ 32767, 32767 }, Stick{ -32768, -32768 }, Stick{ 0, 0 } })
		CHECK(scale_stick(s, 100) == s);
}

static void scales_and_rounds() {
	CHECK((scale_stick({ 10000, -5000 }, 50) == Stick{ 5000, -2500 }));
	CHECK((scale_stick({ 3, -3 }, 50) == Stick{ 2, -2 }));
	CHECK((scale_stick({ 1, 0 }, 49) == Stick{ 0, 0 }));
	CHECK((scale_stick({ 0, 0 }, 200) == Stick{ 0, 0 }));
	CHECK((scale_stick({ -32768, 32767 }, 50) == Stick{ -16384, 16384 }));
}

static void stops_at_the_edge_and_keeps_direction() {
	CHECK((scale_stick({ 20000, 20000 }, 150) == Stick{ 30000, 30000 }));
	CHECK((scale_stick({ 30000, 15000 }, 150) == Stick{ 32767, 16384 }));
	CHECK((scale_stick({ 32767, 0 }, 150) == Stick{ 32767, 0 }));
	CHECK((scale_stick({ -32768, 0 }, 200) == Stick{ -32768, 0 }));
	constexpr double toDegrees = 180 / 3.14159265358979;
	for (int percent : { 50, 150, 200 })
		for (int degrees = 0; degrees < 360; degrees++) {
			const Stick in{ static_cast<int16_t>(30000 * std::cos(degrees / toDegrees)), static_cast<int16_t>(30000 * std::sin(degrees / toDegrees)) };
			const Stick out = scale_stick(in, percent);
			const double turned = std::remainder((std::atan2(out.y, out.x) - std::atan2(in.y, in.x)) * toDegrees, 360.0);
			CHECK(std::abs(turned) < 0.1);
		}
}

// What a game with this dead zone makes of the stick: from 0 inside it to 1 at the edge.
static double seen_by_game(Stick stick, int deadZone) {
	const double way = std::max(std::abs(int{ stick.x }), std::abs(int{ stick.y })) / 32768.0;
	return std::max(0.0, (way - deadZone / 100.0) / (1 - deadZone / 100.0));
}

static void low_values_get_past_the_dead_zone() {
	CHECK((scale_stick({ 32767, 0 }, 50, 50) == Stick{ 24576, 0 }));
	CHECK((scale_stick({ 16000, -16000 }, 50, 50) == Stick{ 16000, -16000 })); // Inside it nothing changes.
	CHECK((scale_stick({ 20000, -9000 }, 100, 50) == Stick{ 20000, -9000 }));
	CHECK((scale_stick({ 32767, 0 }, 200, 50) == Stick{ 32767, 0 }));
	for (int deadZone : { 0, 25, 50, 70 })
		for (int percent : { 10, 50, 90, 150 })
			for (int x = 0; x <= 32767; x += 97) {
				const Stick in{ static_cast<int16_t>(-x), static_cast<int16_t>(x / 3) };
				const double expected = std::min(1.0, seen_by_game(in, deadZone) * percent / 100);
				CHECK(std::abs(seen_by_game(scale_stick(in, percent, deadZone), deadZone) - expected) < 0.0002);
			}
}

static void recoil_pulls_down_past_the_dead_zone() {
	CHECK((pull_down({ 5000, 5000 }, 0, 50) == Stick{ 5000, 5000 }));
	CHECK((pull_down({ 0, 0 }, 25) == Stick{ 0, -8192 }));
	CHECK((pull_down({ 4000, 8192 }, 25) == Stick{ 4000, 0 })); // Pushing up as fast holds the view still.
	CHECK((pull_down({ 0, 8192 }, 25, 0) == Stick{ 0, 0 }));
	CHECK((pull_down({ 0, -32768 }, 60) == Stick{ 0, -32768 }));
	CHECK((pull_down({ 0, 0 }, 20, 50) == Stick{ 0, -19661 })); // Half the way is ignored, then a fifth of the rest.
	CHECK((pull_down({ 900, -700 }, 20, 50) == Stick{ 0, -19661 })); // A stick resting inside the dead zone adds nothing.
	for (int deadZone : { 0, 25, 50, 70 })
		for (int y = -32768; y <= 32767; y += 97) {
			const Stick in{ 0, static_cast<int16_t>(y) };
			const auto speed = [deadZone](Stick stick) { return stick.y < 0 ? -seen_by_game(stick, deadZone) : seen_by_game(stick, deadZone); };
			CHECK(std::abs(speed(pull_down(in, 30, deadZone)) - std::max(-1.0, speed(in) - 0.3)) < 0.0003);
		}
}

static void recoil_needs_both_triggers() {
	const Settings s{ .recoil = 25 };
	Held held;
	CHECK(map_report({ .rt = 255 }, s, held).ry == 0);
	CHECK(map_report({ .lt = 255 }, s, held).ry == 0);
	CHECK((map_report({ .lt = 255, .rt = 255 }, s, held) == Report{ .lt = 255, .rt = 255, .ry = -8192 }));
	CHECK(map_report({ .lt = 255, .rt = 30 }, s, held).ry == -8192); // Between the limits it keeps pulling.
	CHECK(map_report({ .lt = 255, .rt = 24 }, s, held).ry == 0);
}

static void aims_with_hysteresis() {
	bool aiming = false;
	const struct { uint8_t trigger; bool expected; } steps[] = {
		{ 0, false }, { 39, false }, { 40, true }, { 30, true }, { 24, false }, { 30, false }, { 255, true }, { 0, false } };
	for (const auto& step : steps) {
		aiming = update_trigger(aiming, step.trigger, 40, 24);
		CHECK(aiming == step.expected);
	}
}

static void changes_only_the_right_stick() {
	const Settings s{ .hip = 50, .ads = 25 };
	Held held;
	Report in{ 0xFFFF, 0, 200, 1111, -2222, 20000, -10000 };
	Report expected = in;
	expected.rx = 10000;
	expected.ry = -5000;
	CHECK(map_report(in, s, held) == expected);
	CHECK(!held.aiming);
	in.lt = expected.lt = 255;
	expected.rx = 5000;
	expected.ry = -2500;
	CHECK(map_report(in, s, held) == expected);
	CHECK(held.aiming);
}

static void settings_survive_packing() {
	const Settings s{ .hip = 200, .ads = 10, .adsOn = 255, .adsOff = 254, .deadZone = 70, .recoil = 60, .enabled = false };
	CHECK(unpack(pack(s)) == s);
	CHECK(unpack(pack(Settings{})) == Settings{});
	CHECK(clamp_percent(9) == 100);
	CHECK(clamp_percent(201) == 100);
	CHECK(clamp_percent(10) == 10);
	CHECK(clamp_percent(200) == 200);
	CHECK(clamp_dead_zone(70) == 70 && clamp_dead_zone(71) == 0 && clamp_dead_zone(-1) == 0);
	CHECK(clamp_recoil(60) == 60 && clamp_recoil(61) == 0 && clamp_recoil(-1) == 0);
}

static void picks_the_real_controller() {
	CHECK(pick_source(0b0000, 0b0000, 0, -1) == -1);
	CHECK(pick_source(0b0001, 0b0001, 0, -1) == -1); // Only the program's own.
	CHECK(pick_source(0b0011, 0b0000, 0, -1) == 1);  // One other: at once.
	CHECK(pick_source(0b0111, 0b0000, 0, -1) == -1); // Two others: waits for one to be used.
	CHECK(pick_source(0b0111, 0b0100, 0, -1) == 2);
	CHECK(pick_source(0b0111, 0b0100, 0, 1) == 1);   // The one in use is kept.
	CHECK(pick_source(0b0101, 0b0000, 0, 1) == 2);   // Until it disconnects.
}

static void knows_a_used_controller() {
	CHECK(!is_active({}));
	CHECK(!is_active({ .rx = -3255 }));
	CHECK(is_active({ .buttons = 0x1000 }));
	CHECK(is_active({ .lt = 31 }));
	CHECK(is_active({ .ry = -32768 }));
}

static void hides_and_takes_back_only_its_own() {
	const std::wstring program = L"\\Device\\HarddiskVolume3\\lite.exe";
	const Texts pad = { L"USB\\PAD&MI_00\\1", L"HID\\PAD&IG_00\\2" };
	const HideSettings empty;
	const HideSettings used{ .devices = { L"HID\\WHEEL\\1", L"hid\\pad&ig_00\\2" }, .programs = { L"\\Device\\HarddiskVolume3\\other.exe" }, .active = true };
	for (const auto& before : { empty, used }) {
		HideSettings settings = before;
		HideRecord record;
		CHECK(plan_hide(settings, record, pad, program) == HidePlan::Ready);
		CHECK(settings.active && contains(settings.programs, program));
		CHECK(contains(settings.devices, pad[0]) && contains(settings.devices, pad[1]));
		const HideSettings hidden = settings;
		const HideRecord first = record;
		CHECK(plan_hide(settings, record, pad, program) == HidePlan::Ready); // A second time changes nothing.
		CHECK(settings == hidden && record.devices == first.devices);
		plan_show(settings, record);
		CHECK(settings == before);
	}
}

static void leaves_other_hidhide_settings_alone() {
	const Texts pad = { L"HID\\PAD\\1" };
	HideRecord record;
	HideSettings off{ .devices = { L"HID\\WHEEL\\1" } };
	HideSettings settings = off;
	CHECK(plan_hide(settings, record, pad, L"lite.exe") == HidePlan::OthersListed);
	CHECK(settings == off && record.empty());
	const HideSettings turned{ .active = true, .inverse = true };
	settings = turned;
	CHECK(plan_hide(settings, record, pad, L"lite.exe") == HidePlan::Inverse);
	CHECK(settings == turned && record.empty());
	// Somebody lists another device while this program hides one: HidHide stays on for that.
	settings = {};
	plan_hide(settings, record, pad, L"lite.exe");
	settings.devices.push_back(L"HID\\WHEEL\\1");
	plan_show(settings, record);
	CHECK(settings.active && settings.devices == off.devices && settings.programs.empty());
}

static void reads_and_writes_hidhide_lists() {
	using namespace std::string_view_literals;
	CHECK(join_multi({}) == L"\0\0"sv);
	CHECK(join_multi({ L"a", L"bc" }) == L"a\0bc\0\0"sv);
	CHECK(split_multi(L"\0\0"sv).empty() && split_multi({}).empty());
	CHECK((split_multi(L"a\0bc\0\0"sv) == Texts{ L"a", L"bc" }));
}

int main() {
	hides_and_takes_back_only_its_own();
	leaves_other_hidhide_settings_alone();
	reads_and_writes_hidhide_lists();
	unchanged_at_100();
	scales_and_rounds();
	stops_at_the_edge_and_keeps_direction();
	low_values_get_past_the_dead_zone();
	recoil_pulls_down_past_the_dead_zone();
	recoil_needs_both_triggers();
	aims_with_hysteresis();
	changes_only_the_right_stick();
	settings_survive_packing();
	picks_the_real_controller();
	knows_a_used_controller();
	std::printf(failures ? "%d checks failed\n" : "sens_tests: all passed\n", failures);
	return failures;
}
