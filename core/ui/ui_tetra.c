// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC (changes)
// Tools > TETRA (CONFIG_TETRA, core/tetra, docs/spec/tetra.md): the system heard, the group talking in big digits, and
// the last one. OK: network or direct mode, and the groups, to mark the ones to hear. Context key: what the network says
// about itself. Digits: a frequency
#include <string.h>
#include "ui_nav.h"
#include "ui_app.h"
#include "ui_screens.h"
#include "fmt.h"
#include "gfx.h"
#include "hal_time.h"
#include "i18n.h"
#include "config.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"

#if CONFIG_TETRA
#include "tetra/tetra_rx.h"
#include "tetra/tetra_scan.h"
#include "tetra/tetra_mem.h"

static bool searching(const tetra_view_t *v)
{
	return v->scan == TETRA_SCAN_LEVELS || v->scan == TETRA_SCAN_TRYING || v->scan == TETRA_SCAN_ROUND;
}

static const char *state_word(const tetra_view_t *v)
{
	if (v->direct && searching(v))
		return TR(TETRA_STATE_SCANNING, "Scanning");
	if (v->scan == TETRA_SCAN_LEVELS || v->scan == TETRA_SCAN_TRYING)
		return TR(TETRA_STATE_SEARCHING, "Looking for a network");
	if (v->direct)
		return v->network ? TR(TETRA_STATE_IS_NETWORK, "This is a network") : TR(TETRA_STATE_LISTENING, "Listening");
	switch (v->state) {
	case TETRA_TRYING: return TR(TETRA_STATE_TRYING, "Looking for the cell");
	case TETRA_MEASURING: return TR(TETRA_STATE_MEASURING, "Measuring neighbors");
	case TETRA_LOST: return TR(TETRA_STATE_LOST, "No cell found");
	default: return TR(TETRA_STATE_NO_CALL, "No call");
	}
}

static void sb_net(sbuf_t *b, const tetra_view_t *v)	// "213/112"
{
	sb_u32(b, v->mcc, 3);
	sb_chr(b, '/');
	sb_u32(b, v->mnc, 1);
}

// How well the blocks come in, as signal bars: the level alone says nothing about a signal that fades or overlaps
static uint8_t quality_bars(uint8_t q)
{
	return q == 0xFF ? 0 : q >= 98 ? 4 : q >= 90 ? 3 : q >= 70 ? 2 : q >= 30 ? 1 : 0;
}

static void center(const font_t *f, int y, const char *s, color_t c)
{
	char t[48];

	gfx_text_fit(f, s, gfx_width(), t, sizeof t);
	gfx_text(f, (gfx_width() - gfx_text_width(f, t)) / 2, y, t, c);
}

// The biggest font the number fits in
static const font_t *big_font(const char *s)
{
	if (gfx_text_width(ui_layout.large, s) <= gfx_width())
		return ui_layout.large;
	return gfx_text_width(ui_layout.medium, s) <= gfx_width() ? ui_layout.medium : ui_layout.small;
}

static void sb_talker(sbuf_t *b, uint32_t party)
{
	if (party) {
		sb_str(b, TR(TETRA_BODY_FROM, "From "));
		sb_u32(b, party, 1);
	}
}

// A private call: "1002003 > 1002117", a side not known "?"
static void sb_pair(sbuf_t *b, uint32_t from, uint32_t to)
{
	if (from)
		sb_u32(b, from, 1);
	else
		sb_chr(b, '?');
	sb_str(b, " > ");
	sb_u32(b, to, 1);
}

static void sb_filter(sbuf_t *b, const tetra_view_t *v)
{
	if (!v->filter) {
		sb_str(b, TR(TETRA_VALUE_ALL_GROUPS, "All groups"));
		return;
	}
	sb_str(b, TR(TETRA_BODY_ONLY, "Only "));
	sb_u32(b, v->marks, 1);
	sb_str(b, v->marks == 1 ? TR(TETRA_PART_GROUP, " group") : TR(TETRA_PART_GROUPS, " groups"));
}

// The frequency being typed: "390.5____"
static char entry[UI_ENTRY_MAX + 1];
static uint8_t entry_n;

static void sb_entry(sbuf_t *b)
{
	for (unsigned i = 0; i < UI_ENTRY_MAX; i++) {
		if (i == UI_ENTRY_MHZ)
			sb_chr(b, '.');
		sb_chr(b, i < entry_n ? entry[i] : '_');
	}
}

static void sb_relay(sbuf_t *b, const tetra_view_t *v)
{
	sb_str(b, v->comm == 1 ? TR(TETRA_CHIP_REPEATER, "Rep. ") : TR(TETRA_CHIP_GATEWAY, "Gate. "));
	sb_u32(b, v->relay, 1);
}


