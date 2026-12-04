// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// The band scope engine (core/radio/scope.c): the points around the channel, the settle before a reading, a whole sweep
// and its time, the band's edges, the look on the channel between sweeps, the hold while the channel is busy, a point
// the receiver can't read, and the level's range.
#include <stdio.h>
#include <string.h>
#include "radio/scope.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

#define CENTER	146520000u
#define BAND_LO	144000000u
#define BAND_HI	148000000u

static scope_t s;
static uint32_t now;

// Poll every 25 ms until the sweep ends; the points read, each with level dbm(i)
static int sweep(int16_t (*dbm)(uint8_t))
{
	int tunes = 1;	// the caller's TUNE that started it
	scope_tuned(&s, now);
	for (int guard = 0; guard < 1000; guard++) {
		now += 25;
		scope_act_t a = scope_poll(&s, now, dbm(s.at));
		if (a == SCOPE_ACT_HOME)
			return tunes;
		if (a == SCOPE_ACT_TUNE) {
			tunes++;
			scope_tuned(&s, now);
		}
	}
	return -1;
}

static int16_t flat(uint8_t i) { (void)i; return -120; }
static int16_t carrier(uint8_t i) { return i == SCOPE_CENTER + 3 ? -60 : -121; }

static void test_points(void)
{
	CHECK(scope_step_hz(0) == 5000u && scope_step_hz(1) == 12500u && scope_step_hz(2) == 25000u &&
	      scope_step_hz(3) == 50000u && scope_step_hz(9) == 50000u);
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, 1000);
	CHECK(scope_on(&s) && s.phase == SCOPE_LOOK && s.span == 1 && s.step_hz == 12500u);
	CHECK(scope_hz(&s, SCOPE_CENTER) == CENTER);
	CHECK(scope_hz(&s, 0) == CENTER - 20u * 12500u && scope_hz(&s, SCOPE_POINTS - 1) == CENTER + 20u * 12500u);
	for (int i = 0; i < SCOPE_POINTS; i++)
		CHECK(s.level[i] == SCOPE_NO_LEVEL);
	scope_begin(&s, CENTER, 7, BAND_LO, BAND_HI, 1000);
	CHECK(s.span == SCOPE_SPANS - 1);
}

static void test_sweep(void)
{
	now = 5000;
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE);	// the first quiet poll: no look first
	CHECK(scope_sweeping(&s) && s.at == 0 && scope_tune_hz(&s) == scope_hz(&s, 0));
	scope_tuned(&s, now);
	CHECK(scope_poll(&s, now + SCOPE_SETTLE_MS - 1, -60) == SCOPE_ACT_NONE);	// still the last frequency
	CHECK(s.level[0] == SCOPE_NO_LEVEL && s.at == 0);
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, now);
	scope_home_poll(&s, now, false);
	uint32_t start = now;
	CHECK(sweep(carrier) == SCOPE_POINTS);
	CHECK(s.phase == SCOPE_LOOK && s.sweeps == 1);
	CHECK(s.sweep_ms == now - start && s.sweep_ms == SCOPE_POINTS * 25u);
	CHECK(s.level[SCOPE_CENTER + 3] == -60 && s.level[0] == -121 && s.level[SCOPE_POINTS - 1] == -121);
}

static void test_edges(void)
{
	// Five steps above the band's bottom: the 15 points below it are never read
	now = 9000;
	scope_begin(&s, BAND_LO + 5u * 12500u, 1, BAND_LO, BAND_HI, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE && s.at == 15);
	CHECK(scope_tune_hz(&s) == BAND_LO);
	CHECK(sweep(flat) == SCOPE_POINTS - 15);
	for (int i = 0; i < 15; i++)
		CHECK(s.level[i] == SCOPE_NO_LEVEL);
	CHECK(s.level[15] == -120 && s.level[SCOPE_POINTS - 1] == -120);
	// A step below 0 Hz is not a frequency
	scope_begin(&s, 50000u, 3, 0u, BAND_HI, now);
	CHECK(scope_hz(&s, 0) == 0u && scope_hz(&s, SCOPE_CENTER - 1) == 0u && scope_hz(&s, SCOPE_CENTER) == 50000u);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE && s.at == SCOPE_CENTER);
	// No point in the band: the scope stays on the channel
	scope_begin(&s, CENTER, 0, 1000u, 2000u, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_NONE && s.phase == SCOPE_LOOK);
}

static void test_look_and_hold(void)
{
	now = 20000;
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, now);
	scope_home_poll(&s, now, false);
	sweep(flat);
	// Back on the channel: the look lasts SCOPE_LOOK_MS
	uint32_t home = now;
	CHECK(scope_home_poll(&s, home + SCOPE_LOOK_MS - 1, false) == SCOPE_ACT_NONE && s.phase == SCOPE_LOOK);
	CHECK(scope_home_poll(&s, home + SCOPE_LOOK_MS, false) == SCOPE_ACT_TUNE && scope_sweeping(&s));
	// A signal on the channel during the look holds it, until quiet for SCOPE_RESUME_MS
	sweep(flat);
	home = now;
	CHECK(scope_home_poll(&s, home + 50, true) == SCOPE_ACT_NONE && s.phase == SCOPE_HELD);
	CHECK(scope_home_poll(&s, home + 3000, true) == SCOPE_ACT_NONE && s.phase == SCOPE_HELD);
	CHECK(scope_home_poll(&s, home + 3000 + SCOPE_RESUME_MS - 1, false) == SCOPE_ACT_NONE);
	CHECK(scope_home_poll(&s, home + 3000 + SCOPE_RESUME_MS, false) == SCOPE_ACT_TUNE);
	// The radio core brings the receiver home in a sweep (PTT): held from then
	scope_tuned(&s, now);
	scope_hold(&s, now);
	CHECK(s.phase == SCOPE_HELD && scope_poll(&s, now + 100, -60) == SCOPE_ACT_NONE);
	CHECK(scope_home_poll(&s, now + SCOPE_RESUME_MS, false) == SCOPE_ACT_TUNE && s.at == 0);
	// Ended: nothing more
	scope_end(&s);
	CHECK(!scope_on(&s) && scope_home_poll(&s, now + 99999, false) == SCOPE_ACT_NONE);
	CHECK(scope_poll(&s, now + 99999, -60) == SCOPE_ACT_NONE && scope_skip(&s, now) == SCOPE_ACT_NONE);
	scope_hold(&s, now);
	CHECK(!scope_on(&s));	// a hold doesn't start it
}

static void test_skip_and_range(void)
{
	now = 40000;
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, now);
	scope_home_poll(&s, now, false);
	CHECK(scope_skip(&s, now) == SCOPE_ACT_TUNE && s.at == 1 && s.level[0] == SCOPE_NO_LEVEL);
	scope_tuned(&s, now);
	CHECK(scope_poll(&s, now + SCOPE_SETTLE_MS, -160) == SCOPE_ACT_TUNE && s.level[1] == -127);
	scope_tuned(&s, now);
	CHECK(scope_poll(&s, now + SCOPE_SETTLE_MS, 5) == SCOPE_ACT_TUNE && s.level[2] == -1);
	s.at = SCOPE_POINTS - 1;
	CHECK(scope_skip(&s, now) == SCOPE_ACT_HOME && s.phase == SCOPE_LOOK && s.sweeps == 1);
}

int main(void)
{
	test_points();
	test_sweep();
	test_edges();
	test_look_and_hold();
	test_skip_and_range();
	if (failures) {
		printf("scopeTest: %d FAILED\n", failures);
		return 1;
	}
	printf("scopeTest: PASSED\n");
	return 0;
}
