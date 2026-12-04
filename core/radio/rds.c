// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// RDS station text (rds.h). Group layout from the RDS standard (IEC 62106 / EN 50067): block B bits 15:12 the group
// type, bit 11 the version (0 = A, 1 = B); group 0 carries two characters of the name in block D at segment B bits 1:0;
// group 2A four characters of the radio text in blocks C and D, 2B two in block D, at segment B bits 3:0, with the
// text A/B flag in B bit 4 (a new message when it changes) and 0x0D ending a text shorter than the whole.
#include <string.h>
#include "rds.h"

#define RT_SEGS		16
#define CR		0x0D

static void clear_text(rds_t *r)
{
	r->shown.ps[0] = r->shown.rt[0] = '\0';
	memset(r->ps, ' ', sizeof r->ps);
	memset(r->rt, ' ', sizeof r->rt);
	r->ps_seen = r->ps_ok = 0;
	r->ps_conf = r->ps_chg_n = 0;
	r->pi_cand_n = 0;
	r->shown.ps_scrolls = false;
	r->rt_seen = r->rt_ok = 0;
	r->rt_ab = -1;
	r->rt_2b = false;
	r->have_last = false;
}

void rds_reset(rds_t *r)
{
	memset(r, 0, sizeof(*r));
	clear_text(r);
}

// A segment's characters at pos: kept as a candidate the first time, confirmed into buf when the same come again
static void seg_put(char *buf, char *cand, uint32_t *seen, uint32_t *ok, uint32_t bit, int pos, const char *c, int n)
{
	if ((*seen & bit) && memcmp(cand + pos, c, (size_t)n) == 0) {
		memcpy(buf + pos, c, (size_t)n);
		*ok |= bit;
		return;
	}
	memcpy(cand + pos, c, (size_t)n);
	*seen |= bit;
}

// The characters of src[0..n) the screen can draw, ends trimmed. The RDS character table matches ASCII for letters,
// digits and most punctuation; anything else (control codes, the table's accented letters) becomes a space
static void show(char *out, const char *src, int n)
{
	int a = 0, z = n;
	while (a < z && (src[a] == ' ' || (uint8_t)src[a] < 0x20 || (uint8_t)src[a] > 0x7E))
		a++;
	while (z > a && (src[z - 1] == ' ' || (uint8_t)src[z - 1] < 0x20 || (uint8_t)src[z - 1] > 0x7E))
		z--;
	int k = 0;
	for (int i = a; i < z; i++) {
		uint8_t ch = (uint8_t)src[i];
		out[k++] = ch < 0x20 || ch > 0x7E ? ' ' : (char)ch;
	}
	out[k] = '\0';
}

// The name once all four segments are confirmed since it last changed, never half of one name and half of the next
static bool show_ps(rds_t *r)
{
	char t[RDS_PS_LEN + 1];
	if (r->ps_ok != 0x0F)
		return false;
	show(t, r->ps, RDS_PS_LEN);
	if (strcmp(t, r->shown.ps) == 0)
		return false;
	strcpy(r->shown.ps, t);
	return true;
}

// A confirmed segment of the name changed: RDS_SCROLL_CHANGES of them within RDS_SCROLL_GROUPS mark a ticker. Counted
// by segment, not by whole name, so a weak signal that misses most whole words still finds it
static void ps_segment_changed(rds_t *r)
{
	uint16_t g = r->shown.groups;
	if (r->ps_chg_n == 0 || (uint16_t)(g - r->ps_chg_at) > RDS_SCROLL_GROUPS) {
		r->ps_chg_at = g;
		r->ps_chg_n = 0;
	}
	if (++r->ps_chg_n >= RDS_SCROLL_CHANGES)
		r->shown.ps_scrolls = true;
}