static void draw_receiver(const char *home)
{
	const font_t *sm = ui_layout.small;
	tetra_view_t v;
	char net[24], buf[48];
	sbuf_t b;
	int w = gfx_width(), y, gap = sm->h + (gfx_height() > 64 ? 2 : 0), end = ui_layout.hint_y;
	bool ok = ui_svc_tetra_view(&v), small = gfx_height() <= 64, tall = gfx_height() >= UI_TALL_PX;

	gfx_clear(ui_col.bg);
	sb_init(&b, net, sizeof net);
	if (ok && v.direct)
		sb_str(&b, TR(TETRA_CHIP_DIRECT, "direct"));
	else if (ok && v.cell)
		sb_net(&b, &v);
	y = ui_draw_top(ui_view(), &ui_st, home ? ui_mode_name(ui_view()->ch.mode) : "TETRA", net) + 2;
	if (!ok) {
		gfx_text(sm, 0, y, TR(TETRA_WHY_NO_RECEIVER, "Not on this radio"), ui_col.warn);
		goto bottom;
	}
	// The carrier, and how well it is received
	if (!small) {
		int bw = 4 * 4 + 3, x;

		sb_init(&b, buf, sizeof buf);
		sb_freq(&b, v.hz);
		x = gfx_text(sm, 0, y, buf, ui_col.fg);
		sb_init(&b, buf, sizeof buf);
		if (v.follow)
			sb_str(&b, TR(TETRA_CHIP_CALL_CARRIER, "call"));
		else if (v.direct && v.comm && v.calls)
			sb_relay(&b, &v);
		gfx_text(sm, x + sm->w, y, buf, ui_col.dim);
		gfx_icon_bars(w - bw, y, bw, sm->h - 1, 4, quality_bars(v.quality), ui_col.rx, ui_col.line);
		if (searching(&v)) {
			sb_init(&b, buf, sizeof buf);
			sb_u32(&b, v.scan_percent, 1);
			sb_chr(&b, '%');
			if (v.scan_percent)
				gfx_text(sm, w - bw - sm->w / 2 - gfx_text_width(sm, buf), y, buf, ui_col.dim);
		} else if (v.quality != 0xFF) {
			sb_init(&b, buf, sizeof buf);
			sb_u32(&b, v.quality, 1);
			sb_chr(&b, '%');
			gfx_text(sm, w - bw - sm->w / 2 - gfx_text_width(sm, buf), y, buf,
				 v.quality >= 90 ? ui_col.fg : ui_col.warn);
		}
		y += gap + (tall ? sm->h : 1);
	}
	// Two lines at the bottom: the last call, the filter. What is between is the call's
	{
		int foot = end - (small ? 0 : 2 * gap), mid;
		const font_t *f;

		if (entry_n) {
			sb_init(&b, buf, sizeof buf);
			sb_entry(&b);
			f = gfx_text_width(ui_layout.medium, buf) <= w ? ui_layout.medium : sm;
			mid = y + (foot - y - f->h) / 2;
			center(f, mid < y ? y : mid, buf, ui_col.fg);
		} else if (v.ssi || v.enc || v.individual) {
			color_t c = v.playing ? ui_col.rx : v.enc ? ui_col.priv : ui_col.dim;

			sb_init(&b, buf, sizeof buf);
			if (v.ssi && !v.individual)
				sb_u32(&b, v.ssi, 1);
			else
				sb_str(&b, v.individual ? TR(TETRA_STATE_INDIVIDUAL, "Private call") :
					   TR(TETRA_STATE_HIDDEN, "Hidden call"));
			f = v.ssi && !v.individual ? big_font(buf) : ui_layout.medium;
			mid = y + (foot - y - f->h - gap) / 2;
			mid = mid < y ? y : mid;
			center(f, mid, buf, c);
			mid += f->h + 1;
			sb_init(&b, buf, sizeof buf);
			if (v.playing && !v.voice)	// the call would be heard: say here why it isn't
				sb_str(&b, TR(TETRA_STATE_NO_VOICE, "No sound: no tables"));
			else if (v.playing && v.individual)
				sb_pair(&b, v.party, v.ssi);
			else if (v.playing)
				sb_talker(&b, v.party);
			else if (v.enc)
				sb_str(&b, TR(TETRA_STATE_ENCRYPTED, "Encrypted: not played"));
			else if (v.held)
				sb_str(&b, TR(TETRA_STATE_HELD, "Nobody talks now"));
			else if (v.individual)
				sb_str(&b, TR(TETRA_STATE_NOT_PLAYED, "Not played"));
			else if (v.data)
				sb_str(&b, TR(TETRA_STATE_DATA, "Data: no voice"));
			else
				sb_str(&b, TR(TETRA_STATE_NOT_MARKED, "Group not marked"));
			if (mid + sm->h <= foot)
				center(sm, mid, buf, !v.playing ? ui_col.dim : v.voice ? ui_col.fg : ui_col.warn);
		} else {
			f = gfx_text_width(ui_layout.medium, state_word(&v)) <= w ? ui_layout.medium : sm;
			mid = y + (foot - y - f->h) / 2;
			mid = mid < y ? y : mid;
			center(f, mid, state_word(&v), v.state == TETRA_LOST || v.network ? ui_col.warn : ui_col.dim);
			// A small display has no lines of their own for these
			sb_init(&b, buf, sizeof buf);
			if (!v.voice)
				sb_str(&b, TR(TETRA_STATE_NO_VOICE, "No sound: no tables"));
			else if (v.direct)
				sb_freq(&b, v.hz);
			if (small && mid + f->h + 1 + sm->h <= foot)
				center(sm, mid + f->h + 1, buf, v.voice ? ui_col.dim : ui_col.warn);
		}
		if (!small) {
			gfx_hline(0, foot - 1, w, ui_col.line);
			if (v.last_ssi) {
				sb_init(&b, buf, sizeof buf);
				sb_str(&b, TR(TETRA_LABEL_LAST, "Last "));
				sb_u32(&b, v.last_ssi, 1);
				gfx_text(sm, 0, foot + 1, buf, ui_col.fg);
				sb_init(&b, buf, sizeof buf);
				sb_age_long(&b, hal_millis() - v.last_ms);
				gfx_text(sm, w - gfx_text_width(sm, buf), foot + 1, buf, ui_col.dim);
			}
			sb_init(&b, buf, sizeof buf);
			if (v.voice)
				sb_filter(&b, &v);
			else
				sb_str(&b, TR(TETRA_STATE_NO_VOICE, "No sound: no tables"));
			gfx_text(sm, 0, foot + 1 + sm->h, buf, v.filter || !v.voice ? ui_col.warn : ui_col.dim);
		}
	}
bottom:
	ui_draw_bottom(&ui_st, home ? home : entry_n ? TR(APRS_HINT_TYPING, "0-9 type  OK set  Back") :
		TR(TETRA_HINT, "OK options  # info  Back"));
	ui_draw_banner(&ui_st);
}

