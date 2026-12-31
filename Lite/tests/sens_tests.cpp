// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

#include "../src/sens.h"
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

static void aims_with_hysteresis() {
	bool aiming = false;
	const struct { uint8_t trigger; bool expected; } steps[] = {
		{ 0, false }, { 39, false }, { 40, true }, { 30, true }, { 24, false }, { 30, false }, { 255, true }, { 0, false } };
	for (const auto& step : steps) {
		aiming = update_ads(aiming, step.trigger, 40, 24);
		CHECK(aiming == step.expected);
	}
}

static void changes_only_the_right_stick() {
	const Settings s{ .hip = 50, .ads = 25 };
	bool aiming = false;
	Report in{ 0xFFFF, 0, 200, 1111, -2222, 20000, -10000 };
	Report expected = in;
	expected.rx = 10000;
	expected.ry = -5000;
	CHECK(map_report(in, s, aiming) == expected);
	CHECK(!aiming);
	in.lt = expected.lt = 255;
	expected.rx = 5000;
	expected.ry = -2500;
	CHECK(map_report(in, s, aiming) == expected);
	CHECK(aiming);
}

static void settings_survive_packing() {
	const Settings s{ .hip = 200, .ads = 10, .adsOn = 255, .adsOff = 254, .enabled = false };
	CHECK(unpack(pack(s)) == s);
	CHECK(unpack(pack(Settings{})) == Settings{});
	CHECK(clamp_percent(9) == 100);
	CHECK(clamp_percent(201) == 100);
	CHECK(clamp_percent(10) == 10);
	CHECK(clamp_percent(200) == 200);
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

int main() {
	unchanged_at_100();
	scales_and_rounds();
	stops_at_the_edge_and_keeps_direction();
	aims_with_hysteresis();
	changes_only_the_right_stick();
	settings_survive_packing();
	picks_the_real_controller();
	knows_a_used_controller();
	std::printf(failures ? "%d checks failed\n" : "sens_tests: all passed\n", failures);
	return failures;
}
