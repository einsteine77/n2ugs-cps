// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Tools > APRS (docs/spec/aprs.md 10): what APRS is doing (callsign, frequency, position, next beacon, or why nothing
// can be sent) and the everyday choices, one row each: send now, automatic beacons, the frequency (region), the RF
// power (as the channel, or a level of its own), the digipeater path (the hops), our SSID, the interval, SmartBeaconing, the
// way out (radio / DMR / both), KISS on the host port, and the stations heard (receive builds). Where the position
// comes from is the position service's (Settings > Location, ui_position.c). The rest (symbol, comment, digital
// destination, iGate, digipeater) is set with qdmr, the debug link or tools/rfoundry_debug.py (aprs.md 11).
#include <string.h>
#include "ui_nav.h"
#include "ui_svc_aprs.h"
#include "fmt.h"
#include "i18n.h"
#include "config.h"
#include "board.h"

// The services when APRS isn't built (and in the UI simulator): nothing there
#define WEAK __attribute__((weak))
WEAK bool ui_svc_aprs_view(aprs_view_t *v) { memset(v, 0, sizeof(*v)); return false; }
WEAK void ui_svc_aprs_cfg(aprs_cfg_t *c) { memset(c, 0, sizeof(*c)); }
WEAK void ui_svc_aprs_set_cfg(const aprs_cfg_t *c) { (void)c; }
WEAK bool ui_svc_aprs_send_now(void) { return false; }
WEAK bool ui_svc_aprs_send_message(const char *to, const char *text, uint8_t flags)
{
	(void)to;
	(void)text;
	(void)flags;
	return false;
}
WEAK uint8_t ui_svc_aprs_msg_count(void) { return 0; }
WEAK bool ui_svc_aprs_msg(uint8_t i, aprs_msg_t *out, bool read)
{
	(void)i; (void)out; (void)read; return false;
}
WEAK bool ui_svc_aprs_msg_delete(uint8_t i) { (void)i; return false; }
WEAK size_t ui_svc_aprs_last_frame(uint8_t *out, size_t max) { (void)out; (void)max; return 0; }
#if CONFIG_APRS_RX
WEAK bool ui_svc_aprs_scope(int16_t out[APRS_SCOPE_SAMPLES], uint32_t *seq, uint32_t *stamp, aprs_rx_stats_t *stats)
{ (void)out; (void)seq; (void)stamp; memset(stats, 0, sizeof *stats); return false; }
WEAK bool ui_svc_aprs_sonde(imet_view_t *out, uint32_t *hz, bool *active)
{ memset(out, 0, sizeof *out); *hz = 0; *active = false; return false; }
#endif
WEAK uint32_t ui_svc_gps_distance(int32_t a, int32_t b, int32_t c, int32_t d)
{ (void)a; (void)b; (void)c; (void)d; return UINT32_MAX; }
WEAK uint8_t ui_svc_aprs_station_count(void) { return 0; }
WEAK bool ui_svc_aprs_station(uint8_t i, aprs_station_t *out) { (void)i; (void)out; return false; }
WEAK bool ui_svc_aprs_station_find(const char *call, aprs_station_t *out) { (void)call; (void)out; return false; }
WEAK bool ui_svc_aprs_range(const aprs_station_t *s, uint32_t *m, uint16_t *deg) { (void)s; (void)m; (void)deg; return false; }

enum { AP_SEND, AP_AUTO, AP_FREQ, AP_POWER, AP_PATH, AP_SSID, AP_INTERVAL, AP_SMART, AP_VIA, AP_KISS, AP_HEARD, AP_COUNT };

// The rows this build shows, in order: the packet rows (SSID too) only with the AX.25 backend (CONFIG_APRS_AFSK),
// "Send via" only when there is a choice (both backends built)
static const uint8_t rows[] = {
	AP_SEND, AP_AUTO,
#if CONFIG_APRS_AFSK
	AP_FREQ, AP_POWER, AP_PATH,
#endif
	AP_INTERVAL, AP_SMART,
#if CONFIG_APRS_AFSK && CONFIG_APRS_DMR
	AP_VIA,
#endif
	AP_KISS,
#if CONFIG_APRS_AFSK
	AP_HEARD, AP_SSID,	// set once: last, so the rows above keep their digits
#endif
};
#define N_ROWS	((uint16_t)(sizeof(rows) / sizeof(rows[0])))

// Beacons go out on RF only: no DMR backend, or the setting says so
static bool rf_only(const aprs_cfg_t *c)
{
	return !CONFIG_APRS_DMR || c->via == APRS_VIA_RF;
}

static const uint16_t intervals[] = { 0, 60, 120, 300, 600, 1800 };
static const tr_id_t interval_names[] = { TRN(VALUE_OFF, "Off"), TRN(VALUE_1_MIN, "1 min"), TRN(VALUE_2_MIN, "2 min"),
	TRN(VALUE_5_MIN, "5 min"), TRN(VALUE_10_MIN, "10 min"), TRN(VALUE_30_MIN, "30 min") };