static void tetra_draw(void) { draw_receiver(NULL); }

void ui_tetra_home(void)
{
	const radio_view_t *view = ui_view();
	static char caption[48];
	sbuf_t b;

	entry_n = 0;
	sb_init(&b, caption, sizeof caption);
	sb_str(&b, view->vfo ? "VFO" : view->ch.name);
	sb_str(&b, view->ch.mode == RADIO_MODE_TETRA_DMO ? "  DMO  RX" : "  TMO  RX");
	draw_receiver(caption);
}

static bool tetra_key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS;
	tetra_view_t v;

	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
		if (press && ui_svc_tetra_view(&v))
			(void)ui_freq_entry_digit(entry, &entry_n, (char)('0' + (ev->action - ACT_DIGIT_0)));
		ui_dirty();
		return true;
	}
	if (entry_n && press) {
		uint32_t hz;

		ui_dirty();
		if (ev->action == ACT_BACK) {
			entry[--entry_n] = '\0';
			return true;
		}
		if (ev->action == ACT_SELECT) {
			hz = ui_freq_entry_hz(entry, entry_n);
			if (hz) {			// else the toast says why: still typing
				ui_svc_tetra_tune(hz);
				entry_n = 0;
			}
			return true;
		}
		entry_n = 0;				// another key leaves the entry
		return false;
	}
	if (press && (ev->action == ACT_NAV_UP || ev->action == ACT_NAV_DOWN) && ui_svc_tetra_view(&v) &&
	    v.scan == TETRA_SCAN_HOLD) {
		ui_svc_tetra_search_skip();	// the scan goes on
		ui_dirty();
		return true;
	}
	if (!press || (ev->action != ACT_SELECT && ev->action != ACT_CONTEXT))
		return false;
	ui_push(ev->action == ACT_SELECT ? SCR_TETRA_GROUPS : SCR_TETRA_INFO, 0);
	return true;
}

static void tetra_enter(void) { entry_n = 0; }

const ui_scr_def_t ui_tetra_screen = {
	.name = "tetra", .flags = SF_FIELD, .draw = tetra_draw, .key = tetra_key, .enter = tetra_enter,
};

// --- Why no call is heard: the image has no speech tables (docs/spec/tetra.md, "Voice") ---

static uint16_t voice_first, voice_max;

static void voice_enter(void) { voice_first = 0; }

static void voice_draw(void)
{
	voice_max = (uint16_t)ui_draw_text_page(ui_view(), &ui_st, TR(TETRA_TITLE_VOICE, "TETRA: no sound"),
		TR(TETRA_BODY_NO_TABLES, "No sound yet: the TETRA speech tables are missing. "
			"To add them, install again from the web and choose ETSI's file when it asks. "
			"The radio is fine: it still shows the calls. The tables are ETSI's, so the firmware "
			"can't bring them."), &voice_first, false);
}

static bool voice_key(const input_event_t *ev)
{
	if (ev->gesture == GESTURE_PRESS && ev->action == ACT_SELECT) {
		ui_pop();
		return true;
	}
	return text_page_key(ev, &voice_first, voice_max);
}

const ui_scr_def_t ui_tetra_voice_screen = {
	.name = "tetra-voice", .flags = SF_FIELD | SF_NO_STRIP, .draw = voice_draw, .key = voice_key, .enter = voice_enter,
};

