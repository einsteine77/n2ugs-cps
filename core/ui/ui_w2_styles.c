// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP display styles (docs/spec/w2wfp.md 30): Home as a one-channel radio of another kind. Tactical, a manpack LCD
// style (one ink on one background, short labels, boxes and inverted blocks); Modern, a public-safety portable style
// (clean, centered, an event banner while something happens). Each in the light theme (Bright mode) and the dark one
// (Dark mode); night mode tints whatever is drawn (gfx_night). Standard is ui_draw_home as it was
#include <string.h>
#include "config.h"
#if CONFIG_W2_STYLES
#include "ui_screens.h"
#include "ui_svc.h"
#include "i18n.h"
#include "fmt.h"
#include "codeplug/codeplug_modes.h"	// CODEPLUG_KIND_DMR_TRUNK (the trunked status card)
#include "sat_icon.h"	// N2UGS: the status card's satellite (tools/gen_sat_icon.py)
#include "hub_icons.h"	// N2UGS: the app grid's tile glyphs (tools/gen_hub_icons.py)

typedef struct {
	color_t bg, ink, dim, accent;		// accent: Modern's signal bars and battery fill
	color_t rx_bg, rx_fg, em_bg, em_fg, tx_bg, tx_fg, sc_bg, sc_fg;
} w2_pal_t;

// Tactical: one ink on one background, both modes; the dark one has no white anywhere (a night vision device sees it)
static const w2_pal_t tac_bright = {
	RGB565(180, 178, 169), RGB565(23, 52, 4), RGB565(23, 52, 4), RGB565(23, 52, 4),
	0, 0, 0, 0, 0, 0, 0, 0
};
static const w2_pal_t tac_dark = {
	RGB565(4, 52, 44), RGB565(93, 202, 165), RGB565(93, 202, 165), RGB565(93, 202, 165),
	0, 0, 0, 0, 0, 0, 0, 0
};
// Modern: black on white or white on black, green bars and battery, the banners in their own colors (P5: each also
// says its word). TX is blue, never red: red is the emergency's. Scan is a quiet gray band
static const w2_pal_t fut_bright = {
	RGB565(255, 255, 255), RGB565(0, 0, 0), RGB565(96, 96, 96), RGB565(59, 109, 17),
	RGB565(239, 159, 39), RGB565(65, 36, 2), RGB565(226, 75, 74), RGB565(255, 255, 255),
	RGB565(47, 111, 208), RGB565(255, 255, 255), RGB565(95, 94, 90), RGB565(255, 255, 255)
};
static const w2_pal_t fut_dark = {
	RGB565(0, 0, 0), RGB565(255, 255, 255), RGB565(168, 168, 168), RGB565(151, 196, 89),
	RGB565(239, 159, 39), RGB565(65, 36, 2), RGB565(226, 75, 74), RGB565(255, 255, 255),
	RGB565(47, 111, 208), RGB565(255, 255, 255), RGB565(95, 94, 90), RGB565(255, 255, 255)
};

// W2WFP (w2wfp.md 33): every screen in the style's look. Tactical: its one ink on its background everywhere, the
// selection and the status strip inverted, the text in capitals. Modern: the theme's own, with its blue for the
// selection and for transmitting (red stays the emergency's)
bool ui_w2_style_colors(uint8_t style, bool bright, ui_colors_t *c)
{
	if (style == UI_W2_STYLE_TACTICAL) {
		const w2_pal_t *p = bright ? &tac_bright : &tac_dark;
		c->bg = c->hint_bg = p->bg;
		c->fg = c->dim = c->line = c->tx = c->rx = c->warn = c->idle = c->priv = c->chnum = p->ink;
		c->focus = c->strip_bg = p->ink;
		c->focus_fg = c->pill_fg = c->pill_dark_fg = c->strip_warn = p->bg;
		return true;
	}
	if (style == UI_W2_STYLE_MODERN) {
		const w2_pal_t *p = bright ? &fut_bright : &fut_dark;
		c->focus = c->tx = p->tx_bg;
		c->focus_fg = c->pill_fg = p->tx_fg;
		return false;
	}
	return false;
}

// The style's palette for the theme, or NULL: a style takes the light (Bright mode) and dark (Dark mode) themes only
static const w2_pal_t *style_pal(uint8_t style)
{
	uint8_t t = ui_theme_get();
	if (t != UI_THEME_LIGHT && t != UI_THEME_DARK)
		return NULL;
	bool bright = t == UI_THEME_LIGHT;
	if (style == UI_W2_STYLE_TACTICAL)
		return bright ? &tac_bright : &tac_dark;
	if (style == UI_W2_STYLE_MODERN)
		return bright ? &fut_bright : &fut_dark;
	return NULL;
}

static void upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 'a' + 'A');
}

static int center_x(const font_t *f, const char *s)
{
	int x = (gfx_width() - gfx_text_width(f, s)) / 2;
	return x < 0 ? 0 : x;
}

// Text centered on the screen, scrolling when it is wider than w
static void text_center(const font_t *f, int y, const char *s, int w, color_t c)
{
	const char *fit = ui_name_fit(f, s, s, w);
	gfx_text(f, center_x(f, fit), y, fit, c);
}

// Text centered in the largest font from first down (large, medium, small) that fits w whole, kept on the line first
// would sit on; only text too long even for the small font scrolls (W2WFP: Modern scales a long name to fit)
static void text_center_scaled(const font_t *first, int y, const char *s, int w, color_t c)
{
	const ui_layout_t *L = &ui_layout;
	const font_t *order[] = { L->large, L->medium, L->small };
	unsigned k = first == L->large ? 0u : first == L->medium ? 1u : 2u;
	const font_t *f = order[2];
	for (; k < 3; k++) {
		if (gfx_text_width(order[k], s) <= w) {
			f = order[k];
			break;
		}
	}
	text_center(f, y + (first->h - f->h) / 2, s, w, c);
}

// An inverted block: the word in the background color on the ink, a pixel and a half of margin. Returns its right edge
static int block(const font_t *f, int x, int y, const char *s, color_t ink, color_t bg)
{
	int w = gfx_text_width(f, s) + 6;
	gfx_fill(x, y, w, f->h + 2, ink);
	gfx_text(f, x + 3, y + 1, s, bg);
	return x + w;
}

// A boxed word: an outline in the ink round it
static int boxed(const font_t *f, int x, int y, const char *s, color_t ink)
{
	int w = gfx_text_width(f, s) + 6;
	gfx_rect(x, y, w, f->h + 2, ink);
	gfx_text(f, x + 3, y + 1, s, ink);
	return x + w;
}

// The toast in the style's look, over the foot of the screen (Bright mode / Dark mode, Night mode on ...)
static void style_toast(const ui_state_t *s, const w2_pal_t *p, bool tactical)
{
	if (s->toast == NULL)
		return;
	const ui_layout_t *L = &ui_layout;
	const font_t *f = L->small;
	char t[40];
	gfx_text_fit(f, s->toast, gfx_width() - 16, t, sizeof t);
	if (tactical)
		upper(t);
	int w = gfx_text_width(f, t) + 16, h = f->h + 10;
	int x = (gfx_width() - w) / 2, y = gfx_height() - h - 6;
	if (tactical) {
		gfx_fill(x, y, w, h, p->ink);
		gfx_text(f, x + 8, y + 5, t, p->bg);
	} else {
		gfx_round_fill(x, y, w, h, p->ink);
		gfx_text(f, x + 8, y + 5, t, p->bg);
	}
}

// Low as the status strip says it: at or under the warning level (Settings > Power saving, 15 % when unset), or the
// radio core's own low level
static bool batt_low(const radio_view_t *v, const ui_state_t *s)
{
	return v->battery != RADIO_BATT_OK || s->battery_pct <= (s->low_batt_pct ? s->low_batt_pct : 15u);
}

// --- Tactical ---

// The channel's name large, upper case and spaced out, centered; as many characters as fit
static void tac_channel(const char *name, int y, color_t ink)
{
	char up[CODEPLUG_NAME_LEN + 1];
	strncpy(up, name, sizeof up - 1);
	up[sizeof up - 1] = '\0';
	upper(up);
	int n = (int)strlen(up);
	while (n > 0 && up[n - 1] == ' ')
		n--;
	// W2WFP: the whole name. The large font spaced out, else closer, else the medium font (on the large one's line)
	// the same ways; only a name too long for all of them is cut
	const font_t *fonts[] = { ui_layout.large, ui_layout.medium };
	const font_t *f = fonts[1];
	int gap = 0;
	bool found = false;
	for (unsigned k = 0; k < 2 && !found; k++) {
		for (int g = 2; g >= 0; g -= 2) {
			if (n * (fonts[k]->w + g) - g <= gfx_width()) {
				f = fonts[k];
				gap = g;
				found = true;
				break;
			}
		}
	}
	int max = (gfx_width() + gap) / (f->w + gap);
	if (n > max)
		n = max;
	int w = n * (f->w + gap) - gap;
	int x = (gfx_width() - w) / 2;
	y += (ui_layout.large->h - f->h) / 2;
	for (int i = 0; i < n; i++) {
		char c[2] = { up[i], '\0' };
		gfx_text(f, x + i * (f->w + gap), y, c, ink);
	}
}