#define N_INTERVALS	(sizeof(intervals) / sizeof(intervals[0]))
// aprs_path_t order; the text is aprs_path_text()'s, kept here so the page builds without APRS (the simulator)
static const tr_id_t path_names[APRS_PATH_COUNT] = { TRN(VALUE_NONE, "None"), TRX(APRS_VALUE_WIDE1_1, "WIDE1-1"),
	TRX(APRS_VALUE_WIDE1_1_WIDE2_1, "WIDE1-1,WIDE2-1"), TRX(APRS_VALUE_WIDE2_1, "WIDE2-1"),
	TRX(APRS_VALUE_WIDE2_2, "WIDE2-2") };
static const tr_id_t via_names[] = { TRX(APRS_VALUE_AFSK, "AFSK"), TRX(APRS_VALUE_DMR, "DMR"),
	TRN(APRS_VALUE_BOTH, "Both") };
static const tr_id_t pos_names[] = { TRN(VALUE_AUTO, "Auto"), TRX(WORD_GPS, "GPS"), TRN(POS_VALUE_COMPUTER, "Computer"),
	TRN(POS_VALUE_FIXED, "Fixed") };
static const tr_id_t region_names[APRS_REGION_COUNT] = { TRN(APRS_VALUE_REGION_N_AMERICA, "N America"),
	TRN(APRS_VALUE_REGION_EUROPE, "Europe"), TRN(APRS_VALUE_REGION_AUSTRALIA, "Australia"),
	TRN(APRS_VALUE_REGION_NEW_ZEALAND, "New Zealand"), TRN(APRS_VALUE_REGION_JAPAN, "Japan"),
	TRN(APRS_VALUE_REGION_CHINA, "China"), TRN(APRS_VALUE_REGION_CUSTOM, "Custom"),
	TRN(APRS_VALUE_REGION_BRAZIL, "Brazil") };

// The radio can send APRS on RF (a board with an AFSK transmit path; some only receive)
static bool rf_send(void)
{
	return board.afsk != NULL && board.afsk->tx_start != NULL;
}

static const char *why_text(uint8_t block)
{
	switch (block) {
	case APRS_NO_CALL: return TR(APRS_WHY_NO_CALLSIGN, "Set your callsign (the radio name) in qdmr.");
	case APRS_NO_FREQ: return TR(APRS_WHY_NO_FREQUENCY, "No APRS frequency: pick a region.");
	case APRS_NOT_AMATEUR: return TR(APRS_WHY_NOT_HAM_BAND, "Pick a frequency in a ham band this radio sends on.");
	case APRS_NO_AFSK: return TR(APRS_WHY_NO_TONES, "No APRS tones on this radio; DMR positions work.");
	default: return NULL;
	}
}

static const char *aprs_body(void)
{
	static char t[160];
	sbuf_t b;
	aprs_view_t v;
	sb_init(&b, t, sizeof t);
	if (!ui_svc_aprs_view(&v)) {
		sb_str(&b, TR(WHY_APRS_NOT_IN_BUILD, "APRS: not in this build"));
		return t;
	}
	if (CONFIG_APRS_AFSK) {		// who and where on RF: the AX.25 backend's
		sb_str(&b, v.call[0] != '\0' ? v.call : TR(APRS_BODY_NO_CALLSIGN, "No callsign"));
		sb_str(&b, TR(APRS_BODY_ON, " on "));
		sb_freq(&b, v.freq_hz);
		if (v.rf_active) {
			sb_str(&b, TR(APRS_BODY_SENDING, " (sending)"));
		}
		const char *why = why_text(v.block);
		if (why != NULL) {
			sb_chr(&b, '\n');
			sb_str(&b, why);
		}
		sb_chr(&b, '\n');
	}
	if (v.pos_valid) {
		sb_str(&b, tr(pos_names[v.pos_src < 4 ? v.pos_src : 0]));
		sb_chr(&b, ' ');
		sb_degrees(&b, v.lat);
		sb_chr(&b, ' ');
		sb_degrees(&b, v.lon);
	} else {
		sb_str(&b, TR(APRS_BODY_NO_POSITION, "No position"));
	}
	if (v.next_s != 0xFFFFu) {
		sb_chr(&b, '\n');
		sb_str(&b, TR(APRS_BODY_NEXT_IN, "Next in "));
		sb_mmss(&b, v.next_s);
	}
	if (v.rf_sent + v.dmr_sent != 0) {
		sb_str(&b, TR(APRS_BODY_SENT, "  Sent "));
		sb_u32(&b, v.rf_sent + v.dmr_sent, 1);
	}
	return t;
}

static uint16_t aprs_count(void) { return N_ROWS; }

static uint8_t interval_index(uint16_t s)
{
	for (uint8_t i = 0; i < N_INTERVALS; i++) {
		if (intervals[i] >= s) {
			return i;
		}
	}
	return (uint8_t)(N_INTERVALS - 1u);
}

