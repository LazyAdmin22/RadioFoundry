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

void scope_end(scope_t *s)
{
	s->phase = SCOPE_OFF;
}

void scope_tuned(scope_t *s, uint32_t now_ms)
{
	s->tuned_ms = now_ms;
}

scope_act_t scope_skip(scope_t *s, uint32_t now_ms)
{
	if (s->phase != SCOPE_SWEEP)
		return SCOPE_ACT_NONE;
	s->level[s->at] = SCOPE_NO_LEVEL;
	return advance(s, (uint8_t)(s->at + 1u), now_ms);
}

scope_act_t scope_poll(scope_t *s, uint32_t now_ms, int16_t dbm)
{
	if (s->phase != SCOPE_SWEEP || now_ms - s->tuned_ms < SCOPE_SETTLE_MS)
		return SCOPE_ACT_NONE;
	s->level[s->at] = (int8_t)(dbm < -127 ? -127 : dbm > -1 ? -1 : dbm);
	return advance(s, (uint8_t)(s->at + 1u), now_ms);
}

scope_act_t scope_home_poll(scope_t *s, uint32_t now_ms, bool busy)
{
	if (s->phase != SCOPE_LOOK && s->phase != SCOPE_HELD)
		return SCOPE_ACT_NONE;
	if (busy) {
		scope_hold(s, now_ms);
		return SCOPE_ACT_NONE;
	}
	uint32_t wait = s->phase == SCOPE_HELD ? SCOPE_RESUME_MS : SCOPE_LOOK_MS;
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

#endif
