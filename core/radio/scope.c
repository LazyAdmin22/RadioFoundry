// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// The band scope engine (scope.h)
#include <string.h>
#include "radio/scope.h"
#include "config.h"

#if CONFIG_BAND_SCOPE

uint32_t scope_step_hz(uint8_t span)
{
	static const uint32_t steps[SCOPE_SPANS] = { 5000u, 12500u, 25000u, 50000u };
	return steps[span < SCOPE_SPANS ? span : SCOPE_SPANS - 1u];
}

uint32_t scope_bcast_step_hz(uint8_t span)
{
	static const uint32_t steps[SCOPE_SPANS] = { 100000u, 200000u, 400000u, 500000u };
	return steps[span < SCOPE_SPANS ? span : SCOPE_SPANS - 1u];
}

uint32_t scope_hz(const scope_t *s, uint8_t i)
{
	int32_t off = ((int32_t)i - SCOPE_CENTER) * (int32_t)s->step_hz;
	return off < 0 && (uint32_t)-off > s->center_hz ? 0u : (uint32_t)((int32_t)s->center_hz + off);
}

static bool in_band(const scope_t *s, uint8_t i)
{
	uint32_t hz = scope_hz(s, i);
	return hz != 0u && hz >= s->lo_hz && hz <= s->hi_hz;
}

// From point i on, the first one in the band; SCOPE_POINTS when none is left
static uint8_t next_point(const scope_t *s, uint8_t i)
{
	while (i < SCOPE_POINTS && !in_band(s, i))
		i++;
	return i;
}

static void look(scope_t *s, uint32_t now_ms)
{
	s->phase = SCOPE_LOOK;
	s->phase_ms = now_ms;
}

// How long LOOK (held: HELD) stays on the user's channel before a sweep
static uint32_t wait_ms(const scope_t *s, bool held)
{
	uint32_t base = held ? SCOPE_RESUME_MS : SCOPE_LOOK_MS;
	return s->every_ms > base ? s->every_ms : base;
}

// The sweep ends at point i or after it: on to the next point in the band, or home with the sweep counted
static scope_act_t advance(scope_t *s, uint8_t i, uint32_t now_ms)
{
	s->at = next_point(s, i);
	if (s->at < SCOPE_POINTS)
		return SCOPE_ACT_TUNE;
	uint32_t ms = now_ms - s->sweep_start_ms;
	s->sweep_ms = (uint16_t)(ms > UINT16_MAX ? UINT16_MAX : ms);
	s->sweeps++;
	look(s, now_ms);
	return SCOPE_ACT_HOME;
}

void scope_begin(scope_t *s, uint32_t center_hz, uint8_t span, uint32_t lo_hz, uint32_t hi_hz, uint32_t now_ms)
{
	memset(s, 0, sizeof(*s));
	memset(s->level, (uint8_t)SCOPE_NO_LEVEL, sizeof s->level);
	s->span = span < SCOPE_SPANS ? span : SCOPE_SPANS - 1u;
	s->center_hz = center_hz;
	s->step_hz = scope_step_hz(s->span);
	s->lo_hz = lo_hz;
	s->hi_hz = hi_hz;
	look(s, now_ms - SCOPE_LOOK_MS);
}

void scope_begin_bcast(scope_t *s, uint32_t center_hz, uint8_t span, uint32_t lo_hz, uint32_t hi_hz, uint32_t now_ms)
{
	scope_begin(s, center_hz, span, lo_hz, hi_hz, now_ms);
	s->bcast = true;
	s->step_hz = scope_bcast_step_hz(s->span);
	s->every_ms = SCOPE_BCAST_EVERY_MS;
	look(s, now_ms - wait_ms(s, false));
}

void scope_end(scope_t *s)
{
	s->phase = SCOPE_OFF;
}

void scope_again(scope_t *s, uint32_t now_ms)
{
	if (s->phase == SCOPE_LOOK || s->phase == SCOPE_HELD)
		look(s, now_ms - wait_ms(s, false));	// a signal on the channel still holds it (scope_home_poll)
}

void scope_tuned(scope_t *s, uint32_t now_ms)
{
	s->tuned_ms = now_ms;
	s->done = false;
}

scope_act_t scope_skip(scope_t *s, uint32_t now_ms)
{
	if (s->phase != SCOPE_SWEEP)
		return SCOPE_ACT_NONE;
	s->level[s->at] = SCOPE_NO_LEVEL;
	return advance(s, (uint8_t)(s->at + 1u), now_ms);
}

// The point's level, and on to the next
static scope_act_t take(scope_t *s, uint32_t now_ms, int16_t dbm)
{
	s->level[s->at] = (int8_t)(dbm < -127 ? -127 : dbm > -1 ? -1 : dbm);
	return advance(s, (uint8_t)(s->at + 1u), now_ms);
}

scope_act_t scope_poll(scope_t *s, uint32_t now_ms, int16_t dbm)
{
	if (s->phase != SCOPE_SWEEP || now_ms - s->tuned_ms < SCOPE_SETTLE_MS)
		return SCOPE_ACT_NONE;
	return take(s, now_ms, dbm);
}