// Four boxes, filled up to the signal's bars
static void tac_bars(int x, int y, int h, uint8_t bars, color_t ink)
{
	for (int i = 0; i < 4; i++) {
		if (i < bars)
			gfx_fill(x + i * (h - 2), y, h - 4, h, ink);
		else
			gfx_rect(x + i * (h - 2), y, h - 4, h, ink);
	}
}

// The info line under the lower rule: what is happening, else the channel's identity (full) or the last caller (simple)
static void tac_info(const radio_view_t *v, const ui_state_t *s, const ui_w2_facts_t *f, const w2_pal_t *p, int y,
	const char *emer_who)
{
	const font_t *ft = ui_layout.small;
	int w = gfx_width();
	char line[40];
	sbuf_t b;
	const char *word = NULL, *mid = NULL;
	if (emer_who != NULL) {
		word = TR(W2_STYLE_EMER, "EMER");
		mid = emer_who;
	} else if (f->tx) {
		word = "TX";
		mid = f->who;
	} else if (f->rx) {
		word = f->emergency ? TR(W2_STYLE_EMER, "EMER") : "RX";
		mid = f->who;
	} else if (f->scan) {
		word = TR(TOP_CHIP_SCAN, "SCAN");
		mid = f->scan_name;
	}
	if (word == NULL) {
		// An MDC-1200 ID heard on the channel takes the line in either mode (N2UGS): as the standard Home's Last ID
		if (!s->w2_home && !(f->last_mdc && f->last[0])) {
			gfx_text(ft, 0, y, f->info_l, p->ink);
			gfx_text(ft, w - gfx_text_width(ft, f->info_r), y, f->info_r, p->ink);
		} else if (((ui_svc_w2_style_extras() & 4) || f->last_mdc) && f->last[0]) {
			sb_init(&b, line, sizeof line);
			sb_str(&b, TR(W2_STYLE_LAST, "LAST: "));
			sb_str(&b, f->last);
			upper(line);
			text_center(ft, y, line, w, p->ink);
		}
		return;
	}
	int x = block(ft, 0, y - 1, word, p->ink, p->bg) + ft->w;
	int right = w;
	if (f->rx && emer_who == NULL) {
		right = w - 4 * (ft->h - 2);
		tac_bars(right + 2, y, ft->h, f->bars, p->ink);
	} else if (f->tx) {
		right = w - gfx_text_width(ft, f->power);
		gfx_text(ft, right, y, f->power, p->ink);
	}
	if (mid != NULL && mid[0]) {
		strncpy(line, mid, sizeof line - 1);
		line[sizeof line - 1] = '\0';
		upper(line);
		const char *fit = ui_name_fit(ft, line, line, right - x - ft->w);
		int mx = x + (right - x - gfx_text_width(ft, fit)) / 2;
		gfx_text(ft, mx < x ? x : mx, y, fit, p->ink);
	}
	// What the call is to, under it (full mode; simple mode hides the talkgroup)
	if (!s->w2_home && (f->rx || f->tx) && f->target[0] && emer_who == NULL) {
		strncpy(line, f->target, sizeof line - 1);
		line[sizeof line - 1] = '\0';
		upper(line);
		text_center(ft, y + ft->h + 6, line, w, p->ink);
	}
	(void)v;
}

static void tac_home(const radio_view_t *v, const ui_state_t *s, const w2_pal_t *p, const char *emer_who)
{
	const ui_layout_t *L = &ui_layout;
	const font_t *ft = L->small;
	int w = gfx_width();
	char buf[32];
	sbuf_t b;
	ui_w2_facts_t f;
	ui_w2_facts(v, s, &f);
	gfx_clear(p->bg);

	// Status row: PT (CT once encryption is in), the power in a box, SQ, the battery
	int y = 2;
	int x = block(ft, 0, y, "PT", p->ink, p->bg) + 8;
	if (f.power[0])
		x = boxed(ft, x, y, f.power, p->ink) + 8;
	if (ui_cc_shown(f.cc, s->now_ms))	// N2UGS: the trunked system's control channel, steady when locked
		gfx_text(ft, x, y + 1, ui_cc_word(f.cc), p->ink);
	gfx_text(ft, (w - gfx_text_width(ft, "SQ")) / 2 + 12, y + 1, "SQ", p->ink);
	if (!s->no_battery) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, TR(W2_STYLE_BAT, "BAT "));
		sb_u32(&b, s->battery_pct, 1);
		sb_chr(&b, '%');
		int bw = gfx_text_width(ft, buf);
		if (batt_low(v, s))
			block(ft, w - bw - 8, y, buf, p->ink, p->bg);
		else
			gfx_text(ft, w - bw - 2, y + 1, buf, p->ink);
	}
	y += ft->h + 6;
	gfx_fill(0, y, w, 2, p->ink);
	y += 8;

	// PRESET nn and the protocol (full mode only)
	if (!s->w2_home && !ui_scan_searching(v)) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, TR(W2_STYLE_PRESET, "PRESET "));
		sb_u32(&b, v->zone_pos + 1u, 2);
		gfx_text(ft, 0, y, buf, p->ink);
		gfx_text(ft, w - gfx_text_width(ft, f.proto) - 2, y, f.proto, p->ink);
	}
	// The zone, then the channel large, in the middle of the screen's upper part (a portrait panel has height to spare)
	y = 92;
	strncpy(buf, v->zone_name, sizeof buf - 1);
	buf[sizeof buf - 1] = '\0';
	upper(buf);
	text_center(ft, y, buf, w, p->ink);
	y += ft->h + 12;
	tac_channel(ui_title(v), y, p->ink);
	y += L->large->h + 28;
	gfx_fill(0, y, w, 2, p->ink);
	y += 10;
	tac_info(v, s, &f, p, y, emer_who);
	style_toast(s, p, true);
}

// --- Modern ---

// A tower (a mast on two legs) and four rising bars
static void fut_signal(int x, int y, uint8_t bars, const w2_pal_t *p)
{
	gfx_vline(x + 4, y, 16, p->ink);
	gfx_pixel(x + 3, y + 1, p->ink);
	gfx_pixel(x + 5, y + 1, p->ink);
	for (int i = 0; i < 6; i++) {
		gfx_pixel(x + 4 - i * 4 / 6, y + 10 + i, p->ink);
		gfx_pixel(x + 4 + i * 4 / 6, y + 10 + i, p->ink);
	}
	x += 12;
	for (int i = 0; i < 4; i++) {
		int h = 4 + i * 4;
		gfx_fill(x + i * 6, y + 16 - h, 4, h, i < bars ? p->accent : p->dim);
	}
}

// Icons 16 px, drawn from lines: scan (binoculars), the key lock (a padlock), GPS (a pin)
static void icon_scan(int x, int y, color_t c)
{
	gfx_round_fill(x, y + 7, 7, 8, c);
	gfx_round_fill(x + 9, y + 7, 7, 8, c);
	gfx_fill(x + 6, y + 8, 4, 3, c);
	gfx_fill(x + 1, y + 3, 4, 5, c);
	gfx_fill(x + 11, y + 3, 4, 5, c);
}

static void icon_lock(int x, int y, color_t c, color_t bg)
{
	gfx_rect(x + 4, y + 1, 8, 8, c);
	gfx_rect(x + 5, y + 2, 6, 7, c);
	gfx_fill(x + 2, y + 7, 12, 9, c);
	gfx_fill(x + 7, y + 10, 2, 3, bg);
}

static void icon_gps(int x, int y, color_t c, color_t bg)
{
	gfx_round_fill(x + 3, y, 10, 10, c);
	gfx_fill(x + 6, y + 3, 4, 4, bg);
	for (int i = 0; i < 6; i++)
		gfx_hline(x + 4 + i, y + 9 + i, 8 - 2 * i, c);
}

// The icons that apply, centered, no empty slots
static void fut_icons(const ui_state_t *s, const ui_w2_facts_t *f, const w2_pal_t *p, int y)
{
	const font_t *ft = ui_layout.tiny;
	int pw_w = f->power[0] ? gfx_text_width(ft, f->power) + 6 : 0;	// none while a scan searches
	// W2WFP: the mode always, as Tactical shows it ("P25" beside the power)
	const char *proto = f->proto != NULL ? f->proto : "";
	int pr_w = gfx_text_width(ft, proto);
	int n = 0, total = 0;
	bool scan = f->scan, lock = s->locked, gps = f->gps_fix;
	// N2UGS: SITE for a trunked system's control channel; its place is kept while it blinks, so nothing moves
	int cc_w = f->cc != UI_CC_NONE ? gfx_text_width(ft, ui_cc_word(f->cc)) : 0;
	total += cc_w;
	n += cc_w ? 1 : 0;
	total += scan ? 16 : 0;
	total += lock ? 16 : 0;
	total += pw_w + pr_w;
	total += gps ? 16 : 0;
	n += (scan ? 1 : 0) + (lock ? 1 : 0) + (pw_w ? 1 : 0) + (pr_w ? 1 : 0) + (gps ? 1 : 0);
	int gap = 10;
	int x = (gfx_width() - total - (n - 1) * gap) / 2;
	if (scan) {
		icon_scan(x, y, p->ink);
		x += 16 + gap;
	}
	if (lock) {
		icon_lock(x, y, p->ink, p->bg);
		x += 16 + gap;
	}
	if (pw_w) {
		gfx_rect(x, y - 1, pw_w, ft->h + 2, p->ink);
		gfx_text(ft, x + 3, y, f->power, p->ink);
		x += pw_w + gap;
	}
	if (pr_w) {
		gfx_text(ft, x, y, proto, p->ink);
		x += pr_w + gap;
	}
	if (cc_w) {
		if (ui_cc_shown(f->cc, s->now_ms))
			gfx_text(ft, x, y, ui_cc_word(f->cc), p->ink);
		x += cc_w + gap;
	}
	if (gps)
		icon_gps(x, y, p->ink, p->bg);
}

