// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC (github.com/donttellmeimcute, the nxdn-p25 fork, integration/current/ysf-wiresx.patch)
// Copyright (c) 2026 N2UGS
// WIRES-X room control on a YSF channel (docs/spec/ysf.md, "WIRES-X"): find the node, connect to a room by its 5-digit
// ID or from the favorite rooms the CPS wrote (codeplug settings key CODEPLUG_KEY_FORK_WX_ROOMS), disconnect, and the
// node's answer. Each command is one short transmission (radio_req_ysf_wx); the node answers within about 5 s, waited for 8 s.
// Reached from the Quick menu's WX tile (key 9 on a YSF channel) and the WIRES-X key function.
#include "config.h"
#if CONFIG_YSF
#include <string.h>
#include "ui_nav.h"
#include "ui_screens.h"
#include "ui_svc.h"
#include "fmt.h"
#include "i18n.h"
#include "radio/radio.h"
#include "codeplug/codeplug_kv.h"
#include "input/input.h"

// The favorite rooms: the CPS's record, read when the screen opens. Version 1: u8 1, u8 count, then per room a u24
// room ID (little endian, 1..99999), u8 name length (0..16) and the name (Latin-1, no terminator)
#define WX_FAV_MAX	16
#define WX_FAV_NAME	16

static struct {
	uint32_t room;
	char name[WX_FAV_NAME + 1];
} favs[WX_FAV_MAX];
static uint8_t fav_count;

static void favs_load(void)
{
	uint8_t buf[2 + WX_FAV_MAX * (4 + WX_FAV_NAME)];
	int n = codeplug_kv_get(CODEPLUG_KEY_FORK_WX_ROOMS, buf, sizeof(buf));

	fav_count = 0;
	if (n < 2 || buf[0] != 1)
		return;
	unsigned at = 2;
	for (unsigned i = 0; i < buf[1] && fav_count < WX_FAV_MAX && at + 4 <= (unsigned)n; i++) {
		uint32_t room = buf[at] | (uint32_t)buf[at + 1] << 8 | (uint32_t)buf[at + 2] << 16;
		unsigned len = buf[at + 3];
		if (len > WX_FAV_NAME || at + 4 + len > (unsigned)n)
			return;
		if (room >= 1 && room <= YSF_WX_ID_MAX) {
			favs[fav_count].room = room;
			for (unsigned k = 0; k < len; k++) {
				uint8_t c = buf[at + 4 + k];
				favs[fav_count].name[k] = c >= ' ' && c <= '~' ? (char)c : '?';
			}
			favs[fav_count].name[len] = '\0';
			fav_count++;
		}
		at += 4 + len;
	}
}

// Rows: Find node, Connect by ID, the favorites, Disconnect, then the answer (status, node, room)
enum { WX_FIND, WX_LINK };
static uint16_t row_unlink(void) { return (uint16_t)(2 + fav_count); }
static uint16_t row_status(void) { return (uint16_t)(3 + fav_count); }
static uint16_t row_node(void) { return (uint16_t)(4 + fav_count); }
static uint16_t row_room(void) { return (uint16_t)(5 + fav_count); }

static uint32_t wx_id;
static uint8_t wx_digits;
static bool wx_edit;

static void wx_enter(void)
{
	wx_edit = false;
	wx_digits = 0;
	wx_id = 0;
	favs_load();
}

static uint16_t wx_count(void) { return (uint16_t)(6 + fav_count); }

static bool is_fav(uint16_t i) { return i >= 2 && i < 2u + fav_count; }

