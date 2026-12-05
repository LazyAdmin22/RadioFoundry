// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// The band scope engine (docs/spec/radio-features.md 2.3; Tyler Kramer, 2026): which frequency to read next, what each
// one read, and when to go back to the user's channel. No hardware here: the radio core (radio_sm.c) tunes the receiver
// and passes each reading in.
//
// A sweep reads SCOPE_POINTS frequencies a step apart, centered on the user's channel, one per poll once the receiver
// has settled. After each sweep the receiver goes back to the user's channel (LOOK): a signal there holds the scope
// (HELD) until it has been gone SCOPE_RESUME_MS, so a call on the channel is heard whole; otherwise the next sweep
// starts SCOPE_LOOK_MS later.
//
// On a broadcast station (scope_begin_bcast; Tyler Kramer, 2026) the broadcast receiver sweeps instead, in steps of
// 100 kHz and up. It can't play the station while it reads another frequency, so the station goes quiet for each sweep
// and the sweeps come SCOPE_BCAST_EVERY_MS apart, or at once on scope_again.
#ifndef RADIO_SCOPE_H
#define RADIO_SCOPE_H

#include <stdint.h>
#include <stdbool.h>

#define SCOPE_POINTS		41	// frequencies a sweep reads: the channel and 20 steps each side
#define SCOPE_CENTER		(SCOPE_POINTS / 2)
#define SCOPE_SPANS		4	// steps of 5, 12.5, 25 and 50 kHz: +-100, 250, 500 kHz and 1 MHz
#define SCOPE_NO_LEVEL		INT8_MIN	// a point not read (outside the band, or not yet)
#define SCOPE_SETTLE_MS		25	// a reading this long after a retune is the new frequency's (one poll)
#define SCOPE_LOOK_MS		150	// on the user's channel between sweeps: long enough for the squelch to open
#define SCOPE_RESUME_MS		2000	// a signal on the user's channel ended: sweep again after this long
#define SCOPE_SIGNAL_DB		10	// a point this far over the sweep's noise floor is a signal
#define SCOPE_HIST		16	// sweeps the waterfall keeps
#define SCOPE_BCAST_EVERY_MS	60000	// broadcast: from the end of one sweep to the next (a sweep silences the station ~11 s)
#define SCOPE_BCAST_TUNE_MS	200	// broadcast: a point the receiver hasn't finished tuning by then is skipped
#define SCOPE_BCAST_LEVEL_MS	100	// broadcast: the least wait after the receiver says it has tuned (its level lags)
#define SCOPE_BCAST_LEVEL_MAX_MS 400	// ... and the most, for a level still rising

typedef enum { SCOPE_OFF, SCOPE_SWEEP, SCOPE_LOOK, SCOPE_HELD } scope_phase_t;
typedef enum { SCOPE_ACT_NONE, SCOPE_ACT_TUNE, SCOPE_ACT_HOME } scope_act_t;

typedef struct {
	uint8_t phase;		// scope_phase_t
	uint8_t span;		// 0 .. SCOPE_SPANS - 1
	uint8_t at;		// SWEEP: the point being read
	bool bcast;		// the broadcast receiver sweeps (scope_begin_bcast)
	uint32_t every_ms;	// the least time on the user's channel between sweeps, past SCOPE_LOOK_MS (broadcast)
	uint32_t center_hz, step_hz;
	uint32_t lo_hz, hi_hz;	// the band the points must be in (inclusive)
	uint32_t tuned_ms;	// SWEEP: when the point was tuned
	uint32_t done_ms;	// SWEEP, broadcast: when the receiver first said it had tuned the point (done)
	bool done;
	int8_t last;		// SWEEP, broadcast: the last poll's level, to see whether it still rises
	uint32_t phase_ms;	// when LOOK began
	uint32_t heard_ms;	// HELD: the last poll with a signal on the user's channel
	uint32_t sweep_start_ms;
	uint16_t sweep_ms;	// the last whole sweep's time
	uint32_t sweeps;	// whole sweeps
	int8_t level[SCOPE_POINTS];	// dBm, SCOPE_NO_LEVEL where not read
} scope_t;