// Tools > TETRA. Without the tables the page above comes first, every time: the radio
// seems broken to who doesn't know. The network page opens it too
void ui_tetra_open(void)
{
	tetra_view_t v;

	ui_tetra_entered();
	ui_svc_tetra_run(true);
	ui_push(SCR_TETRA, 0);
	if (ui_svc_tetra_view(&v) && !v.voice)
		ui_push(SCR_TETRA_VOICE, 0);
}

// --- The options: the mode, the filter, private calls; then the groups: marked ones, then the latest heard. Digits type one ---

enum { G_MODE, G_SEARCH, G_MEMS, G_HEAR, G_PRIVATE, G_FIRST };	// the rows above the groups

static char digits[8 + 1];
static uint8_t ndigits;

static uint16_t groups_count(void)
{
	tetra_heard_t g;
	uint16_t n = 0;

	while (n < TETRA_HEARD_MAX && ui_svc_tetra_group((uint8_t)n, &g))
		n++;
	return (uint16_t)(n + G_FIRST);
}

static void groups_item(uint16_t i, ui_item_t *it)
{
	tetra_view_t v;
	tetra_heard_t g;
	sbuf_t b;

	if (i < G_FIRST) {
		if (!ui_svc_tetra_view(&v))
			return;
		sb_init(&b, it->value, sizeof it->value);
		if (i == G_MODE) {
			str_copy(it->label, sizeof it->label, TR(TETRA_LABEL_MODE, "Mode"));
			sb_str(&b, v.direct ? "DMO" : "TMO");
			return;
		}
		if (i == G_SEARCH) {
			str_copy(it->label, sizeof it->label, v.direct ? TR(TETRA_LABEL_SCAN, "Scan") : TR(TETRA_LABEL_SEARCH, "Search"));
			if (searching(&v))
				sb_str(&b, TR(TETRA_VALUE_RUNNING, "Running"));
			else if (!v.direct && v.search)
				sb_str(&b, TR(TETRA_VALUE_AUTO, "Automatic"));
			return;
		}
		if (i == G_MEMS) {
			str_copy(it->label, sizeof it->label, TR(TETRA_TITLE_MEMS, "Memories"));
			return;
		}
		if (i == G_PRIVATE) {
			str_copy(it->label, sizeof it->label, TR(TETRA_LABEL_PRIVATE, "Private calls"));
			sb_str(&b, !v.private_calls ? TR(VALUE_OFF, "Off") : v.filter ? TR(TETRA_VALUE_OF_GROUPS, "Of my groups") :
				TR(TETRA_VALUE_ALL, "All"));
			return;
		}
		str_copy(it->label, sizeof it->label, TR(TETRA_LABEL_HEAR, "Hear"));
		sb_str(&b, v.filter ? TR(TETRA_VALUE_MARKED, "Marked") : TR(TETRA_VALUE_ALL_GROUPS, "All groups"));
		return;
	}
	if (!ui_svc_tetra_group((uint8_t)(i - G_FIRST), &g))
		return;
	sb_init(&b, it->label, sizeof it->label);
	sb_str(&b, g.mark ? "[x] " : "[ ] ");
	sb_u32(&b, g.ssi, 1);
	sb_init(&b, it->value, sizeof it->value);
	if (!g.heard)
		it->flags |= UI_ITEM_DIM;
	if (g.enc) {
		sb_str(&b, TR(TETRA_CHIP_ENCRYPTED, "Encr."));
	} else if (!g.heard) {
		sb_chr(&b, '-');
	} else {
		sb_age(&b, hal_millis() - g.ms);
	}
}

static void groups_select(uint16_t i, bool hold)
{
	tetra_view_t v;
	tetra_heard_t g;

	(void)hold;
	if (!ui_svc_tetra_view(&v))
		return;
	if (i == G_MODE) {
		ui_svc_tetra_direct(!v.direct);
	} else if (i == G_SEARCH) {
		ui_push(SCR_TETRA_SEARCH, 0);
		return;
	} else if (i == G_MEMS) {
		ui_push(SCR_TETRA_MEMS, 0);
		return;
	} else if (i == G_PRIVATE) {
		ui_svc_tetra_private(!v.private_calls);
	} else if (i == G_HEAR) {
		if (!v.filter && !v.marks)
			ui_toast(TR(TETRA_TOAST_MARK_FIRST, "Mark a group first"));
		else
			ui_svc_tetra_filter(!v.filter);
	} else if (ui_svc_tetra_group((uint8_t)(i - G_FIRST), &g)) {
		ui_svc_tetra_mark(g.ssi, !g.mark);
		// The list is in order of marks: the focus stays on the group
		for (uint8_t k = 0; k < TETRA_HEARD_MAX; k++) {
			tetra_heard_t at;

			if (!ui_svc_tetra_group(k, &at))
				break;
			if (at.ssi == g.ssi)
				ui_frame()->focus = (uint16_t)(k + G_FIRST);
		}
	}
	ui_dirty();
}

