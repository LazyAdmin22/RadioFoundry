// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// RDS station text (core/radio/rds.c): the name from group 0 and the radio text from groups 2A and 2B, each segment
// shown only when heard the same twice, the same group read again not counting, block B errors dropped, the text's
// end at 0x0D, a new message on the A/B flag, a new station code starting over, and characters the screen can't draw.
// The clock (group 4A): its fields, a time only once two groups a minute apart agree, across midnight, and reset.
#include <stdio.h>
#include <string.h>
#include "radio/rds.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

#define PI	0xC201u

static rds_t r;

static bool grp(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
	const uint16_t blk[4] = { a, b, c, d };
	return rds_group(&r, blk, 0, 0);
}

static uint16_t two(const char *s) { return (uint16_t)(((uint8_t)s[0] << 8) | (uint8_t)s[1]); }

// Group 0A segment seg with name characters s[0..1], tagged so no two calls give the same group
static bool ps_seg(int seg, const char *s, uint16_t tag) { return grp(PI, (uint16_t)(0x0000u | seg), tag, two(s)); }

static void send_ps(const char *name8, uint16_t tag)
{
	for (int seg = 0; seg < 4; seg++)
		ps_seg(seg, name8 + seg * 2, (uint16_t)(tag + seg));
}

// Group 2A segment seg, flag ab, characters s[0..3]
static bool rt_seg(int seg, int ab, const char *s)
{
	return grp(PI, (uint16_t)(0x2000u | (ab << 4) | seg), two(s), two(s + 2));
}

static void test_ps(void)
{
	rds_reset(&r);
	send_ps("  CBC   ", 0x100);
	CHECK(r.shown.ps[0] == '\0');	// heard once: not yet
	CHECK(r.shown.pi == PI);
	send_ps("  CBC   ", 0x200);
	CHECK(strcmp(r.shown.ps, "CBC") == 0);	// twice, ends trimmed

	// A segment that changes starts a new name: shown only once the other three are confirmed after it, never
	// half of the old name and half of the new ("Atal By" from "Ariana" and "Petal By")
	ps_seg(1, "XX", 0x300);
	CHECK(!ps_seg(1, "XX", 0x301));
	CHECK(strcmp(r.shown.ps, "CBC") == 0);
	ps_seg(0, "  ", 0x302);
	ps_seg(2, "C ", 0x303);
	CHECK(strcmp(r.shown.ps, "CBC") == 0);
	CHECK(ps_seg(3, "  ", 0x304));
	CHECK(strcmp(r.shown.ps, "XXC") == 0);	// "  " "XX" "C " "  "
	CHECK(!r.shown.ps_scrolls);		// two names: not yet a ticker
}

// A station that scrolls words through the name: a third name within RDS_SCROLL_GROUPS marks a ticker; a station
// whose name changes now and then never does
static void test_ticker(void)
{
	static const char *const words[] = { "Petal By", "Ariana  ", "Grande O", "n 94.5 V" };
	rds_reset(&r);
	uint16_t tag = 0x100;
	for (int w = 0; w < 4; w++) {
		send_ps(words[w], tag);
		send_ps(words[w], (uint16_t)(tag + 0x10));
		tag = (uint16_t)(tag + 0x20);
		CHECK(r.shown.ps_scrolls == (w >= 2));
	}
	CHECK(strcmp(r.shown.ps, "n 94.5 V") == 0);

	rds_reset(&r);
	tag = 0x100;
	for (int w = 0; w < 3; w++) {
		send_ps(words[w], tag);
		send_ps(words[w], (uint16_t)(tag + 0x10));
		tag = (uint16_t)(tag + 0x20);
		for (int i = 0; i < RDS_SCROLL_GROUPS; i++)	// a name a while: another group type between
			grp(PI, 0x4000u, (uint16_t)i, (uint16_t)w);
	}
	CHECK(!r.shown.ps_scrolls);
}

static void test_same_group_again(void)
{
	rds_reset(&r);
	for (int seg = 0; seg < 4; seg++) {
		const uint16_t blk[4] = { PI, (uint16_t)seg, 0, two("ABCDEFGH" + seg * 2) };
		rds_group(&r, blk, 0, 0);
		rds_group(&r, blk, 0, 0);	// the receiver gave the same group twice: heard once
	}
	CHECK(r.shown.ps[0] == '\0');
}

static void test_errors(void)
{
	rds_reset(&r);
	const uint16_t blk[4] = { PI, 0, 0, two("AB") };
	CHECK(!rds_group(&r, blk, 0, 2));	// block B with 3-5 errors: dropped
	CHECK(r.shown.bad == 1 && r.shown.groups == 0);
	CHECK(r.shown.pi == 0);
	// Block A bad, B good: the group counts, the station code isn't taken from it
	rds_group(&r, blk, 3, 1);
	CHECK(r.shown.groups == 1 && r.shown.pi == 0);
}