// The radio text once every segment up to its end (0x0D, or the last segment) is confirmed
static bool show_rt(rds_t *r)
{
	int per = r->rt_2b ? 2 : 4;
	int len = RT_SEGS * per;
	for (int s = 0; s < RT_SEGS; s++) {
		if (!(r->rt_ok & (1u << s)))
			return false;
		const char *p = memchr(r->rt + s * per, CR, (size_t)per);
		if (p != NULL) {
			len = (int)(p - r->rt);
			break;
		}
	}
	char t[RDS_RT_LEN + 1];
	show(t, r->rt, len);
	if (strcmp(t, r->shown.rt) == 0)
		return false;
	strcpy(r->shown.rt, t);
	return true;
}

bool rds_group(rds_t *r, const uint16_t blk[4], uint8_t err_a, uint8_t err_b)
{
	if (err_b > RDS_ERR_OK) {
		r->shown.bad++;
		return false;
	}
	if (r->have_last && memcmp(r->last, blk, sizeof r->last) == 0)
		return false;	// the same group read again, not heard again
	memcpy(r->last, blk, sizeof r->last);
	r->have_last = true;

	bool changed = false;
	if (err_a <= RDS_ERR_OK && blk[0] == r->shown.pi) {
		r->pi_cand_n = 0;	// the station again: a stray code before doesn't count toward a later one
	} else if (err_a == 0) {
		if (r->shown.pi != 0) {
			// Maybe a block A miscorrected, maybe another station: taken only clean, RDS_PI_REPEAT times in a row
			if (blk[0] != r->pi_cand || r->pi_cand_n == 0) {
				r->pi_cand = blk[0];
				r->pi_cand_n = 0;
			}
			if (++r->pi_cand_n < RDS_PI_REPEAT)
				return false;
		}
		// Another station on this frequency, or the first one heard: its own text from the start
		changed = r->shown.ps[0] != '\0' || r->shown.rt[0] != '\0' || r->shown.pi != 0;
		clear_text(r);
		memcpy(r->last, blk, sizeof r->last);
		r->have_last = true;
		r->shown.pi = blk[0];
	}
	r->shown.groups++;

	uint8_t type = (uint8_t)(blk[1] >> 12);
	bool ver_b = (blk[1] & 0x0800u) != 0;
	char c[4] = { (char)(blk[2] >> 8), (char)blk[2], (char)(blk[3] >> 8), (char)blk[3] };
	if (type == 0) {
		int seg = blk[1] & 3;
		uint8_t bit = (uint8_t)(1u << seg);
		const char *ch = c + 2;
		if ((r->ps_seen & bit) && memcmp(r->ps_cand + seg * 2, ch, 2) == 0) {
			if (memcmp(r->ps + seg * 2, ch, 2) != 0) {
				memcpy(r->ps + seg * 2, ch, 2);
				if (r->ps_ok == 0x0F)
					r->ps_ok = 0;	// a new name: the other segments are confirmed again before it shows
				if (r->ps_conf & bit)
					ps_segment_changed(r);	// not its first characters
			}
			r->ps_ok |= bit;
			r->ps_conf |= bit;
		} else {
			memcpy(r->ps_cand + seg * 2, ch, 2);
			r->ps_seen |= bit;
		}
		changed = show_ps(r) || changed;
	} else if (type == 2) {
		int8_t ab = (int8_t)((blk[1] >> 4) & 1);
		if (ab != r->rt_ab || ver_b != r->rt_2b) {
			// A new message: collected from nothing, the one shown stays until it is whole
			memset(r->rt, ' ', sizeof r->rt);
			r->rt_seen = r->rt_ok = 0;
			r->rt_ab = ab;
			r->rt_2b = ver_b;
		}
		uint32_t seen = r->rt_seen, ok = r->rt_ok;
		int seg = blk[1] & 0x0F;
		if (ver_b)
			seg_put(r->rt, r->rt_cand, &seen, &ok, 1u << seg, seg * 2, c + 2, 2);
		else
			seg_put(r->rt, r->rt_cand, &seen, &ok, 1u << seg, seg * 4, c, 4);
		r->rt_seen = (uint16_t)seen;
		r->rt_ok = (uint16_t)ok;
		changed = show_rt(r) || changed;
	}
	return changed;
}
