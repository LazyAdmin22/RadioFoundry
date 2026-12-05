// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// The band scope engine (core/radio/scope.c): the points around the channel, the settle before a reading, a whole sweep
// and its time, the band's edges, the look on the channel between sweeps, the hold while the channel is busy, a point
// the receiver can't read, and the level's range. The jump to the next signal and the waterfall's rows. A broadcast
// station's steps and the wait between its sweeps, and its reading taken once the receiver's level has caught up.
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

// Levels: the floor at -120, signals where given
static void levels(int8_t lv[SCOPE_POINTS])
{
	for (int i = 0; i < SCOPE_POINTS; i++)
		lv[i] = -120;
}

static void test_next_peak(void)
{
	int8_t lv[SCOPE_POINTS];
	levels(lv);
	CHECK(scope_floor(lv) == -120);
	CHECK(scope_next_peak(lv, SCOPE_CENTER, 1) == SCOPE_CENTER);	// nothing: stays
	CHECK(scope_next_peak(lv, SCOPE_CENTER, -1) == SCOPE_CENTER);

	// A wide signal at 25..28, strongest at 27; a narrow one at 10; one only 9 dB up at 33 (not a signal)
	lv[25] = -90; lv[26] = -80; lv[27] = -70; lv[28] = -95;
	lv[10] = -100;
	lv[33] = -111;
	CHECK(scope_next_peak(lv, SCOPE_CENTER, 1) == 27);
	CHECK(scope_next_peak(lv, 27, 1) == 27);	// on the last signal that way: stays
	CHECK(scope_next_peak(lv, 25, 1) == 25);	// on its edge: past it there is none (33 is too weak): stays
	CHECK(scope_next_peak(lv, 27, -1) == 10);	// off this one, to the next
	CHECK(scope_next_peak(lv, SCOPE_CENTER, -1) == 10);
	CHECK(scope_next_peak(lv, 10, -1) == 10);
	CHECK(scope_next_peak(lv, 0, 1) == 10);

	// Equal strongest points: the nearest one
	lv[26] = -70;
	CHECK(scope_next_peak(lv, SCOPE_CENTER, 1) == 26);
	CHECK(scope_next_peak(lv, 40, -1) == 27);

	// Points not read don't count, as a floor or a signal
	levels(lv);
	for (int i = 0; i < 5; i++)
		lv[i] = SCOPE_NO_LEVEL;
	lv[30] = -100;
	CHECK(scope_floor(lv) == -120 && scope_next_peak(lv, 0, 1) == 30);
	for (int i = 0; i < SCOPE_POINTS; i++)
		lv[i] = SCOPE_NO_LEVEL;
	CHECK(scope_floor(lv) == SCOPE_NO_LEVEL && scope_next_peak(lv, 3, 1) == 3);

	// A stray low reading (as the radio gave) is not the floor: the signals stay apart and 6 / 4 still jump
	levels(lv);
	lv[0] = -127;
	lv[2] = -126;
	lv[10] = -100;
	lv[30] = -95;
	CHECK(scope_floor(lv) == -120);
	CHECK(scope_next_peak(lv, SCOPE_CENTER, 1) == 30 && scope_next_peak(lv, SCOPE_CENTER, -1) == 10);
	// Noise that moves a few dB: the floor sits in its lower part, and the noise isn't a signal
	for (int i = 0; i < SCOPE_POINTS; i++)
		lv[i] = (int8_t)(-122 + (i * 7) % 6);
	lv[30] = -95;
	int8_t q = scope_floor(lv);
	CHECK(q >= -122 && q <= -120);
	CHECK(scope_next_peak(lv, SCOPE_CENTER, 1) == 30 && scope_next_peak(lv, SCOPE_CENTER, -1) == SCOPE_CENTER);
}