// The step for a span
uint32_t scope_step_hz(uint8_t span);
// ... on a broadcast station: 100, 200, 400 and 500 kHz, +-2, 4, 8 and 10 MHz (the widest holds a whole band)
uint32_t scope_bcast_step_hz(uint8_t span);
// Point i's frequency
uint32_t scope_hz(const scope_t *s, uint8_t i);
// Start on center_hz (in lo_hz .. hi_hz): every level unread, LOOK as if it just ended, so the first poll that finds
// the channel quiet starts a sweep
void scope_begin(scope_t *s, uint32_t center_hz, uint8_t span, uint32_t lo_hz, uint32_t hi_hz, uint32_t now_ms);
// The same on a broadcast station: its steps, a sweep every SCOPE_BCAST_EVERY_MS, the first at the first poll
void scope_begin_bcast(scope_t *s, uint32_t center_hz, uint8_t span, uint32_t lo_hz, uint32_t hi_hz, uint32_t now_ms);
void scope_end(scope_t *s);
// Sweep at the next quiet poll rather than wait (broadcast, key 5): LOOK as if it just ended
void scope_again(scope_t *s, uint32_t now_ms);
static inline bool scope_on(const scope_t *s) { return s->phase != SCOPE_OFF; }
static inline bool scope_sweeping(const scope_t *s) { return s->phase == SCOPE_SWEEP; }
// SWEEP: the frequency to tune for the point being read
static inline uint32_t scope_tune_hz(const scope_t *s) { return scope_hz(s, s->at); }
// SWEEP: the radio core tuned it
void scope_tuned(scope_t *s, uint32_t now_ms);
// SWEEP: the point can't be tuned (a listen-only band): no level, on to the next. TUNE: tune scope_tune_hz; HOME: the
// sweep is done, back to the user's channel (LOOK)
scope_act_t scope_skip(scope_t *s, uint32_t now_ms);
// SWEEP, every poll: a reading past the settle is the point's level, and the sweep moves on (TUNE or HOME as above)
scope_act_t scope_poll(scope_t *s, uint32_t now_ms, int16_t dbm);
// The same on a broadcast station (Tyler Kramer, 2026). tuning: the receiver says it is still tuning (the point is
// skipped once that has lasted SCOPE_BCAST_TUNE_MS). Once it has tuned, its level lags behind and climbs (on the radio
// a station at -62 dBm read -92 at once, -76 after 100 ms), so the reading is the first one from SCOPE_BCAST_LEVEL_MS
// on that is no higher than the poll's before, or the one at SCOPE_BCAST_LEVEL_MAX_MS
scope_act_t scope_bcast_poll(scope_t *s, uint32_t now_ms, bool tuning, int16_t dbm);
// LOOK and HELD, every poll on the user's channel. busy: a signal there, the monitor, a transmission. TUNE: a sweep
// starts (tune scope_tune_hz)
scope_act_t scope_home_poll(scope_t *s, uint32_t now_ms, bool busy);
// The radio core went back to the user's channel for something of the user's (PTT): HELD from now
void scope_hold(scope_t *s, uint32_t now_ms);

// The sweep's noise floor: the level a quarter of the way up those read, so a stray low reading doesn't make every
// other point a signal (Tyler Kramer, 2026); SCOPE_NO_LEVEL when none was read
int8_t scope_floor(const int8_t level[SCOPE_POINTS]);
// The next signal from point `from` towards dir (+1 right, -1 left; Tyler Kramer, 2026): past the signal `from` is on,
// if any, the strongest point of the next run of points SCOPE_SIGNAL_DB over scope_floor (the nearest of equals). `from`
// when there is none that way
uint8_t scope_next_peak(const int8_t level[SCOPE_POINTS], uint8_t from, int dir);

// The waterfall (Tyler Kramer, 2026): the levels of the last SCOPE_HIST whole sweeps, newest first. Pure, so the screen
// keeps it and the tests check it
typedef struct {
	int8_t row[SCOPE_HIST][SCOPE_POINTS];
	uint8_t head;		// the newest row
	uint8_t n;		// rows kept, 0 .. SCOPE_HIST
	uint32_t sweeps;	// the scope's sweep count when the newest was kept
	uint32_t center_hz, step_hz;	// the points the rows are of
} scope_hist_t;
void scope_hist_clear(scope_hist_t *h);
// Keep s's levels when a sweep ended since the last call: true when a row was added. Another center or step first
// starts it over, since the old rows are of other frequencies
bool scope_hist_push(scope_hist_t *h, const scope_t *s);
// The row `age` sweeps old (0 = newest), NULL past the rows kept
const int8_t *scope_hist_row(const scope_hist_t *h, uint8_t age);

#endif