// A full-width band with its word centered
static void fut_banner(int y, const char *word, color_t bg, color_t fg)
{
	const font_t *f = ui_layout.medium;
	gfx_fill(0, y, gfx_width(), f->h + 8, bg);
	gfx_text(f, center_x(f, word), y + 4, word, fg);
}

static void fut_home(const radio_view_t *v, const ui_state_t *s, const w2_pal_t *p, const char *emer_who)
{
	const ui_layout_t *L = &ui_layout;
	int w = gfx_width();
	char buf[40];
	sbuf_t b;
	ui_w2_facts_t f;
	ui_w2_facts(v, s, &f);
	gfx_clear(p->bg);

	// Status row: the signal left, the clock (only with a valid time) in the middle, the battery right
	fut_signal(0, 3, f.bars, p);
	if (f.clock) {
		sb_init(&b, buf, sizeof buf);
		sb_u32(&b, f.hh, 2);
		sb_chr(&b, ':');
		sb_u32(&b, f.mm, 2);
		gfx_text(L->small, center_x(L->small, buf), 2, buf, p->ink);
	}
	if (!s->no_battery) {
		gfx_icon_battery(w - 34, 4, 32, 14, s->battery_pct, p->ink, batt_low(v, s) ? p->em_bg : p->accent);
	}
	gfx_fill(0, 24, w, 2, p->ink);
	fut_icons(s, &f, p, 34);

	// The channel large, the zone under it
	int y = 78;
	text_center_scaled(L->large, y, ui_title(v), w, p->ink);
	y += L->large->h + 4;
	text_center_scaled(L->medium, y, v->zone_name, w, p->ink);
	y += L->medium->h + 8;
	if ((ui_svc_w2_style_extras() & 2) && !s->w2_home) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, f.proto);
		// One space beside the longer "P25 P2", so a five-digit talk group stays whole
		const char *sep = strcmp(f.proto, UI_P25_PHASE2) == 0 ? " " : "  ";
		if (f.info_r[0]) {
			sb_str(&b, sep);
			sb_str(&b, f.info_r);
		}
		if (f.info_l[0]) {
			sb_str(&b, sep);
			sb_str(&b, f.info_l);
		}
		text_center(L->small, y, buf, w, p->dim);
	}
	y += L->small->h + 22;

	// The event banner, only while something happens, and who under it
	const char *under = NULL;
	if (emer_who != NULL || (f.rx && f.emergency)) {
		fut_banner(y, TR(EMERG_STATE_EMERGENCY, "EMERGENCY"), p->em_bg, p->em_fg);
		under = emer_who != NULL ? emer_who : f.who;
	} else if (f.tx) {
		fut_banner(y, f.waiting ? TR(CALL_STATE_WAITING, "WAITING") : "TX", p->tx_bg, p->tx_fg);
		under = f.target[0] && !s->w2_home ? f.target : f.who;	// simple mode shows no talkgroup
	} else if (f.rx) {
		fut_banner(y, "RX", p->rx_bg, p->rx_fg);
		under = f.who;
	} else if (f.scan) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, TR(TOP_CHIP_SCAN, "SCAN"));
		if (f.scan_name != NULL) {
			sb_str(&b, "  ");
			sb_str(&b, f.scan_name);
		}
		char fit[40];
		gfx_text_fit(L->medium, buf, w - 8, fit, sizeof fit);
		fut_banner(y, fit, p->sc_bg, p->sc_fg);
	} else if (((ui_svc_w2_style_extras() & 1) || f.last_mdc) && f.last[0]) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, TR(W2_STYLE_LAST, "LAST: "));
		sb_str(&b, f.last);
		text_center(L->small, y + 6, buf, w, p->dim);
	}
	y += L->medium->h + 14;
	if (under != NULL && under[0])
		text_center_scaled(L->medium, y, under, w, p->ink);
	// The talk group under the caller (full mode; simple mode hides it)
	if (f.rx && !s->w2_home && f.target[0] && emer_who == NULL)
		text_center(L->small, y + L->medium->h + 4, f.target, w, p->dim);
	style_toast(s, p, false);
}

// --- Every other screen's top (w2wfp.md 33) ---

// A word in a solid block the strip's height (Tactical: inverted; Modern: a rounded chip in its banner colors)
static int strip_chip(const font_t *f, int x, int h, const char *word, color_t bg, color_t fg, bool round)
{
	int w = gfx_text_width(f, word) + 8;
	if (round)
		gfx_round_fill(x, 0, w, h, bg);
	else
		gfx_fill(x, 0, w, h, bg);
	gfx_text(f, x + 4, (h - f->h + 1) / 2, word, fg);
	return x + w;
}

// Modern's header band (w2wfp.md 33): a dark slate in both modes, white on it, the green of Dark mode's bars
static const w2_pal_t fut_band = {
	RGB565(28, 39, 51), RGB565(255, 255, 255), RGB565(110, 120, 130), RGB565(151, 196, 89),
	RGB565(239, 159, 39), RGB565(65, 36, 2), RGB565(226, 75, 74), RGB565(255, 255, 255),
	RGB565(47, 111, 208), RGB565(255, 255, 255), RGB565(95, 94, 90), RGB565(255, 255, 255)
};


int ui_w2_style_top(const radio_view_t *v, const ui_state_t *s, radio_state_t st, const char *prefix, const char *name)
{
	if (s->w2_style == UI_W2_STYLE_WAVEX)
		return -1;	// N2UGS: WaveX's menus: draw_top_as calls ui_wx_top itself (off this frame: stack check)
	const w2_pal_t *p = style_pal(s->w2_style);
	if (p != NULL && s->w2_style == UI_W2_STYLE_MODERN)
		p = &fut_band;
	const ui_layout_t *L = &ui_layout;
	if (p == NULL || gfx_bpp() == 1 || gfx_height() < UI_TALL_PX)
		return -1;
	const font_t *f = L->small;
	int w = gfx_width(), h = L->strip_h, ty = (h - f->h + 1) / 2;
	bool tac = s->w2_style == UI_W2_STYLE_TACTICAL;
	char buf[16];
	sbuf_t b;
	ui_w2_facts_t fa;
	ui_w2_facts(v, s, &fa);
	// The state as the standard strip says it (P5: the word, never the color alone)
	const char *word = NULL;
	color_t cb = p->ink, cf = p->bg;
	if (st == RS_TX) {
		word = "TX";
		cb = p->tx_bg;
		cf = p->tx_fg;
	} else if (st == RS_RX || (st == RS_IDLE && v->monitor && v->ch.mode != RADIO_MODE_DMR)) {
		word = "RX";
		cb = p->rx_bg;
		cf = p->rx_fg;
	} else if (st == RS_TX_DENIED) {
		word = TR(TOP_STATE_NO_TX, "NO TX");
		cb = p->em_bg;
		cf = p->em_fg;
	} else if (fa.scan) {
		word = TR(TOP_CHIP_SCAN, "SCAN");
		cb = p->sc_bg;
		cf = p->sc_fg;
	}
	gfx_fill(0, 0, w, h, p->bg);
	int rx = w;
	if (tac) {
		// PT (or the state) inverted, the power boxed, the mode; the battery right, inverted when low
		int x = strip_chip(f, 0, h, word != NULL ? word : "PT", p->ink, p->bg, false) + 6;
		int pw = fa.power[0] ? gfx_text_width(f, fa.power) + 6 : 0;	// none while a scan searches
		if (pw) {
			gfx_rect(x, 0, pw, h, p->ink);
			gfx_text(f, x + 3, ty, fa.power, p->ink);
		}
		int px = gfx_text(f, x + pw + 6, ty, fa.proto, p->ink), bat_w = 0;
		if (!s->no_battery) {
			sb_init(&b, buf, sizeof buf);
			sb_str(&b, TR(W2_STYLE_BAT, "BAT "));
			sb_u32(&b, s->battery_pct, 1);
			sb_chr(&b, '%');
			bat_w = gfx_text_width(f, buf) + (batt_low(v, s) ? 8 : 2);
		}
		// "P25 P2" (Phase 2) is longer than any mode SITE stood beside: smaller then, where the battery leaves less
		const font_t *sf = f;
		const char *cw = ui_cc_word(fa.cc);
		if ((strcmp(fa.proto, UI_P25_PHASE2) == 0 || fa.cc == UI_CC_TALKAROUND) &&
		    px + 6 + gfx_text_width(f, cw) + 6 > w - bat_w)
			sf = ui_strip_site_font(w - bat_w - px - 12, cw);
		if (sf != NULL && ui_cc_shown(fa.cc, s->now_ms))
			gfx_text(sf, px + 6, ty + f->ascent - sf->ascent, cw, p->ink);
		if (!s->no_battery) {
			if (batt_low(v, s))
				strip_chip(f, w - bat_w, h, buf, p->ink, p->bg, false);
			else
				gfx_text(f, w - bat_w, ty, buf, p->ink);
		}
	} else {
		// The tower and bars, the state chip; the clock in the middle; the lock and the battery right
		int x = 0;
		if (h >= 17)
			fut_signal(0, (h - 16) / 2, fa.bars, p);
		x = 38;
		if (word != NULL)
			strip_chip(f, x, h, word, cb, cf, true);
		if (fa.clock) {
			sb_init(&b, buf, sizeof buf);
			sb_u32(&b, fa.hh, 2);
			sb_chr(&b, ':');
			sb_u32(&b, fa.mm, 2);
			gfx_text(f, center_x(f, buf), ty, buf, p->ink);
		}
		if (!s->no_battery) {
			rx -= 30;
			gfx_icon_battery(rx, (h - 12) / 2, 28, 12, s->battery_pct, p->ink, batt_low(v, s) ? p->em_bg : p->accent);
		}
		if (h >= 17 && s->locked) {
			rx -= 20;
			icon_lock(rx, (h - 16) / 2, p->ink, p->bg);
		}
	}
	if (prefix == NULL && name == NULL)
		return h;
	// The title row: Tactical's with its two-pixel rule, Modern's on the header band
	int y = h;
	color_t dim = ui_col.dim;
	if (tac) {
		// Its rule doubled, as Home's: an inverted title would run into the inverted selection under it
		gfx_fill(0, y, w, f->h + 2, p->bg);
		ui_draw_title(f, 0, y, w, prefix, name, p->ink);
		gfx_fill(0, y + f->h, w, 2, p->ink);
	} else {
		// On the band, under the strip: the band itself ends the header, no rule
		gfx_fill(0, y, w, f->h + 2, p->bg);
		ui_col.dim = p->dim;
		ui_draw_title(f, 0, y, w, prefix, name, p->ink);
	}
	ui_col.dim = dim;
	return y + f->h + 2;
}