static const char *groups_body(void)
{
	static char t[32];
	sbuf_t b;

	if (!ndigits)
		return NULL;
	sb_init(&b, t, sizeof t);
	sb_str(&b, TR(TETRA_LABEL_GROUP, "Group "));
	sb_str(&b, digits);
	sb_chr(&b, '_');
	return t;
}

static bool groups_key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS;

	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
		if (press && ndigits < 8) {
			digits[ndigits++] = (char)('0' + (ev->action - ACT_DIGIT_0));
			digits[ndigits] = '\0';
			ui_dirty();
		}
		return true;
	}
	if (!ndigits || !press)
		return false;
	if (ev->action == ACT_BACK) {
		digits[--ndigits] = '\0';
	} else if (ev->action == ACT_SELECT) {
		uint32_t ssi = 0;

		for (uint8_t k = 0; k < ndigits; k++)
			ssi = ssi * 10u + (uint32_t)(digits[k] - '0');
		if (ssi == 0 || ssi > 0xFFFFFFu)
			ui_toast(TR(TETRA_TOAST_RANGE, "1 to 16777215"));
		else if (!ui_svc_tetra_mark(ssi, true))
			ui_toast(TR(TETRA_TOAST_FULL, "The list is full"));
		else
			ndigits = 0;
		digits[ndigits] = '\0';
	} else {
		ndigits = 0;		// another key leaves the entry
		ui_dirty();
		return false;
	}
	ui_dirty();
	return true;
}

static void groups_enter(void) { ndigits = 0; }

const ui_scr_def_t ui_tetra_groups_screen = {
	.name = "tetra-groups", .flags = SF_LIST | SF_FIELD, .prefix = TRN(TETRA_TITLE_GROUPS, "TETRA options"),
	.hint = TRN(TETRA_HINT_GROUPS, "OK mark  0-9 add  Back"),
	.count = groups_count, .item = groups_item, .select = groups_select, .key = groups_key, .body = groups_body,
	.enter = groups_enter,
};

// --- Memories: a network or a direct mode channel, its groups and its name, in the codeplug (tetra_mem.h) ---

#define MEM_KEY(slot)	(CODEPLUG_KEY_TETRA + (slot))

static struct {
	char name[TETRA_MEM_NAME + 1];
	uint32_t hz;			// 0: free
	bool direct;
} mems[TETRA_MEMS];			// what the list and the scan need; the rest is read when used
static tetra_mem_t edit;		// the one being read, named or written
static uint8_t edit_slot;

static bool mem_read(uint8_t slot)
{
	uint8_t rec[TETRA_MEM_REC];
	int n = codeplug_kv_get(MEM_KEY(slot), rec, sizeof rec);

	return n > 0 && n <= (int)sizeof rec && tetra_mem_decode(rec, n, &edit);
}

static void mem_note(uint8_t slot, bool used)
{
	memset(&mems[slot], 0, sizeof mems[slot]);
	if (used) {
		memcpy(mems[slot].name, edit.name, sizeof mems[slot].name);
		mems[slot].hz = edit.hz;
		mems[slot].direct = edit.direct;
	}
}

static void mems_load(void)
{
	for (uint8_t i = 0; i < TETRA_MEMS; i++)
		mem_note(i, mem_read(i));
}

static uint8_t job_rec[TETRA_MEM_REC], job_len;	// 0: remove the key
static uint16_t job_key;

static void store_job(void *ctx)
{
	(void)ctx;
	const codeplug_kv_op_t op = { job_key, job_len ? job_len : CODEPLUG_KV_REMOVE, job_rec };
	(void)codeplug_kv_write(&op, 1);
}

static bool mem_store(uint8_t slot, bool used)
{
	if (codeplug_foreign()) {
		ui_toast(TR(OOK_WHY_FOREIGN, "Another firmware's codeplug: not saved"));
		return false;
	}
	if (!storage_job_busy()) {
		job_key = MEM_KEY(slot);
		job_len = used ? tetra_mem_encode(&edit, job_rec) : 0u;
		if (storage_job_post(store_job, NULL)) {
			mem_note(slot, used);
			return true;
		}
	}
	ui_toast(TR(OOK_WHY_BUSY, "Busy saving: try again"));
	return false;
}

static void mem_named(void)
{
	edit.name[TETRA_MEM_NAME] = '\0';
	if (mem_store(edit_slot, true))
		ui_toast(TR(TOAST_SAVED, "Saved"));
	ui_dirty();
}

// What it listens to now into a slot, under a name; a network's is there to keep or change
static void mem_new(uint8_t slot)
{
	tetra_view_t v;
	sbuf_t b;

	if (!ui_svc_tetra_now(&edit) || !ui_svc_tetra_view(&v))
		return;
	sb_init(&b, edit.name, sizeof edit.name);
	if (v.cell && !v.direct)
		sb_net(&b, &v);
	else
		sb_freq(&b, edit.hz);
	edit_slot = slot;
	ui_menu_text_open(edit.name, TETRA_MEM_NAME, mem_named);
}

static uint16_t mems_count(void) { return TETRA_MEMS; }