static void test_rt(void)
{
	rds_reset(&r);
	const char *msg = "Now: Song\r";
	char seg4[4];
	for (int pass = 0; pass < 2; pass++) {
		CHECK(r.shown.rt[0] == '\0');
		for (int seg = 0; seg < 3; seg++) {
			memset(seg4, ' ', 4);
			memcpy(seg4, msg + seg * 4, strlen(msg + seg * 4) < 4 ? strlen(msg + seg * 4) : 4);
			r.have_last = false;	// the same groups again on purpose: heard again
			rt_seg(seg, 0, seg4);
		}
	}
	CHECK(strcmp(r.shown.rt, "Now: Song") == 0);

	// A new message (flag B): the old one stays until the new one is whole
	for (int pass = 0; pass < 2; pass++) {
		r.have_last = false;
		rt_seg(0, 1, "Hi\r ");
	}
	CHECK(strcmp(r.shown.rt, "Hi") == 0);

	// A full 64-character text with no end mark, and a character the screen can't draw
	rds_reset(&r);
	char full[65];
	for (int i = 0; i < 64; i++)
		full[i] = (char)('a' + i % 26);
	full[64] = '\0';
	full[10] = (char)0x8A;
	for (int pass = 0; pass < 2; pass++)
		for (int seg = 0; seg < 16; seg++) {
			r.have_last = false;
			rt_seg(seg, 0, full + seg * 4);
		}
	CHECK(strlen(r.shown.rt) == 64);
	CHECK(r.shown.rt[10] == ' ' && r.shown.rt[11] == 'l');
}

static void test_rt_2b(void)
{
	rds_reset(&r);
	for (int pass = 0; pass < 2; pass++) {
		r.have_last = false;
		grp(PI, 0x2800u | 0, PI, two("OK"));
		r.have_last = false;
		grp(PI, 0x2800u | 1, PI, two("!\r"));
	}
	CHECK(strcmp(r.shown.rt, "OK!") == 0);
}

static void test_new_station(void)
{
	rds_reset(&r);
	send_ps("ONE     ", 0x100);
	send_ps("ONE     ", 0x200);
	CHECK(strcmp(r.shown.ps, "ONE") == 0);
	// Another code once (a bad block A that passed): ignored
	CHECK(!grp(0x1234, 0, 1, two("ZZ")));
	CHECK(strcmp(r.shown.ps, "ONE") == 0 && r.shown.pi == PI);
	// Back to the station, then the other code heard once more: still only once in a row
	grp(PI, 1, 7, two("NE"));
	CHECK(!grp(0x1234, 0, 2, two("ZZ")));
	CHECK(r.shown.pi == PI);
	// Twice in a row: still not (a weak signal can miscorrect block A twice); a corrected block A doesn't count
	CHECK(!grp(0x1234, 0, 3, two("ZZ")));
	const uint16_t fixed[4] = { 0x1234, 0, 4, two("ZZ") };
	CHECK(!rds_group(&r, fixed, 1, 0));
	CHECK(r.shown.pi == PI && strcmp(r.shown.ps, "ONE") == 0);
	// Three clean in a row: another station, its text from nothing
	CHECK(grp(0x1234, 0, 5, two("ZZ")));
	CHECK(r.shown.pi == 0x1234 && r.shown.ps[0] == '\0' && !r.shown.ps_scrolls);
}

// Group 4A for a day, UTC hour and minute and an offset in half hours
static bool ct(uint32_t mjd, unsigned hour, unsigned minute, int half)
{
	unsigned h = half < 0 ? (unsigned)-half : (unsigned)half;
	return grp(PI, (uint16_t)(0x4000u | ((mjd >> 15) & 3u)), (uint16_t)(((mjd & 0x7FFFu) << 1) | (hour >> 4)),
		   (uint16_t)(((hour & 0xFu) << 12) | (minute << 6) | (half < 0 ? 0x20u : 0u) | h));
}

static void test_clock(void)
{
	// The fields: MJD 61013 (2025-12-04), 19:32 UTC, offset -5 h (-10 half hours)
	const uint16_t blk[4] = { PI, (uint16_t)(0x4000u | (61013u >> 15)), (uint16_t)(((61013u & 0x7FFFu) << 1) | 1u),
				  (uint16_t)((3u << 12) | (32u << 6) | 0x20u | 10u) };
	uint32_t mjd;
	uint16_t min;
	int8_t off;
	CHECK(rds_ct_fields(blk, &mjd, &min, &off));
	CHECK(mjd == 61013u && min == 19u * 60u + 32u && off == -10);

	rds_reset(&r);
	CHECK(!ct(61013, 19, 32, -10));		// alone: not yet
	CHECK(r.shown.ct_n == 0);
	CHECK(ct(61013, 19, 33, -10));		// the next minute: confirmed
	CHECK(r.shown.ct_n == 1 && r.shown.ct_mjd == 61013u && r.shown.ct_min == 19u * 60u + 33u && r.shown.ct_off == -10);
	CHECK(ct(61013, 19, 34, -10));		// and each minute after
	CHECK(r.shown.ct_n == 2);

	// Garbled: a jump, a changed offset, out of range: not taken, the last good time stays
	CHECK(!ct(61013, 21, 0, -10));
	CHECK(!ct(61013, 21, 1, -8));
	CHECK(!ct(61013, 25, 0, -10));
	CHECK(!ct(61013, 25, 1, -10));
	CHECK(r.shown.ct_n == 2 && r.shown.ct_min == 19u * 60u + 34u);

	// Across midnight UTC: the next day's minute 0
	rds_reset(&r);
	ct(61013, 23, 59, 2);
	CHECK(ct(61014, 0, 0, 2));
	CHECK(r.shown.ct_mjd == 61014u && r.shown.ct_min == 0 && r.shown.ct_off == 2);

	// A new frequency starts over
	rds_reset(&r);
	CHECK(r.shown.ct_n == 0 && r.shown.ct_mjd == 0);
	ct(61014, 0, 1, 2);
	rds_reset(&r);
	CHECK(!ct(61014, 0, 2, 2));		// the minute before was another frequency's
}

int main(void)
{
	test_ps();
	test_ticker();
	test_same_group_again();
	test_errors();
	test_rt();
	test_rt_2b();
	test_new_station();
	test_clock();
	printf("# rdsTest: %s\n", failures ? "FAILED" : "PASSED");
	return failures != 0;
}