// --- N2UGS: WaveX, a phone-style Home ---
// Rounded cards on black (Dark mode) or light gray (Bright mode): the channel, its frequency large, chips for the
// channel, the squelch and the mode, a twelve-segment meter; a second card for the other dual watch channel, the call,
// or the zone; a status card for GPS, the last caller and the battery. The look of the WaveX firmware, drawn here with
// this firmware's own fonts and code
typedef struct {
	color_t bg, card, sep, text, dim;
} wx_pal_t;
static const wx_pal_t wx_dark = { RGB565(0, 0, 0), RGB565(28, 28, 30), RGB565(58, 58, 60), RGB565(255, 255, 255),
	RGB565(142, 142, 147) };
static const wx_pal_t wx_bright = { RGB565(242, 242, 247), RGB565(255, 255, 255), RGB565(209, 209, 214),
	RGB565(0, 0, 0), RGB565(108, 108, 112) };
#define WX_BLUE		RGB565(10, 132, 255)
#define WX_GREEN	RGB565(48, 209, 88)
#define WX_ORANGE	RGB565(255, 159, 10)
#define WX_RED		RGB565(255, 69, 58)
#define WX_PURPLE	RGB565(191, 90, 242)
#define WX_TEAL		RGB565(64, 200, 224)
#define WX_PINK		RGB565(255, 55, 95)
#define WX_CYAN		RGB565(46, 183, 255)
#define WX_WHITE	RGB565(255, 255, 255)
#define WX_YELLOW	RGB565(255, 214, 10)
#define WX_YELLOW_DEEP	RGB565(190, 130, 0)	// on a white card, where the light one can't be read
#define WX_MDC_HOLD_MS	3000u	// the MDC-1200 card after the transmission ends

static int wx_isqrt(int n)
{
	int r = 0;
	while ((r + 1) * (r + 1) <= n)
		r++;
	return r;
}

// A filled rectangle with round corners of radius r
static void wx_round(int x, int y, int w, int h, int r, color_t c)
{
	if (r * 2 > h)
		r = h / 2;
	if (r * 2 > w)
		r = w / 2;
	for (int i = 0; i < h; i++) {
		int in = 0;
		int d = i < r ? r - i : i >= h - r ? i - (h - r) + 1 : 0;
		if (d > 0)
			in = r - wx_isqrt(r * r - d * d + d);	// the row's middle, d - 0.5 from the corner's center
		if (in < 0)
			in = 0;
		gfx_hline(x + in, y + i, w - 2 * in, c);
	}
}

// A chip: white text on a round-ended color, h high; returns the x after it and a gap
static int wx_chip(const font_t *f, int x, int y, int h, const char *t, color_t c)
{
	int w = gfx_text_width(f, t) + 16;
	wx_round(x, y, w, h, h / 2, c);
	gfx_text_bg(f, x + 8, y + (h - f->h + 1) / 2, t, WX_WHITE, c);
	return x + w + 5;
}

static color_t wx_mode_color(const char *proto)
{
	if (strcmp(proto, "DMR") == 0)
		return WX_BLUE;
	if (strncmp(proto, "P25", 3) == 0)	// "P25 P2" too
		return WX_PURPLE;
	if (strncmp(proto, "NXDN", 4) == 0)
		return WX_ORANGE;
	if (strcmp(proto, "YSF") == 0)
		return WX_PINK;
	if (strcmp(proto, "M17") == 0)
		return WX_RED;
	if (strncmp(proto, "D-", 2) == 0 || strcmp(proto, "DSTAR") == 0)
		return WX_CYAN;
	return WX_GREEN;
}

// S-units from dBm (S9 = -73 dBm, 6 dB a unit), and dB over S9 in tens: 0..9 then 10..12 for +10..+30
static int wx_level(int16_t dbm)
{
	if (dbm >= -73) {
		int over = (dbm + 73) / 10;
		return 9 + (over > 3 ? 3 : over);
	}
	int sv = (dbm + 127) / 6;
	return sv < 0 ? 0 : sv;
}

#if CONFIG_MDC1200
// An MDC-1200 unit ID, 4 hex digits
static void sb_mdc_hex(sbuf_t *b, uint16_t id)
{
	for (int sh = 12; sh >= 0; sh -= 4)
		sb_chr(b, "0123456789ABCDEF"[(id >> sh) & 0xFu]);
}
#endif


// The status row. Left: four signal bars, the GPS pin, the trunked site and the key lock; the clock in the middle, or
// a word on a chip in its place (word not NULL); right: the battery's percentage and the battery
static void wx_status(const radio_view_t *v, const ui_state_t *s, const ui_w2_facts_t *f, const wx_pal_t *p,
	const char *word, color_t wc)
{
	const ui_layout_t *L = &ui_layout;
	int w = gfx_width();
	char buf[8], pct[8] = "";
	sbuf_t b;
	int lx = 8, rx = w - 6;
	for (int i = 0; i < 4; i++)
		wx_round(lx + i * 6, 15 - i * 3, 4, 4 + i * 3, 1, f->bars > i ? p->text : p->sep);
	lx += 22 + 6;
	if (s->gps_status != UI_GPS_OFF) {
		// A map pin: a round head with a point under it, green with a fix
		color_t c = s->gps_status == UI_GPS_FIX ? WX_GREEN : p->dim;
		wx_round(lx, 3, 10, 10, 5, c);
		for (int i = 0; i < 5; i++)
			gfx_hline(lx + 1 + i, 12 + i, 8 - 2 * i, c);
		wx_round(lx + 3, 6, 4, 4, 2, p->bg);
		lx += 10 + 6;
	}
	if (!s->no_battery) {
		bool low = batt_low(v, s);
		rx -= 28;
		gfx_icon_battery(rx, 4, 26, 13, s->battery_pct, p->dim, low ? WX_RED : p->text);
		sb_init(&b, pct, sizeof pct);
		sb_u32(&b, s->battery_pct, 1);
		sb_chr(&b, '%');
		rx -= 4 + gfx_text_width(L->small, pct);
		gfx_text(L->small, rx, 2, pct, low ? WX_RED : p->dim);
	}
	sb_init(&b, buf, sizeof buf);
	if (f->clock) {
		sb_u32(&b, f->hh, 2);
		sb_chr(&b, ':');
		sb_u32(&b, f->mm, 2);
	} else {
		sb_str(&b, "--:--");
	}
	int mw = word != NULL ? gfx_text_width(L->small, word) + 10 : gfx_text_width(L->small, buf);
	int mx = (w - mw) / 2;
	int right = s->no_battery ? rx : w - 6 - 28 - 4 - gfx_text_width(L->small, "100%");	// the same at any charge
	// The trunked system's control channel (P25 trunking, DMR Tier III): a tower and SITE, green and steady once
	// locked, gray and blinking while the radio hunts for it. The tower alone where the word leaves the middle no room
	int site_w = 18 + gfx_text_width(L->small, "SITE") + 6;
	bool site = lx + site_w + (s->locked ? 18 : 0) + mw + 4 <= right;
	if (f->cc == UI_CC_TALKAROUND) {
		lx = gfx_text(L->small, lx, 2, ui_cc_word(f->cc), WX_ORANGE) + 6;
	} else if (f->cc != UI_CC_NONE) {
		if (ui_cc_shown(f->cc, s->now_ms)) {
			color_t c = f->cc == UI_CC_LOCKED ? WX_GREEN : p->dim;
			// A lattice mast: a beacon on top, legs spreading to the ground, a brace, and two waves each side
			int tx = lx + 8, ty = 2;
			wx_round(tx - 1, ty + 3, 3, 3, 1, c);
			for (int i = 0; i < 10; i++) {
				int d = i * 4 / 9;
				gfx_hline(tx - d, ty + 6 + i, 1, c);
				gfx_hline(tx + d, ty + 6 + i, 1, c);
			}
			gfx_hline(tx - 2, ty + 11, 5, c);
			gfx_hline(tx - 4, ty + 15, 9, c);
			static const int8_t in_w[] = { 1, 0, 0, 1 }, out_w[] = { 2, 1, 0, 0, 1, 2 };
			for (int i = 0; i < 4; i++) {			// the inner waves, around the beacon
				gfx_hline(tx - 4 + in_w[i], ty + 2 + i, 1, c);
				gfx_hline(tx + 4 - in_w[i], ty + 2 + i, 1, c);
			}
			for (int i = 0; i < 6; i++) {			// the outer ones
				gfx_hline(tx - 7 + out_w[i], ty + 1 + i, 1, c);
				gfx_hline(tx + 7 - out_w[i], ty + 1 + i, 1, c);
			}
			if (site)
				gfx_text(L->small, lx + 18, 2, "SITE", c);
		}
		lx += site ? site_w : 16 + 6;
	}
	if (s->locked) {
		// A padlock
		wx_round(lx + 2, 3, 8, 11, 4, WX_ORANGE);
		wx_round(lx + 4, 5, 4, 8, 2, p->bg);
		wx_round(lx, 9, 12, 9, 2, WX_ORANGE);
		lx += 12 + 6;
	}
	// The middle, moved right only as far as what is left of it needs
	if (mx < lx)
		mx = lx;
	if (mx + mw + 4 > rx)
		return;
	if (word != NULL) {
		wx_round(mx, 3, mw, L->small->h + 2, (L->small->h + 2) / 2, wc);
		gfx_text(L->small, mx + 5, 4, word, WX_WHITE);
	} else {
		gfx_text(L->small, mx, 2, buf, p->text);
	}
}