static void mems_item(uint16_t i, ui_item_t *it)
{
	sbuf_t b;

	if (i >= TETRA_MEMS)
		return;
	it->num = i < 10u ? (char)('0' + (i + 1u) % 10u) : 0;
	if (!mems[i].hz) {
		str_copy(it->label, sizeof it->label, TR(OOK_ROW_EMPTY, "(empty)"));
		it->flags |= UI_ITEM_DIM;
		return;
	}
	str_copy(it->label, sizeof it->label, mems[i].name[0] ? mems[i].name : "-");
	sb_init(&b, it->value, sizeof it->value);
	if (mems[i].direct)
		sb_str(&b, "DMO ");
	sb_freq(&b, mems[i].hz);
}

static void mems_select(uint16_t i, bool hold)
{
	if (i >= TETRA_MEMS)
		return;
	if (!mems[i].hz) {
		mem_new((uint8_t)i);
	} else if (hold) {
		ui_push(SCR_TETRA_MEM, i);
	} else if (mem_read((uint8_t)i)) {
		ui_svc_tetra_recall(&edit);
		ui_pop();
		ui_pop();			// to the receiver
	}
}

static void mems_context(uint16_t i)
{
	if (i < TETRA_MEMS && mems[i].hz)
		ui_push(SCR_TETRA_MEM, i);
}

const ui_scr_def_t ui_tetra_mems_screen = {
	.name = "tetra-mems", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(TETRA_TITLE_MEMS, "Memories"),
	.hint = TRN(TETRA_HINT_MEMS, "OK use or save  # edit"),
	.count = mems_count, .item = mems_item, .select = mems_select, .context = mems_context, .enter = mems_load,
};

enum { M_RENAME, M_REPLACE, M_DELETE, M_ROWS };

static uint16_t mem_count(void) { return M_ROWS; }

static void mem_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t rows[M_ROWS] = { TRN(LABEL_NAME, "Name"),
		TRN(TETRA_ROW_REPLACE, "Save what is on now"), TRN(OOK_ROW_DELETE, "Delete") };

	if (i >= M_ROWS)
		return;
	it->num = (char)('1' + i);
	str_copy(it->label, sizeof it->label, tr(rows[i]));
	if (i == M_RENAME)
		str_copy(it->value, sizeof it->value, mems[ui_frame()->arg % TETRA_MEMS].name);
}

static void mem_select(uint16_t i, bool hold)
{
	uint8_t slot = (uint8_t)(ui_frame()->arg % TETRA_MEMS);

	(void)hold;
	if (i == M_RENAME && mem_read(slot)) {
		edit_slot = slot;
		ui_menu_text_open(edit.name, TETRA_MEM_NAME, mem_named);
	} else if (i == M_REPLACE) {
		char name[TETRA_MEM_NAME + 1];

		memcpy(name, mems[slot].name, sizeof name);
		if (!ui_svc_tetra_now(&edit))
			return;
		memcpy(edit.name, name, sizeof name);
		edit_slot = slot;
		mem_named();
		ui_pop();
	} else if (i == M_DELETE && mem_store(slot, false)) {
		ui_toast(TR(OOK_TOAST_DELETED, "Deleted"));
		ui_pop();
	}
}

const ui_scr_def_t ui_tetra_mem_screen = {
	.name = "tetra-mem", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(TETRA_TITLE_MEM, "Memory"),
	.hint = TRN(OOK_HINT_EDIT, "OK change  Back"),
	.count = mem_count, .item = mem_item, .select = mem_select,
};

// --- Searches: a network to stay on, or the list of them; direct mode: the memories or the band, round and round ---

enum { S_GO, S_AUTO, S_VFO, S_BAND, S_LIST, S_CELLS };		// network; then a row a cell found
enum { S_MEMS = 10, S_BAND_SCAN, S_DIRECT_BAND };	// direct mode

static const uint8_t net_rows[] = { S_GO, S_AUTO, S_VFO, S_BAND, S_LIST }, scan_rows[] = { S_MEMS, S_BAND_SCAN, S_DIRECT_BAND };

static uint8_t direct_mems(uint32_t hz[TETRA_MEMS])
{
	uint8_t n = 0;

	for (uint8_t i = 0; i < TETRA_MEMS; i++)
		if (mems[i].hz && mems[i].direct)
			hz[n++] = mems[i].hz;
	return n;
}

static uint16_t search_count(void)
{
	tetra_view_t v;
	tetra_scan_cell_t c;
	uint16_t n = 0;

	if (!ui_svc_tetra_view(&v))
		return 0;
	if (v.direct)
		return sizeof scan_rows;
	while (ui_svc_tetra_cell((uint8_t)n, &c))
		n++;
	return (uint16_t)(n + sizeof net_rows);
}