static void aprs_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[] = { TRN(APRS_ROW_SEND_NOW, "Send position now"),
		TRN(APRS_LABEL_BEACONS, "Automatic beacons"), TRN(APRS_LABEL_FREQUENCY, "Frequency"),
		TRN(LABEL_POWER, "Power"), TRN(APRS_LABEL_PATH, "Path"), TRX(APRS_LABEL_SSID, "SSID"),
		TRN(APRS_LABEL_INTERVAL, "Interval"),
		TRN(APRS_LABEL_SMARTBEACONING, "SmartBeaconing"), TRN(APRS_LABEL_SEND_VIA, "Send via"),
		TRN(APRS_LABEL_KISS_ON_USB, "KISS on USB"), TRN(APRS_ROW_STATIONS_HEARD, "Stations heard") };
	aprs_view_t v;
	aprs_cfg_t c;
	bool built = ui_svc_aprs_view(&v);
	ui_svc_aprs_cfg(&c);
	it->num = i < 10u ? (char)('0' + (i + 1u) % 10u) : 0;	// rows after the 10th have no digit
	i = i < N_ROWS ? rows[i] : AP_COUNT;
	if (i >= AP_COUNT) {
		return;
	}
	// Without the AX.25 backend the host port is no TNC: it only takes NMEA positions
	str_copy(it->label, sizeof it->label, i == AP_KISS && !CONFIG_APRS_AFSK ?
		TR(APRS_LABEL_NMEA_ON_USB, "NMEA on USB") : tr(names[i]));
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	if (!built) {
		it->flags |= UI_ITEM_DIM;
		return;
	}
	switch (i) {
	case AP_SEND:
		if (v.block != APRS_OK && rf_only(&c)) {
			it->flags |= UI_ITEM_DIM;
		}
		break;
	case AP_AUTO: sb_str(&b, c.tx_on ? TR(VALUE_ON, "On") : TR(VALUE_OFF, "Off")); break;
	case AP_FREQ:
		if (board.afsk == NULL && !CONFIG_APRS_RX) {
			it->flags |= UI_ITEM_DIM;	// no APRS on RF here
		} else if (c.region == APRS_REGION_CUSTOM) {
			sb_freq(&b, c.freq_hz);
		} else {
			sb_str(&b, tr(region_names[c.region < APRS_REGION_COUNT ? c.region : 0]));
		}
		break;
	case AP_POWER:
		if (!rf_send()) {
			it->flags |= UI_ITEM_DIM;	// no APRS on RF here (no transmit tone path)
		} else {
			sb_str(&b, c.power == 0 ? TR(APRS_VALUE_AS_CHANNEL, "As channel") :
				ui_power_name((uint8_t)(c.power - 1u), v.freq_hz));
		}
		break;
	case AP_PATH:
		if (!rf_send()) {
			it->flags |= UI_ITEM_DIM;	// the path is for RF packets only
		} else {
			sb_str(&b, tr(path_names[c.path < APRS_PATH_COUNT ? c.path : 0]));
		}
		break;
	case AP_SSID:
		if (!rf_send()) {
			it->flags |= UI_ITEM_DIM;	// RF packets only: DMR positions carry the network's SSID
		} else {
			sb_u32(&b, c.ssid, 1);
		}
		break;
	case AP_INTERVAL: sb_str(&b, tr(interval_names[interval_index(c.interval_s)])); break;
	case AP_SMART: sb_str(&b, c.smart ? TR(VALUE_ON, "On") : TR(VALUE_OFF, "Off")); break;
	case AP_VIA: sb_str(&b, tr(via_names[c.via < APRS_VIA_COUNT ? c.via : 0])); break;
	case AP_KISS: sb_str(&b, c.kiss ? TR(VALUE_ON, "On") : TR(VALUE_OFF, "Off")); break;
	case AP_HEARD:
		if (!CONFIG_APRS_RX) {
			it->flags |= UI_ITEM_DIM;
		} else {
			sb_u32(&b, v.stations, 1);
		}
		break;
	default: break;
	}
}