#if CONFIG_DMR_TRUNK
// N2UGS: on a trunked channel the status card names the talkgroup instead of the last caller, in two lines: a
// label (and the talkgroup's ID) over its name. One talkgroup followed (the channel's, or one picked alone):
// "MONITORING". An RX group list: the talkgroup a call lands on ("ON", green while it's heard), then that one
// ("LAST"); before any call there is no talkgroup to show, and the card is the last caller's as on any channel. The talkgroup setting decides ID and name (0 both, 1 the
// ID, 2 the name): an ID alone goes on the second line. True when written; *live: a call is heard
static bool wx_trunk_card(const radio_view_t *v, const ui_state_t *s, sbuf_t *top, sbuf_t *line, bool *live)
{
	// What the channel follows, looked up once per channel and list (the codeplug read stays out of every frame)
	static uint16_t ch, ch_list;
	static bool multi;
	static uint32_t landed;		// the last talkgroup a call landed on, on this channel
	static char landed_name[CODEPLUG_NAME_LEN + 1];
	*live = false;
	if (ui_scan_searching(v))
		return false;
	if (v->vfo || v->ch.kind != CODEPLUG_KIND_DMR_TRUNK || v->t3.sys == 0) {
		ch = 0;
		return false;
	}
	if (ch != v->channel_number || ch_list != v->ch.listen_list) {
		static listen_list_t l;	// static: not on the task's stack
		contact_t c;
		ch = v->channel_number;
		ch_list = v->ch.listen_list;
		multi = false;
		landed = 0;
		if (v->ch.listen_list && codeplug_listen_list(v->ch.listen_list, &l)) {
			for (uint8_t i = 0; i < l.count && !multi; i++)
				multi = codeplug_contact(l.contacts[i], &c) && c.type == CONTACT_GROUP;
		}
	}
	uint32_t tg = v->t3.call_tg;
	if (tg != 0 && tg != landed) {
		contact_t c;
		landed = tg;
		landed_name[0] = '\0';
		if (v->dmr.call.group && v->dmr.call.dst == tg && v->dmr.call.dst_name[0])
			strcpy(landed_name, v->dmr.call.dst_name);
		else if (codeplug_contact_find(tg, true, &c))
			strcpy(landed_name, c.name);
	}
	uint32_t id;
	const char *name;
	if (!multi || v->t3.solo) {
		// One talkgroup: where the channel listens (and talks)
		if (v->dmr.target_id == 0 || v->dmr.target_private)
			return false;
		sb_str(top, TR(WX_MONITORING, "MONITORING"));
		id = v->dmr.target_id;
		name = v->dmr.target_name;
		*live = tg == id;
	} else if (tg != 0 || landed != 0) {
		sb_str(top, tg != 0 ? TR(WX_ON_TG, "ON") : TR(WX_LAST_TG, "LAST"));
		id = landed;
		name = landed_name;
		*live = tg != 0;
	} else {
		return false;	// no talkgroup yet: the GPS card as on any channel
	}
	bool named = name[0] != '\0' && s->w2_tg != 1;
	if (named && s->w2_tg == 0) {
		sb_str(top, " TG ");
		sb_u32(top, id, 1);
	}
	if (named) {
		sb_str(line, name);
	} else {
		sb_str(line, "TG ");
		sb_u32(line, id, 1);
	}
	return true;
}
#endif

// --- The scan's wave (w2wfp.md 19) ---
// A pixel wave under a large SCANNING, in place of the channel, its chips and the meter, which say nothing between
// signals. It only shows that the scan runs, not what is heard. A step every 100 ms, from the clock: a late frame skips
// a step and the speed stays. The gaps between its blocks never change, so the panel gets three rows of every four
#define WAVE_STEP_MS	100u
#define WAVE_CELL	4	// a block of 3 pixels and its gap
static bool wave_drawn;
static uint32_t wave_step;

void ui_wave_off(void)
{
	wave_drawn = false;
}

bool ui_wave_on(void)
{
	return wave_drawn;
}

bool ui_wave_due(uint32_t now_ms)
{
	return wave_drawn && now_ms / WAVE_STEP_MS != wave_step;
}

static void wave_blocks(int x, int y, int col, int sine, int height, color_t c)
{
	static const int8_t sine24[24] = { 0, 33, 64, 90, 110, 123, 127, 123, 110, 90, 64, 33,
					   0, -33, -64, -90, -110, -123, -127, -123, -110, -90, -64, -33 };
	int top = (18 * 127 + sine24[sine % 24] * height + 127) / 254;	// the middle row 9, height in half rows
	for (int i = 0; i < 2; i++)
		gfx_fill(x + col * WAVE_CELL, y + (top + i) * WAVE_CELL, WAVE_CELL - 1, WAVE_CELL - 1, c);
}

static void wx_scanning(const radio_view_t *v, const ui_state_t *s, const wx_pal_t *p, int x, int y, int w)
{
	const ui_layout_t *L = &ui_layout;
	const char *word = ui_title(v);
	int tw = gfx_text_width(L->medium, word) * 2;
	if (tw > w || !gfx_text_2x(L->medium, x + (w - tw) / 2, y + 6, word, p->text)) {	// a longer translation
		const font_t *f = gfx_text_width(L->large, word) <= w ? L->large : L->medium;
		gfx_text_bg(f, x + (w - gfx_text_width(f, word)) / 2, y + 6 + (2 * L->medium->h - f->h) / 2, word, p->text,
			    p->card);
	}
	wave_step = s->now_ms / WAVE_STEP_MS;
	wave_drawn = true;
	int t = (int)(wave_step % 24u), cols = w / WAVE_CELL;
	y += 68;
	for (int i = 0; i < cols; i++)
		wave_blocks(x, y, i, (8 * i + 20 * (24 - t)) / 10, 12, p->sep);	// behind, the other way and faster
	for (int i = 0; i < cols; i++)
		wave_blocks(x, y, i, i + t, 16, WX_GREEN);
}