static void test_hist(void)
{
	static scope_hist_t h;
	scope_hist_clear(&h);
	CHECK(scope_hist_row(&h, 0) == NULL);
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, 0);
	CHECK(!scope_hist_push(&h, &s));		// no whole sweep yet
	for (uint32_t k = 1; k <= SCOPE_HIST + 3; k++) {
		s.sweeps = k;
		s.level[0] = (int8_t)-k;
		CHECK(scope_hist_push(&h, &s));
		CHECK(!scope_hist_push(&h, &s));	// the same sweep again
	}
	CHECK(h.n == SCOPE_HIST);
	CHECK(scope_hist_row(&h, 0)[0] == -(SCOPE_HIST + 3));	// newest first
	CHECK(scope_hist_row(&h, SCOPE_HIST - 1)[0] == -4);	// the oldest kept
	CHECK(scope_hist_row(&h, SCOPE_HIST) == NULL);

	// Another span: the old rows are of other frequencies
	scope_begin(&s, CENTER, 2, BAND_LO, BAND_HI, 0);
	s.sweeps = 1;
	CHECK(scope_hist_push(&h, &s));
	CHECK(h.n == 1 && scope_hist_row(&h, 1) == NULL);
	// A restart on the same points (the screen left and opened again) counts from 1 again
	scope_begin(&s, CENTER, 2, BAND_LO, BAND_HI, 0);
	s.sweeps = 1;
	CHECK(!scope_hist_push(&h, &s));	// looks like the sweep kept: the screen clears it on entry
	scope_hist_clear(&h);
	CHECK(scope_hist_push(&h, &s) && h.n == 1);
}

// A broadcast station's scope (Tyler Kramer, 2026): its steps, the first sweep at once, then SCOPE_BCAST_EVERY_MS
// between sweeps, a hold no shorter, and scope_again
static void test_bcast(void)
{
	CHECK(scope_bcast_step_hz(0) == 100000u && scope_bcast_step_hz(1) == 200000u &&
	      scope_bcast_step_hz(2) == 400000u && scope_bcast_step_hz(3) == 500000u && scope_bcast_step_hz(9) == 500000u);
	now = 1000;	// less than the wait: the first sweep still comes at once
	scope_begin_bcast(&s, 101100000u, 1, 65000000u, 108000000u, now);
	CHECK(s.bcast && s.step_hz == 200000u && s.every_ms == SCOPE_BCAST_EVERY_MS);
	CHECK(scope_hz(&s, 0) == 97100000u && scope_hz(&s, SCOPE_POINTS - 1) == 105100000u);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE);
	CHECK(sweep(flat) == SCOPE_POINTS && s.sweeps == 1);
	CHECK(scope_home_poll(&s, now + SCOPE_LOOK_MS, false) == SCOPE_ACT_NONE);
	CHECK(scope_home_poll(&s, now + SCOPE_BCAST_EVERY_MS - 1, false) == SCOPE_ACT_NONE);
	CHECK(scope_home_poll(&s, now + SCOPE_BCAST_EVERY_MS, false) == SCOPE_ACT_TUNE);
	CHECK(sweep(flat) == SCOPE_POINTS && s.sweeps == 2);
	// Held: no sooner than the wait either
	scope_hold(&s, now);
	CHECK(scope_home_poll(&s, now + SCOPE_RESUME_MS, false) == SCOPE_ACT_NONE);
	CHECK(scope_home_poll(&s, now + SCOPE_BCAST_EVERY_MS, false) == SCOPE_ACT_TUNE);
	CHECK(sweep(flat) == SCOPE_POINTS && s.sweeps == 3);
	// Again: the next quiet poll, but a signal on the channel still holds it
	now += 100;
	scope_again(&s, now);
	CHECK(scope_home_poll(&s, now, true) == SCOPE_ACT_NONE && s.phase == SCOPE_HELD);
	scope_again(&s, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE);
	scope_again(&s, now);	// in a sweep: nothing
	CHECK(scope_sweeping(&s));
	// The band's top: points past 108 MHz unread
	scope_begin_bcast(&s, 106100000u, 3, 65000000u, 108000000u, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE);
	CHECK(sweep(flat) == SCOPE_CENTER + 4 && s.level[SCOPE_CENTER + 3] == -120 &&
	      s.level[SCOPE_CENTER + 4] == SCOPE_NO_LEVEL);
	// The FM scope keeps its own steps and no wait
	scope_begin(&s, CENTER, 1, BAND_LO, BAND_HI, now);
	CHECK(!s.bcast && s.every_ms == 0 && s.step_hz == 12500u);
}