static void aprs_select(uint16_t i, bool hold)
{
	aprs_view_t v;
	aprs_cfg_t c;
	if (!ui_svc_aprs_view(&v)) {
		ui_toast(TR(WHY_APRS_NOT_IN_BUILD, "APRS: not in this build"));
		return;
	}
	ui_svc_aprs_cfg(&c);
	switch (i < N_ROWS ? rows[i] : AP_COUNT) {
	case AP_SEND:
		if (ui_svc_aprs_send_now()) {
			ui_toast(TR(APRS_TOAST_SENDING_POSITION, "Sending position"));
		} else {
			ui_toast(v.block == APRS_NO_CALL ?
				TR(APRS_TOAST_SET_CALLSIGN_FIRST, "Set your callsign first") :
				TR(APRS_TOAST_CANT_SEND_NOW, "Can't send now"));
		}
		return;
	case AP_AUTO:
		c.tx_on = !c.tx_on;
		ui_toast(c.tx_on ? TR(APRS_TOAST_BEACONS_ON, "Beacons on") : TR(APRS_TOAST_BEACONS_OFF, "Beacons off"));
		break;
	case AP_FREQ:
		if (board.afsk == NULL && !CONFIG_APRS_RX) {
			return;
		}
		c.region = (uint8_t)((c.region + 1u) % APRS_REGION_COUNT);
		if (c.region == APRS_REGION_CUSTOM && c.freq_hz == 0) {
			c.region = (uint8_t)((c.region + 1u) % APRS_REGION_COUNT);	// skip unset Custom
		}
		break;
	case AP_POWER:
		if (!rf_send()) {
			return;
		}
		c.power = (uint8_t)((c.power + 1u) % (board.power_count + 1u));	// as the channel, then each level
		break;
	case AP_PATH:
		if (!rf_send()) {
			return;
		}
		c.path = (uint8_t)((c.path + 1u) % APRS_PATH_COUNT);	// none, then more hops; WIDE2-2 wraps to none
		break;
	case AP_SSID:
		if (!rf_send()) {
			return;
		}
		c.ssid = (uint8_t)((c.ssid + (hold ? 15u : 1u)) % 16u);	// 0-15, wrapping; hold steps back
		break;
	case AP_INTERVAL: c.interval_s = intervals[(interval_index(c.interval_s) + 1u) % N_INTERVALS]; break;
	case AP_SMART: c.smart = !c.smart; break;
	case AP_VIA: c.via = (uint8_t)((c.via + 1u) % APRS_VIA_COUNT); break;
	case AP_KISS: c.kiss = !c.kiss; break;
	case AP_HEARD:
#if CONFIG_APRS_RX
		if (hold) {
			ui_push(SCR_APRS_FRAME, 0);
			return;
		}
#endif
		if (!CONFIG_APRS_RX) {
			ui_toast(TR(APRS_WHY_CANT_RECEIVE, "This radio can't receive APRS"));
		} else {
			ui_push(SCR_APRS_HEARD, 0);
		}
		return;
	default: return;
	}
	ui_svc_aprs_set_cfg(&c);
	ui_dirty();
}

const ui_scr_def_t ui_aprs_screen = {
	.name = "aprs", .flags = SF_LIST | SF_NUMBERED | SF_FIELD, .prefix = TRX(WORD_APRS, "APRS"),
	.hint = TRN(HINT_0_9_PICK_BACK, "0-9 pick  Back"),
	.count = aprs_count, .item = aprs_item, .select = aprs_select, .body = aprs_body,
};

// Full bytes are copied once; a new packet never changes the rows being inspected.
#if CONFIG_APRS_RX
static uint8_t frame_bytes[AX25_FRAME_MAX];
static uint16_t frame_len;
static uint8_t frame_addresses;

static void frame_enter(void)
{
	frame_len = (uint16_t)ui_svc_aprs_last_frame(frame_bytes, sizeof frame_bytes);
	frame_addresses = 0;
	for (unsigned at = 0; at + 7u <= frame_len && frame_addresses < 10u; at += 7u) {
		++frame_addresses;
		if (frame_bytes[at + 6u] & 1u)
			break;
	}
}

static uint16_t frame_count(void)
{
	return 3u + frame_addresses + (frame_len + 3u) / 4u;
}

static const char *frame_body(void)
{
	static char t[48];
	sbuf_t b;
	sb_init(&b, t, sizeof t);
	sb_u32(&b, frame_len, 1);
	sb_str(&b, " bytes (no FCS)");
	return t;
}

static void frame_item(uint16_t i, ui_item_t *it)
{
	sbuf_t l, v;
	sb_init(&l, it->label, sizeof it->label);
	sb_init(&v, it->value, sizeof it->value);
	if (!i) {
		sb_str(&l, TR(APRS_DIAG_REFRESH, "Refresh"));
		return;
	}
	if (i == 1u) {
		sb_str(&l, TR(APRS_SCOPE_TITLE, "AFSK scope"));
		return;
	}
	if (i == 2u) {
		sb_str(&l, TR(SONDE_TITLE, "Weather sonde"));
		return;
	}
	i -= 3u;
	if (i < frame_addresses) {
		sb_str(&l, i == 0 ? TR(APRS_DIAG_DEST, "Destination") :
			i == 1 ? TR(APRS_DIAG_SOURCE, "Source") : TR(APRS_DIAG_DIGI, "Digipeater"));
		if (i > 1) { sb_chr(&l, ' '); sb_u32(&l, i - 1u, 1); }
		const uint8_t *p = frame_bytes + i * 7u;
		for (unsigned j = 0; j < 6u; ++j) {
			char c = (char)(p[j] >> 1);
			if (c != ' ') sb_chr(&v, c >= '!' && c <= '~' ? c : '?');
		}
		unsigned ssid = (p[6] >> 1) & 15u;
		if (ssid) { sb_chr(&v, '-'); sb_u32(&v, ssid, 1); }
		if (i > 1 && (p[6] & 0x80u)) sb_chr(&v, '*');
	} else {
		unsigned at = (i - frame_addresses) * 4u;
		sb_hex(&l, at, 3);
		sb_chr(&l, ':');
		for (unsigned j = 0; j < 4u && at + j < frame_len; ++j) {
			uint8_t c = frame_bytes[at + j];
			sb_chr(&l, ' ');
			sb_hex(&l, c, 2);
			sb_chr(&v, c >= 32 && c <= 126 ? (char)c : '.');
		}
	}
	it->flags |= UI_ITEM_DIM;
}