// What the main card says of the channel: its frequency, name, chips and meter
static void wx_channel(const radio_view_t *v, const ui_state_t *s, const ui_w2_facts_t *f, const wx_pal_t *p, int y,
	bool typing)
{
	const ui_layout_t *L = &ui_layout;
	const int cx = 4, cw = gfx_width() - 8, x0 = cx + 10, iw = cw - 20;
	char buf[40], fit[40];
	sbuf_t b;
	bool tx = f->tx && v->state == RS_TX;

	// The frequency, large, with MHz after it (transmitting: the TX frequency in red), and a dot: green while a
	// signal is heard, red transmitting
	uint32_t hz = tx ? v->ch.tx_hz : v->ch.rx_hz;
	// N2UGS: a trunked channel where its receiver really is: the control channel held, or "VC" and the voice channel
	bool vc = false;
	uint32_t thz;
	if (ui_trunk_hz(v, &thz, &vc))
		hz = thz;
	sb_init(&b, buf, sizeof buf);
	sb_u32(&b, hz / 1000000u, 1);
	sb_chr(&b, '.');
	sb_u32(&b, (hz % 1000000u) / 100u, 4);
	// The VFO's frequency being typed: the digits so far in its place. In dual watch that is the selected side's, the
	// one this card shows
	if (typing) {
		ui_home_entry_text(s, buf, sizeof buf);
		vc = false;
	}
	int fy = y + 10;
	int fx = x0;
	if (vc)	// small, on the frequency's baseline, so the frequency keeps its size
		fx = gfx_text_bg(L->small, fx, fy + L->medium->h - L->small->h - 1, "VC", WX_GREEN, p->card) + 4;
	fx = gfx_text_bg(L->medium, fx, fy, buf, tx ? WX_RED : typing ? WX_ORANGE : p->text, p->card);
	if (fx + 4 + gfx_text_width(L->small, "MHz") <= cx + cw - 26)
		gfx_text_bg(L->small, fx + 4, fy + L->medium->h - L->small->h - 1, "MHz", p->dim, p->card);
	if (f->rx || tx)
		wx_round(cx + cw - 22, fy + (L->medium->h - 12) / 2, 12, 12, 6, tx ? WX_RED : WX_GREEN);

	// The channel's name under it, large; a name too long for the large font is drawn whole in the medium one
	const char *name = v->vfo ? "VFO" : ui_title(v);
	strncpy(buf, name, sizeof buf - 1);
	buf[sizeof buf - 1] = 0;
	upper(buf);
	const font_t *nf = gfx_text_width(L->large, buf) <= iw ? L->large : L->medium;
	gfx_text_fit(nf, buf, iw, fit, sizeof fit);
	color_t name_c = f->emergency ? WX_RED : tx ? WX_RED : p->text;
	int ny = fy + L->medium->h + 2;
	gfx_text_bg(nf, x0, ny + (L->large->h - nf->h) / 2, fit, name_c, p->card);

	// The chips: the channel (or SCAN, VFO), the squelch (or MON), the mode
	const font_t *cf = L->small;
	int chip_h = cf->h + 8, cy = ny + L->large->h + 6;
	int x = x0 - 2;
	sb_init(&b, buf, sizeof buf);
	color_t c1 = WX_BLUE;
	if (f->scan) {
		sb_str(&b, TR(TOP_CHIP_SCAN, "SCAN"));
		c1 = WX_RED;
	} else if (v->vfo) {
		sb_str(&b, "VFO");
	} else {
		sb_str(&b, "CH ");
		sb_u32(&b, v->channel_number, 3);
	}
	x = wx_chip(cf, x, cy, chip_h, buf, c1);
	sb_init(&b, buf, sizeof buf);
	if (v->monitor) {
		sb_str(&b, "MON");
	} else {
		sb_str(&b, "SQ ");
		sb_u32(&b, v->squelch, 1);
	}
	x = wx_chip(cf, x, cy, chip_h, buf, WX_ORANGE);
	// N2UGS: the mode always shows; a name too long for the row ("D-STAR") in the tiny font
	const font_t *mf = x + gfx_text_width(cf, f->proto) + 16 <= cx + cw - 6 ? cf : L->tiny;
	if (strcmp(f->proto, UI_P25_PHASE2) == 0 && x + gfx_text_width(mf, f->proto) + 16 > cx + cw - 6)
		mf = &font_aa_6x12;	// beside a four-digit channel number
	if (f->proto[0] && x + gfx_text_width(mf, f->proto) + 16 <= cx + cw - 6)
		x = wx_chip(mf, x, cy, chip_h, f->proto, wx_mode_color(f->proto));
#if CONFIG_DUAL_WATCH
	if (s->dual.on && x + gfx_text_width(cf, "DW") + 16 <= cx + cw - 6)
		wx_chip(cf, x, cy, chip_h, "DW", WX_TEAL);
#endif

	// The meter: twelve segments, green to S8, orange to S9+20, red beyond; transmitting, the power in red
	int my = cy + chip_h + 10, lv;
	if (tx) {
		lv = f->power[0] == 'H' ? 12 : f->power[0] == 'M' ? 8 : f->power[0] == 'L' ? 4 : 8;
	} else {
		lv = wx_level(v->rssi_dbm);
		if (!f->rx && !v->monitor && v->ch.mode != RADIO_MODE_FM)
			lv = 0;		// digital idle: no call to show
	}
	int seg = (iw + 3) / 12;
	for (int i = 0; i < 12; i++) {
		color_t c = i >= lv ? p->sep : tx ? WX_RED : i < 8 ? WX_GREEN : i < 11 ? WX_ORANGE : WX_RED;
		wx_round(x0 + i * seg, my, seg - 3, 12, 3, c);
	}

	// Under the meter: the S reading (TX: the power and seconds) left, the mode's details right
	int iy = my + 18;
	sb_init(&b, buf, sizeof buf);
	if (tx) {
		sb_str(&b, "TX ");
		if (f->power[0] == 'L' || f->power[0] == 'M' || f->power[0] == 'H') {
			sb_str(&b, f->power);
			sb_str(&b, "  ");
		}
		sb_u32(&b, v->tx_elapsed_ms / 1000u, 1);
		sb_str(&b, " s");
	} else {
		int sv = lv;
		sb_chr(&b, 'S');
		sb_u32(&b, (uint32_t)(sv > 9 ? 9 : sv), 1);
		if (sv > 9) {
			sb_chr(&b, '+');
			sb_u32(&b, (uint32_t)(sv - 9) * 10u, 2);
		}
	}
	int lw = gfx_text_bg(L->small, x0, iy, buf, p->dim, p->card) - x0;
	const char *det = f->info_l[0] ? f->info_l : f->info_r;
	if (det[0]) {
		gfx_text_fit(L->small, det, iw - lw - 10, fit, sizeof fit);
		gfx_text_bg(L->small, x0 + iw - gfx_text_width(L->small, fit), iy, fit, p->dim, p->card);
	}
}

// b over a at k thirds (k 0..3)
static color_t wx_mix(color_t a, color_t b, unsigned k)
{
	unsigned ar = a >> 11, ag = (a >> 5) & 63u, ab = a & 31u, br = b >> 11, bg = (b >> 5) & 63u, bb = b & 31u;
	return (color_t)((((ar * (3u - k) + br * k + 1u) / 3u) << 11) | (((ag * (3u - k) + bg * k + 1u) / 3u) << 5) |
			 ((ab * (3u - k) + bb * k + 1u) / 3u));
}

// A square glyph of 2-bit coverage, px a side, its edges smoothed from bg to ink
static void wx_glyph(const uint8_t *g, int px, int x, int y, color_t bg, color_t ink)
{
	const color_t shade[4] = { bg, wx_mix(bg, ink, 1), wx_mix(bg, ink, 2), ink };
	for (int i = 0; i < px * px; i++) {
		unsigned k = (g[i >> 2] >> ((i & 3) * 2)) & 3u;
		if (k != 0)
			gfx_pixel(x + i % px, y + i / px, shade[k]);
	}
}

// N2UGS: the status card's satellites, ending at x: how many the position uses, then a satellite; the number green with a
// position, yellow searching among the satellites it hears, red when none is heard; off, a gray satellite alone.
// Returns the width it takes
static int wx_gps(const ui_state_t *s, const wx_pal_t *p, int x, int y, int h)
{
	const font_t *f = ui_layout.small;
	bool on = s->gps_status != UI_GPS_OFF;
	int w = SAT_ICON_PX;
	if (on) {
		color_t c = s->gps_status == UI_GPS_FIX ? WX_GREEN :
			    !s->gps_seen ? WX_RED : p == &wx_bright ? WX_YELLOW_DEEP : WX_YELLOW;
		char n[4];
		sbuf_t b;
		sb_init(&b, n, sizeof n);
		sb_u32(&b, s->gps_sats, 1);
		int nw = gfx_text_width(f, n);
		w += nw + 6;
		gfx_text_bg(f, x - w, y + (h - f->h + 1) / 2, n, c, p->card);
	}
	wx_glyph(sat_icon_bits, SAT_ICON_PX, x - SAT_ICON_PX, y + (h - SAT_ICON_PX) / 2, p->card, on ? p->text : p->dim);
	return w;
}

// N2UGS: the caller the card keeps through a scan: each stop starts without one, so while a scan runs the card shows the
// latest heard. Before it, the one the card showed; in it, a call with a caller, or a new MDC-1200 ID, fire tone page
// or DTMF string. A channel's older caller, there again as the scan stops on it, is none of these
static void wx_keep_last(const radio_view_t *v, ui_w2_facts_t *f)
{
	static char kept[sizeof f->last];
	static bool kept_mdc;
	const char *now = f->last;
	bool news = v->scan == 0 && f->last[0] != '\0', mdc = f->last_mdc;
	if (f->rx && f->who[0] != '\0' && v->ch.mode != RADIO_MODE_FM) {
		news = true;
		now = f->who;
		mdc = false;
	}
#if CONFIG_MDC1200
	static uint32_t mdc_ms;
	if (v->mdc.last_ms != mdc_ms) {
		mdc_ms = v->mdc.last_ms;
		news = news || (mdc_ms != 0 && f->last[0] != '\0');
	}
#endif
#if CONFIG_DTMF_RX
	static uint16_t dtmf_seq;
	if (v->dtmf_rx.seq != dtmf_seq) {
		dtmf_seq = v->dtmf_rx.seq;
		news = news || strncmp(f->last, "DTMF ", 5) == 0 || strncmp(f->last, "SELCALL ", 8) == 0;
	}
#endif
	if (news) {
		memmove(kept, now, sizeof kept - 1);
		kept_mdc = mdc;
	}
#if CONFIG_FIRE_TONES
	static uint16_t fire_seq;
	if (v->fire.seq != fire_seq) {	// a page may be heard between two stops
		fire_seq = v->fire.seq;
		if (v->fire.last_ms != 0 && v->fire.name[0] != '\0') {
			sbuf_t b;
			sb_init(&b, kept, sizeof kept);
			sb_str(&b, "TONE ");
			sb_str(&b, v->fire.name);
			kept_mdc = true;
		}
	}
#endif
	if (v->scan != 0) {
		memcpy(f->last, kept, sizeof kept);
		f->last_mdc = kept_mdc;
	}
}