// The broadcast receiver's level, done tuning at `done`, one poll every 25 ms: from the poll at done + 25 * i
static int16_t climb[] = { -92, -90, -85, -80, -72, -66, -62, -62, -61 };

// Polls from done on, with levels lv[]: the time the point was read, 0 if not by the last
static uint32_t read_at(uint32_t done, const int16_t *lv, int n)
{
	for (int i = 0; i < n; i++) {
		uint32_t t = done + 25u * (uint32_t)i;
		if (scope_bcast_poll(&s, t, false, lv[i]) != SCOPE_ACT_NONE)
			return t;
	}
	return 0;
}

// A broadcast point's reading (Tyler Kramer, 2026): not while the receiver tunes (skipped after SCOPE_BCAST_TUNE_MS),
// and not before SCOPE_BCAST_LEVEL_MS after it says it has tuned; then once the level stops climbing (on the radio a
// station at -62 dBm read -92 at once and -76 after 100 ms), at SCOPE_BCAST_LEVEL_MAX_MS at the latest
static void test_bcast_level(void)
{
	now = 50000;
	scope_begin_bcast(&s, 101100000u, 1, 65000000u, 108000000u, now);
	CHECK(scope_home_poll(&s, now, false) == SCOPE_ACT_TUNE && s.at == 0);
	scope_tuned(&s, now);
	now += 25;
	CHECK(scope_bcast_poll(&s, now, true, -92) == SCOPE_ACT_NONE);	// still tuning
	now += 25;
	uint32_t done = now;
	// A station: read once it stops climbing, past the least wait
	CHECK(read_at(done, climb, 9) == done + 7 * 25 && s.level[0] == -62 && s.at == 1 && s.done_ms == done);
	// An empty frequency: level at once, read at the least wait
	now = done + 7 * 25;
	scope_tuned(&s, now);
	CHECK(!s.done);
	static const int16_t flat_lv[] = { -85, -85, -85, -85, -85, -85 };
	CHECK(read_at(now + 25, flat_lv, 6) == now + 25 + SCOPE_BCAST_LEVEL_MS && s.level[1] == -85);
	// One a little under the poll's before at the least wait: read then, its own level
	now += 25 + SCOPE_BCAST_LEVEL_MS;
	scope_tuned(&s, now);
	static const int16_t dip[] = { -92, -88, -84, -83, -84, -80 };
	CHECK(read_at(now + 25, dip, 6) == now + 25 + SCOPE_BCAST_LEVEL_MS && s.level[2] == -84);
	// Still climbing at the most wait: read there
	now += 25 + SCOPE_BCAST_LEVEL_MS;
	scope_tuned(&s, now);
	int16_t up[SCOPE_BCAST_LEVEL_MAX_MS / 25 + 4];
	for (int i = 0; i < (int)(sizeof up / sizeof up[0]); i++)
		up[i] = (int16_t)(-120 + i);
	CHECK(read_at(now + 25, up, (int)(sizeof up / sizeof up[0])) == now + 25 + SCOPE_BCAST_LEVEL_MAX_MS &&
	      s.level[3] == -120 + SCOPE_BCAST_LEVEL_MAX_MS / 25 && s.at == 4);
	// A receiver that never says it has tuned: skipped, unread
	now += 25 + SCOPE_BCAST_LEVEL_MAX_MS;
	scope_tuned(&s, now);
	CHECK(scope_bcast_poll(&s, now + SCOPE_BCAST_TUNE_MS - 1, true, -60) == SCOPE_ACT_NONE);
	CHECK(scope_bcast_poll(&s, now + SCOPE_BCAST_TUNE_MS, true, -60) == SCOPE_ACT_TUNE && s.level[4] == SCOPE_NO_LEVEL &&
	      s.at == 5);
	// Out of a sweep: nothing
	scope_hold(&s, now);
	CHECK(scope_bcast_poll(&s, now + 99999, false, -60) == SCOPE_ACT_NONE);
}

int main(void)
{
	test_points();
	test_sweep();
	test_edges();
	test_look_and_hold();
	test_skip_and_range();
	test_next_peak();
	test_hist();
	test_bcast();
	test_bcast_level();
	if (failures) {
		printf("scopeTest: %d FAILED\n", failures);
		return 1;
	}
	printf("scopeTest: PASSED\n");
	return 0;
}