static void frame_select(uint16_t i, bool hold)
{
	(void)hold;
	if (!i) { frame_enter(); ui_dirty(); }
	else if (i == 1u) ui_push(SCR_APRS_SCOPE, 0);
	else if (i == 2u) ui_push(SCR_APRS_SONDE, 0);
}

const ui_scr_def_t ui_aprs_frame_screen = {
	.name = "aprs-frame", .flags = SF_LIST | SF_FIELD, .prefix = TRN(APRS_DIAG_LAST_FRAME, "Last AX.25 frame"),
	.hint = TRN(HINT_BACK, "Back"), .count = frame_count, .item = frame_item,
	.body = frame_body, .enter = frame_enter, .select = frame_select,
};

// Scope and scrolling audio spectrum. This is demodulated 8 kHz AF, not RF I/Q.
#define SCOPE_BINS 16u
#define SCOPE_ROWS 18u
static int16_t scope_pcm[APRS_SCOPE_SAMPLES];
static uint8_t scope_water[SCOPE_ROWS][SCOPE_BINS];
static uint8_t scope_next, scope_rows;
static uint32_t scope_seq, scope_tick_ms;
static bool scope_waterfall, scope_seen;
static const int8_t scope_sin[64] = { 0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126, 127, 126, 125, 122, 117, 112, 106, 98, 90, 81, 71, 60, 49, 37, 25, 12, 0, -12, -25, -37, -49, -60, -71, -81, -90, -98, -106, -112, -117, -122, -125, -126, -127, -126, -125, -122, -117, -112, -106, -98, -90, -81, -71, -60, -49, -37, -25, -12 };

static uint8_t scope_level(unsigned bin)
{
	int32_t re = 0, im = 0;
	// 64-point DFT, bins 2,4,...32: 250 Hz spacing. Triangular window.
	for (unsigned i = 0; i < APRS_SCOPE_SAMPLES; i++) {
		unsigned phase = (i * (bin + 1u) * 2u) & 63u;
		int32_t x = (scope_pcm[i] / 256) * (int32_t)(i < 32u ? i : 63u - i) / 32;
		re += x * scope_sin[(phase + 16u) & 63u];
		im += x * scope_sin[phase];
	}
	uint32_t mag = (uint32_t)(re < 0 ? -re : re) + (uint32_t)(im < 0 ? -im : im);
	uint8_t level = 0;
	for (uint32_t limit = 700u; level < 7u && mag >= limit; limit <<= 1)
		level++;
	return level;
}

static void scope_enter(void)
{
	scope_seen = scope_waterfall = false;
	scope_next = scope_rows = 0;
	scope_tick_ms = 0;
}

void ui_aprs_scope_tick(uint32_t now_ms)
{
	if ((ui_frame()->scr == SCR_APRS_SCOPE || ui_frame()->scr == SCR_APRS_SONDE) &&
	    now_ms - scope_tick_ms >= 150u) {
		scope_tick_ms = now_ms;
		ui_dirty();
	}
}

static bool scope_key(const input_event_t *ev)
{
	if (ev->gesture != GESTURE_PRESS || ev->action != ACT_SELECT)
		return false;
	scope_waterfall = !scope_waterfall;
	ui_dirty();
	return true;
}

