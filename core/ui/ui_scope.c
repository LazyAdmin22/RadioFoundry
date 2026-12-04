// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// Tools > Band scope (CONFIG_BAND_SCOPE; docs/spec/radio-features.md 2.3), the Ferrite layout's
// only: the signal level around the channel as one bar a frequency, the channel's in the middle under a dashed line.
// Left / Right (the knob) move a cursor and show its frequency and level, Up / Down widen or narrow the span, OK
// opens the VFO on the cursor's frequency. The radio core sweeps while the screen is open (radio_req_scope) and goes
// back to the channel between sweeps; leaving the screen stops it.
#include "config.h"
#if CONFIG_BAND_SCOPE
#include <string.h>
#include "ui_nav.h"
#include "fmt.h"
#include "i18n.h"
#include "radio/radio.h"

#define FLOOR_DBM	(-130)	// the bars' bottom and top
#define TOP_DBM		(-50)
#define OVER_NOISE_DB	10	// a bar this far over the sweep's quietest point is a signal (bright)

static uint8_t span = 1;	// +-250 kHz; kept between visits
static uint8_t cursor = SCOPE_CENTER;

static int bar_h(int level, int h)
{
	int v = level < FLOOR_DBM ? FLOOR_DBM : level > TOP_DBM ? TOP_DBM : level;
	int bh = (v - FLOOR_DBM) * h / (TOP_DBM - FLOOR_DBM);
	return bh < 1 ? 1 : bh;
}

// Point i's frequency for a center and a step (as scope_hz, without a copy of the engine on the stack)
static uint32_t point_hz(uint32_t center, uint32_t step, int i)
{
	int32_t off = (i - SCOPE_CENTER) * (int32_t)step;
	return off < 0 && (uint32_t)-off > center ? 0u : (uint32_t)((int32_t)center + off);
}

// MHz and kHz ("146.520")
static void sb_khz(sbuf_t *b, uint32_t hz)
{
	sb_u32(b, hz / 1000000u, 1);
	sb_chr(b, '.');
	sb_u32(b, (hz / 1000u) % 1000u, 3);
}

// The card, the bars of s (NULL: none), the channel's dashed line and the cursor
static void draw_graph(const scope_t *s, int x, int y, int w, int h)
{
	ui_ferrite_card(x, y, w, h, ui_col.line, 2);
	int pitch = (w - 8) / SCOPE_POINTS;
	int bh_max = h - 10;
	if (pitch < 2 || bh_max < 4)
		return;
	int x0 = x + (w - pitch * SCOPE_POINTS) / 2;
	int base = y + h - 5;
	int quiet = 0;
	for (int i = 0; s != NULL && i < SCOPE_POINTS; i++) {
		if (s->level[i] != SCOPE_NO_LEVEL && (quiet == 0 || s->level[i] < quiet))
			quiet = s->level[i];
	}
	for (int i = 0; s != NULL && i < SCOPE_POINTS; i++) {
		if (s->level[i] == SCOPE_NO_LEVEL)
			continue;
		int bh = bar_h(s->level[i], bh_max);
		color_t c = s->level[i] >= quiet + OVER_NOISE_DB ? ui_col.rx : ui_col.dim;
		gfx_fill(x0 + i * pitch, base - bh, pitch - 1, bh, c);
	}
	int cx = x0 + SCOPE_CENTER * pitch + (pitch - 1) / 2;
	for (int yy = y + 4; yy < base; yy += 6)
		gfx_vline(cx, yy, yy + 3 < base ? 3 : base - yy, ui_col.focus);
	gfx_rect(x0 + cursor * pitch - 1, y + 4, pitch + 1, base - y - 3, ui_col.warn);
}