static void wx_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t statuses[] = {
		[RADIO_WX_IDLE] = TRN(YSF_WX_READY, "Ready"),
		[RADIO_WX_WAITING] = TRN(YSF_WX_WAITING, "Waiting for node"),
		[RADIO_WX_LINKED] = TRN(YSF_WX_LINKED, "Connected"),
		[RADIO_WX_UNLINKED] = TRN(YSF_WX_UNLINKED, "Disconnected"),
		[RADIO_WX_BUSY] = TRN(YSF_WX_BUSY, "Node busy"),
		[RADIO_WX_OFFLINE] = TRN(YSF_WX_OFFLINE, "Unavailable"),
		[RADIO_WX_TIMEOUT] = TRN(YSF_WX_NO_REPLY, "No reply"),
		[RADIO_WX_REFUSED] = TRN(YSF_WX_REFUSED, "TX refused"),
		[RADIO_WX_GARBLED] = TRN(YSF_WX_GARBLED, "Heard, not read"),
	};
	uint8_t state = ui_view()->ysf.wx_state;
	sbuf_t b;

	sb_init(&b, it->value, sizeof(it->value));
	if (i == WX_FIND) {
		str_copy(it->label, sizeof(it->label), TR(YSF_WX_FIND, "Find node"));
	} else if (i == WX_LINK) {
		str_copy(it->label, sizeof(it->label), TR(YSF_WX_CONNECT, "Connect by ID"));
		if (wx_edit || wx_digits) {
			if (wx_digits)
				sb_u32(&b, wx_id, wx_digits);
			if (wx_edit)
				sb_chr(&b, '_');
		}
		if (wx_edit)
			it->flags |= UI_ITEM_EDIT;
	} else if (is_fav(i)) {
		// a favorite: its name, its ID as the value (the name alone when there is no room for both)
		const char *name = favs[i - 2].name;
		sbuf_t l;
		sb_init(&l, it->label, sizeof(it->label));
		if (name[0])
			sb_str(&l, name);
		else
			sb_u32(&l, favs[i - 2].room, 5);
		sb_u32(&b, favs[i - 2].room, 5);
	} else if (i == row_unlink()) {
		str_copy(it->label, sizeof(it->label), TR(YSF_WX_DISCONNECT, "Disconnect"));
	} else if (i == row_status()) {
		str_copy(it->label, sizeof(it->label), TR(YSF_WX_STATUS, "Status"));
		sb_str(&b, tr(statuses[state < sizeof(statuses) / sizeof(statuses[0]) ? state : RADIO_WX_IDLE]));
	} else if (i == row_node() || i == row_room()) {
		bool node = i == row_node();
		str_copy(it->label, sizeof(it->label), node ? TR(YSF_WX_NODE, "Node") : TR(YSF_WX_ROOM, "Room"));
		if (node || state == RADIO_WX_LINKED) {
			radio_ysf_wx_view_t info;
			ui_svc_ysf_wx_info(&info);
			if (!node || info.node[0]) {
				sb_u32(&b, node ? info.node_id : info.room, 5);
				sb_chr(&b, ' ');
				sb_str(&b, node ? info.node : info.name);
			}
		}
	}
	if (i >= row_status() || state == RADIO_WX_WAITING)
		it->flags |= UI_ITEM_DIM;
}

static void send(uint8_t command, uint32_t room)
{
	if (!ui_svc_ysf_wx(command, room, ui_view()->ch.rx_hz))
		ui_toast(TR(YSF_WX_REFUSED, "TX refused"));
}

static void wx_select(uint16_t i, bool hold)
{
	if (hold || i >= row_status() || ui_view()->ysf.wx_state == RADIO_WX_WAITING)
		return;
	if (i == WX_LINK) {
		if (!wx_edit) {
			wx_id = 0;
			wx_digits = 0;
			wx_edit = true;
			return;
		}
		if (wx_digits != 5) {
			ui_toast(TR(YSF_WX_ENTER_ID, "Enter a 5-digit ID"));
			return;
		}
		wx_edit = false;
		send(YSF_WX_LINK, wx_id);
	} else if (is_fav(i)) {
		send(YSF_WX_LINK, favs[i - 2].room);
	} else {
		send(i == WX_FIND ? YSF_WX_DX : YSF_WX_UNLINK, 0);
	}
}

// Typing the room ID: digits while Connect by ID is being edited, Back deletes one (none left: stops editing)
static bool wx_key(const input_event_t *ev)
{
	if (!wx_edit || ui_frame()->focus != WX_LINK)
		return false;
	if (ev->action == ACT_NAV_UP || ev->action == ACT_NAV_DOWN || ev->action == ACT_ENC_STEP)
		return true;
	if (ev->gesture != GESTURE_PRESS)
		return false;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
		if (wx_digits < 5) {
			wx_id = wx_id * 10u + (uint32_t)(ev->action - ACT_DIGIT_0);
			wx_digits++;
		}
		return true;
	}
	if (ev->action == ACT_BACK) {
		if (wx_digits) {
			wx_id /= 10u;
			wx_digits--;
		} else {
			wx_edit = false;
		}
		return true;
	}
	return false;
}

const ui_scr_def_t ui_wiresx_screen = {
	.name = "wiresx", .flags = SF_LIST | SF_FIELD, .prefix = TRX(YSF_WX_TITLE, "WIRES-X"),
	.hint = TRN(HINT_BACK, "Back"), .count = wx_count, .item = wx_item,
	.enter = wx_enter, .select = wx_select, .key = wx_key,
};

// Open it from the Tools list, the Quick menu or a key: only where WIRES-X can work (a YSF channel the radio both
// receives and transmits on, not the hotspot); else say what it needs
void ui_wiresx_open(void)
{
	const radio_view_t *v = ui_view();

	if (v->ch.mode != RADIO_MODE_YSF || v->hotspot || !(v->ysf.flags & RADIO_YSF_ON) ||
	    (v->ysf.fit & (AIR_FIT_RX | AIR_FIT_TX)) != (AIR_FIT_RX | AIR_FIT_TX)) {
		ui_toast(TR(YSF_WX_NEEDS_YSF, "WIRES-X needs a YSF channel"));
		return;
	}
	ui_push(SCR_YSF_WX, 0);
	if (v->ysf.flags & RADIO_YSF_NARROW)	// commercial nodes and radios use Wide
		ui_toast(TR(YSF_WX_NARROW, "Channel is Narrow: nodes use Wide"));
}
#endif