static void scope_draw(void)
{
	static const color_t palette[] = {0, RGB565(0,0,80), RGB565(0,40,120), RGB565(0,100,150),
		RGB565(0,180,130), RGB565(140,210,0), RGB565(250,140,0), RGB565(255,255,220)};
	aprs_rx_stats_t stats;
	uint32_t seq = 0, stamp = 0;
	bool fresh = ui_svc_aprs_scope(scope_pcm, &seq, &stamp, &stats) && ui_st.now_ms - stamp < 1000u;
	if (fresh && (!scope_seen || seq != scope_seq)) {
		for (unsigned i = 0; i < SCOPE_BINS; ++i)
			scope_water[scope_next][i] = scope_level(i);
		scope_next = (uint8_t)((scope_next + 1u) % SCOPE_ROWS);
		if (scope_rows < SCOPE_ROWS) ++scope_rows;
		scope_seen = true;
		scope_seq = seq;
	}
	gfx_clear(ui_col.bg);
	int top = ui_draw_top(ui_view(), &ui_st, TR(APRS_SCOPE_TITLE, "AFSK scope"),
		scope_waterfall ? TR(APRS_WATERFALL, "Waterfall") : "8 kHz") + 2;
	const font_t *font = ui_layout.tiny;
	char line[40];
	sbuf_t b;
	sb_init(&b, line, sizeof line);
	sb_str(&b, "RX "); sb_u32(&b, stats.frames, 1);
	sb_str(&b, " FCS "); sb_u32(&b, stats.fcs_errors, 1);
	gfx_text(font, 1, top, line, ui_col.fg);
	top += font->h + 2;
	int w = gfx_width(), bottom = ui_layout.hint_y - font->h - 2, height = bottom - top;
	if (height > 4 && w > 8) {
		if (!fresh) {
			gfx_text(font, 1, top + 1, TR(APRS_SCOPE_WAIT, "Waiting for APRS audio"), ui_col.fg);
		} else if (scope_waterfall) {
			for (unsigned row = 0; row < scope_rows; ++row) {
				unsigned src = (scope_next + SCOPE_ROWS - 1u - row) % SCOPE_ROWS;
				int y0 = top + (int)row * height / SCOPE_ROWS;
				int y1 = top + (int)(row + 1u) * height / SCOPE_ROWS;
				for (unsigned bin = 0; bin < SCOPE_BINS; ++bin) {
					int x0 = (int)bin * w / SCOPE_BINS, x1 = (int)(bin + 1u) * w / SCOPE_BINS;
					uint8_t level = scope_water[src][bin];
					if (level && x1 > x0 && y1 > y0)
						gfx_fill(x0, y0, x1 - x0, y1 - y0, palette[level]);
				}
			}
		} else {
			int mid = top + height / 2, prev = mid;
			gfx_hline(0, mid, w, ui_col.line);
			for (unsigned i = 0; i < APRS_SCOPE_SAMPLES; ++i) {
				int x = (int)i * (w - 1) / (APRS_SCOPE_SAMPLES - 1u);
				int y = mid - (int32_t)scope_pcm[i] * (height / 2 - 1) / 32768;
				int lo = y < prev ? y : prev, hi = y > prev ? y : prev;
				if (i) gfx_vline(x, lo, hi - lo + 1, ui_col.rx);
				else gfx_pixel(x, y, ui_col.rx);
				prev = y;
			}
		}
		gfx_text(font, 1, bottom + 1, scope_waterfall ? "250 Hz - 4 kHz" : "8 ms", ui_col.dim);
	}
	ui_draw_bottom(&ui_st, TR(APRS_SCOPE_HINT, "OK view  Back"));
	ui_draw_banner(&ui_st);
}
const ui_scr_def_t ui_aprs_scope_screen = {
	.name = "aprs-scope", .flags = SF_FIELD, .prefix = TRN(APRS_SCOPE_TITLE, "AFSK scope"),
	.draw = scope_draw, .key = scope_key, .enter = scope_enter,
};

static void sonde_decimal(sbuf_t *b, int32_t x, uint32_t scale, int digits)
{
	uint32_t mag = x < 0 ? (uint32_t)(-(int64_t)x) : (uint32_t)x;
	if (x < 0) sb_chr(b, '-');
	sb_u32(b, mag / scale, 1);
	sb_chr(b, '.');
	sb_u32(b, mag % scale, digits);
}

static uint16_t sonde_count(void) { return 10; }

static const char *sonde_body(void)
{
	static char text[100];
	imet_view_t v;
	uint32_t hz;
	bool active;
	ui_svc_aprs_sonde(&v, &hz, &active);
	sbuf_t b;
	sb_init(&b, text, sizeof text);
	if (!active) {
		sb_str(&b, TR(SONDE_RX_ONLY, "Select RX-only FM 400.15-406 MHz"));
		return text;
	}
	sb_str(&b, "iMet / ");
	sb_freq(&b, hz);
	sb_chr(&b, '\n');
	sb_str(&b, TR(SONDE_VALID_FRAMES, "CRC-valid frames"));
	sb_chr(&b, ' ');
	sb_u32(&b, v.gps_packets + v.ptu_packets, 1);
	return text;
}