static void scope_draw(void)
{
	const radio_view_t *v = ui_view();
	radio_scope_view_t sv;
	bool on = radio_get_scope(&sv);
	const scope_t *s = &sv.scope;
	const font_t *sm = ui_layout.small, *md = ui_layout.medium, *lg = ui_layout.large;
	int w = gfx_width();
	char buf[48];
	sbuf_t b;
	gfx_clear(ui_col.bg);
	int y = ui_draw_top(v, &ui_st, TR(SCOPE_TITLE, "Band scope"), NULL) + 2;
	uint32_t center = on ? s->center_hz : v->ch.rx_hz;
	ui_ferrite_freq(lg, 2, y, center, NULL, ui_col.fg);
	y += lg->h + 1;

	sb_init(&b, buf, sizeof buf);
	sb_str(&b, TR(SCOPE_LABEL_SPAN, "Span"));
	sb_chr(&b, ' ');
	sb_str(&b, FONT_LATIN1 ? "\xB1" : "+/-");
	uint32_t half = scope_step_hz(span) * SCOPE_CENTER;
	if (half >= 1000000u) {
		sb_u32(&b, half / 1000000u, 1);
		sb_str(&b, " MHz");
	} else {
		sb_u32(&b, half / 1000u, 1);
		sb_str(&b, " kHz");
	}
	gfx_text(sm, 2, y, buf, ui_col.dim);
	const char *keys = TR(SCOPE_HINT_SPAN, "Up/Dn");
	gfx_text(sm, w - 2 - gfx_text_width(sm, keys), y, keys, ui_col.dim);
	y += sm->h + 3;

	int status_y = ui_layout.hint_y - sm->h - 2;
	int read_y = status_y - md->h - 2;
	int axis_y = read_y - sm->h - 3;
	if (axis_y - 2 - y > 0)
		draw_graph(on ? s : NULL, 2, y, w - 4, axis_y - 2 - y);	// off: the levels are another start's

	// The axis: the ends and the channel
	uint32_t step = scope_step_hz(span);
	sb_init(&b, buf, sizeof buf);
	sb_khz(&b, point_hz(center, step, 0));
	gfx_text(sm, 2, axis_y, buf, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	sb_khz(&b, point_hz(center, step, SCOPE_POINTS - 1));
	gfx_text(sm, w - 2 - gfx_text_width(sm, buf), axis_y, buf, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	sb_khz(&b, center);
	gfx_text(sm, (w - gfx_text_width(sm, buf)) / 2, axis_y, buf, ui_col.focus);

	// The cursor's frequency and level
	sb_init(&b, buf, sizeof buf);
	sb_freq(&b, point_hz(center, step, cursor));
	gfx_text(md, 2, read_y, buf, ui_col.warn);
	sb_init(&b, buf, sizeof buf);
	if (on && s->level[cursor] != SCOPE_NO_LEVEL)
		sb_i32(&b, s->level[cursor]);
	else
		sb_str(&b, "--");
	sb_str(&b, " dBm");
	gfx_text(md, w - 2 - gfx_text_width(md, buf), read_y, buf, ui_col.fg);

	// What the scope is doing
	color_t c = ui_col.dim;
	sb_init(&b, buf, sizeof buf);
	if (!on && sv.why != RSCOPE_WHY_NONE) {
		c = ui_col.warn;
		sb_str(&b, sv.why == RSCOPE_WHY_NOT_FM ? TR(SCOPE_WHY_NOT_FM, "Band scope works on FM") :
			   sv.why == RSCOPE_WHY_SCAN ? TR(SCOPE_WHY_SCAN, "Stop scan or dual watch") :
			   TR(SCOPE_WHY_BUSY, "Radio busy: try again"));
	} else if (on && s->phase == SCOPE_HELD && v->state == RS_RX) {
		c = ui_col.rx;
		sb_str(&b, TR(SCOPE_STATUS_RECEIVING, "Call on your channel"));
	} else if (on && s->phase == SCOPE_HELD) {
		sb_str(&b, TR(SCOPE_STATUS_PAUSED, "Paused"));
	} else if (!on || s->sweeps == 0) {
		sb_str(&b, TR(SCOPE_STATUS_STARTING, "Starting"));	// the request on its way, or the first sweep
		sb_str(&b, GLYPH_ELLIPSIS);
	} else {
		sb_str(&b, TR(SCOPE_LABEL_SWEEP, "Sweep"));
		sb_str(&b, ": ");
		sb_u32(&b, s->sweep_ms / 1000u, 1);
		sb_chr(&b, '.');
		sb_u32(&b, (s->sweep_ms % 1000u) / 100u, 1);
		sb_str(&b, " s");
	}
	char fit[48];
	gfx_text_fit(sm, buf, w - 4, fit, sizeof fit);	// a translation can be longer than the line
	gfx_text(sm, 2, status_y, fit, c);

	ui_draw_bottom(&ui_st, TR(SCOPE_HINT, "<> move  OK tune  Back"));
	ui_draw_banner(&ui_st);
}

static bool scope_key(const input_event_t *ev)
{
	int move = 0;
	if (ev->action == ACT_ENC_STEP) {
		move = ev->value > 0 ? 1 : ev->value < 0 ? -1 : 0;
	} else if (ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_REPEAT) {
		switch (ev->action) {
		case ACT_NAV_RIGHT: move = 1; break;
		case ACT_NAV_LEFT: move = -1; break;
		case ACT_NAV_UP:
		case ACT_NAV_DOWN: {
			int sp = span + (ev->action == ACT_NAV_UP ? 1 : -1);
			if (sp < 0 || sp >= SCOPE_SPANS)
				return true;
			span = (uint8_t)sp;
			radio_req_scope((int8_t)span);
			ui_dirty();
			return true;
		}
		case ACT_SELECT:
			if (ev->gesture != GESTURE_PRESS)
				return true;
			{
				radio_scope_view_t sv;
				if (radio_get_scope(&sv)) {
					radio_req_vfo_set(scope_hz(&sv.scope, cursor));	// opens the VFO there
					ui_go_home();
				}
			}
			return true;
		default:
			break;
		}
	}
	if (move == 0)
		return false;
	int at = cursor + move;
	if (at >= 0 && at < SCOPE_POINTS)
		cursor = (uint8_t)at;
	ui_dirty();
	return true;
}

static void scope_enter(void)
{
	cursor = SCOPE_CENTER;
	radio_req_scope((int8_t)span);
}

static void scope_leave(void)
{
	radio_req_scope(RADIO_SCOPE_STOP);
}

const ui_scr_def_t ui_scope_screen = {
	.name = "band-scope", .flags = SF_FIELD, .key = scope_key, .draw = scope_draw, .enter = scope_enter,
	.leave = scope_leave,
};
#endif