// The status card's two lines, the label small over the text; the text alone where the fonts don't fit
static void wx_two_lines(int x, int y, int w, const char *top, const char *line, color_t tc, color_t lc, color_t bg,
	bool scroll)
{
	const font_t *sf = ui_layout.small;
	const font_t *ft = ui_layout.tiny->h + sf->h <= 30 ? ui_layout.tiny :
			   font_aa_6x12.h + sf->h <= 30 ? &font_aa_6x12 : NULL;
	char fit[40];
	int ly = y + (32 - sf->h + 1) / 2;
	if (ft != NULL) {
		int ty = y + (32 - ft->h - sf->h) / 2;
		gfx_text_fit(ft, top, w, fit, sizeof fit);
		gfx_text_bg(ft, x, ty, fit, tc, bg);
		ly = ty + ft->h;
	}
	if (!scroll)
		gfx_text_fit(sf, line, w, fit, sizeof fit);
	gfx_text_bg(sf, x, ly, scroll ? ui_name_fit(sf, line, line, w) : fit, lc, bg);
}

static void wx_home(const radio_view_t *v, const ui_state_t *s, const wx_pal_t *p)
{
	const ui_layout_t *L = &ui_layout;
	int w = gfx_width(), h = gfx_height();
	char buf[40], fit[40];
	sbuf_t b;
	ui_w2_facts_t f;
	ui_w2_facts(v, s, &f);
	bool tx = f.tx && v->state == RS_TX;
	gfx_clear(p->bg);
	wx_keep_last(v, &f);
	wx_status(v, s, &f, p, NULL, 0);

	// The main card
	const int cx = 4, cw = w - 8, x0 = cx + 10, iw = cw - 20;
	int y = 26, ch = 160;
	wx_round(cx, y, cw, ch, 16, p->card);

	bool typing = s->entry && v->vfo && !tx;
	if (ui_scan_searching(v))
		wx_scanning(v, s, p, x0, y, iw);
	else
		wx_channel(v, s, &f, p, y, typing);

	// The second card: the other dual watch channel, else the call in progress, else the zone
	int by = y + ch + 8, bh = 70;
	wx_round(cx, by, cw, bh, 14, p->card);
	const char *label = NULL, *line = NULL, *sub = NULL;
	color_t lc = p->dim;
	char lab[24], sb2[32];
	(void)sb2;
	bool mdc_rx = false, mdc_hold = false;
#if CONFIG_MDC1200
	mdc_rx = f.rx && v->ch.mode == RADIO_MODE_FM && v->mdc.source != 0;
	// The MDC-1200 card stays 3 s after the transmission ends (the radio clears the caller at once); another call,
	// our own transmission or another channel ends it sooner
	static uint32_t mdc_until, mdc_hz;
	static uint16_t mdc_unit, mdc_ch;
	static char mdc_who[sizeof f.who];
	static bool mdc_named;
	if (mdc_rx) {
		mdc_until = s->now_ms + WX_MDC_HOLD_MS;
		if (mdc_until == 0)
			mdc_until = 1;
		mdc_unit = v->mdc.source;
		mdc_named = v->mdc.name[0] != '\0';
		mdc_ch = v->channel_number;
		mdc_hz = v->ch.rx_hz;
		memcpy(mdc_who, f.who, sizeof mdc_who);
	} else if (mdc_until != 0) {
		// A new reception (with an ID or without), our transmission, another channel, or the 3 s are up
		if (f.rx || tx || v->state == RS_RX || v->channel_number != mdc_ch || v->ch.rx_hz != mdc_hz ||
		    (int32_t)(mdc_until - s->now_ms) <= 0)
			mdc_until = 0;
	}
	mdc_hold = !mdc_rx && mdc_until != 0;
#endif
#if CONFIG_DUAL_WATCH
	if (s->dual.on) {
		uint8_t o = s->dual.sel ? 0 : 1;
		const ui_dual_pane_t *pane = &s->dual.pane[o];
		label = o ? TR(WX_SIDE_B, "SIDE B") : TR(WX_SIDE_A, "SIDE A");
		lc = pane->rx ? WX_GREEN : WX_TEAL;
		line = pane->vfo ? "VFO" : pane->name;
		if (pane->rx && pane->caller[0]) {
			sub = pane->caller;
		} else {
			sbuf_t u;
			sb_init(&u, sb2, sizeof sb2);
			sb_freq(&u, pane->rx_hz);
			if (pane->detail[0]) {
				sb_str(&u, "  ");
				sb_str(&u, pane->detail);
			}
			sub = sb2;
		}
	} else
#endif
	if (f.emergency && f.rx) {
		label = TR(EMERG_STATE_EMERGENCY, "EMERGENCY");
		lc = WX_RED;
		line = f.who;
		sub = f.target;
	} else if (tx) {
		label = f.waiting ? TR(CALL_STATE_WAITING, "WAITING") : TR(WX_TRANSMITTING, "TRANSMITTING");
		lc = WX_RED;
		if (v->ch.mode == RADIO_MODE_FM) {
			// FM: no DMR ID on air; the MDC-1200 ID when the channel sends one (its own, or the radio's)
			line = v->ch.name;
#if CONFIG_MDC1200
			if (v->ch.ani_type == CODEPLUG_ANI_MDC1200 &&
			    (v->ch.ani_opts & (CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST)) != 0) {
				sbuf_t u;
				sb_init(&u, sb2, sizeof sb2);
				sb_str(&u, TR(WX_MDC_SENT, "MDC-1200 ID sent"));
				if (v->ch.ani_id != 0) {
					sb_chr(&u, ' ');
					sb_mdc_hex(&u, v->ch.ani_id);
				}
				sub = sb2;
			}
#endif
		} else {
			line = f.target[0] ? f.target : f.who;
			sub = f.target[0] ? f.who : NULL;
		}
	} else if (mdc_rx) {
#if CONFIG_MDC1200
		// An MDC-1200 ID heard in this reception: the unit's name (MDC Units) or its ID; with a name, the ID under it
		label = "MDC-1200";
		lc = WX_GREEN;
		line = f.who;
		if (v->mdc.name[0]) {
			sbuf_t u;
			sb_init(&u, sb2, sizeof sb2);
			sb_str(&u, TR(WX_UNIT, "Unit "));
			sb_mdc_hex(&u, v->mdc.source);
			sub = sb2;
		}
#endif
	} else if (mdc_hold) {
#if CONFIG_MDC1200
		label = "MDC-1200";
		lc = WX_GREEN;
		line = mdc_who;
		if (mdc_named) {
			sbuf_t u;
			sb_init(&u, sb2, sizeof sb2);
			sb_str(&u, TR(WX_UNIT, "Unit "));
			sb_mdc_hex(&u, mdc_unit);
			sub = sb2;
		}
#endif
	} else if (f.note[0]) {
		// N2UGS: an M17 call kept silent, the codec too slow, or a signal without M17 sync: the word in the warn
		// color, the caller (when one is known) and where it calls
		label = f.note;
		lc = f.note_warn ? WX_ORANGE : WX_GREEN;
		line = f.who[0] ? f.who : f.proto;
		sub = f.target;
	} else if (f.rx && f.who[0]) {
		// A digital call: the mode, who calls and the talk group (or private call) it is to
		sbuf_t u;
		sb_init(&u, lab, sizeof lab);
		sb_str(&u, TR(WX_RECEIVING, "RECEIVING"));
		if (v->ch.mode != RADIO_MODE_FM) {
			sb_str(&u, " " GLYPH_DOT " ");
			sb_str(&u, f.proto);
		}
		label = lab;
		lc = WX_GREEN;
		line = f.who;
		sub = f.target;
	} else {
		label = f.scan && f.scan_name != NULL ? TR(TOP_CHIP_SCAN, "SCAN") : TR(WX_ZONE, "ZONE");
		line = f.scan && f.scan_name != NULL ? f.scan_name : v->zone_name;
		sub = typing ? TR(FREQ_HINT_ENTRY, "OK tune  Back delete") : f.info_r[0] && f.info_l[0] ? f.info_r : NULL;
	}
	// N2UGS: a label too long for the card ("MUTED: waiting for page") in the tiny font, not off its edge
	gfx_text_bg(gfx_text_width(L->small, label) <= iw ? L->small : L->tiny, x0, by + 5, label, lc, p->card);
	if (line != NULL && line[0]) {
		gfx_text_bg(L->medium, x0, by + 5 + L->small->h + 1, ui_name_fit(L->medium, line, line, iw), p->text,
			    p->card);
	}
	if (sub != NULL && sub[0]) {
		gfx_text_bg(L->small, x0, by + bh - L->small->h - 4, ui_name_fit(L->small, sub, sub, iw), p->dim, p->card);
	}

	// The status card at the foot: the last caller (an MDC-1200 ID, a fire tone page, a DMR call); the satellites right
	int gy = h - 38;
	if (gy < by + bh + 6)
		gy = by + bh + 6;
	wx_round(cx, gy, cw, 32, 12, p->card);
	int ty = gy + (32 - L->small->h + 1) / 2;
	int rw = wx_gps(s, p, cx + cw - 10, gy, 32);
#if CONFIG_DMR_TRUNK
	// N2UGS: a trunked channel's talkgroup
	char tg_top[32], tg_line[CODEPLUG_NAME_LEN + 16];
	sbuf_t tb, lb;
	bool tg_live;
	sb_init(&tb, tg_top, sizeof tg_top);
	sb_init(&lb, tg_line, sizeof tg_line);
	if (wx_trunk_card(v, s, &tb, &lb, &tg_live)) {
		wx_two_lines(x0, gy, iw - rw - 10, tg_top, tg_line, tg_live ? WX_GREEN : p->dim, tg_live ? WX_GREEN : p->text,
			     p->card, false);
	} else
#endif
	if (f.last[0]) {
		// The last caller: a DMR or digital ID, an MDC-1200 ID, a DTMF string ("DTMF ...") or a fire tone page
		// ("TONE ...": the department). Its kind goes in the label
		const char *who = f.last;
		sb_init(&b, buf, sizeof buf);
		if (strncmp(who, "TONE ", 5) == 0) {
			sb_str(&b, TR(WX_TONE, "TONE"));
			who += 5;
		} else {
			sb_str(&b, TR(WX_LAST, "LAST"));
			if (strncmp(who, "DTMF ", 5) == 0) {
				sb_str(&b, " DTMF");
				who += 5;
			} else if (strncmp(who, "SELCALL ", 8) == 0) {
				sb_str(&b, " SELCALL");
				who += 8;
			} else if (f.last_mdc) {
				sb_str(&b, " MDC");
			}
		}
		wx_two_lines(x0, gy, iw - rw - 10, buf, who, p->dim, p->text, p->card, true);
	}
	// A fire tone page takes the status card for 15 s (any key ends it), red: the page and the department; no popup
	if (s->banner.kind == UI_BANNER_FIRE) {
		wx_round(cx, gy, cw, 32, 12, WX_RED);
		wx_two_lines(x0, gy, iw, s->banner.title, s->banner.text, WX_WHITE, WX_WHITE, WX_RED, false);
	} else if (s->toast != NULL) {
		// A message takes the status card's place for a moment, as on WaveX
		wx_round(cx, gy, cw, 32, 12, WX_BLUE);
		gfx_text_fit(L->small, s->toast, cw - 20, fit, sizeof fit);
		gfx_text_bg(L->small, cx + (cw - gfx_text_width(L->small, fit)) / 2, ty, fit, WX_WHITE, WX_BLUE);
	}
}