static void search_item(uint16_t i, ui_item_t *it)
{
	uint32_t hz[TETRA_MEMS];
	tetra_view_t v;
	tetra_scan_cell_t c;
	sbuf_t b;

	if (!ui_svc_tetra_view(&v))
		return;
	it->num = i < 9u ? (char)('1' + i) : 0;
	sb_init(&b, it->value, sizeof it->value);
	if (!v.direct && i >= sizeof net_rows) {
		if (!ui_svc_tetra_cell((uint8_t)(i - sizeof net_rows), &c))
			return;
		v.mcc = c.mcc;
		v.mnc = c.mnc;
		sb_i32(&b, c.dbm);
		sb_init(&b, it->label, sizeof it->label);
		sb_net(&b, &v);
		sb_chr(&b, ' ');
		sb_freq(&b, c.hz);
		return;
	}
	if (i >= (v.direct ? sizeof scan_rows : sizeof net_rows))
		return;
	switch (v.direct ? scan_rows[i] : net_rows[i]) {
	case S_GO: str_copy(it->label, sizeof it->label, TR(TETRA_ROW_SEARCH, "Search now")); break;
	case S_AUTO:
		str_copy(it->label, sizeof it->label, TR(TETRA_VALUE_AUTO, "Automatic"));
		sb_str(&b, v.search ? TR(VALUE_ON, "On") : TR(VALUE_OFF, "Off"));
		break;
	case S_VFO:
		str_copy(it->label, sizeof it->label, TR(TETRA_ROW_FROM_VFO, "From the VFO"));
		sb_str(&b, v.vfo_last ? TR(TETRA_VALUE_LAST_CELL, "Last cell") : TR(TETRA_VALUE_VFO_FREQ, "VFO freq."));
		break;
	case S_LIST:
		str_copy(it->label, sizeof it->label, TR(TETRA_ROW_CELLS, "List the networks"));
		if (v.listing) {
			sb_u32(&b, v.scan_percent, 1);
			sb_chr(&b, '%');
		} else if (v.scan == TETRA_SCAN_DONE && i + 1u == search_count()) {
			sb_str(&b, TR(TETRA_VALUE_NONE, "None"));
		}
		break;
	case S_MEMS:
		str_copy(it->label, sizeof it->label, TR(TETRA_ROW_SCAN_MEMS, "Scan memories"));
		sb_u32(&b, direct_mems(hz), 1);
		break;
	case S_BAND_SCAN: str_copy(it->label, sizeof it->label, TR(TETRA_ROW_SCAN_BAND, "Scan the band")); break;
	default:
		str_copy(it->label, sizeof it->label, TR(TETRA_LABEL_BAND, "Band"));
		if (!ui_svc_tetra_band(v.band)) {
			sb_chr(&b, '-');
			break;
		}
		sb_u32(&b, tetra_bands[v.band].lo_hz / 1000000u, 1);
		sb_chr(&b, '-');
		sb_u32(&b, tetra_bands[v.band].hi_hz / 1000000u, 1);
		break;
	}
}

static void to_receiver(bool ok)
{
	if (!ok) {
		ui_toast(TR(TETRA_TOAST_NO_SEARCH, "Nothing to search"));
		return;
	}
	ui_pop();
	ui_pop();
}

static void search_select(uint16_t i, bool hold)
{
	uint32_t hz[TETRA_MEMS];
	tetra_view_t v;
	tetra_scan_cell_t c;
	uint8_t n;

	(void)hold;
	if (!ui_svc_tetra_view(&v))
		return;
	ui_dirty();
	if (!v.direct && i >= sizeof net_rows) {
		if (ui_svc_tetra_cell((uint8_t)(i - sizeof net_rows), &c)) {
			ui_svc_tetra_tune(c.hz);
			to_receiver(true);
		}
		return;
	}
	if (i >= (v.direct ? sizeof scan_rows : sizeof net_rows))
		return;
	switch (v.direct ? scan_rows[i] : net_rows[i]) {
	case S_GO: case S_BAND_SCAN: to_receiver(ui_svc_tetra_search(NULL, 0)); break;
	case S_AUTO: ui_svc_tetra_search_auto(!v.search); break;
	case S_VFO: ui_svc_tetra_vfo_last(!v.vfo_last); break;
	case S_LIST:
		if (v.listing)
			ui_svc_tetra_search_stop();
		else
			ui_svc_tetra_cells();
		break;
	case S_MEMS:
		n = direct_mems(hz);
		if (n)
			to_receiver(ui_svc_tetra_search(hz, n));
		else
			ui_toast(TR(TETRA_TOAST_NO_MEMS, "No direct mode memories"));
		break;
	default:
		for (n = 1; n <= TETRA_BANDS; n++)
			if (ui_svc_tetra_band((uint8_t)((v.band + n) % TETRA_BANDS))) {
				ui_svc_tetra_band_set((uint8_t)((v.band + n) % TETRA_BANDS));
				break;
			}
		break;
	}
}

static const char *search_title(void)
{
	tetra_view_t v;

	return ui_svc_tetra_view(&v) && v.direct ? TR(TETRA_LABEL_SCAN, "Scan") : TR(TETRA_LABEL_SEARCH, "Search");
}

