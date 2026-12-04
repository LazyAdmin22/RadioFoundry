// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// RDS station text (core/radio/rds.c): the name from group 0 and the radio text from groups 2A and 2B, each segment
// shown only when heard the same twice, the same group read again not counting, block B errors dropped, the text's
// end at 0x0D, a new message on the A/B flag, a new station code starting over, and characters the screen can't draw.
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

	// A segment that changes (a station scrolling its name) changes once it is heard twice
	ps_seg(1, "XX", 0x300);
	CHECK(strcmp(r.shown.ps, "CBC") == 0);
	CHECK(ps_seg(1, "XX", 0x301));
	CHECK(strcmp(r.shown.ps, "XXC") == 0);	// "  " "XX" "C " "  "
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
	// Twice in a row: another station, its text from nothing
	CHECK(grp(0x1234, 0, 3, two("ZZ")));
	CHECK(r.shown.pi == 0x1234 && r.shown.ps[0] == '\0');
}

int main(void)
{
	test_ps();
	test_same_group_again();
	test_errors();
	test_rt();
	test_rt_2b();
	test_new_station();
	printf("# rdsTest: %s\n", failures ? "FAILED" : "PASSED");
	return failures != 0;
}