scope_act_t scope_bcast_poll(scope_t *s, uint32_t now_ms, bool tuning, int16_t dbm)
{
	if (s->phase != SCOPE_SWEEP)
		return SCOPE_ACT_NONE;
	if (tuning) {
		s->done = false;
		return now_ms - s->tuned_ms >= SCOPE_BCAST_TUNE_MS ? scope_skip(s, now_ms) : SCOPE_ACT_NONE;
	}
	if (!s->done) {
		s->done = true;
		s->done_ms = now_ms;
		s->last = INT8_MIN;
	}
	int8_t prev = s->last;
	s->last = (int8_t)(dbm < -127 ? -127 : dbm > -1 ? -1 : dbm);
	uint32_t since = now_ms - s->done_ms;
	if (since < SCOPE_BCAST_LEVEL_MS || (since < SCOPE_BCAST_LEVEL_MAX_MS && s->last > prev))
		return SCOPE_ACT_NONE;	// too soon, or still climbing
	return take(s, now_ms, dbm);
}

scope_act_t scope_home_poll(scope_t *s, uint32_t now_ms, bool busy)
{
	if (s->phase != SCOPE_LOOK && s->phase != SCOPE_HELD)
		return SCOPE_ACT_NONE;
	if (busy) {
		scope_hold(s, now_ms);
		return SCOPE_ACT_NONE;
	}
	uint32_t wait = wait_ms(s, s->phase == SCOPE_HELD);
	uint32_t since = s->phase == SCOPE_HELD ? s->heard_ms : s->phase_ms;
	if (now_ms - since < wait)
		return SCOPE_ACT_NONE;
	s->at = next_point(s, 0);
	if (s->at >= SCOPE_POINTS) {
		look(s, now_ms);	// nothing in the band to read: stay on the channel
		return SCOPE_ACT_NONE;
	}
	s->phase = SCOPE_SWEEP;
	s->sweep_start_ms = now_ms;
	return SCOPE_ACT_TUNE;
}

void scope_hold(scope_t *s, uint32_t now_ms)
{
	if (s->phase == SCOPE_OFF)
		return;
	s->phase = SCOPE_HELD;
	s->heard_ms = now_ms;
}

int8_t scope_floor(const int8_t level[SCOPE_POINTS])
{
	// The levels read, sorted (insertion: 41 at most); the one a quarter of the way up. Not the lowest: one reading
	// far under the rest (on the radio) made every other point a signal, so 4 / 6 found one run and stayed
	int8_t v[SCOPE_POINTS];
	int n = 0;
	for (int i = 0; i < SCOPE_POINTS; i++) {
		if (level[i] == SCOPE_NO_LEVEL)
			continue;
		int j = n++;
		for (; j > 0 && v[j - 1] > level[i]; j--)
			v[j] = v[j - 1];
		v[j] = level[i];
	}
	return n == 0 ? SCOPE_NO_LEVEL : v[n / 4];
}

static bool is_signal(const int8_t level[SCOPE_POINTS], int i, int8_t floor_db)
{
	return level[i] != SCOPE_NO_LEVEL && level[i] >= floor_db + SCOPE_SIGNAL_DB;
}

uint8_t scope_next_peak(const int8_t level[SCOPE_POINTS], uint8_t from, int dir)
{
	int8_t q = scope_floor(level);
	if (q == SCOPE_NO_LEVEL || from >= SCOPE_POINTS || dir == 0)
		return from;
	int d = dir > 0 ? 1 : -1;
	int i = from;
	while (i >= 0 && i < SCOPE_POINTS && is_signal(level, i, q))
		i += d;		// off the signal the cursor is on
	while (i >= 0 && i < SCOPE_POINTS && !is_signal(level, i, q))
		i += d;		// to the next one
	if (i < 0 || i >= SCOPE_POINTS)
		return from;
	int best = i;
	for (; i >= 0 && i < SCOPE_POINTS && is_signal(level, i, q); i += d)
		if (level[i] > level[best])
			best = i;	// its strongest point, the nearest of equals
	return (uint8_t)best;
}

void scope_hist_clear(scope_hist_t *h)
{
	memset(h, 0, sizeof(*h));
}

bool scope_hist_push(scope_hist_t *h, const scope_t *s)
{
	if (s->sweeps == 0 || (h->n != 0 && s->sweeps == h->sweeps))
		return false;
	if (h->n != 0 && (s->center_hz != h->center_hz || s->step_hz != h->step_hz))
		scope_hist_clear(h);
	h->head = h->n == 0 ? 0 : (uint8_t)((h->head + 1u) % SCOPE_HIST);
	memcpy(h->row[h->head], s->level, SCOPE_POINTS);
	if (h->n < SCOPE_HIST)
		h->n++;
	h->sweeps = s->sweeps;
	h->center_hz = s->center_hz;
	h->step_hz = s->step_hz;
	return true;
}

const int8_t *scope_hist_row(const scope_hist_t *h, uint8_t age)
{
	if (age >= h->n)
		return NULL;
	return h->row[(h->head + SCOPE_HIST - age) % SCOPE_HIST];
}

#endif