static void sonde_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t labels[] = {
		TRN(SONDE_LAT, "Latitude"), TRN(SONDE_LON, "Longitude"), TRN(SONDE_ALT, "Altitude"),
		TRN(SONDE_ASCENT, "Ascent"), TRN(SONDE_SATS, "Satellites"), TRN(SONDE_TIME, "UTC"),
		TRN(SONDE_TEMP, "Temperature"), TRN(SONDE_HUM, "Humidity"), TRN(SONDE_PRESSURE, "Pressure"),
		TRN(SONDE_BATTERY, "Battery"),
	};
	imet_view_t v;
	uint32_t hz;
	bool active;
	ui_svc_aprs_sonde(&v, &hz, &active);
	str_copy(it->label, sizeof it->label, tr(labels[i]));
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	bool gps = active && v.gps_valid && ui_st.now_ms - v.gps_ms < 10000u;
	bool ptu = active && v.ptu_valid && ui_st.now_ms - v.ptu_ms < 10000u;
	if ((i < 6 && !gps) || (i >= 6 && !ptu) || (i == 3 && !v.ascent_valid)) {
		sb_str(&b, "--"); return;
	}
	switch (i) {
	case 0: sb_degrees(&b, v.lat_e7); break;
	case 1: sb_degrees(&b, v.lon_e7); break;
	case 2: sb_i32(&b, v.altitude_m); sb_str(&b, " m"); break;
	case 3: sonde_decimal(&b, v.ascent_centi_ms, 100, 2); sb_str(&b, " m/s"); break;
	case 4: sb_u32(&b, v.satellites, 1); break;
	case 5: sb_u32(&b, v.hour, 2); sb_chr(&b, ':'); sb_u32(&b, v.minute, 2);
		sb_chr(&b, ':'); sb_u32(&b, v.second, 2); break;
	case 6: sonde_decimal(&b, v.temperature_centi_c, 100, 2); sb_str(&b, " C"); break;
	case 7: sonde_decimal(&b, v.humidity_centi_pct, 100, 2); sb_chr(&b, '%'); break;
	case 8: sonde_decimal(&b, (int32_t)v.pressure_centi_hpa, 100, 2); sb_str(&b, " hPa"); break;
	case 9: sonde_decimal(&b, v.battery_deciv, 10, 1); sb_str(&b, " V"); break;
	}
	it->flags |= UI_ITEM_DIM;
}
const ui_scr_def_t ui_aprs_sonde_screen = {
	.name = "aprs-sonde", .flags = SF_LIST | SF_FIELD, .prefix = TRN(SONDE_TITLE, "Weather sonde"),
	.hint = TRN(HINT_BACK, "Back"), .body = sonde_body, .count = sonde_count, .item = sonde_item,
};
#endif

// --- Stations heard (receive builds) ---

#if CONFIG_APRS_RX
static char station_call[AX25_CALL_LEN + 4];
#endif

static uint16_t heard_count(void) { return ui_svc_aprs_station_count(); }

static void heard_select(uint16_t i, bool hold)
{
	(void)hold;
#if CONFIG_APRS_RX
	aprs_station_t s;
	if (ui_svc_aprs_station((uint8_t)i, &s)) {
		str_copy(station_call, sizeof station_call, s.call);
		ui_push(SCR_APRS_STATION, 0);
	}
#else
	ui_push(SCR_APRS_STATION, i);
#endif
}

static void heard_item(uint16_t i, ui_item_t *it)
{
	aprs_station_t s;
	if (!ui_svc_aprs_station((uint8_t)i, &s)) {
		return;
	}
	sbuf_t b;
	uint32_t m, at = s.heard_ms;
	uint16_t deg;
	sb_init(&b, it->label, sizeof it->label);
	sb_str(&b, s.call);
	if (ui_svc_aprs_range(&s, &m, &deg)) {
		// How far and which way ("12.3 km NE"): an alternate, so a narrow row drops it before the call (font.h)
		sb_str(&b, TEXT_ALT_OPEN " ");
		sb_range(&b, m, deg);
		sb_str(&b, TEXT_ALT_NEXT TEXT_ALT_CLOSE);
		at = s.pos_ms;	// the age of the position the range is from, not of the station's last packet
	}
	ui_sb_age(it->value, sizeof it->value, ui_st.now_ms - at);
	if (!s.direct) {
		it->flags |= UI_ITEM_TEMP;	// heard through a digipeater
	}
}

const ui_scr_def_t ui_aprs_heard_screen = {
	.name = "aprs-heard", .flags = SF_LIST | SF_FIELD, .prefix = TRN(APRS_TITLE_HEARD, "Heard"),
	.hint = TRN(HINT_BACK, "Back"),
	.empty = TRN(APRS_EMPTY_NOTHING_HEARD, "Nothing heard yet"),
	.count = heard_count, .item = heard_item, .select = heard_select,
};

#if CONFIG_APRS_RX
enum { ST_MESSAGE, ST_RANGE, ST_HEARD, ST_PATH, ST_POS_AGE, ST_SPEED, ST_COURSE, ST_SYMBOL, ST_TEXT, ST_PACKETS, ST_COUNT };

