// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Five-tone selective calling (N2UGS, docs/spec/selcall.md): type an ID and call it on a SelCall channel, and the radio's
// own ID, tone length and lead-in. Reached from the Quick menu (key 9 on a SelCall channel) and Settings > My radio.
#include "config.h"
#if CONFIG_SELCALL
#include <string.h>
#include "ui_nav.h"
#include "ui_screens.h"
#include "ui_svc.h"
#include "fmt.h"
#include "i18n.h"
#include "radio/radio.h"
#include "dtmf/ccir.h"
#include "input/input.h"

enum { SC_CALL, SC_HEARD, SC_MY_ID, SC_TONE, SC_LEAD, SC_COUNT };

static char call_id[CCIR_ID_LEN + 1];	// the ID last called, kept until the radio restarts
static char typed[CCIR_ID_LEN + 1];
static uint8_t typed_n;
static uint8_t edit;			// the row being typed on, SC_COUNT none
static ccir_cfg_t cfg;

static void sc_enter(void)
{
	edit = SC_COUNT;
	typed_n = 0;
	ui_svc_selcall_get(&cfg);
}

static uint16_t sc_count(void) { return SC_COUNT; }

static void sc_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t labels[SC_COUNT] = { TRN(SELCALL_ROW_CALL, "Call"), TRN(SELCALL_ROW_LAST_HEARD, "Last heard"),
		TRN(SELCALL_ROW_MY_ID, "My SelCall ID"), TRN(SELCALL_ROW_TONE, "Tone length"),
		TRN(SELCALL_ROW_LEAD_IN, "Lead-in") };
	const radio_view_t *v = ui_view();
	sbuf_t b;
	if (i >= SC_COUNT)
		return;
	str_copy(it->label, sizeof it->label, tr(labels[i]));
	sb_init(&b, it->value, sizeof it->value);
	if (edit == i) {
		typed[typed_n] = '\0';
		sb_str(&b, typed);
		sb_chr(&b, '_');
		it->flags |= UI_ITEM_EDIT;
		return;
	}
	switch (i) {
	case SC_CALL:
		sb_str(&b, call_id[0] != '\0' ? call_id : TR(VALUE_NONE, "None"));
		if (!v->ch.sel_ccir)
			it->flags |= UI_ITEM_DIM;	// a SelCall channel sends it
		break;
	case SC_HEARD:
		if (v->ch.sel_ccir && v->dtmf_rx.last_ms != 0 && v->dtmf_rx.text[0] != '\0')
			sb_str(&b, v->dtmf_rx.name[0] != '\0' ? v->dtmf_rx.name : v->dtmf_rx.text);
		else
			sb_str(&b, TR(VALUE_NONE, "None"));
		it->flags |= UI_ITEM_DIM;
		break;
	case SC_MY_ID:
		sb_str(&b, cfg.id[0] != '\0' ? cfg.id : TR(VALUE_NOT_SET, "Not set"));
		break;
	case SC_TONE:
		sb_u32(&b, cfg.tone_ms, 1);
		sb_str(&b, " ms");
		break;
	default:
		sb_u32(&b, cfg.lead_ms, 1);
		sb_str(&b, " ms");
		break;
	}
}

static void save(const ccir_cfg_t *next)
{
	if (ui_svc_selcall_set(next))
		cfg = *next;
	else
		ui_toast(TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
}

static void type_on(uint8_t row)
{
	edit = row;
	typed_n = 0;
}

static void call(void)
{
	const radio_view_t *v = ui_view();
	if (!v->ch.sel_ccir)
		ui_toast(TR(SELCALL_WHY_CHANNEL, "Pick a SelCall channel first"));
	else if (v->scan != 0)
		ui_toast(TR(SELCALL_WHY_SCAN, "Stop the scan first"));
	else if (!ui_svc_selcall_call(call_id, v->ch.rx_hz))
		ui_toast(TR(DENY_WHY_RADIO_REFUSED, "Radio refused to send"));
}

static void sc_select(uint16_t i, bool hold)
{
	static const uint8_t tones[] = { 40, 70, 100 };
	static const uint16_t leads[] = { 500, 1000, 2000, 3000, 4000 };
	ccir_cfg_t next = cfg;
	(void)hold;
	switch (i) {
	case SC_CALL:
		if (edit != SC_CALL) {
			if (call_id[0] != '\0')
				call();
			else
				type_on(SC_CALL);
			break;
		}
		if (typed_n == 0) {
			ui_toast(TR(SELCALL_ENTER_ID, "Type 5 digits"));
			break;
		}
		if (typed_n < CCIR_ID_LEN) {
			// Fewer digits: the group they start. Shown first, the next OK calls it
			while (typed_n < CCIR_ID_LEN)
				typed[typed_n++] = 'A';
			ui_toast(TR(SELCALL_GROUP_CONFIRM, "Group call: OK sends it"));
			break;
		}
		typed[typed_n] = '\0';
		memcpy(call_id, typed, sizeof call_id);
		edit = SC_COUNT;
		call();
		break;
	case SC_MY_ID:
		if (edit != SC_MY_ID) {
			type_on(SC_MY_ID);
			break;
		}
		if (typed_n != 0 && typed_n != CCIR_ID_LEN) {
			ui_toast(TR(SELCALL_ENTER_ID, "Type 5 digits"));
			break;
		}
		edit = SC_COUNT;
		if (typed_n == 0)
			break;		// nothing typed: unchanged
		typed[typed_n] = '\0';
		memcpy(next.id, typed, sizeof next.id);
		save(&next);
		break;
	case SC_TONE:
		next.tone_ms = tones[0];
		for (unsigned k = 0; k + 1 < sizeof tones; k++) {
			if (cfg.tone_ms >= tones[k] && cfg.tone_ms < tones[k + 1])
				next.tone_ms = tones[k + 1];
		}
		save(&next);
		break;
	case SC_LEAD:
		next.lead_ms = leads[0];
		for (unsigned k = 0; k < sizeof leads / sizeof leads[0]; k++) {
			if (leads[k] > cfg.lead_ms) {
				next.lead_ms = leads[k];
				break;
			}
		}
		save(&next);
		break;
	default:
		break;
	}
}

// Digits type on Call and My SelCall ID; Back deletes one (none left: stops typing)
static bool sc_key(const input_event_t *ev)
{
	uint16_t row = ui_frame()->focus;
	bool press = ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_LONG;
	if (press && ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && (row == SC_CALL || row == SC_MY_ID)) {
		if (edit != row || (typed_n != 0 && typed[typed_n - 1] == 'A'))
			type_on((uint8_t)row);
		if (typed_n < CCIR_ID_LEN)
			typed[typed_n++] = (char)('0' + (ev->action - ACT_DIGIT_0));
		ui_dirty();
		return true;
	}
	if (edit == SC_COUNT)
		return false;
	if (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS) {
		if (typed_n != 0)
			typed_n--;
		else
			edit = SC_COUNT;
		ui_dirty();
		return true;
	}
	if (ev->action == ACT_NAV_UP || ev->action == ACT_NAV_DOWN || ev->action == ACT_ENC_STEP)
		edit = SC_COUNT;	// another row: what was typed is dropped
	return false;
}

const ui_scr_def_t ui_selcall_screen = {
	.name = "selcall", .flags = SF_LIST | SF_FIELD, .prefix = TRX(SELCALL_TITLE, "SelCall"),
	.hint = TRN(HINT_TYPE_OK_CALL_BACK, "0-9 type  OK call/set  Back"), .count = sc_count, .item = sc_item,
	.enter = sc_enter, .select = sc_select, .key = sc_key,
};
#endif