// --- N2UGS: WaveX's menus ---
// The status row as on Home, a large centered title, rows in a rounded card with the selection a lighter rounded
// block, and Hub as an app grid of rounded tiles. The look of the WaveX firmware's menus, drawn with this firmware's
// own code. Colors: the selection and the rules between rows, each mode
#define WX_SEL_DARK	RGB565(58, 58, 60)
#define WX_SEL_BRIGHT	RGB565(222, 222, 228)
#define WX_SEP_DARK	RGB565(44, 44, 46)
#define WX_SEP_BRIGHT	RGB565(216, 216, 220)
#define WX_GRAY		RGB565(142, 142, 147)
#define WX_STATUS_H	26	// the status row's height (wx_status)

static const wx_pal_t *wx_menu_pal(void)
{
	return ui_theme_get() == UI_THEME_LIGHT ? &wx_bright : &wx_dark;
}

bool ui_wx_menu_colors(bool bright, ui_colors_t *c)
{
	const wx_pal_t *p = bright ? &wx_bright : &wx_dark;
	c->bg = c->hint_bg = p->bg;
	c->fg = c->chnum = p->text;
	c->dim = p->dim;
	c->line = bright ? WX_SEP_BRIGHT : WX_SEP_DARK;
	c->focus = bright ? WX_SEL_BRIGHT : WX_SEL_DARK;
	c->focus_fg = p->text;
	c->idle = WX_BLUE;
	return true;
}

void ui_wx_card(int x, int y, int w, int h)
{
	wx_round(x, y, w, h, 14, wx_menu_pal()->card);
}

void ui_wx_select(int x, int y, int w, int h, color_t c)
{
	wx_round(x, y, w, h, 10, c);
}

// The title under the status row: the screen's name large and centered; a prefix with a name over it, small and dim
int ui_wx_top_h(const char *prefix, const char *name)
{
	const ui_layout_t *L = &ui_layout;
	if (prefix == NULL && name == NULL)
		return WX_STATUS_H;
	return WX_STATUS_H + L->medium->h + 4 + (prefix != NULL && name != NULL && name[0] ? L->small->h : 0);
}

int ui_wx_top(const radio_view_t *v, const ui_state_t *s, radio_state_t st, const char *prefix, const char *name)
{
	const ui_layout_t *L = &ui_layout;
	const wx_pal_t *p = wx_menu_pal();
	int w = gfx_width();
	char fit[48];
	ui_w2_facts_t fa;
	ui_w2_facts(v, s, &fa);
	gfx_fill(0, 0, w, WX_STATUS_H, p->bg);
	// The radio's state in the clock's place, in its color and its word (P5)
	const char *word = st == RS_TX ? "TX" : st == RS_RX ? "RX" : st == RS_TX_DENIED ? TR(TOP_STATE_NO_TX, "NO TX") :
			   NULL;
	wx_status(v, s, &fa, p, word, st == RS_RX ? WX_GREEN : st == RS_TX ? WX_RED : WX_ORANGE);
	if (prefix == NULL && name == NULL)
		return WX_STATUS_H;
	int y = WX_STATUS_H;
	const char *big = prefix != NULL ? prefix : name;
	const char *sub = prefix != NULL && name != NULL && name[0] ? name : NULL;
	gfx_fill(0, y, w, ui_wx_top_h(prefix, name) - y, p->bg);
	const font_t *tf = L->medium;
	gfx_text_fit(tf, big, w - 8, fit, sizeof fit);
	gfx_text(tf, (w - gfx_text_width(tf, fit)) / 2, y, fit, p->text);
	y += tf->h;
	if (sub != NULL) {
		gfx_text_fit(L->small, sub, w - 8, fit, sizeof fit);
		gfx_text(L->small, (w - gfx_text_width(L->small, fit)) / 2, y, fit, p->dim);
		y += L->small->h;
	}
	return y + 4;
}

// N2UGS: the app grid's tiles. A slate slab with a crisp light glyph, the focused tile in the one accent blue with a
// white glyph: one look for every tile, as a professional radio's menu. The glyphs are drawn once from vector shapes
// (tools/gen_hub_icons.py) and kept as 2-bit coverage, so their edges are smoothed with two in-between shades (16-color
// panels keep within their palette)
#define WX_ACCENT	RGB565(0, 112, 210)

void ui_wx_tile(uint8_t icon, int x, int y, int size, bool focus)
{
	bool bright = ui_theme_get() == UI_THEME_LIGHT;
	color_t tile = focus ? WX_ACCENT : bright ? RGB565(224, 227, 233) : RGB565(40, 44, 52);
	color_t ink = focus ? WX_WHITE : bright ? RGB565(36, 44, 58) : RGB565(232, 236, 242);
	wx_round(x, y, size, size, size / 5, tile);
	if (icon == UI_ICON_NONE || icon >= HUB_ICON_COUNT)
		return;
	wx_glyph(hub_icon_bits[icon], HUB_ICON_PX, x + (size - HUB_ICON_PX) / 2, y + (size - HUB_ICON_PX) / 2, tile, ink);
}

bool ui_w2_style_home(const radio_view_t *v, const ui_state_t *s)
{
	if (s->w2_style == UI_W2_STYLE_WAVEX) {
		uint8_t t = ui_theme_get();
		if (gfx_bpp() == 1 || gfx_width() < 200 || gfx_height() < UI_TALL_PX)
			return false;	// the cards need a tall color screen
		wx_home(v, s, t == UI_THEME_LIGHT ? &wx_bright : &wx_dark);
		if (s->banner.kind != UI_BANNER_FIRE)
			ui_draw_banner(s);	// a fire page is in the status card
		return true;
	}
	const w2_pal_t *p = style_pal(s->w2_style);
	if (p == NULL || gfx_bpp() == 1)
		return false;
	if (s->w2_style == UI_W2_STYLE_TACTICAL)
		tac_home(v, s, p, NULL);
	else
		fut_home(v, s, p, NULL);
	ui_draw_banner(s);
	return true;
}

bool ui_w2_style_emergency(const radio_view_t *v, const ui_state_t *s, uint32_t id, const char *name)
{
	const w2_pal_t *p = style_pal(s->w2_style);
	if (p == NULL || gfx_bpp() == 1)
		return false;
	char who[24];
	sbuf_t b;
	sb_init(&b, who, sizeof who);
	if (name != NULL && name[0]) {
		sb_str(&b, name);
	} else {
		sb_str(&b, "ID ");
		sb_u32(&b, id, 1);
	}
	if (s->w2_style == UI_W2_STYLE_TACTICAL)
		tac_home(v, s, p, who);
	else
		fut_home(v, s, p, who);
	// How to answer it, small at the foot (the received emergency asks for OK; Home itself shows no keys)
	if (s->toast == NULL) {
		const font_t *f = ui_layout.tiny;
		const char *h = TR(EMERG_HINT, "OK acknowledge  Back hide");
		gfx_text(f, center_x(f, h), gfx_height() - f->h - 2, h, p->dim);
	}
	return true;
}
#endif