// Resolve the rows to show from one station copy in one pass. Each row draw looks the station up again, so no copy
// of the engine's station table lives in the UI between draws.
static uint8_t station_rows(const aprs_station_t *s, uint8_t shown[ST_COUNT], uint32_t *m, uint16_t *deg)
{
	bool range = ui_svc_aprs_range(s, m, deg);
	uint8_t n = 0;
	for (uint8_t row = 0; row < ST_COUNT; row++) {
		if ((row == ST_RANGE && !range) ||
		    (row == ST_POS_AGE && (!s->has_pos || s->pos_ms == s->heard_ms)) ||
		    (row == ST_SPEED && (!s->has_pos || s->speed_kn == 0xFFFFu)) ||
		    (row == ST_COURSE && (!s->has_pos || s->course == 0xFFFFu)) ||
		    (row == ST_SYMBOL && (!s->sym_table || !s->sym_code)) ||
		    (row == ST_TEXT && !s->text[0])) {
			continue;
		}
		shown[n++] = row;
	}
	return n;
}

static uint16_t station_count(void)
{
	aprs_station_t s;
	if (!ui_svc_aprs_station_find(station_call, &s)) {
		return 2;
	}
	uint8_t shown[ST_COUNT];
	uint32_t m;
	uint16_t deg;
	return station_rows(&s, shown, &m, &deg);
}

static void station_item(uint16_t i, ui_item_t *it)
{
	aprs_station_t s;
	bool found = ui_svc_aprs_station_find(station_call, &s);
	if (i == 0) {
		str_copy(it->label, sizeof it->label, TR(WORD_MESSAGE, "Message"));
		return;
	}
	if (!found) {
		str_copy(it->label, sizeof it->label, TR(APRS_BODY_STATION_GONE, "No longer in list"));
		return;
	}
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	const char *label = "";
	uint8_t shown[ST_COUNT];
	uint32_t m;
	uint16_t deg;
	uint8_t n = station_rows(&s, shown, &m, &deg);
	switch (i < n ? shown[i] : ST_COUNT) {
	case ST_RANGE:
		label = TR(APRS_LABEL_DISTANCE, TEXT_ALT_OPEN "Distance" TEXT_ALT_NEXT "Dist"
			TEXT_ALT_NEXT "" TEXT_ALT_CLOSE);
		sb_range(&b, m, deg);
		break;
	case ST_HEARD:
		label = TR(APRS_TITLE_HEARD, "Heard");
		ui_sb_age(it->value, sizeof it->value, ui_st.now_ms - s.heard_ms);
		break;
	case ST_PATH: label = s.direct ? TR(APRS_VALUE_DIRECT, "Direct") :
		TR(APRS_VALUE_VIA_DIGIPEATER, "Via digipeater"); break;
	case ST_POS_AGE:
		label = TR(APRS_LABEL_POSITION_AGE, TEXT_ALT_OPEN "Position age"
			TEXT_ALT_NEXT "Pos age" TEXT_ALT_CLOSE);
		ui_sb_age(it->value, sizeof it->value, ui_st.now_ms - s.pos_ms);
		break;
	case ST_SPEED:
		label = TR(LABEL_SPEED, "Speed");
		sb_u32(&b, ((uint32_t)s.speed_kn * 1852u + 500u) / 1000u, 1);
		sb_str(&b, " km/h");
		break;
	case ST_COURSE:
		label = TR(APRS_LABEL_COURSE, "Course");
		sb_u32(&b, s.course, 1);
		sb_str(&b, GLYPH_DEGREE " ");
		sb_compass(&b, s.course);
		break;
	case ST_SYMBOL:
		label = TR(APRS_LABEL_SYMBOL, "Symbol");
		sb_chr(&b, s.sym_table);
		sb_chr(&b, s.sym_code);
		break;
	case ST_TEXT:
		label = s.text;
		it->flags |= UI_ITEM_PREVIEW;
		break;
	case ST_PACKETS:
		label = TR(APRS_LABEL_PACKETS, "Packets");
		sb_u32(&b, s.count, 1);
		break;
	default: break;
	}
	str_copy(it->label, sizeof it->label, label);
}

static const char *station_title(void) { return station_call; }
static void station_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i == 0) {
		ui_aprs_compose(station_call);
	}
}
#else
static uint16_t station_count(void) { return 1; }
static void station_item(uint16_t i, ui_item_t *it)
{
	(void)i;
	str_copy(it->label, sizeof it->label, TR(WORD_MESSAGE, "Message"));
}
static const char *station_title(void)
{
	static char call[AX25_CALL_LEN + 4];
	aprs_station_t s;
	if (!ui_svc_aprs_station((uint8_t)ui_frame()->arg, &s))
		return "";
	str_copy(call, sizeof call, s.call);
	return call;
}
static void station_select(uint16_t i, bool hold)
{
	(void)i; (void)hold;
	aprs_station_t s;
	if (ui_svc_aprs_station((uint8_t)ui_frame()->arg, &s))
		ui_aprs_compose(s.call);
}
#endif
const ui_scr_def_t ui_aprs_station_screen = {
	.name = "aprs-station", .flags = SF_LIST | SF_FIELD, .prefix = TRN(APRS_TITLE_HEARD, "Heard"),
	.hint = TRN(HINT_OK_CHOOSE_BACK, "OK choose  Back"),
	.count = station_count, .item = station_item, .select = station_select, .title = station_title,
};