// Leaving with the list done or half done: the receiver back to work
static void search_leave(void)
{
	tetra_view_t v;

	if (ui_svc_tetra_view(&v) && v.scan == TETRA_SCAN_DONE)
		ui_svc_tetra_search_stop();
}

const ui_scr_def_t ui_tetra_search_screen = {
	.name = "tetra-search", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(TETRA_TITLE, "TETRA"), .title = search_title,
	.hint = TRN(TETRA_HINT_SEARCH, "OK select  Back"),
	.count = search_count, .item = search_item, .select = search_select, .enter = mems_load, .leave = search_leave,
};

// --- What the network says about itself ---

enum { I_VOICE, I_NET, I_CC, I_LA, I_CARRIER, I_MAIN, I_LEVEL, I_QUALITY, I_OFFSET, I_AIR_ENC, I_NB, I_RELAY };

// Direct mode has no cell: the rows it shows
static const uint8_t direct_rows[] = { I_VOICE, I_RELAY, I_NET, I_CARRIER, I_LEVEL, I_QUALITY, I_OFFSET };

static uint16_t info_count(void)
{
	tetra_view_t v;

	return !ui_svc_tetra_view(&v) ? 0 : v.direct ? sizeof direct_rows : (uint16_t)(I_NB + v.nb_n);
}

static void info_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[I_NB] = {
		TRN(TETRA_LABEL_VOICE, "Voice"),
		TRN(TETRA_LABEL_NETWORK, "Network"), TRN(CHAN_LABEL_COLOR_CODE, "Color code"), TRN(TETRA_LABEL_AREA, "Area"),
		TRN(TETRA_LABEL_CARRIER, "Carrier"), TRN(TETRA_LABEL_MAIN, "Main"), TRN(TETRA_LABEL_LEVEL, "Level"),
		TRN(TETRA_LABEL_QUALITY, "Quality"), TRN(TETRA_LABEL_OFFSET, "Offset"), TRN(TETRA_LABEL_AIR_ENC, "Encryption") };
	tetra_view_t v;
	sbuf_t b;

	if (!ui_svc_tetra_view(&v) || i >= (v.direct ? (int)sizeof direct_rows : I_NB + v.nb_n))
		return;
	sb_init(&b, it->value, sizeof it->value);
	if (v.direct)
		i = direct_rows[i];
	if (v.direct && i == I_RELAY) {
		str_copy(it->label, sizeof it->label, TR(TETRA_LABEL_RELAY, "Through"));
		if (v.comm)
			sb_relay(&b, &v);
		else
			sb_chr(&b, '-');
		return;
	}
	if (i >= I_NB) {
		sbuf_t l;

		i = (uint16_t)(i - I_NB);
		sb_init(&l, it->label, sizeof it->label);
		sb_str(&l, TR(TETRA_LABEL_NEIGHBOR, "Neighbor "));
		sb_u32(&l, (uint32_t)i + 1u, 1);
		sb_freq(&b, v.nb_hz[i]);
		return;
	}
	str_copy(it->label, sizeof it->label, tr(names[i]));
	if (((i == I_NET || i == I_CC) && !v.cell) || ((i == I_LA || i == I_MAIN || i == I_AIR_ENC) && !v.sysinfo) ||
	    (i == I_QUALITY && v.quality == 0xFF)) {
		sb_chr(&b, '-');
		return;
	}
	switch (i) {
	case I_VOICE:
		sb_str(&b, v.voice ? TR(TETRA_VALUE_VOICE_READY, "Ready") : TR(TETRA_VALUE_NO_TABLES, "No tables"));
		break;
	case I_NET: sb_net(&b, &v); break;
	case I_CC: sb_u32(&b, v.cc, 1); break;
	case I_LA: sb_u32(&b, v.la, 1); break;
	case I_CARRIER: sb_freq(&b, v.hz); break;
	case I_MAIN: sb_freq(&b, v.main_hz); break;
	case I_LEVEL: sb_i32(&b, v.rssi_dbm); sb_str(&b, " dBm"); break;
	case I_QUALITY: sb_u32(&b, v.quality, 1); sb_chr(&b, '%'); break;
	case I_OFFSET: sb_i32(&b, v.off_hz); sb_str(&b, " Hz"); break;
	default: sb_str(&b, v.air_enc ? TR(TETRA_VALUE_OFFERED, "Offered") : TR(TETRA_VALUE_NONE, "None")); break;
	}
}

static void info_select(uint16_t i, bool hold)
{
	tetra_view_t v;

	(void)hold;
	if (i == I_VOICE && ui_svc_tetra_view(&v) && !v.voice)
		ui_push(SCR_TETRA_VOICE, 0);
}

const ui_scr_def_t ui_tetra_info_screen = {
	.name = "tetra-info", .flags = SF_LIST | SF_FIELD, .prefix = TRN(TETRA_TITLE_INFO, "TETRA info"),
	.hint = TRN(GPS_HINT, "Up Down page  Back"), .empty = TRN(TETRA_WHY_NO_RECEIVER, "Not on this radio"),
	.count = info_count, .item = info_item, .select = info_select,
};

#endif
