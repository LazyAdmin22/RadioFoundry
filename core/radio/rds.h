// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// RDS station text (CONFIG_BCAST_RDS; docs/spec/airband-and-broadcast.md 4.6): the station's name (PS, group 0) and
// its radio text (RT, group 2) from the groups a broadcast receiver decodes (hal_bcast_t.rds). Each segment of either
// is shown only when the same characters came twice in a row, since the receiver reports errors for blocks A and B
// only; the text starts over on a new frequency or a new station code (PI). Pure: the radio core and its tests share it.
#ifndef RDS_H
#define RDS_H

#include <stdint.h>
#include <stdbool.h>

#define RDS_PS_LEN	8	// characters of the station name
#define RDS_RT_LEN	64	// characters of the radio text (group 2A; 2B carries 32)
#define RDS_ERR_OK	1	// the largest block error level (hal_bcast.h) a block A or B is taken with: corrected
// Three names within this many groups (about 15 s at 11.4 a second) make the name a ticker (rds_text_t.ps_scrolls)
#define RDS_SCROLL_GROUPS	170

// What the screen shows: empty strings until a whole name or text was heard
typedef struct {
	uint16_t pi;			// the station's code, 0 until heard
	char ps[RDS_PS_LEN + 1];	// the name, trailing spaces cut
	char rt[RDS_RT_LEN + 1];	// the radio text, trailing spaces cut
	uint16_t groups;		// groups taken since the frequency was set (wraps)
	uint16_t bad;			// groups dropped for an error in block B (wraps)
	bool ps_scrolls;		// the station scrolls words through the name (a ticker): the text says it better
} rds_text_t;

typedef struct {
	rds_text_t shown;
	uint16_t pi_cand;		// a new PI heard once; twice starts the text over
	uint16_t last[4];		// the last group taken: a receiver may give the same one again
	bool have_last;
	char ps[RDS_PS_LEN], ps_cand[RDS_PS_LEN];
	uint8_t ps_seen;		// segments (bits 0..3) heard once into ps_cand
	uint8_t ps_ok;			// segments confirmed into ps since the name last changed
	uint8_t ps_names;		// names shown so far, up to 2 (the ticker check)
	uint16_t ps_name_at[2];		// shown.groups when the last two names showed, older first
	char rt[RDS_RT_LEN], rt_cand[RDS_RT_LEN];
	uint16_t rt_seen;		// the same for the radio text's 16 segments
	uint16_t rt_ok;
	int8_t rt_ab;			// the text A/B flag of the message being received, -1 = none yet
	bool rt_2b;			// the message comes in group 2B (two characters a segment)
} rds_t;

// Start over: a new frequency, the receiver off
void rds_reset(rds_t *r);
// One group: blocks A-D as received, err_a / err_b the receiver's error levels for blocks A and B (0 none .. 3
// uncorrectable). Returns true when the shown text changed
bool rds_group(rds_t *r, const uint16_t blk[4], uint8_t err_a, uint8_t err_b);

#endif
