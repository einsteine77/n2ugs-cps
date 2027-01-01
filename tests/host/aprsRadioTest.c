// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// APRS through the radio core (docs/spec/aprs.md 6, 7, 9): the engine (core/aprs/aprs.c) and radio_sm.c's APRS block
// in an FM-only build, against a fake board with an AFSK transmitter whose tones are decoded back to AX.25 frames.
// Defaults (nothing sent), the amateur and callsign rules, beacon triggers and the hard minimum, CSMA on a busy
// channel, PTT cutting a transmission short, return to the channel, KISS frames from the host, NMEA from the host,
// messages with retries and acks, the station list, the digipeater and the iGate rules.
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "radio/radio_sm.h"
#include "settings/settings.h"
#include "aprs/aprs.h"
#include "aprs/aprs_host.h"
#include "aprs/aprs_beacon.h"
#include "aprs/aprs_fmt.h"
#include "aprs/ax25.h"
#include "aprs/hdlc.h"
#include "aprs/kiss.h"
#include "aprs/afsk.h"
#if CONFIG_MDC1200
#include "mdc/mdc1200.h"
#endif
#include "radio/tx_limit.h"
#include "codeplug/codeplug_kv.h"	// the settings area fakes
#include "fuzz.h"
#include "ui/ui_svc_aprs.h"

static int failures;
static int checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define CH_HZ		146520000u
#define CH2_HZ		146050000u
#define APRS_HZ		144390000u

// ---- fake board ----
static struct {
	uint32_t rx_hz;
	int tx_calls;
	uint32_t tx_hz;
	uint8_t tx_power;
	int tx_off_calls;
	bool keyed;
	bool speaker;
	uint16_t tone_hz;	// the TX tone in force (0 = the microphone)
	uint8_t noise_on_aprs;	// noise reading on 144.390 (low = a carrier)
	uint8_t noise_on_ch;	// ... and on the channel (0: none there, the squelch stays closed)
	// AFSK
	uint8_t tones[600];
	uint16_t nbits;
	uint16_t space;		// the space tone of the last transmission
	radio_bw_t tx_bw;
	int starts, stops;
	uint32_t afsk_end_ms;
	bool afsk_busy;
	uint8_t level;
	// Faults
	bool tx_fail;		// the transmitter won't key
	bool afsk_fail;		// the AFSK transmitter won't start
	bool afsk_stuck;	// ... or never finishes
} hw;

#if CONFIG_APRS_RX
static unsigned retunes_with_aprs_audio;
#endif
static uint32_t now;
uint32_t hal_millis(void) { return now; }	// ui_svc_aprs.c
static char frames[8][AX25_TNC2_MAX];	// what went out, decoded from the tones
static int nframes;

static void r_init(void) {}
static void r_set_mode(radio_mode_t m) { (void)m; }
static bool r_rx(uint32_t hz, radio_bw_t bw, const subtone_t *t)
{
	(void)bw;
	(void)t;
#if CONFIG_APRS_RX
	if (hz != APRS_HZ && aprs_rx_listening()) {
		retunes_with_aprs_audio++;
	}
#endif
	hw.rx_hz = hz;
	return true;
}
static bool r_tx(uint32_t hz, radio_bw_t bw, uint8_t p, const subtone_t *t)
{
	(void)t;
	hw.tx_bw = bw;
	if (hw.tx_fail) {
		return false;
	}
	hw.tx_calls++;
	hw.tx_hz = hz;
	hw.tx_power = p;
	hw.keyed = true;
	return true;
}
static void r_tx_off(void)
{
	hw.tx_off_calls++;
	hw.keyed = false;
}
static void r_status(radio_status_t *st)
{
	st->noise = hw.rx_hz == APRS_HZ ? hw.noise_on_aprs : hw.noise_on_ch != 0 ? hw.noise_on_ch : 120;
	st->rssi_dbm = -120;
	st->carrier = false;
	st->tone_ok = true;
}
static void r_audio(bool on) { hw.speaker = on; }
static struct { uint16_t hz; uint32_t ms; bool keyed; } tones_sent[16];	// what tx_tone and tx_tone_key did, and when
static unsigned tones_n;
static void tone_note(uint16_t hz, bool keyed)
{
	if (tones_n < 16) {
		tones_sent[tones_n].hz = hz;
		tones_sent[tones_n].ms = now;
		tones_sent[tones_n++].keyed = keyed;
	}
}
static bool r_tone(uint16_t hz)
{
	hw.tone_hz = hz;
	tone_note(hz, hz != 0);
	return true;
}
static int rx_sleeps;	// N2UGS: receiver power save naps (radio_settings_t.rx_save, off unless a test sets it)
static void r_sleep(bool on) { rx_sleeps += on; }
static hal_radio_t fake_radio = {	// a test adds the volume hook (fire tone pages)
	.init = r_init, .set_mode = r_set_mode, .rx = r_rx, .tx = r_tx, .tx_off = r_tx_off, .status = r_status,
	.audio = r_audio, .tx_tone = r_tone, .rx_sleep = r_sleep,
};

static void p_led(uint8_t which, bool on) { (void)which; (void)on; }
static uint16_t p_battery_mv(void) { return 7600; }
static uint8_t p_battery_pct(void) { return 80; }
static uint8_t p_mic(void) { return 0; }
static hal_power_t fake_power = {	// likewise
	.led = p_led, .battery_mv = p_battery_mv, .battery_pct = p_battery_pct, .mic_level = p_mic,
};

// The tones back to frames, as a receiver would
static void decode_tones(void)
{
	hdlc_dec_t d;
	hdlc_dec_init(&d);
	for (uint32_t i = 0; i < hw.nbits; i++) {
		size_t n = hdlc_dec_bit(&d, hdlc_tone_bit(hw.tones, i));
		ax25_frame_t f;
		if (n != 0 && nframes < 8 && ax25_decode(d.buf, n, &f)) {
			ax25_to_tnc2(&f, frames[nframes++], AX25_TNC2_MAX);
		}
	}
}

static bool a_tx_start(const uint8_t *t, uint16_t n, uint16_t baud, uint16_t mark, uint16_t space, uint8_t level)
{
	// Bell 202 for APRS, or MDC-1200's tones
	if (hw.afsk_fail || !hw.keyed || baud != 1200 || mark != 1200 || (space != 2200 && space != 1800) ||
	    (n + 7u) / 8u > sizeof(hw.tones)) {
		return false;
	}
	memcpy(hw.tones, t, (n + 7u) / 8u);
	hw.nbits = n;
	hw.space = space;
	hw.level = level;
	hw.starts++;
	hw.afsk_busy = true;
	hw.afsk_end_ms = now + (uint32_t)n * 1000u / 1200u;
	if (space == 2200) {
		decode_tones();
	}
	return true;
}
static bool a_tx_busy(void)
{
	if (hw.afsk_busy && !hw.afsk_stuck && (int32_t)(now - hw.afsk_end_ms) >= 0) {
		hw.afsk_busy = false;
	}
	return hw.afsk_busy;
}
static void a_tx_stop(void)
{
	hw.stops++;
	hw.afsk_busy = false;
}
static hal_afsk_t fake_afsk = { .tx_start = a_tx_start, .tx_busy = a_tx_busy, .tx_stop = a_tx_stop };	// a test swaps it

// The PCM stream (no receive path of the AFSK's own): FM receive audio on its input when the tap says so
static struct {
	audio_block_cb_t cb;
	void *ctx;
	int starts, stops;
} pcm;
static bool s_start(audio_block_cb_t cb, void *ctx)
{
	pcm.cb = cb;
	pcm.ctx = ctx;
	pcm.starts++;
	return true;
}
static void s_stop(void)
{
	pcm.cb = NULL;
	pcm.stops++;
}
static void s_speaker(bool on) { (void)on; }
static const hal_audio_t fake_audio = { .start = s_start, .stop = s_stop, .speaker_pcm = s_speaker };
static hal_audio_tap_t fake_tap;	// caps 0: the stream's input is the microphone

// A broadcast receiver on an empty frequency: an APRS job's carrier sense must read the channel receiver on 144.390
static bool bc_on;
static bool b_power(bool on) { bc_on = on; return true; }
static bool b_tune(uint32_t khz) { (void)khz; return bc_on; }
static bool b_seek(bool up) { (void)up; return false; }
static void b_volume(uint8_t level) { (void)level; }
static bool b_status(bcast_status_t *st)
{
	memset(st, 0, sizeof(*st));
	st->rssi = 5;
	return bc_on;
}
static void b_audio(bool on) { (void)on; }
static const hal_bcast_t fake_bcast = {
	.lo_khz = 65000, .hi_khz = 108000, .grid_khz = 50, .power = b_power, .tune = b_tune, .seek = b_seek,
	.volume = b_volume, .status = b_status, .audio = b_audio,
};

#if CONFIG_DUAL_WATCH
static struct {
	bool up, active;
	uint32_t hz;
	int tunes, stops;
} other_rx;

static bool x_tune(const rx2_tune_t *t)
{
	if (!other_rx.up) {
		return false;
	}
	other_rx.hz = t->rx_hz;
	other_rx.tunes++;
	return true;
}
static void x_stop(void) { other_rx.stops++; }
static void x_status(rx2_status_t *st)
{
	memset(st, 0, sizeof(*st));
	st->up = st->tuned = other_rx.up;
	st->active = other_rx.active;
}
static void x_audio(bool on) { (void)on; }
static const hal_rx2_t fake_rx2 = { .tune = x_tune, .stop = x_stop, .status = x_status, .audio = x_audio };
#endif

static const band_t bands[] = {
	{ 136000000, 174000000, true }, { 400000000, 480000000, true }, { 65000000, 108000000, false },
};
static const char *const power_names[] = { "L", "H" };

// A module that is always there and always on (hal_gps_t with no hooks)
static const hal_gps_t fake_gps = { 0 };

#if CONFIG_FIRE_TONES
// A flash holding the open-firmware EEPROM image at 0 with a fire tone area (mdc/firetone.h): one department, ENGINE 1,
// watched on channels 1 and 2. Reads are counted, to see when the radio reads the area
static uint8_t flash_mem[0x10000];
static uint32_t flash_reads;
static bool f_read(uint32_t a, void *buf, uint32_t len)
{
	flash_reads++;
	if (a + len > sizeof flash_mem) {
		return false;
	}
	memcpy(buf, flash_mem + a, len);
	return true;
}
static const hal_flash_map_t flash_map = { .openfw_eeprom = 0 };
static const hal_flash_t fake_flash = { .size = sizeof flash_mem, .erase_size = 0x1000, .read = f_read,
	.map = &flash_map };

static void fire_area(void)
{
	memset(flash_mem, 0xFF, sizeof flash_mem);
	uint8_t *t = flash_mem + FIRETONE_AREA + FIRETONE_HEADER_BYTES;
	memset(t, 0, FIRETONE_ENTRY_BYTES);
	t[0] = 3490 & 0xFF;
	t[1] = 3490 >> 8;
	t[2] = 6009 & 0xFF;
	t[3] = 6009 >> 8;
	t[4] = 10;
	t[5] = 30;
	memcpy(t + 6, "ENGINE 1", 8);
	const uint8_t recs[] = { 1, 0, 1, 0, 0, 2, 0, 1, 0, 0 };	// channels 1 and 2: department 0
	memcpy(t + FIRETONE_ENTRY_BYTES, recs, sizeof recs);
	uint32_t len = FIRETONE_ENTRY_BYTES + sizeof recs;
	uint32_t crc = firetone_crc32(0, t, len);
	uint8_t h[FIRETONE_HEADER_BYTES] = { 'F', 'T', 'N', '1', 1, 0, 2, 0, (uint8_t)crc, (uint8_t)(crc >> 8),
		(uint8_t)(crc >> 16), (uint8_t)(crc >> 24), (uint8_t)len, (uint8_t)(len >> 8), 0, 0 };
	memcpy(flash_mem + FIRETONE_AREA, h, sizeof h);
}
#endif

const board_t board = {
	.name = "fake",
	.caps = CAP_GPS | CAP_BCAST_FM,
	.gps = &fake_gps,
	.bands = bands,
	.band_count = 3,
	.power_count = 2,
	.power_names = power_names,
	.power_default = 0,
	.radio = &fake_radio,
	.power = &fake_power,
	.battery_low_mv = 6400,
	.battery_critical_mv = 6000,
	.afsk = &fake_afsk,
#if CONFIG_FIRE_TONES
	.flash = &fake_flash,
#endif
	.audio = &fake_audio,
	.audio_tap = &fake_tap,
	.bcast = &fake_bcast,
#if CONFIG_DUAL_WATCH
	.rx2 = &fake_rx2,
#endif
};

// ---- fake codeplug ----
static channel_t chan, chan2;
static zone_t zone;
static char cp_name[CODEPLUG_NAME_LEN + 1];
codeplug_source_t codeplug_source(void) { return CODEPLUG_OPENFW; }
static uint32_t cp_serial = 1;
static char cp_path[2][10];		// the APRS record's path entries
static uint8_t cp_ssid;			// ... and its SSID
static uint32_t cp_freq;		// ... and its frequency
uint32_t codeplug_serial(void) { return cp_serial; }
// The settings area holds at most the radio's MDC-1200 ID (kv_mdc_id below), which the radio core's key rows walk to
void codeplug_kv_begin(codeplug_kv_cursor_t *c, uint16_t lo, uint16_t hi)
{
	memset(c, 0, sizeof(*c));
	c->lo = lo;
	c->hi = hi;
}
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max);
int codeplug_kv_next(codeplug_kv_cursor_t *c, uint16_t *key, void *buf, uint16_t max)
{
	if (c->done || CODEPLUG_KEY_FORK_MDC_ID < c->lo || CODEPLUG_KEY_FORK_MDC_ID > c->hi) {
		return -1;
	}
	c->done = 1;
	uint8_t v[2];
	int n = codeplug_kv_get(CODEPLUG_KEY_FORK_MDC_ID, v, sizeof v);
	if (n < 0) {
		return -1;
	}
	*key = CODEPLUG_KEY_FORK_MDC_ID;
	if (buf != NULL) {
		memcpy(buf, v, max < (uint16_t)n ? max : (uint16_t)n);
	}
	return n;
}
static uint8_t kv_serial;	// moves when a test changes a key, as a write moves the area's
uint8_t codeplug_kv_serial(void) { return kv_serial; }
// W2WFP: the scan lists live in the settings area (w2wfp.md 18), which this test's fake codeplug has none of
int codeplug_kv_get_at(uint16_t key, uint16_t offset, void *buf, uint16_t max)
{
	(void)key;
	(void)offset;
	(void)buf;
	(void)max;
	return -1;
}

static int32_t kv_mdc_id = -1;		// the codeplug's radio MDC-1200 ID (CODEPLUG_KEY_MDC_ID), -1 absent
#if CONFIG_DTMF_RX
bool codeplug_dtmf_contact_find(const char *digits, char out[CODEPLUG_NAME_LEN + 1])
{
	(void)digits;
	out[0] = '\0';
	return false;		// no DTMF contacts in this codeplug
}
static uint8_t kv_dtmf[1 + 5 * 16 + 4];	// N2UGS: the DTMF signaling record (CODEPLUG_KEY_FORK_DTMF), [0] 0 absent
#endif
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max)
{
#if CONFIG_DTMF_RX
#if CONFIG_SELCALL
	if (key == CODEPLUG_KEY_FORK_SELCALL) {
		static const uint8_t rec[CCIR_REC_LEN] = { 1, '1', '2', '3', '4', '5', 70, 0x58, 0x02 };	// 70 ms, 600 ms
		memcpy(buf, rec, max < sizeof rec ? max : sizeof rec);
		return (int)sizeof rec;
	}
#endif
	if (key == CODEPLUG_KEY_FORK_DTMF) {
		if (kv_dtmf[0] == 0)
			return -1;
		uint16_t n = max < sizeof kv_dtmf ? max : (uint16_t)sizeof kv_dtmf;
		memcpy(buf, kv_dtmf, n);
		return (int)sizeof kv_dtmf;
	}
#endif
#if CONFIG_MDC1200
	if (key != CODEPLUG_KEY_MDC_ID || kv_mdc_id < 0) {
		return -1;
	}
#else
	if (kv_mdc_id < 0 || key != 0) {
		return -1;
	}
#endif
	uint8_t v[2] = { (uint8_t)kv_mdc_id, (uint8_t)(kv_mdc_id >> 8) };
	memcpy(buf, v, max < 2 ? max : 2);
	return 2;
}
bool codeplug_kv_write(const codeplug_kv_op_t *ops, uint8_t n) { (void)ops; (void)n; return false; }
void storage_lock(void) {}
void storage_unlock(void) {}
void storage_quick_lock(void) {}
void storage_quick_unlock(void) {}
uint16_t codeplug_channel_count(void) { return 2; }
bool codeplug_channel(uint16_t n, channel_t *out)
{
	if (n == 1) {
		*out = chan;
		return true;
	}
	if (n == 2) {
		*out = chan2;
		return true;
	}
	return false;
}
uint16_t codeplug_zone_count(void) { return 1; }
bool codeplug_zones_stored(void) { return true; }
bool codeplug_zone(uint16_t i, zone_t *out)
{
	if (i != 0) {
		return false;
	}
	*out = zone;
	return true;
}
void codeplug_radio_name(char out[CODEPLUG_NAME_LEN + 1]) { memcpy(out, cp_name, sizeof(cp_name)); }
bool codeplug_aprs(uint8_t n, codeplug_aprs_t *out)
{
	memset(out, 0, sizeof(*out));
	if (n != 1) {
		return false;
	}
	strcpy(out->comment, "RadioFoundry test");
	strcpy(out->path[0], cp_path[0]);
	strcpy(out->path[1], cp_path[1]);
	out->ssid = cp_ssid;
	out->freq_hz = cp_freq;
	return true;
}
bool codeplug_set_aprs_path(uint8_t n, const char *path1, const char *path2)
{
	if (n != 1) {
		return false;
	}
	strcpy(cp_path[0], path1);
	strcpy(cp_path[1], path2);
	cp_serial++;
	return true;
}
static unsigned cp_ssid_writes;
bool codeplug_set_aprs_ssid(uint8_t n, uint8_t ssid)
{
	if (n != 1 || ssid > 15) {
		return false;
	}
	cp_ssid = ssid;
	cp_ssid_writes++;
	cp_serial++;
	return true;
}
void codeplug_boot_text(char line1[CODEPLUG_NAME_LEN + 1], char line2[CODEPLUG_NAME_LEN + 1])
{
	line1[0] = line2[0] = '\0';
}

// The host link isn't here: aprs_host.c registers with it
#include "hostlink/hostlink.h"
void hostlink_set_tnc(const hostlink_tnc_t *tnc) { (void)tnc; }

// ---- helpers ----
static radio_sm_t sm;

static void run(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += RADIO_POLL_MS) {
		now += RADIO_POLL_MS;
		radio_sm_poll(&sm, now);
	}
}

// Run until the AFSK transmitter has started n times in all (CSMA waits a random number of slots)
static bool wait_start(int n, uint32_t max_ms)
{
	for (uint32_t t = 0; t < max_ms && hw.starts < n; t += RADIO_POLL_MS) {
		run(RADIO_POLL_MS);
	}
	return hw.starts >= n;
}

// ... and until it is back on the channel
static void wait_idle(void)
{
	for (int i = 0; i < 400 && (sm.aprs_phase != 0 || hw.keyed); i++) {
		run(RADIO_POLL_MS);
	}
}

static void req(uint8_t type, int32_t arg)
{
	radio_req_t r = { type, arg, 0 };
	radio_sm_request(&sm, &r, now);
}

static void reset(void)
{
	memset(&hw, 0, sizeof(hw));
#if CONFIG_DUAL_WATCH
	memset(&other_rx, 0, sizeof(other_rx));
#endif
	hw.noise_on_aprs = 120;
	nframes = 0;
	memset(frames, 0, sizeof(frames));
	now = 1000;
	memset(&chan, 0, sizeof(chan));
	strcpy(chan.name, "Home");
	chan.rx_hz = chan.tx_hz = CH_HZ;
	chan.mode = RADIO_MODE_FM;
	chan.bw = RADIO_BW_25K;
	chan.power = CODEPLUG_POWER_DEFAULT;
	chan2 = chan;
	strcpy(chan2.name, "Other");
	chan2.rx_hz = chan2.tx_hz = CH2_HZ;
	memset(&zone, 0, sizeof(zone));
	strcpy(zone.name, "Z");
	zone.count = 1;
	zone.channels[0] = 1;
	strcpy(cp_name, "");
	strcpy(cp_path[0], "WIDE1-1");
	strcpy(cp_path[1], "WIDE2-1");
	cp_freq = 0;
	cp_ssid = APRS_SSID_DEFAULT;
	cp_ssid_writes = 0;
	settings_init();
	radio_sm_init(&sm, now);
	aprs_set_test_call("");
}

// The fixed position (the position service's setting)
static void fixed_position(int32_t lat, int32_t lon)
{
	position_cfg_t pc;
	position_get_cfg(&pc);
	pc.fix_lat = lat;
	pc.fix_lon = lon;
	position_set_cfg(&pc, now);
}

// The settings read again, as the radio core does when they were replaced (RREQ_RELOAD)
static void reload_settings(void)
{
	settings_t st;
	settings_read(&st);
	position_load(&st);
	aprs_reload();
}

// Callsign, a fixed position, automatic beacons every interval_s
static void configure(uint16_t interval_s, bool smart)
{
	aprs_cfg_t c;
	fixed_position(490583333, -720291667);	// 49 03.50 N, 072 01.75 W
	aprs_get_cfg(&c);
	c.tx_on = true;
	c.interval_s = interval_s;
	c.smart = smart;
	c.compressed = false;
	aprs_set_cfg(&c, now);
}

static bool host_out_has(const char *needle)
{
	static uint8_t buf[2048];
	size_t n = aprs_host_output(buf, sizeof(buf) - 1);
	buf[n] = 0;
	for (size_t i = 0; i + strlen(needle) <= n; i++) {
		if (memcmp(buf + i, needle, strlen(needle)) == 0) {
			return true;
		}
	}
	return false;
}

static void rx_line(const char *tnc2)
{
	ax25_frame_t f;
	uint8_t buf[AX25_FRAME_MAX];
	CHECK(ax25_from_tnc2(tnc2, strlen(tnc2), &f));
	f.dst.h = true;
	size_t n = ax25_encode(&f, buf, sizeof(buf));
	aprs_rx_frame(buf, n, now);
}

// ---- tests ----

static void test_defaults(void)
{
	reset();
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.block == APRS_NO_CALL);		// no callsign in the settings or the codeplug
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	CHECK(!c.tx_on && c.region == APRS_REGION_NA && aprs_cfg_freq(&c) == APRS_HZ && c.ssid == 7);
	// Callsign and a position, but transmit off: nothing in an hour
	strcpy(cp_name, "Q1TST");
	fixed_position(490583333, -720291667);
	aprs_set_cfg(&c, now);
	run(3600u * 1000u);
	CHECK(hw.tx_calls == 0 && hw.starts == 0);
	aprs_get_view(&v);
	CHECK(v.block == APRS_OK && strcmp(v.call, "Q1TST-7") == 0 && v.pos_valid && v.pos_src == POSITION_SRC_FIXED);
	CHECK(hw.rx_hz == CH_HZ);
	// N0CALL (refused by name) and a name without a digit are no callsign
	CHECK(!aprs_callsign_ok("N0CALL") && !aprs_callsign_ok("QTEST") && !aprs_callsign_ok("1ABC") &&
	      aprs_callsign_ok("Q1ABC") && aprs_callsign_ok("Q2Q0AB") && aprs_callsign_ok("QK2ABC"));
}

static void test_beacon_on_air(void)
{
	reset();
	aprs_set_test_call("q1tst");
	configure(60, false);
	run(59u * 1000u);
	CHECK(hw.starts == 0 && hw.rx_hz == CH_HZ);
	CHECK(wait_start(1, 5000));
	CHECK(hw.tx_calls == 1 && hw.tx_hz == APRS_HZ && hw.starts == 1);
	CHECK(sm.view.state == RS_TX);
	CHECK(sm.view.tx_auto && !radio_view_wakes(&sm.view));	// a timed beacon leaves the screen as it is
	CHECK(nframes == 1);
	CHECK(strcmp(frames[0], "Q1TST-7>APZRDF,WIDE1-1,WIDE2-1:!4903.50N/07201.75W[RadioFoundry test") == 0);
	if (nframes > 0) {
		printf("# on air: %s\n", frames[0]);
	}
	// preamble 300 ms = 45 flags: the first frame bit starts after 360 symbols
	CHECK(hw.nbits > 45u * 8u && hw.level == APRS_LEVEL_DEFAULT);
	wait_idle();
	CHECK(hw.stops == 1 && hw.tx_off_calls == 1 && !hw.keyed && hw.rx_hz == CH_HZ && sm.view.state == RS_IDLE);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.rf_sent == 1 && v.last_why == APRS_WHY_INTERVAL);
	// the next one a minute after that one
	run(55u * 1000u);
	CHECK(hw.starts == 1);
	CHECK(wait_start(2, 8000));
}

static void test_brazil_beacon(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.region = APRS_REGION_BR;
	c.freq_hz = 145825000u;  // the saved custom frequency must not override the preset
	aprs_set_cfg(&c, now);
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 8000) && hw.tx_hz == 145570000u);
	wait_idle();
	CHECK(!hw.keyed && hw.rx_hz == CH_HZ);
}

// The test TX limit refuses a beacon whose frequency isn't on its list at key-up (APRS_RF_NO_KEY): nothing keyed, the
// radio back on the channel. With the APRS frequency on it, the beacon goes
static void test_tx_limit(void)
{
#if CONFIG_DEBUGLINK
	static const uint32_t ch[] = { CH_HZ }, both[] = { CH_HZ, APRS_HZ };
	tx_limit_info_t l0, l;
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	tx_limit_get(&l0, NULL, 0);
	CHECK(tx_limit_set(false, ch, 1));
	CHECK(aprs_send_now());
	run(8000);
	tx_limit_get(&l, NULL, 0);
	CHECK(hw.tx_calls == 0 && !hw.keyed && hw.starts == 0 && hw.rx_hz == CH_HZ);
	CHECK(l.refused == l0.refused + 1 && l.last_hz == APRS_HZ);
	CHECK(tx_limit_set(false, both, 2));
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 8000) && hw.tx_hz == APRS_HZ);
	wait_idle();
	CHECK(tx_limit_set(false, NULL, 0));
#endif
}

static void test_min_interval(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(1, false);	// asks for every second: the hard minimum is 30 s
	run(10u * 60u * 1000u);
	CHECK(hw.starts >= 18 && hw.starts <= 21);
}

static void test_busy_channel(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(60, false);
	hw.noise_on_aprs = 30;	// a carrier on 144.390
	run(61u * 1000u);
	CHECK(hw.rx_hz == APRS_HZ && hw.tx_calls == 0);	// listening
	run(10u * 1000u);
	CHECK(hw.tx_calls == 0 && hw.rx_hz == CH_HZ);	// gave up, back on the channel
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.rf_busy == 1);
	hw.noise_on_aprs = 120;
	run(20u * 1000u);	// tried again after the retry wait
	CHECK(hw.starts == 1);
}

// On a broadcast channel the beacon's carrier sense reads the channel receiver on 144.390, not the broadcast one
static void test_bcast_channel(void)
{
	reset();
	chan.rx_hz = chan.tx_hz = 100100000u;
	radio_sm_init(&sm, now);
	aprs_set_test_call("Q1TST");
	configure(60, false);
	hw.noise_on_aprs = 30;	// a carrier on 144.390; the broadcast frequency is empty
	aprs_view_t v;
	aprs_get_view(&v);
	uint32_t busy = v.rf_busy;
	run(61u * 1000u);
	CHECK(sm.view.bcast && hw.rx_hz == APRS_HZ && hw.tx_calls == 0);	// listening, and holding off
	run(10u * 1000u);
	aprs_get_view(&v);
	CHECK(hw.tx_calls == 0 && v.rf_busy == busy + 1);
	CHECK(sm.view.bcast && sm.view.state == RS_RX);	// back on the broadcast channel, listening again
}

static void test_ptt_cuts(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(60, false);
	run(60u * 1000u + 100u);	// on the APRS frequency, listening or keyed
	CHECK(hw.rx_hz == APRS_HZ || hw.keyed);
	req(RREQ_PTT, 1);
	CHECK(sm.view.state == RS_TX && hw.tx_hz == CH_HZ);	// talking on the channel
	run(3000);
	CHECK(hw.starts == 0 || hw.stops >= 1);
	req(RREQ_PTT, 0);
	run(100);
	CHECK(sm.view.state == RS_IDLE && hw.rx_hz == CH_HZ);
	run(20u * 1000u);	// the beacon goes again later
	CHECK(hw.starts >= 1);
}

#if CONFIG_DUAL_WATCH
static void test_dual_watch_beacon(void)
{
	reset();
	zone.count = 2;
	zone.channels[1] = 2;
	radio_sm_init(&sm, now);
	aprs_set_test_call("N0TST");
	configure(0, false);
	radio_req_t watch = { RREQ_SCAN, RSCAN_DUAL, 1 };
	radio_sm_request(&sm, &watch, now);
	CHECK(sm.scan.kind == SCAN_DUAL);
	for (int i = 0; i < 100 && sm.dual_at != 1; i++) {
		run(RADIO_POLL_MS);
	}
	CHECK(sm.dual_at == 1 && hw.rx_hz == CH2_HZ);
	uint32_t steps = sm.scan.steps;
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 5000));
	CHECK(sm.scan.kind == SCAN_DUAL && hw.tx_hz == APRS_HZ && hw.starts == 1);
	wait_idle();
	CHECK(sm.scan.kind == SCAN_DUAL && sm.scan.phase == SCAN_PH_LISTEN &&
	      sm.dual_at == 1 && hw.rx_hz == CH2_HZ && !hw.keyed);
	run(RADIO_SCAN_DUAL_MIN_DWELL_MS + RADIO_POLL_MS);
	CHECK(sm.dual_at == 0 && hw.rx_hz == CH_HZ);
	run(5000);
	CHECK(sm.scan.kind == SCAN_DUAL && sm.scan.steps > steps);
	// PTT still uses the selected channel after a beacon interrupted the watch.
	req(RREQ_PTT, 1);
	CHECK(sm.scan.kind == SCAN_DUAL && hw.tx_hz == CH_HZ);
	req(RREQ_PTT, 0);
	// A regular zone scan still holds a queued packet until the scan stops.
	req(RREQ_SCAN, RSCAN_STOP);
	req(RREQ_SCAN, RSCAN_ZONE);
	CHECK(sm.scan.kind == SCAN_ZONE && aprs_send_now());
	run(5000);
	CHECK(sm.scan.kind == SCAN_ZONE && hw.starts == 1);
	req(RREQ_SCAN, RSCAN_STOP);
	CHECK(wait_start(2, 5000) && hw.tx_hz == APRS_HZ);
	wait_idle();
}

static void test_dual_receiver_beacon(void)
{
	reset();
	zone.count = 2;
	zone.channels[1] = 2;
	radio_sm_init(&sm, now);
	aprs_set_test_call("N0TST");
	configure(0, false);
	other_rx.up = true;
	radio_req_t watch = { RREQ_SCAN, RSCAN_DUAL, 1 };
	radio_sm_request(&sm, &watch, now);
	CHECK(sm.rx2_on && other_rx.hz == CH2_HZ && hw.rx_hz == CH_HZ);
	other_rx.active = true;
	CHECK(aprs_send_now());
	run(5000);
	CHECK(hw.starts == 0 && sm.rx2_on && other_rx.stops == 0);
	int tunes = other_rx.tunes;
	other_rx.active = false;
	CHECK(wait_start(1, 5000));
	CHECK(!sm.rx2_on && other_rx.stops == 1 && hw.tx_hz == APRS_HZ);
	wait_idle();
	CHECK(sm.scan.kind == SCAN_DUAL && sm.scan.phase == SCAN_PH_LISTEN && sm.rx2_on && other_rx.tunes == tunes + 1 &&
	      other_rx.hz == CH2_HZ && hw.rx_hz == CH_HZ);
}

static void test_dual_watch_beacon_abort(void)
{
	reset();
	zone.count = 2;
	zone.channels[1] = 2;
	radio_sm_init(&sm, now);
	aprs_set_test_call("N0TST");
	configure(0, false);
	radio_req_t watch = { RREQ_SCAN, RSCAN_DUAL, 1 };
	radio_sm_request(&sm, &watch, now);
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 5000));
	uint8_t at = sm.dual_at;
	req(RREQ_POWER, 1);	// abort without ending the watch or keying PTT
	CHECK(sm.aprs_phase == 0 && sm.scan.kind == SCAN_DUAL && sm.scan.phase == SCAN_PH_LISTEN && !hw.keyed);
	CHECK(hw.rx_hz == (at == 0 ? CH_HZ : CH2_HZ));
	run(RADIO_SCAN_DUAL_MIN_DWELL_MS + RADIO_POLL_MS);
	CHECK(sm.dual_at != at);
}
#endif
// PTT over a beacon on a channel with its tone burst on: the beacon gives way and the fresh key-up opens with the burst
// (the beacon's RS_TX is the radio's own transmission, not the user's)
static void test_ptt_cuts_burst(void)
{
#if CONFIG_FM_TX_TONES
	reset();
	aprs_set_test_call("Q1TST");
	configure(60, false);
	chan.tone_burst = true;
	req(RREQ_ZONE_POS, 0);
	run(50);
	CHECK(sm.view.ch.tone_burst);
	run(59u * 1000u);
	CHECK(wait_start(1, 5000));
	CHECK(sm.view.state == RS_TX && sm.view.tx_auto && hw.tx_hz == APRS_HZ && hw.tone_hz == 0);
	req(RREQ_PTT, 1);
	CHECK(sm.view.state == RS_TX && !sm.view.tx_auto && hw.tx_hz == CH_HZ);
	CHECK(sm.view.tone_burst && hw.tone_hz == RADIO_BURST_HZ);
	run(RADIO_BURST_MIN_MS + 20);
	radio_sm_tick(&sm, now);	// the burst's timer runs on the tick, which run() doesn't drive
	CHECK(sm.view.state == RS_TX && !sm.view.tone_burst && hw.tone_hz == 0);	// the microphone follows
	req(RREQ_PTT, 0);
	run(300);
	CHECK(sm.view.state == RS_IDLE && hw.rx_hz == CH_HZ);
#endif
}

static void test_not_amateur(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(60, false);
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.region = APRS_REGION_CUSTOM;
	c.freq_hz = 150000000u;		// in the radio's band, not amateur
	aprs_set_cfg(&c, now);
	run(10u * 60u * 1000u);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.block == APRS_NOT_AMATEUR && hw.tx_calls == 0);
	// The band edges, 33 cm included
	CHECK(aprs_amateur_hz(144000000u) && aprs_amateur_hz(450000000u) && !aprs_amateur_hz(450000001u));
	CHECK(aprs_amateur_hz(902000000u) && aprs_amateur_hz(927500000u) && aprs_amateur_hz(928000000u));
	CHECK(!aprs_amateur_hz(901999999u) && !aprs_amateur_hz(928000001u));
	c.freq_hz = 144800000u;
	aprs_set_cfg(&c, now);
	run(30u * 1000u);
	CHECK(wait_start(1, 40000) && hw.tx_calls == 1 && hw.tx_hz == 144800000u);
}

static void test_manual_and_ptt_trigger(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);	// no interval
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.tx_on = false;
	aprs_set_cfg(&c, now);
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 5000));
	wait_idle();
	// after PTT, with automatic beacons on
	c.tx_on = true;
	c.after_ptt = true;
	aprs_set_cfg(&c, now);
	run(200u * 1000u);
	CHECK(hw.starts == 1);
	req(RREQ_PTT, 1);
	run(2000);
	req(RREQ_PTT, 0);
	CHECK(wait_start(2, 6000));
	wait_idle();
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.last_why == APRS_WHY_PTT);
	// again right away: the gap isn't reached
	req(RREQ_PTT, 1);
	run(2000);
	req(RREQ_PTT, 0);
	run(5000);
	CHECK(hw.starts == 2);
#if !CONFIG_APRS_DMR
	// A build without the DMR backend (this one) has one way out: "Send via: DMR" left in the settings by another
	// build is not asked, and the beacon goes out on RF
	c.tx_on = false;
	c.via = APRS_VIA_DMR;
	aprs_set_cfg(&c, now);
	run(200u * 1000u);
	CHECK(aprs_send_now());
	CHECK(wait_start(3, 5000));
	wait_idle();
	aprs_get_view(&v);
	CHECK(v.dmr_sent == 0 && v.dmr_failed == 0);
	c.via = APRS_VIA_RF;
	aprs_set_cfg(&c, now);
#endif
}

// APRS keys at the radio's current power level, a temporary change included (it used the settings' default, so a
// radio stepped down to its lowest level still sent APRS at the default power)
static void test_tx_power(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	CHECK(sm.view.power == 0);
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 5000));
	CHECK(hw.tx_power == 0);
	CHECK(sm.view.aprs_tx && sm.view.state == RS_TX);
	wait_idle();
	CHECK(!sm.view.aprs_tx);
	req(RREQ_POWER, 1);		// temporary: H
	CHECK(sm.view.power == 1 && sm.view.temporary);
	run(6000);			// past the 5 s "send now" repeat guard
	CHECK(aprs_send_now());
	CHECK(wait_start(2, 5000));
	CHECK(hw.tx_power == 1);
	CHECK(sm.view.aprs_tx);
	wait_idle();
	CHECK(!sm.view.aprs_tx && sm.view.power == 1 && hw.rx_hz == CH_HZ);
}

// APRS's own power setting (aprs_power, 0 = the radio's level) overrides the radio's current level
static void test_tx_power_own(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.power = 2;			// level 2 of 2: H
	aprs_set_cfg(&c, now);
	CHECK(sm.view.power == 0);
	CHECK(aprs_send_now());
	CHECK(wait_start(1, 5000));
	CHECK(hw.tx_power == 1);
	CHECK(sm.view.aprs_tx);
	wait_idle();
	CHECK(!sm.view.aprs_tx && sm.view.power == 0);	// the radio's own level is untouched
	CHECK(aprs_tx_power(0) == 1);
	c.power = 1;
	aprs_set_cfg(&c, now);
	CHECK(aprs_tx_power(1) == 0);
	c.power = 0;
	aprs_set_cfg(&c, now);
	CHECK(aprs_tx_power(1) == 1);
}

static void test_host_kiss_nmea(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.kiss = true;
	c.to_is = true;
	c.tx_on = true;
	c.interval_s = 600;
	c.smart = true;
	c.compressed = true;
	aprs_set_cfg(&c, now);
	CHECK(aprs_host_claims(0xC0) && aprs_host_claims('$') && !aprs_host_claims('R'));
	// NMEA from the host: the position, moving at 22.4 kn
	const char *rmc = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n";
	aprs_host_feed((const uint8_t *)rmc, strlen(rmc), now);
	run(100);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.pos_valid && v.pos_src == POSITION_SRC_HOST && v.lat == 481173000 && v.speed_kmh == 41 && v.course == 84);
	// a KISS data frame from the host, from our call (another SSID)
	ax25_frame_t f;
	uint8_t frame[AX25_FRAME_MAX], kiss[2 * AX25_FRAME_MAX];
	const char *line = "Q1TST-9>APRS,WIDE2-1:>from the host";
	CHECK(ax25_from_tnc2(line, strlen(line), &f));
	f.dst.h = true;
	size_t n = ax25_encode(&f, frame, sizeof(frame));
	size_t k = kiss_encode(KISS_CMD_DATA, frame, n, kiss, sizeof(kiss));
	nframes = 0;
	aprs_host_feed(kiss, k, now);
	CHECK(wait_start(hw.starts + 1, 5000));
	wait_idle();
	bool seen = false;
	for (int i = 0; i < nframes; i++) {
		seen = seen || strcmp(frames[i], line) == 0;
	}
	CHECK(seen);
	run(3000);
	// someone else's call: refused
	line = "Q1ABC>APRS:>not ours";
	CHECK(ax25_from_tnc2(line, strlen(line), &f));
	n = ax25_encode(&f, frame, sizeof(frame));
	CHECK(!aprs_host_frame(frame, n, now));
	// the rate limit: a burst of 3, then one per 10 s
	line = "Q1TST>APRS:>burst";
	CHECK(ax25_from_tnc2(line, strlen(line), &f));
	n = ax25_encode(&f, frame, sizeof(frame));
	int ok = 0;
	for (int i = 0; i < 6; i++) {
		ok += aprs_host_frame(frame, n, now) ? 1 : 0;
		run(2000);
	}
	CHECK(ok >= 2 && ok <= 4);
	// our beacon also went to APRS-IS as a 'G' line
	host_out_has("");
	CHECK(aprs_send_now());
	run(1000);
	CHECK(host_out_has("GQ1TST-7>APZRDF,TCPIP*:!/"));	// compressed, no messaging (no receive path)
}

// The last try's ack wait ends while the frequency is blocked: the message is over, not pending forever
static void test_message_ends_blocked(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	CHECK(aprs_send_message("Q1ABC-9", "Hello"));
	CHECK(wait_start(1, 5000));
	wait_idle();
	CHECK(wait_start(2, 35u * 1000u));
	wait_idle();
	CHECK(wait_start(3, 65u * 1000u));
	wait_idle();
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.region = APRS_REGION_CUSTOM;
	c.freq_hz = 150000000u;		// not amateur: nothing can be sent now
	aprs_set_cfg(&c, now);
	run(125u * 1000u);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.block == APRS_NOT_AMATEUR && !v.msg_pending && hw.starts == 3);
}

static void test_messages(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	CHECK(!aprs_send_message("Q1ABC-9", ""));
	CHECK(!aprs_send_message("not a call", "Hello"));
	CHECK(!aprs_send_message("Q1ABC-9", "Line\nTwo"));
	CHECK(!aprs_send_message(NULL, "Hello"));
	aprs_cfg_t cfg;
	aprs_get_cfg(&cfg);
	aprs_cfg_t bad = cfg;
	bad.region = APRS_REGION_CUSTOM;
	bad.freq_hz = 150000000u;
	aprs_set_cfg(&bad, now);
	CHECK(!aprs_send_message("Q1ABC-9", "Hello"));
	aprs_set_cfg(&cfg, now);
	CHECK(aprs_send_message("Q1ABC-9", "Hello"));
	CHECK(aprs_send_message("Q1ABC-9", "Again"));	// newest message replaces the pending retry
	CHECK(wait_start(1, 5000));
	CHECK(nframes == 1);
	char msgno[8] = "";
	const char *brace = nframes > 0 ? strchr(frames[0], '{') : NULL;
	CHECK(brace != NULL && strstr(frames[0], "::Q1ABC-9  :Again{") != NULL);
	if (brace != NULL) {
		strncpy(msgno, brace + 1, sizeof(msgno) - 1);
	}
	wait_idle();
	run(28u * 1000u);
	CHECK(wait_start(2, 6000));	// no ack: tried again at 30 s
	wait_idle();
#if CONFIG_APRS_RX
	// the ack comes: no third try
	char ack[64];
	snprintf(ack, sizeof(ack), "Q1ABC-9>APRS::Q1TST-7  :ack%s", msgno);
	rx_line(ack);
	run(200u * 1000u);
	CHECK(hw.starts == 2);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.msg_acked || !v.msg_pending);
	// a message to us: kept and acked
	nframes = 0;
	rx_line("Q1ABC-9>APRS,WIDE1-1::Q1TST-7  :Hi there{42");
	CHECK(wait_start(3, 5000));
	wait_idle();
	CHECK(aprs_msg_count() == 1);
	aprs_msg_t m;
	CHECK(aprs_msg(0, &m) && strcmp(m.from, "Q1ABC-9") == 0 && strcmp(m.text, "Hi there") == 0);
	CHECK(nframes == 1 && strstr(frames[0], "::Q1ABC-9  :ack42") != NULL);
	// its retry: acked again, not kept twice
	rx_line("Q1ABC-9>APRS,WIDE1-1::Q1TST-7  :Hi there{42");
	CHECK(wait_start(4, 5000));
	wait_idle();
	CHECK(aprs_msg_count() == 1 && nframes == 2);
#else
	(void)rx_line;
#endif
}

// Messages from APRS-IS reach RF through an iGate as third-party packets ("}SRC>DST,TCPIP,IGATE*:info"): the message
// inside is from SRC, kept and acked to SRC; the station list holds the iGate, the station actually heard

// N2UGS: M17 text messages kept in the same store (docs/spec/m17.md 9): beside APRS ones, newest first, tagged by
// source, ours read and marked when they fail, the store's sequence moving with each, the oldest dropped when full
static void test_m17_store(void)
{
#if CONFIG_APRS_RX
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	aprs_view_t v;
	aprs_get_view(&v);
	uint16_t seq0 = v.store_seq;
	rx_line("Q1ABC-9>APQRX,WIDE2-1::Q1TST-7  :Hi from APRS{12");
	CHECK(wait_start(1, 5000));
	wait_idle();
	aprs_msg_store(APRS_MSG_SRC_M17, "N0CALL", "ALL", "CQ M17", 0, 1000);
	aprs_msg_store(APRS_MSG_SRC_M17, "W1AW", "", "QSL", APRS_MSG_F_SENT, 2000);
	aprs_get_view(&v);
	CHECK(aprs_msg_count() == 3 && v.unread == 2 && (uint16_t)(v.store_seq - seq0) == 3);
	aprs_msg_t m;
	CHECK(aprs_msg_peek(0, &m) && m.src == APRS_MSG_SRC_M17 && m.flags == APRS_MSG_F_SENT && m.read &&
	      strcmp(m.from, "W1AW") == 0 && strcmp(m.text, "QSL") == 0 && m.ms == 2000);
	CHECK(aprs_msg_peek(1, &m) && m.src == APRS_MSG_SRC_M17 && !m.read && strcmp(m.from, "N0CALL") == 0 &&
	      strcmp(m.to, "ALL") == 0 && strcmp(m.text, "CQ M17") == 0);
	CHECK(aprs_msg_peek(2, &m) && m.src == APRS_MSG_SRC_APRS && m.flags == 0 && strcmp(m.from, "Q1ABC-9") == 0);
	// ours failed: marked, the sequence moves (the UI's warning)
	aprs_msg_sent_failed();
	aprs_get_view(&v);
	CHECK(aprs_msg_peek(0, &m) && (m.flags & APRS_MSG_F_FAILED) && (uint16_t)(v.store_seq - seq0) == 4);
	// a heard one on top: nothing to mark
	aprs_msg_store(APRS_MSG_SRC_M17, "N0CALL", "Q1TST", "Direct", 0, 3000);
	uint16_t s1 = v.store_seq;
	aprs_msg_sent_failed();
	aprs_get_view(&v);
	CHECK(v.store_seq == (uint16_t)(s1 + 1u) && aprs_msg_peek(0, &m) && !(m.flags & APRS_MSG_F_FAILED));
	// read and delete as the Messages screens do
	CHECK(aprs_msg(0, &m) && aprs_msg_peek(0, &m) && m.read);
	// a long text is cut to the store's 67
	char longtext[120];
	memset(longtext, 'x', sizeof longtext - 1u);
	longtext[sizeof longtext - 1u] = '\0';
	aprs_msg_store(APRS_MSG_SRC_M17, "N0CALL", "ALL", longtext, 0, 4000);
	CHECK(aprs_msg_peek(0, &m) && strlen(m.text) == sizeof m.text - 1u);
	// full: the oldest (the APRS one) went
	CHECK(aprs_msg_count() == APRS_MESSAGES);
	for (uint8_t i = 0; aprs_msg_peek(i, &m); i++)
		CHECK(m.src == APRS_MSG_SRC_M17);
	CHECK(aprs_msg_delete(0) && aprs_msg_count() == APRS_MESSAGES - 1u);
#endif
}

static void test_third_party_messages(void)
{
#if CONFIG_APRS_RX
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	nframes = 0;
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1ABC-9>APQRX,TCPIP,Q1GTE*::Q1TST-7  :From the net{77");
	CHECK(wait_start(1, 5000));
	wait_idle();
	CHECK(aprs_msg_count() == 1);
	aprs_msg_t m;
	CHECK(aprs_msg(0, &m) && strcmp(m.from, "Q1ABC-9") == 0 && strcmp(m.text, "From the net") == 0 &&
	      strcmp(m.msgno, "77") == 0);
	CHECK(nframes == 1 && strstr(frames[0], "::Q1ABC-9  :ack77") != NULL);
	// its retry: acked again, not kept twice
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1ABC-9>APQRX,TCPIP,Q1GTE*::Q1TST-7  :From the net{77");
	CHECK(wait_start(2, 5000));
	wait_idle();
	CHECK(aprs_msg_count() == 1 && nframes == 2);
	// the station list: the iGate, not the Internet station (which must not count as heard on RF)
	aprs_station_t s;
	bool gate = false, inner = false;
	for (uint8_t i = 0; aprs_station(i, &s); i++) {
		gate |= strcmp(s.call, "Q1GTE") == 0;
		inner |= strcmp(s.call, "Q1ABC-9") == 0;
	}
	CHECK(gate && !inner);
	// to another station, malformed, our own message gated back, nested: ignored, nothing sent
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1ABC-9>APQRX,TCPIP,Q1GTE*::Q1XYZ    :Not ours{78");
	rx_line("Q1GTE>APDW17,WIDE2*:}garbage");
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1ABC>:");
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1TST-7>APZRDF,TCPIP,Q1GTE*::Q1TST-7  :Echo{79");
	rx_line("Q1GTE>APDW17,WIDE2*:}Q1GTF>APDW17,TCPIP,Q1GTE*:}Q1ABC-9>APQRX,TCPIP,Q1GTF*::Q1TST-7  :Nested{80");
	run(10u * 1000u);
	CHECK(aprs_msg_count() == 1 && nframes == 2 && hw.starts == 2);
	// the ack of our message to an Internet station comes back wrapped too: no more retries
	CHECK(aprs_send_message("Q1ABC-9", "To the net"));
	CHECK(wait_start(3, 5000));
	char msgno[8] = "";
	const char *brace = strchr(frames[nframes - 1], '{');
	CHECK(brace != NULL);
	if (brace != NULL) {
		strncpy(msgno, brace + 1, sizeof(msgno) - 1);
	}
	wait_idle();
	char ack[96];
	snprintf(ack, sizeof(ack), "Q1GTE>APDW17,WIDE2*:}Q1ABC-9>APRS,TCPIP,Q1GTE*::Q1TST-7  :ack%s", msgno);
	rx_line(ack);
	run(200u * 1000u);
	CHECK(hw.starts == 3);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.msg_acked);
#endif
}

static void test_message_options(void)
{
	reset();
	aprs_set_test_call("N0TST");
	configure(0, false);
	fixed_position(0, 0);
	CHECK(!aprs_send_message_opts("K1ABC-9", "Here", APRS_MSG_POSITION));
	fixed_position(490583333, -720291667);
	char long_text[APRS_MSG_TEXT_MAX + 1];
	memset(long_text, 'x', sizeof(long_text) - 1u);
	long_text[sizeof(long_text) - 1u] = '\0';
	CHECK(!aprs_send_message_opts("K1ABC-9", long_text, APRS_MSG_POSITION));
	CHECK(aprs_send_message_opts("K1ABC-9", "Here", APRS_MSG_POSITION));
	CHECK(wait_start(1, 5000));
	CHECK(strstr(frames[0], "::K1ABC-9  :Here @49.0583N 072.0292W") != NULL);
	CHECK(strchr(frames[0], '{') == NULL);
	wait_idle();
	run(200u * 1000u);
	CHECK(hw.starts == 1);
	CHECK(aprs_send_message_opts("K1ABC-9", "Ack me", APRS_MSG_ACK));
	CHECK(wait_start(2, 5000));
	CHECK(strstr(frames[1], "::K1ABC-9  :Ack me{") != NULL);
}

static void test_message_replaces_pending(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	CHECK(aprs_send_message("Q1ABC-9", "First"));
	CHECK(wait_start(1, 5000));
	wait_idle();
	CHECK(aprs_send_message("K1ABC-9", "Second"));
	CHECK(wait_start(2, 5000));
	CHECK(strstr(frames[1], "::K1ABC-9  :Second{") != NULL);
	wait_idle();
	run(28u * 1000u);
	CHECK(wait_start(3, 6000));
	CHECK(strstr(frames[2], "::K1ABC-9  :Second{") != NULL);
}

#if CONFIG_APRS_RX
static void test_message_rejection(void)
{
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	CHECK(aprs_send_message("Q1ABC-9", "Hello"));
	CHECK(wait_start(1, 5000));
	const char *brace = strchr(frames[0], '{');
	CHECK(brace != NULL);
	char rej[64];
	snprintf(rej, sizeof(rej), "Q1ABC-9>APRS::Q1TST-7  :rej%s", brace != NULL ? brace + 1 : "");
	wait_idle();
	rx_line(rej);
	run(200u * 1000u);
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(!v.msg_pending && !v.msg_acked);
	CHECK(hw.starts == 1);
	CHECK(aprs_send_message("Q1ABC-9", "Another"));
}
#endif

#if CONFIG_APRS_RX
static void test_stations_digi_igate(void)
{
	reset();
	uint8_t last[AX25_FRAME_MAX];
	CHECK(aprs_last_frame(last, sizeof last) == 0);
	int16_t pcm_scope[APRS_SCOPE_SAMPLES], snap[APRS_SCOPE_SAMPLES];
	uint32_t seq = 0, stamp = 0;
	for (unsigned i = 0; i < APRS_SCOPE_SAMPLES; ++i) pcm_scope[i] = (int16_t)(i * 10u);
	aprs_rx_audio(pcm_scope, APRS_SCOPE_SAMPLES / 2u, now);
	CHECK(!aprs_scope_snapshot(snap, &seq, &stamp));
	aprs_rx_audio(pcm_scope + APRS_SCOPE_SAMPLES / 2u, APRS_SCOPE_SAMPLES / 2u, now);
	CHECK(aprs_scope_snapshot(snap, &seq, &stamp) && seq && stamp == now);
	CHECK(memcmp(pcm_scope, snap, sizeof snap) == 0);
	aprs_set_test_call("Q1TST");
	configure(0, false);
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.digi = 1;		// fill-in
	c.kiss = true;
	c.igate = true;
	c.igate_tx = true;
	aprs_set_cfg(&c, now);
	host_out_has("");
	rx_line("Q1ABC-9>APZRDF,WIDE1-1,WIDE2-1:=4903.50N/07201.75W>Mobile");
	size_t last_n = aprs_last_frame(last, sizeof last);
	ax25_frame_t decoded;
	CHECK(last_n && ax25_decode(last, last_n, &decoded));
	CHECK(aprs_last_frame(last, 1) == 0);
	CHECK(aprs_station_count() == 1);
	aprs_station_t s;
	CHECK(aprs_station(0, &s) && strcmp(s.call, "Q1ABC-9") == 0 && s.has_pos && s.direct && s.sym_code == '>');
	// gated to APRS-IS with our q construct; the raw frame to the KISS host too
	CHECK(host_out_has("GQ1ABC-9>APZRDF,WIDE1-1,WIDE2-1,qAR,Q1TST-7:=4903.50N/07201.75W>Mobile"));
	// digipeated (fill-in): our call in the path, used (TNC2 stars the last used entry)
	CHECK(wait_start(1, 5000));
	wait_idle();
	CHECK(nframes == 1 && strcmp(frames[0], "Q1ABC-9>APZRDF,Q1TST-7,WIDE1*,WIDE2-1:=4903.50N/07201.75W>Mobile") == 0);
	// a message from APRS-IS for the station we just heard: to RF as a third-party packet
	nframes = 0;
	const char *is = "Q9WXY>APRS,TCPIP*,qAC,TIER2::Q1ABC-9  :From the net{7";
	aprs_host_is_line(is, strlen(is), now);
	CHECK(wait_start(2, 5000));
	wait_idle();
	CHECK(nframes == 1 && strcmp(frames[0], "Q1TST-7>APZRDF:}Q9WXY>APRS,TCPIP,Q1TST-7*::Q1ABC-9  :From the net{7") == 0);
	// RFONLY stays local
	rx_line("Q2DEF>APRS,RFONLY:>local only");
	CHECK(!host_out_has("Q2DEF"));
}
#endif

#if CONFIG_APRS_RX
static unsigned station_locks, station_unlocks;
static bool station_locked;

static void station_lock(void)
{
	CHECK(!station_locked);
	station_locked = true;
	station_locks++;
}

static void station_unlock(void)
{
	CHECK(station_locked);
	station_locked = false;
	if (++station_unlocks == 2) {
		// Trap for a lookup that locks more than once (the old count-then-rows scan): a packet moves A to the
		// front between reads, so that scan misses A and the find CHECK below fails. One locked copy never gets here.
		aprs_set_lock(NULL, NULL);
		rx_line("Q1ABC-9>APRS:>Moved");
	}
}

static void test_station_lookup(void)
{
	reset();
	rx_line("Q1ABC-9>APRS:>First");
	rx_line("Q1ABC-8>APRS:>Second");
	station_locks = station_unlocks = 0;
	station_locked = false;
	aprs_set_lock(station_lock, station_unlock);
	aprs_station_t s;
	CHECK(ui_svc_aprs_station_find("Q1ABC-9", &s) && strcmp(s.call, "Q1ABC-9") == 0);
	CHECK(station_locks == 1 && station_unlocks == 1 && !station_locked);
	aprs_set_lock(NULL, NULL);
	CHECK(aprs_station_count() == 2);
	CHECK(!ui_svc_aprs_station_find("Q1ABC", &s));
	CHECK(!ui_svc_aprs_station_find("Q1ABC-7", &s));
	CHECK(!ui_svc_aprs_station_find("q1abc-9", &s));
	// The 24-byte retained field holds 23 comment bytes and the terminator.
	rx_line("Q1ABC-9>APRS:=4903.50N/07201.75W>12345678901234567890123EXCESS");
	CHECK(ui_svc_aprs_station_find("Q1ABC-9", &s));
	CHECK(sizeof s.text == 24 && strlen(s.text) == 23);
	CHECK(strcmp(s.text, "12345678901234567890123") == 0);
}

// The range Stations heard shows (ui_svc_aprs_range): from our position as position_now gives it, to the
// station's. EP: our position none / fixed / GPS (GPS wins in Auto) x the station's none / valid. BVA: the same
// spot is 0 m; 10 minutes of latitude due north is 18.5 km at bearing 0
static void test_station_range(void)
{
	aprs_station_t far, here, nopos;
	uint32_t m = 1;
	uint16_t deg = 1;

	reset();
	aprs_set_test_call("Q1TST");
	rx_line("Q1ABC-9>APZRDF:=4913.50N/07201.75W>North");	// 10' north of the fixed position
	rx_line("Q1ABC-8>APZRDF:=4903.50N/07201.75W>Here");	// on it
	rx_line("Q1ABC-7>APZRDF:>Status only");
	CHECK(aprs_station_count() == 3);
	CHECK(ui_svc_aprs_station_find("Q1ABC-9", &far) && far.has_pos);
	rx_line("Q1ABC-8>APZRDF:>New packet");
	CHECK(aprs_station(0, &here) && strcmp(here.call, "Q1ABC-8") == 0);
	CHECK(ui_svc_aprs_station_find("Q1ABC-9", &far) && strcmp(far.call, "Q1ABC-9") == 0);
	CHECK(!ui_svc_aprs_station_find("Q1NONE", &nopos));
	rx_line("Q1ABC-7>APZRDF:>Status only");
	CHECK(aprs_station(2, &far) && far.has_pos && aprs_station(1, &here) && here.has_pos);
	CHECK(aprs_station(0, &nopos) && !nopos.has_pos);
	// our position: none
	CHECK(!ui_svc_aprs_range(&far, &m, &deg) && !ui_svc_aprs_range(&nopos, &m, &deg));
	// fixed
	configure(0, false);
	CHECK(ui_svc_aprs_range(&far, &m, &deg) && m > 18450 && m < 18600 && deg == 0);
	CHECK(ui_svc_aprs_range(&here, &m, &deg) && m < 5);	// the APRS position's 0.01' rounding, about 1 m
	CHECK(!ui_svc_aprs_range(&nopos, &m, &deg));
	// GPS (48 07.038 N 011 31.000 E) wins over the fixed position: the station is across the Atlantic, to the west
	const char *rmc = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
	position_nmea(rmc, strlen(rmc), true, now);
	run(100);
	CHECK(ui_svc_aprs_range(&here, &m, &deg) && m > 5814000 && m < 5816000 && deg == 305);	// haversine: 5815.2 km, 304.6
	CHECK(!ui_svc_aprs_range(&nopos, &m, &deg));
	// EP on the packet that carries a position: an object or an item is somewhere else than its sender. A station
	// with a position keeps it (and its range); one heard sending only objects and items has none
	reset();
	aprs_set_test_call("Q1TST");
	configure(0, false);
	rx_line("Q1ABC-9>APZRDF:=4913.50N/07201.75W>North");
	rx_line("Q1ABC-9>APZRDF:;LEADER   *092345z4803.50N/07001.75W>Object far away");
	rx_line("Q1ABC-9>APZRDF:)AID#2!4703.50N/07101.75W>Item far away");
	rx_line("Q1ABC-9>APZRDF:;LEADER   _092345z4803.50N/07001.75W>Object deleted");
	rx_line("Q1OBJ>APZRDF:;MARKER   *092345z4803.50N/07001.75W>Object only");
	rx_line("Q1OBJ>APZRDF:)AID#3!4703.50N/07101.75W>Item only");
	CHECK(aprs_station_count() == 2 && aprs_station(1, &far) && strcmp(far.call, "Q1ABC-9") == 0);
	CHECK(far.count == 4 && far.has_pos && far.lat == 492250000);
	CHECK(ui_svc_aprs_range(&far, &m, &deg) && m > 18450 && m < 18600 && deg == 0);
	CHECK(aprs_station(0, &nopos) && strcmp(nopos.call, "Q1OBJ") == 0 && nopos.count == 2 && !nopos.has_pos);
	CHECK(!ui_svc_aprs_range(&nopos, &m, &deg));
	// The position's time: packets without one later move heard_ms on, not pos_ms (the row shows pos_ms's age)
	uint32_t t0 = now;
	now += 600000;
	rx_line("Q1ABC-9>APZRDF:>Status, no position");
	CHECK(aprs_station(0, &far) && strcmp(far.call, "Q1ABC-9") == 0 && far.heard_ms == now && far.pos_ms == t0);
	CHECK(far.has_pos && ui_svc_aprs_range(&far, &m, &deg) && m > 18450 && m < 18600);
	rx_line("Q1ABC-9>APZRDF:=4923.50N/07201.75W>Further north");
	CHECK(aprs_station(0, &far) && far.pos_ms == now && ui_svc_aprs_range(&far, &m, &deg) && m > 37000 && m < 37200);

	// BVA on the position's age (STATION_POS_MS, 24 h): packets without a position keep the entry fresh, the
	// position goes at 24 h (so its age never wraps at 2^32 ms), across the clock's own wrap too
	static const uint32_t starts[] = { 1000, 0xFFFFFFFFu - 3600000u };	// the 2nd wraps 1 h into the day
	for (size_t k = 0; k < sizeof starts / sizeof starts[0]; k++) {
		reset();
		aprs_set_test_call("Q1TST");
		configure(0, false);
		now = starts[k];
		rx_line("Q1ABC-9>APZRDF:=4913.50N/07201.75W>North");
		t0 = now;
		for (int h = 1; h < 24; h++) {	// a status every hour
			now = t0 + (uint32_t)h * 3600000u;
			rx_line("Q1ABC-9>APZRDF:>Status");
			run(RADIO_POLL_MS);
		}
		now = t0 + 24u * 3600000u - RADIO_POLL_MS - 1u;	// 1 ms inside the day after this poll
		run(RADIO_POLL_MS);
		CHECK(aprs_station(0, &far) && far.has_pos && ui_svc_aprs_range(&far, &m, &deg) && m > 18450 && m < 18600);
		run(RADIO_POLL_MS);				// a day old: gone
		CHECK(aprs_station(0, &far) && !far.has_pos && !ui_svc_aprs_range(&far, &m, &deg));
		now = t0 + 0x80000000u;				// still sending, the old position doesn't come back
		rx_line("Q1ABC-9>APZRDF:>Status");
		run(RADIO_POLL_MS);
		CHECK(aprs_station_count() == 1 && aprs_station(0, &far) && !far.has_pos && far.heard_ms == now - RADIO_POLL_MS);
		rx_line("Q1ABC-9>APZRDF:=4913.50N/07201.75W>North");	// a new one counts again
		CHECK(aprs_station(0, &far) && far.has_pos && far.pos_ms == now);
	}
}
#endif

// The position DMR GPS Info takes (position_now): the fixed position, the setting, ambiguity; and DMR callers'
// positions in the station list
static void test_dmr_position(void)
{
	aprs_cfg_t c;
	int32_t lat, lon;
	uint32_t err;
	bool send = true;

	reset();
	CHECK(!position_now(&lat, &lon, &err, &send, now) && !send);	// no position, setting off by default
	configure(0, false);
	CHECK(position_now(&lat, &lon, &err, &send, now) && lat == 490583333 && lon == -720291667 && err == 200 &&
	      !send);
	position_cfg_t pc;
	position_get_cfg(&pc);
	pc.dmr_gps = true;
	pc.ambiguity = 2;	// whole minutes: the middle of the minute, about 1.9 km
	position_set_cfg(&pc, now);
	CHECK(position_now(&lat, &lon, &err, &send, now) && send && err == 1852);
	CHECK(lat == 490583334 && lon == -720250000);	// 49 03.5 N (already mid-minute), 072 01.5 W
	// APRS over DMR blurs the exact position the same way (position_blur)
	int32_t blat = 490583333, blon = -720291667;
	uint32_t berr = 0;
	position_blur(&blat, &blon, POSITION_SRC_FIXED, &berr);
	CHECK(blat == lat && blon == lon && berr == 1852);
	// An APRS save leaves the position settings as they are, and both come back from the store
	aprs_get_cfg(&c);
	c.via = APRS_VIA_BOTH;
	aprs_set_cfg(&c, now);
	reload_settings();
	run(200);
	position_get_cfg(&pc);
	aprs_get_cfg(&c);
	CHECK(pc.dmr_gps && pc.ambiguity == 2 && pc.fix_lat == 490583333 && c.via == APRS_VIA_BOTH);
#if CONFIG_APRS_RX
	uint8_t n0 = aprs_station_count();
	aprs_dmr_heard(9997040, "qd9xyz Bob", 337490000, -843880000, now);
	aprs_dmr_heard(9997040, "qd9xyz Bob", 337490000, -843880000, now + 1000);	// the same: not counted again
	aprs_dmr_heard(9990001, "", 337000000, -843000000, now);
	aprs_dmr_heard(9990002, "Not a call", 337000000, -843000000, now);
	aprs_station_t st;
	CHECK(aprs_station_count() == n0 + 3);
	CHECK(aprs_station(0, &st) && strcmp(st.call, "9990002") == 0 && st.has_pos);
	CHECK(aprs_station(1, &st) && strcmp(st.call, "9990001") == 0);
	CHECK(aprs_station(2, &st) && strcmp(st.call, "QD9XYZ") == 0 && st.count == 1 && st.lat == 337490000 &&
	      st.pos_ms == now);	// the position's time, as for RF stations
#endif
}

// Settings > Location > GPS (position_gps_enable): a board fix is the position while the setting is on, and with it off
// the fix is gone at once (not 60 s later) and new sentences from the driver are ignored
static void test_gps_setting(void)
{
	const char *rmc = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
	aprs_view_t v;

	reset();
	configure(0, false);
	position_nmea(rmc, strlen(rmc), true, now);
	run(100);
	aprs_get_view(&v);
	CHECK(v.pos_valid && v.pos_src == POSITION_SRC_GPS && v.lat == 481173000);
	position_gps_enable(false);
	run(100);
	aprs_get_view(&v);
	CHECK(v.pos_src == POSITION_SRC_FIXED);		// the fixed position, not the GPS fix
	position_nmea(rmc, strlen(rmc), true, now);	// a sentence that was already in the driver's queue
	run(100);
	aprs_get_view(&v);
	CHECK(v.pos_src == POSITION_SRC_FIXED);
	position_gps_enable(true);
	position_nmea(rmc, strlen(rmc), true, now);
	run(100);
	aprs_get_view(&v);
	CHECK(v.pos_src == POSITION_SRC_GPS);
}

// The Position screen's view of the board GPS (position_gps): nothing before a sentence, then satellites without a fix,
// then the fix; gone with the setting off and after a minute of silence
static void test_gps_status(void)
{
	const char *nofix = "$GPGGA,123519,,,,,0,05,,,M,,M,,*6E";
	const char *fix = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
	position_gps_t g;

	reset();
	configure(0, false);
	CHECK(!position_gps(&g, now));			// never heard
	position_nmea(nofix, strlen(nofix), true, now);
	CHECK(position_gps(&g, now) && !g.fix && g.sats == 5);
	position_nmea(fix, strlen(fix), false, now);	// the host's GPS isn't the board's
	CHECK(position_gps(&g, now) && !g.fix);
	position_nmea(fix, strlen(fix), true, now);
	CHECK(position_gps(&g, now) && g.fix && g.sats == 8 && g.lat == 481173000 && g.lon == 115166666 && g.alt_m == 545);
	CHECK(!position_gps(&g, now + 61000));		// silent for a minute
	position_gps_enable(false);
	CHECK(!position_gps(&g, now));
	position_gps_enable(true);
	CHECK(!position_gps(&g, now));			// until the module speaks again
	position_nmea(nofix, strlen(nofix), true, now);
	CHECK(position_gps(&g, now) && !g.fix);		// the old fix was dropped with the setting
}

// DMR destination: EP the default and stored values (a stored 5057 is kept as stored), BVA at the ends of the
// 24-bit range (0 and above 16777215 load as the default), PBT random IDs survive store and reload
static uint32_t dst_after_reload(uint32_t id)
{
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.dmr_dst = id;
	aprs_set_cfg(&c, now);
	aprs_reload();
	run(200);
	aprs_get_cfg(&c);
	return c.dmr_dst;
}

static void test_dmr_dst(void)
{
	reset();
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	CHECK(c.dmr_dst == 310999u && APRS_DMR_DST_DEFAULT == 310999u);	// EP: never saved
	CHECK(dst_after_reload(5057) == 5057 && dst_after_reload(204999) == 204999);	// EP: stored values are kept
	CHECK(dst_after_reload(0) == APRS_DMR_DST_DEFAULT);			// BVA
	CHECK(dst_after_reload(1) == 1 && dst_after_reload(16777215u) == 16777215u);
	CHECK(dst_after_reload(16777216u) == APRS_DMR_DST_DEFAULT);
	fuzz_t f;
	fuzz_init(&f, 0xD57);			// PBT
	for (long i = 0; i < fuzz_iters(200); i++) {
		uint32_t id = 1u + fuzz_below(&f, 16777215u);
		CHECK(dst_after_reload(id) == id);
	}
}

// The configuration kept in the settings (settings_t aprs_*): back exactly after a reload, and a stored record with
// values out of range (another firmware's, a damaged one) loads field by field with the defaults for the bad ones
static void test_cfg_store(void)
{
	reset();
	aprs_cfg_t c, b;
	aprs_get_cfg(&c);
	c.tx_on = c.smart = c.compressed = c.after_ptt = c.boot = c.kiss = c.narrow = c.rx_on = true;
	c.igate = c.igate_tx = c.messaging = c.dmr_udt = c.to_is = true;
	c.region = APRS_REGION_CUSTOM;
	c.freq_hz = 145825000;
	c.ssid = 9;
	c.sym_table = '\\';
	c.sym_code = 'k';
	c.path = APRS_PATH_WIDE2_2;
	position_cfg_t pc = { .pref = POSITION_FIXED, .fix_lat = -337000000, .fix_lon = 1512000000, .fix_alt_m = -12,
			      .ambiguity = 3, .dmr_gps = true }, pb;
	position_set_cfg(&pc, now);
	c.interval_s = 900;
	c.distance_m = 2500;
	c.level = 63;
	c.txdelay = 45;
	c.via = APRS_VIA_BOTH;
	c.dmr_dst = 5057;
	c.digi = 2;
	aprs_set_cfg(&c, now);
	reload_settings();
	run(200);			// (taken on the radio task's next tick)
	aprs_get_cfg(&b);
	position_get_cfg(&pb);
	CHECK(b.tx_on && b.smart && b.compressed && b.after_ptt && b.boot && b.kiss && b.narrow && b.rx_on);
	CHECK(b.igate && b.igate_tx && b.messaging && b.dmr_udt && b.to_is && pb.dmr_gps);
	CHECK(b.region == APRS_REGION_CUSTOM && b.freq_hz == 145825000 && b.ssid == 9 && b.sym_table == '\\' &&
	      b.sym_code == 'k' && b.path == APRS_PATH_WIDE2_2 && pb.ambiguity == 3 && pb.pref == POSITION_FIXED);
	CHECK(pb.fix_lat == -337000000 && pb.fix_lon == 1512000000 && pb.fix_alt_m == -12 && b.interval_s == 900 &&
	      b.distance_m == 2500 && b.level == 63 && b.txdelay == 45 && b.via == APRS_VIA_BOTH && b.dmr_dst == 5057 &&
	      b.digi == 2);
	// The appended preset persists without changing the stored Custom region ID.
	CHECK(APRS_REGION_CUSTOM == 6 && aprs_region_hz(APRS_REGION_CUSTOM) == 0);
	c.region = APRS_REGION_BR;
	aprs_set_cfg(&c, now);
	reload_settings();
	run(200);
	aprs_get_cfg(&b);
	CHECK(b.region == APRS_REGION_BR && aprs_cfg_freq(&b) == 145570000u && b.freq_hz == 145825000u);
	// Out of range on the way in: kept in range
	c.ssid = 40;
	c.level = 200;
	pc.ambiguity = 9;
	aprs_set_cfg(&c, now);
	position_set_cfg(&pc, now);
	aprs_get_cfg(&b);
	position_get_cfg(&pb);
	CHECK(b.ssid == 7 && b.level <= 100 && pb.ambiguity == 4);
	// A damaged record
	settings_t *st = settings_begin();
	st->aprs_region = 99;
	st->aprs_ssid = 77;
	st->aprs_dmr_dst = 0x1000000u;
	st->aprs_symbol[0] = '/';
	st->aprs_symbol[1] = 0x7F;
	st->aprs_path = 50;
	st->aprs_pos_src = 50;
	st->aprs_level = 101;
	st->aprs_txdelay = 0;
	st->aprs_misc = 3u | (3u << 2) | (7u << 4);	// via, digipeater mode and ambiguity all out of range
	settings_end(now);
	reload_settings();
	run(200);			// (taken on the radio task's next tick)
	aprs_get_cfg(&b);
	position_get_cfg(&pb);
	aprs_cfg_t d;
	aprs_cfg_default(&d);
	CHECK(b.region == APRS_REGION_NA && b.ssid == d.ssid && b.dmr_dst == d.dmr_dst && b.sym_code == d.sym_code &&
	      b.sym_table == d.sym_table);
	CHECK(b.path == APRS_PATH_WIDE1_WIDE2 && pb.pref == POSITION_AUTO && b.level == d.level &&
	      b.txdelay == d.txdelay && b.via == APRS_VIA_RF && b.digi == 0 && pb.ambiguity == 0);
	CHECK(b.tx_on && b.freq_hz == 145825000);	// the good fields stay
	// Not stored at all: the defaults
	st = settings_begin();
	st->aprs_stored = 0;
	settings_end(now);
	aprs_reload();
	run(200);			// (taken on the radio task's next tick)
	aprs_get_cfg(&b);
	CHECK(!b.tx_on && b.region == d.region && b.interval_s == d.interval_s);
}

// The path lives in the settings and in the codeplug's APRS record; the one changed last wins (aprs.md 11)
static void test_codeplug_path(void)
{
	aprs_cfg_t c;
	reset();
	strcpy(cp_path[0], "WIDE2-1");		// a CPS wrote WIDE2-1
	cp_path[1][0] = '\0';
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE2);
	settings_t st;
	settings_read(&st);
	CHECK(st.aprs_stored == 1 && st.aprs_path == APRS_PATH_WIDE2 && settings_aprs_cp_path(&st) == APRS_PATH_WIDE2 + 1u);
	// The menu changes it: the codeplug's unchanged path doesn't take it back
	c.path = APRS_PATH_WIDE2_2;
	aprs_set_cfg(&c, now);
	aprs_reload();
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE2_2);
	// ... and the storage job writes it into the codeplug
	CHECK(aprs_to_codeplug());
	CHECK(strcmp(cp_path[0], "WIDE2-2") == 0 && cp_path[1][0] == '\0');
	run(200);
	aprs_get_cfg(&c);
	settings_read(&st);
	CHECK(c.path == APRS_PATH_WIDE2_2 && settings_aprs_cp_path(&st) == APRS_PATH_WIDE2_2 + 1u);
	// Two entries go into both slots
	c.path = APRS_PATH_WIDE1_WIDE2;
	aprs_set_cfg(&c, now);
	CHECK(aprs_to_codeplug() && strcmp(cp_path[0], "WIDE1-1") == 0 && strcmp(cp_path[1], "WIDE2-1") == 0);
	// None: both empty
	c.path = APRS_PATH_NONE;
	aprs_set_cfg(&c, now);
	CHECK(aprs_to_codeplug() && cp_path[0][0] == '\0' && cp_path[1][0] == '\0');
	// The CPS writes a new path: taken
	strcpy(cp_path[0], "WIDE1-1");
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE1);
	// A path we don't offer is left alone
	strcpy(cp_path[0], "RELAY");
	strcpy(cp_path[1], "WIDE2-1");
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE1);
	strcpy(cp_path[0], "");			// a second entry without a first
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE1);
}

// And the frequency: what the CPS writes is used (it was ignored, and the radio stayed on its region's), a change on the
// radio stays until the CPS writes another
static void test_codeplug_freq(void)
{
	aprs_cfg_t c;
	aprs_view_t v;
	settings_t st;
	reset();
	strcpy(cp_name, "Q1TST");
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.region == APRS_REGION_NA);	// none given: ours
	cp_freq = 144990000u;
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	aprs_get_view(&v);
	settings_read(&st);
	CHECK(c.region == APRS_REGION_CUSTOM && c.freq_hz == 144990000u && aprs_cfg_freq(&c) == 144990000u);
	CHECK(v.freq_hz == 144990000u);
	CHECK(st.aprs_region == APRS_REGION_CUSTOM && st.aprs_freq_hz == 144990000u && st.aprs_cp_freq == 144990000u);
	c.region = APRS_REGION_EU;		// the menu changes it: the codeplug's unchanged one doesn't take it back
	aprs_set_cfg(&c, now);
	aprs_reload();
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.region == APRS_REGION_EU && c.freq_hz == 144990000u);
	cp_freq = 144390000u;			// a region's own frequency is that region
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.region == APRS_REGION_NA && c.freq_hz == 144990000u);	// Custom keeps the one before
	cp_freq = 0;				// cleared in the CPS: ours stays ...
	cp_serial++;
	run(200);
	c.region = APRS_REGION_EU;
	aprs_set_cfg(&c, now);
	cp_freq = 144390000u;			// ... and the same one written again is taken again
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.region == APRS_REGION_NA);
	cp_freq = 0;
}

// The SSID too: a CPS write of a new SSID is taken (it used to stay at the settings' 7), a change on the radio stays
// and goes into the codeplug, and a later CPS change wins again
static void test_codeplug_ssid(void)
{
	aprs_cfg_t c;
	aprs_view_t v;
	settings_t st;
	reset();
	strcpy(cp_name, "Q1TST");
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.ssid == APRS_SSID_DEFAULT);
	settings_read(&st);
	CHECK(settings_aprs_cp_ssid(&st) == APRS_SSID_DEFAULT + 1u && settings_aprs_cp_path(&st) == APRS_PATH_WIDE1_WIDE2 + 1u);
	cp_ssid = 9;				// the CPS writes 9
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	aprs_get_view(&v);
	settings_read(&st);
	CHECK(c.ssid == 9 && st.aprs_ssid == 9 && settings_aprs_cp_ssid(&st) == 10u);
	CHECK(strcmp(v.call, "Q1TST-9") == 0);
	CHECK(settings_aprs_cp_path(&st) == APRS_PATH_WIDE1_WIDE2 + 1u);	// the path marker kept
	// The menu changes it: the codeplug's unchanged 9 doesn't take it back
	c.ssid = 5;
	aprs_set_cfg(&c, now);
	aprs_reload();
	run(200);
	aprs_get_cfg(&c);
	aprs_get_view(&v);
	CHECK(c.ssid == 5 && strcmp(v.call, "Q1TST-5") == 0);
	// ... and the storage job writes it into the codeplug, leaving the path (unchanged) unwritten
	uint32_t ser = cp_serial;
	CHECK(aprs_to_codeplug() && cp_ssid == 5 && cp_ssid_writes == 1u && cp_serial == ser + 1u);
	run(200);
	aprs_get_cfg(&c);
	settings_read(&st);
	CHECK(c.ssid == 5 && settings_aprs_cp_ssid(&st) == 6u);
	CHECK(aprs_to_codeplug() && cp_ssid_writes == 1u);	// nothing differs: no write
	// SSID 0 (no suffix) both ways
	cp_ssid = 0;
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	aprs_get_view(&v);
	CHECK(c.ssid == 0 && strcmp(v.call, "Q1TST") == 0);
	// A path change on its own leaves the SSID alone
	strcpy(cp_path[0], "WIDE2-1");
	cp_path[1][0] = '\0';
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.path == APRS_PATH_WIDE2 && c.ssid == 0);
}

// The first take after an upgrade (no SSID marker yet) leaves a codeplug SSID of 0 alone: the radio keeps sending
// its own SSID, not the bare callsign. A later CPS write of another SSID is taken as usual
static void test_codeplug_ssid_first_zero(void)
{
	aprs_cfg_t c;
	aprs_view_t v;
	settings_t st;
	reset();
	strcpy(cp_name, "Q1TST");
	run(200);
	settings_t *s = settings_begin();	// a record from before the SSID marker
	settings_set_aprs_cp_ssid(s, 0);
	settings_end(now);
	cp_ssid = 0;				// ... and a codeplug that says 0
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	aprs_get_view(&v);
	settings_read(&st);
	CHECK(c.ssid == APRS_SSID_DEFAULT && strcmp(v.call, "Q1TST-7") == 0);
	CHECK(settings_aprs_cp_ssid(&st) == 1u);	// 0 marked as taken: not looked at again
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.ssid == APRS_SSID_DEFAULT);
	cp_ssid = 9;
	cp_serial++;
	run(200);
	aprs_get_cfg(&c);
	CHECK(c.ssid == 9);
}

// The transmission's failures: the transmitter won't key, the AFSK won't start, the AFSK never finishes. Each time
// the radio goes back to its channel unkeyed, and the frame is tried again later, then given up
static void test_rf_failures(void)
{
	aprs_view_t v;
	reset();
	strcpy(cp_name, "Q1TST");
	configure(0, false);
	for (int fault = 0; fault < 3; fault++) {
		hw.tx_fail = fault == 0;
		hw.afsk_fail = fault == 1;
		hw.afsk_stuck = fault == 2;
		aprs_get_view(&v);
		uint32_t failed = v.rf_failed;
		CHECK(aprs_send_now());
		run(30000);
		aprs_get_view(&v);
		CHECK(v.rf_failed > failed && v.rf_sent == 0);
		static const uint8_t why[3] = { APRS_RF_NO_KEY, APRS_RF_NO_AFSK, APRS_RF_TIMEOUT };
		CHECK(v.rf_fail == why[fault]);
		CHECK(!hw.keyed && hw.rx_hz == CH_HZ && sm.view.state == RS_IDLE && sm.aprs_phase == 0 &&
		      !sm.view.aprs_tx);
		run(60000);		// the retries, then given up
		aprs_get_view(&v);
		CHECK(!aprs_rf_pending() && !v.rf_active && !hw.keyed && hw.rx_hz == CH_HZ);
	}
	hw.tx_fail = hw.afsk_fail = hw.afsk_stuck = false;
	// Working again: a status goes out; with the longest preamble a long one still fits (the preamble shortened)
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.txdelay = 255;
	aprs_set_cfg(&c, now);
	int starts = hw.starts;
	nframes = 0;
	CHECK(aprs_send_status("A status text long enough to make the frame and a 2.5 s preamble overflow the tones"));
	CHECK(wait_start(starts + 1, 20000));
	wait_idle();
	aprs_get_view(&v);
	CHECK(v.rf_sent >= 1 && nframes >= 1 && strstr(frames[0], ">A status text") != NULL);
	// No callsign: a status isn't sent
	strcpy(cp_name, "");
	aprs_set_cfg(&c, now);
	CHECK(!aprs_send_status("x"));
}

#if CONFIG_APRS_RX
// The receiver must release the APRS input before the board retunes, and take it back on returning.
static void test_rx_release_on_retune(void)
{
	fake_tap.caps = AUDIO_TAP_FM_RX;
	memset(&pcm, 0, sizeof(pcm));
	reset();
	retunes_with_aprs_audio = 0;
	zone.count = 2;
	zone.channels[1] = 2;
	chan.rx_hz = chan.tx_hz = APRS_HZ;
	settings_init();
	radio_sm_init(&sm, now);
	run(200);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening());
	req(RREQ_CH_STEP, 1);
	CHECK(hw.rx_hz == CH2_HZ && !aprs_rx_listening() && retunes_with_aprs_audio == 0);
	req(RREQ_CH_STEP, -1);
	run(200);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening());
#if CONFIG_DUAL_WATCH
	radio_req_t watch = { RREQ_SCAN, RSCAN_DUAL, 1 };
	radio_sm_request(&sm, &watch, now);
	int starts = pcm.starts;
	run(3000);
	CHECK(sm.scan.kind == SCAN_DUAL && pcm.starts > starts + 3 && retunes_with_aprs_audio == 0);
	req(RREQ_SCAN, RSCAN_STOP);
#endif
	fake_tap.caps = 0;
}

// One 20 ms block of receive audio through the stream, then a radio poll
static void feed(const int16_t *s)
{
	int16_t spk[AUDIO_BLOCK_SAMPLES];
	if (pcm.cb != NULL) {
		pcm.cb(s, spk, pcm.ctx);
	}
	run(RADIO_POLL_MS);
}

// FM receive audio on the PCM stream (AUDIO_TAP_FM_RX) into the demodulator: only on the APRS frequency, battery saving
// held off while it listens (docs/spec/aprs.md 5.3)
static void test_rx_stream(void)
{
	fake_tap.caps = AUDIO_TAP_FM_RX;
	memset(&pcm, 0, sizeof(pcm));
	reset();
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	CHECK(aprs_can_receive() && c.rx_on && c.messaging);	// a receive path: on by default
	// Not on the APRS frequency: the stream stays off
	run(500);
	CHECK(!aprs_rx_listening() && pcm.starts == 0);
	// A channel on 144.390
	chan.rx_hz = chan.tx_hz = APRS_HZ;
	settings_init();
	radio_sm_init(&sm, now);
	run(200);
	CHECK(aprs_rx_listening() && pcm.starts == 1 && pcm.cb != NULL);
	// A packet: silence, the tones (flags first, as a transmitter's TX delay), silence
	static uint8_t tones[256];
	static int16_t audio[24000];
	const char *line = "Q1ABC-9>APRS,WIDE2-1:!4903.50N/07201.75W-Heard on air";
	ax25_frame_t f;
	uint8_t frame[AX25_FRAME_MAX];
	CHECK(ax25_from_tnc2(line, strlen(line), &f));
	f.dst.h = true;
	size_t n = ax25_encode(&f, frame, sizeof(frame));
	hdlc_enc_t e;
	hdlc_enc_init(&e, tones, sizeof(tones));
	CHECK(hdlc_enc_flags(&e, 30) && hdlc_enc_frame(&e, frame, n) && hdlc_enc_flags(&e, 3));
	afsk_mod_t m;
	afsk_mod_init(&m, 8000);
	memset(audio, 0, sizeof(audio));
	size_t k = afsk_mod(&m, tones, e.nbits, 8000, audio + 800, sizeof(audio) / sizeof(audio[0]) - 1600);
	CHECK(k > 0);
	CHECK(aprs_station_count() == 0);
	aprs_rx_stats_t r0;
	aprs_rx_stats(&r0);
	CHECK(r0.peak == 0 && r0.frames == 0);	// silence so far
	for (size_t i = 0; i + AUDIO_BLOCK_SAMPLES <= k + 1600; i += AUDIO_BLOCK_SAMPLES) {
		feed(audio + i);
	}
	run(100);
	aprs_station_t st;
	CHECK(aprs_station_count() == 1 && aprs_station(0, &st) && strcmp(st.call, "Q1ABC-9") == 0);
	aprs_rx_stats_t rs;
	aprs_rx_stats(&rs);
	CHECK(rs.peak > 7000 && rs.peak <= 8000 && rs.frames == 1 && rs.bits > 900);
	// A signal: the squelch holds through 100 ms of noise readings over the line (a packet's tones do that), closes
	// after 300 ms of them
	hw.noise_on_aprs = 30;
	run(100);
	CHECK(sm.view.state == RS_RX);
	hw.noise_on_aprs = 120;
	run(100);
	hw.noise_on_aprs = 30;
	run(50);
	CHECK(sm.view.state == RS_RX);
	hw.noise_on_aprs = 120;
	run(325);
	CHECK(sm.view.state == RS_IDLE);
	// Receive off: the stream stops
	aprs_get_cfg(&c);
	c.rx_on = false;
	aprs_set_cfg(&c, now);
	run(200);
	CHECK(!aprs_rx_listening() && pcm.stops == 1 && pcm.cb == NULL);
	// ... and the squelch closes after 50 ms again
	hw.noise_on_aprs = 30;
	run(100);
	CHECK(sm.view.state == RS_RX);
	hw.noise_on_aprs = 120;
	run(75);
	CHECK(sm.view.state == RS_IDLE);
	fake_tap.caps = 0;
}
// A board with its own receive path and no transmit one (tx_start NULL): its audio reaches the
// demodulator at its own rate, nothing is sent on RF and the transmitter is never keyed for APRS
static struct {
	const int16_t *s;
	size_t n, pos;
	int starts, stops, refuse;
	bool paced;		// 256 samples every 32 ms, as a paced audio path delivers them, not all that is queued at once
	uint32_t paced_ms;	// when pacing started
	size_t paced_given;
#if CONFIG_DUAL_WATCH
	bool timed;
	uint32_t air_ms, capture_ms;
	size_t captured;
#endif
} brx;
static bool b_rx_start(void)
{
	brx.starts++;
	if (brx.refuse > 0) {
		brx.refuse--;
		return false;
	}
#if CONFIG_DUAL_WATCH
	brx.capture_ms = now;
	brx.captured = 0;
#endif
	return true;
}
static void b_rx_stop(void) { brx.stops++; }
static uint16_t b_rx_read(int16_t *buf, uint16_t max)
{
	uint16_t k = 0;
#if CONFIG_DUAL_WATCH
	if (brx.timed) {
		// A paced audio path delivers 256 samples every 32 ms. The signal on air keeps moving across retunes.
		size_t ready = ((now - brx.capture_ms) / 32u) * 256u;
		while (k < max && brx.captured < ready) {
			int32_t i = (int32_t)(brx.capture_ms - brx.air_ms) * 8 + (int32_t)brx.captured++;
			buf[k++] = hw.rx_hz == APRS_HZ && i >= 0 && (size_t)i < brx.n ? brx.s[i] : 0;
		}
		return k;
	}
#endif
	if (brx.paced) {
		size_t ready = ((now - brx.paced_ms) / 32u) * 256u;
		while (k < max && brx.paced_given < ready && brx.pos < brx.n) {
			buf[k++] = brx.s[brx.pos++];
			brx.paced_given++;
		}
		return k;
	}
	while (k < max && k < 200u && brx.pos < brx.n) {	// 25 ms at 8 kHz per poll
		buf[k++] = brx.s[brx.pos++];
	}
	return k;
}

static void test_rx_board_only(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk = (hal_afsk_t){ .rx_rate_hz = 8000, .rx_start = b_rx_start, .rx_read = b_rx_read, .rx_stop = b_rx_stop };
	memset(&brx, 0, sizeof(brx));
	reset();
	CHECK(aprs_can_receive());
	chan.rx_hz = chan.tx_hz = APRS_HZ;
	settings_init();
	radio_sm_init(&sm, now);
	strcpy(cp_name, "Q1TST");
	configure(60, false);
	run(200);
	CHECK(aprs_rx_listening() && brx.starts == 1);
	aprs_rx_stats_t rs;
	aprs_rx_stats(&rs);
	CHECK(rs.start_fails == 0);
	static uint8_t tones[256];
	static int16_t audio[24000];
	const char *line = "Q1ABC-9>APRS,WIDE2-1:!4903.50N/07201.75W-Own path";
	ax25_frame_t f;
	uint8_t frame[AX25_FRAME_MAX];
	CHECK(ax25_from_tnc2(line, strlen(line), &f));
	f.dst.h = true;
	size_t n = ax25_encode(&f, frame, sizeof(frame));
	hdlc_enc_t e;
	hdlc_enc_init(&e, tones, sizeof(tones));
	CHECK(hdlc_enc_flags(&e, 30) && hdlc_enc_frame(&e, frame, n) && hdlc_enc_flags(&e, 3));
	afsk_mod_t m;
	afsk_mod_init(&m, 8000);
	memset(audio, 0, sizeof(audio));
	size_t k = afsk_mod(&m, tones, e.nbits, 8000, audio + 800, sizeof(audio) / sizeof(audio[0]) - 1600);
	CHECK(k > 0);
	brx.s = audio;
	brx.n = k + 1600;
	run(3000);
	aprs_station_t st;
	CHECK(aprs_station_count() == 1 && aprs_station(0, &st) && strcmp(st.call, "Q1ABC-9") == 0);
	// A beacon can't go out on RF: blocked, never keyed
	aprs_view_t v;
	aprs_get_view(&v);
	CHECK(v.block == APRS_NO_AFSK);
	aprs_send_now();
	run(60000);
	CHECK(hw.tx_calls == 0 && !hw.keyed && hw.starts == 0);
	// Receive off: the path stops
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.rx_on = false;
	aprs_set_cfg(&c, now);
	run(200);
	CHECK(!aprs_rx_listening() && brx.stops == 1);
	// A start the board refuses is tried again a second later, not on every tick
	brx.starts = 0;
	brx.refuse = 2;
	c.rx_on = true;
	aprs_set_cfg(&c, now);
	run(500);
	aprs_rx_stats(&rs);
	CHECK(!aprs_rx_listening() && brx.starts == 1 && rs.start_fails == 1);
	run(1000);
	aprs_rx_stats(&rs);
	CHECK(!aprs_rx_listening() && brx.starts == 2 && rs.start_fails == 2);
	run(1100);
	CHECK(aprs_rx_listening() && brx.starts == 3);
	// Receive off and on again after a refusal: the new start is at once, not after the refused one's wait
	c.rx_on = false;
	aprs_set_cfg(&c, now);
	run(200);
	brx.refuse = 1;
	c.rx_on = true;
	aprs_set_cfg(&c, now);
	run(200);
	CHECK(!aprs_rx_listening() && brx.starts == 4);
	c.rx_on = false;
	aprs_set_cfg(&c, now);
	run(200);
	c.rx_on = true;
	aprs_set_cfg(&c, now);
	run(200);
	CHECK(aprs_rx_listening() && brx.starts == 5);
	fake_afsk = saved;
}

#if CONFIG_DUAL_WATCH
static void start_timed_rx(bool aprs_selected, bool watch)
{
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	memset(&brx, 0, sizeof(brx));
	brx.timed = true;
	reset();
	settings_t *s = settings_begin();
	s->vfo = 1;
	s->vfo_rx_hz = s->vfo_tx_hz = aprs_selected ? APRS_HZ : CH_HZ;
	settings_set_vfo_mode_bw(s, RADIO_MODE_FM, RADIO_BW_25K);
	s->vfo2_rx_hz = s->vfo2_tx_hz = aprs_selected ? CH2_HZ : APRS_HZ;
	s->vfo2_mode = RADIO_MODE_FM;
	s->vfo2_bw = RADIO_BW_25K;
	settings_end(now);
	radio_sm_init(&sm, now);
	if (watch) {
		radio_dual_ref_t a = { .vfo = true, .pos = 0 }, b = { .vfo = true, .pos = 1 };
		radio_req_t request = { RREQ_DUAL, (int32_t)radio_dual_arg(&a, true), radio_dual_arg(&b, false) };
		radio_sm_request(&sm, &request, now);
		CHECK(sm.scan.kind == SCAN_DUAL && sm.view.vfo && sm.view.vfo_index == 0);
	}
}

static void timed_burst(const char *line, uint16_t flags)
{
	static uint8_t tones[768];
	static int16_t audio[41000];
	hdlc_enc_t e;
	hdlc_enc_init(&e, tones, sizeof(tones));
	CHECK(hdlc_enc_flags(&e, flags));
	if (line != NULL) {
		ax25_frame_t f;
		uint8_t frame[AX25_FRAME_MAX];
		CHECK(ax25_from_tnc2(line, strlen(line), &f));
		size_t n = ax25_encode(&f, frame, sizeof(frame));
		CHECK(n != 0 && hdlc_enc_frame(&e, frame, n) && hdlc_enc_flags(&e, 3));
	}
	afsk_mod_t m;
	afsk_mod_init(&m, 8000);
	brx.air_ms = now;
	brx.s = audio;
	brx.n = afsk_mod(&m, tones, e.nbits, 8000, audio, sizeof(audio) / sizeof(audio[0]));
	CHECK(m.bit + 1u == e.nbits && brx.n > 8u * RADIO_SCAN_DUAL_MIN_DWELL_MS);
}

static bool wait_rx_hz(uint32_t hz, uint32_t limit_ms)
{
	for (uint32_t t = 0; hw.rx_hz != hz && t < limit_ms; t += RADIO_POLL_MS) {
		run(RADIO_POLL_MS);
	}
	return hw.rx_hz == hz;
}

static void check_timed_packet(const char *call, const char *text)
{
	aprs_view_t v;
	aprs_get_view(&v);
	aprs_station_t st;
	CHECK(v.rx_frames == 1);
	CHECK(aprs_station_count() == 1 && aprs_station(0, &st) && strcmp(st.call, call) == 0 &&
	      strncmp(st.text, text, sizeof(st.text) - 1u) == 0);
}

static void test_dual_watch_rx_packets(void)
{
	hal_afsk_t saved = fake_afsk;
	const char *line = "Q1ABC-9>APRS,WIDE2-1:>Dual watch regression: complete AX.25 frame over the FM capture path";
	const char *status = "Dual watch regression: complete AX.25 frame over the FM capture path";

	start_timed_rx(true, false);
	run(100);
	timed_burst(line, 30);
	run(1000);
	check_timed_packet("Q1ABC-9", status);

	// APRS selected, with the packet starting near the end of the normal APRS dwell.
	start_timed_rx(true, true);
	run(RADIO_SCAN_DUAL_MIN_DWELL_MS - 2u * RADIO_POLL_MS);
	timed_burst(line, 30);
	run(1000);
	check_timed_packet("Q1ABC-9", status);
	CHECK(wait_rx_hz(CH2_HZ, 2u * RADIO_SCAN_DUAL_MIN_DWELL_MS));

	// APRS unselected, with the first preamble flags already gone when capture starts.
	start_timed_rx(false, true);
	run(RADIO_SCAN_DUAL_MIN_DWELL_MS - 2u * RADIO_POLL_MS);
	timed_burst(line, 30);
	CHECK(wait_rx_hz(APRS_HZ, RADIO_SCAN_DUAL_MIN_DWELL_MS));
	run(1000);
	check_timed_packet("Q1ABC-9", status);
	CHECK(wait_rx_hz(CH_HZ, 2u * RADIO_SCAN_DUAL_MIN_DWELL_MS));

	// A full information field and eight digipeaters exercise the receive buffer and hold budget.
	char longest[AX25_TNC2_MAX] = "Q1MAX>APRS,WIDE1-1,WIDE2-1,WIDE3-1,WIDE4-1,WIDE5-1,WIDE6-1,WIDE7-1,WIDE8-1:>";
	size_t prefix = strlen(longest);
	memset(longest + prefix, '~', AX25_INFO_MAX - 1u);
	longest[prefix + AX25_INFO_MAX - 1u] = '\0';
	start_timed_rx(true, true);
	run(50);
	timed_burst(longest, 30);
	run(3100);
	check_timed_packet("Q1MAX", longest + prefix);
	CHECK(wait_rx_hz(CH2_HZ, 2u * RADIO_SCAN_DUAL_MIN_DWELL_MS));

	// Truncate after the preamble. The station list stays empty and the watch resumes promptly.
	start_timed_rx(true, true);
	run(50);
	timed_burst(line, 30);
	brx.n = 240u * 8u;
	run(250);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening());
	CHECK(wait_rx_hz(CH2_HZ, 150) && aprs_station_count() == 0);

	// The scan also looks at APRS during the voice channel's wait for a reply.
	start_timed_rx(false, true);
	hw.noise_on_ch = 30;
	run(2u * RADIO_SCAN_DUAL_MIN_DWELL_MS);
	CHECK(hw.rx_hz == CH_HZ && hw.speaker && sm.scan.phase == SCAN_PH_HOLD);
	hw.noise_on_ch = 0;
	CHECK(wait_rx_hz(APRS_HZ, 1000) && sm.dual_peek);
	timed_burst(line, 30);
	run(1000);
	check_timed_packet("Q1ABC-9", status);
	CHECK(wait_rx_hz(CH_HZ, 1000));
	fake_afsk = saved;
}

static void test_dual_watch_rx_guards(void)
{
	hal_afsk_t saved = fake_afsk;
	const char *line = "Q1ABC-9>APRS:>Voice and PTT retain priority during APRS receive";

	start_timed_rx(false, true);
	CHECK(wait_rx_hz(APRS_HZ, RADIO_SCAN_DUAL_MIN_DWELL_MS));
	hw.noise_on_aprs = 30;
	timed_burst(line, 30);
	run(125);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening() && !hw.speaker);
	req(RREQ_PTT, 1);
	CHECK(hw.keyed && hw.tx_hz == CH_HZ && !aprs_rx_listening());
	req(RREQ_PTT, 0);
	hw.noise_on_ch = 30;
	run(100);
	CHECK(hw.rx_hz == CH_HZ && hw.speaker && !hw.keyed);
	CHECK(aprs_station_count() == 0);

	// A same-frequency PTT also releases the demodulator before keying.
	start_timed_rx(true, true);
	run(RADIO_POLL_MS);
	timed_burst(line, 30);
	run(100);
	aprs_set_test_call("N0TST");
	configure(0, false);
	CHECK(aprs_send_now());
	run(50);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening());
	CHECK(sm.aprs_phase == 0 && !hw.keyed);
	req(RREQ_PTT, 1);
	CHECK(hw.keyed && hw.tx_hz == APRS_HZ && !aprs_rx_listening());
	req(RREQ_PTT, 0);

	// An ordinary FM carrier on the APRS frequency is still audible.
	start_timed_rx(true, true);
	hw.noise_on_aprs = 30;
	run(300);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening() && hw.speaker);

	start_timed_rx(false, true);
	CHECK(wait_rx_hz(APRS_HZ, RADIO_SCAN_DUAL_MIN_DWELL_MS));
	timed_burst(NULL, 700);	// flags forever, with the analog squelch driven open
	hw.noise_on_aprs = 30;
	run(2u * RADIO_SCAN_DUAL_MIN_DWELL_MS);
	CHECK(hw.rx_hz == APRS_HZ && aprs_rx_listening() && !hw.speaker);
	hw.noise_on_ch = 30;
	CHECK(wait_rx_hz(CH_HZ, 3000));
	run(100);
	CHECK(hw.speaker && !aprs_rx_listening() && aprs_station_count() == 0);
	fake_afsk = saved;
}
#endif
#endif

#if CONFIG_MDC1200
// ---- MDC-1200 PTT ID (radio-features.md 3.8) ----

// The channel with an MDC-1200 ID, sent when opts says
static void mdc_channel(uint8_t opts, uint16_t id)
{
	reset();
	chan.ani_type = CODEPLUG_ANI_MDC1200;
	chan.ani_opts = opts;
	chan.ani_id = id;
	radio_sm_init(&sm, now);
}

// The last transmission of the AFSK sender was this MDC-1200 burst
static bool mdc_sent(uint8_t arg, uint16_t id)
{
	uint8_t want[MDC1200_BURST_BYTES];
	uint16_t n = mdc1200_tones(MDC1200_OP_PTT_ID, arg, id, want);
	return hw.space == 1800 && hw.nbits == n && memcmp(hw.tones, want, sizeof(want)) == 0;
}

static void set_roger(radio_settings_t *s) { s->roger_beep = true; }

static void test_fm_mdc_roger(void)
{
	reset();
	radio_settings_t s = sm.set;
	s.roger_beep = RADIO_FM_ROGER_MDC;
	s.fm_roger_mdc_id = 0xBEEF;
	radio_sm_set_settings(&sm, &s, now);
	radio_sm_init(&sm, now);
	CHECK(sm.set.roger_beep == RADIO_FM_ROGER_MDC && sm.set.fm_roger_mdc_id == 0xBEEF);
	req(RREQ_VFO_SET, CH_HZ);
	CHECK(sm.view.vfo && sm.view.ch.mode == RADIO_MODE_FM);
	req(RREQ_PTT, 1);
	run(250);
	CHECK(hw.starts == 0);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 1 && hw.keyed && mdc_sent(MDC1200_ARG_PTT_POST, 0xBEEF));
	run(300);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed && hw.tone_hz == 0 && !sm.view.roger);

	mdc_channel(CODEPLUG_ANI_POST, 0x1A2B);
	radio_sm_set_settings(&sm, &s, now);
	req(RREQ_PTT, 1);
	run(250);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_POST, 0x1A2B));
	run(500);
	CHECK(hw.starts == 1 && sm.view.state == RS_IDLE && hw.tone_hz == 0);

	reset();
	s.fm_roger_mdc_id = 0;
	radio_sm_set_settings(&sm, &s, now);
	req(RREQ_PTT, 1);
	run(250);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 0 && sm.view.state == RS_IDLE && !hw.keyed);
}

// A channel set to send with no ID of its own sends the radio's: the codeplug's, else the menu's FM roger MDC ID
static void test_mdc_radio_id(void)
{
	mdc_channel(CODEPLUG_ANI_PRE, 0);
	kv_mdc_id = 0x2468;
	kv_serial++;	// a key written: the radio core reads its keys again at its next tick
	radio_sm_tick(&sm, now);
	req(RREQ_PTT, 1);
	run(100);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x2468));
	run(300);
	req(RREQ_PTT, 0);
	run(300);
	// the channel's own ID wins
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1357);
	req(RREQ_PTT, 1);
	run(100);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x1357));
	run(300);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 2 && mdc_sent(MDC1200_ARG_PTT_POST, 0x1357));
	run(500);
	// no codeplug ID: the menu's
	kv_mdc_id = -1;
	kv_serial++;
	radio_sm_tick(&sm, now);
	mdc_channel(CODEPLUG_ANI_POST, 0);
	radio_settings_t s = sm.set;
	s.fm_roger_mdc_id = 0xBEEF;
	radio_sm_set_settings(&sm, &s, now);
	req(RREQ_PTT, 1);
	run(250);
	CHECK(hw.starts == 0);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_POST, 0xBEEF));
	run(500);
	// nowhere: nothing sent, the radio still talks
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0);
	req(RREQ_PTT, 1);
	run(250);
	CHECK(hw.starts == 0 && sm.view.state == RS_TX);
	req(RREQ_PTT, 0);
	run(300);
	CHECK(hw.starts == 0 && sm.view.state == RS_IDLE);
	// N2UGS: Settings > Sound > MDC TX off: a channel with its own ID sends nothing either way, and still talks
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1357);
	radio_settings_t off = sm.set;
	off.mdc_tx_off = true;
	radio_sm_set_settings(&sm, &off, now);
	req(RREQ_PTT, 1);
	run(250);
	CHECK(hw.starts == 0 && sm.view.state == RS_TX);
	req(RREQ_PTT, 0);
	run(300);
	CHECK(hw.starts == 0 && sm.view.state == RS_IDLE);
	// ... and on again, as before
	off.mdc_tx_off = false;
	radio_sm_set_settings(&sm, &off, now);
	mdc_channel(CODEPLUG_ANI_PRE, 0x1357);
	req(RREQ_PTT, 1);
	run(100);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x1357));
	run(300);
	req(RREQ_PTT, 0);
	run(300);
}

static void test_mdc_ptt_id(void)
{
	// A channel without an ID type: PTT sends nothing
	reset();
	req(RREQ_PTT, 1);
	run(1000);
	req(RREQ_PTT, 0);
	run(500);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 0 && hw.tx_calls == 1);

	// At the start: the carrier first, the burst 100 ms later at the 25 kHz level, then the microphone
	mdc_channel(CODEPLUG_ANI_PRE, 0x1A2B);
	req(RREQ_PTT, 1);
	CHECK(sm.view.state == RS_TX && hw.keyed && hw.starts == 0);
	run(75);
	CHECK(hw.starts == 0);
	run(25);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x1A2B) && hw.level == 80 && hw.stops == 0);
	run(150);
	CHECK(hw.stops == 0);		// 173 ms on the air
	run(50);
	CHECK(hw.stops == 1 && sm.view.state == RS_TX && hw.keyed);
	run(2000);
	req(RREQ_PTT, 0);
	run(RADIO_POLL_MS);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed && hw.starts == 1);	// nothing at the end

	// A 12.5 kHz channel: half the level. With a TX tone the far squelch needs longer
	mdc_channel(CODEPLUG_ANI_PRE, 0x0001);
	chan.bw = RADIO_BW_12K5;
	chan.tx_tone = (subtone_t){ TONE_CTCSS, 1000 };
	radio_sm_init(&sm, now);
	req(RREQ_PTT, 1);
	run(275);
	CHECK(hw.starts == 0);
	run(25);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x0001) && hw.level == 40);
	req(RREQ_PTT, 0);		// N2UGS: let go during the burst: it finishes, then the transmission ends
	CHECK(hw.stops == 0 && sm.view.state == RS_TX);
	run(250);
	CHECK(hw.stops == 1 && sm.view.state == RS_IDLE);
	// N2UGS: Settings > Sound > MDC level, 5 per step at 12.5 kHz (10 at 25 kHz); out of range is the default
	radio_settings_t lv = sm.set;
	CHECK(lv.mdc_level == RADIO_MDC_LEVEL_DEFAULT);
	lv.mdc_level = RADIO_MDC_LEVEL_MAX;
	radio_sm_set_settings(&sm, &lv, now);
	mdc_channel(CODEPLUG_ANI_PRE, 0x0001);
	chan.bw = RADIO_BW_12K5;
	radio_sm_init(&sm, now);
	radio_sm_set_settings(&sm, &lv, now);
	req(RREQ_PTT, 1);
	run(300);
	CHECK(hw.starts == 1 && hw.level == 100);
	req(RREQ_PTT, 0);
	lv.mdc_level = 0;
	mdc_channel(CODEPLUG_ANI_PRE, 0x0001);
	chan.bw = RADIO_BW_12K5;
	radio_sm_init(&sm, now);
	radio_sm_set_settings(&sm, &lv, now);
	req(RREQ_PTT, 1);
	run(300);
	CHECK(hw.starts == 1 && hw.level == 40);
	req(RREQ_PTT, 0);
	lv.mdc_level = RADIO_MDC_LEVEL_DEFAULT;
	radio_sm_set_settings(&sm, &lv, now);

	// N2UGS: PTT up for a moment and down again while the start ID is on the air (a blip on the shared PTT line, a
	// bounce) with a roger beep that keeps the carrier up: the ID is sent whole, not cut to a chirp, and the
	// transmission goes on
	mdc_channel(CODEPLUG_ANI_PRE, 0x1A2B);
	radio_settings_t rb = sm.set;
	rb.roger_beep = RADIO_FM_ROGER_CLASSIC;
	radio_sm_set_settings(&sm, &rb, now);
	req(RREQ_PTT, 1);
	run(120);
	CHECK(hw.starts == 1 && hw.afsk_busy);
	req(RREQ_PTT, 0);
	run(30);
	CHECK(hw.afsk_busy && hw.stops == 0 && sm.view.state == RS_TX);
	req(RREQ_PTT, 1);
	run(200);
	CHECK(hw.stops == 1 && !hw.afsk_busy && sm.view.state == RS_TX && hw.keyed && hw.starts == 1);
	run(1000);
	CHECK(sm.view.state == RS_TX && hw.keyed);
	req(RREQ_PTT, 0);
	run(1000);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed);
	// Let go for good during the start ID: it finishes, then the roger beep and the carrier off
	req(RREQ_PTT, 1);
	run(120);
	CHECK(hw.starts == 2 && hw.afsk_busy);
	req(RREQ_PTT, 0);
	run(30);
	CHECK(hw.afsk_busy && sm.view.state == RS_TX);
	run(1000);
	CHECK(hw.stops == 2 && sm.view.state == RS_IDLE && !hw.keyed);
	rb.roger_beep = RADIO_FM_ROGER_OFF;
	radio_sm_set_settings(&sm, &rb, now);

	// PTT let go before the burst started: none
	mdc_channel(CODEPLUG_ANI_PRE, 0x1A2B);
	req(RREQ_PTT, 1);
	run(50);
	req(RREQ_PTT, 0);
	run(500);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 0);

	// At the end: nothing at the start; on release the burst, then the carrier off
	mdc_channel(CODEPLUG_ANI_POST, 0xBEEF);
	req(RREQ_PTT, 1);
	run(1000);
	CHECK(hw.starts == 0);
	req(RREQ_PTT, 0);
	CHECK(sm.view.state == RS_TX && hw.keyed && hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_POST, 0xBEEF));
	run(150);
	CHECK(sm.view.state == RS_TX && hw.keyed);
	run(50);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed && hw.stops == 1 && hw.tx_off_calls == 1);

	// Both, and PTT again during the burst at the end: the transmission goes on, with no second start burst
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1A2B);
	req(RREQ_PTT, 1);
	run(400);
	CHECK(hw.starts == 1 && hw.stops == 1);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 2 && mdc_sent(MDC1200_ARG_PTT_POST, 0x1A2B));
	run(50);
	req(RREQ_PTT, 1);
	CHECK(sm.view.state == RS_TX && hw.keyed && hw.stops == 2 && hw.tx_calls == 1);
	run(1000);
	CHECK(hw.starts == 2);
	req(RREQ_PTT, 0);
	run(250);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 3 && hw.stops == 3);

	// Let go during the burst at the start: N2UGS, it finishes, then the one at the end goes out
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1A2B);
	req(RREQ_PTT, 1);
	run(150);
	CHECK(hw.starts == 1 && hw.stops == 0);
	req(RREQ_PTT, 0);
	CHECK(hw.stops == 0 && hw.starts == 1 && sm.view.state == RS_TX);
	run(150);
	CHECK(hw.stops == 1 && hw.starts == 2 && mdc_sent(MDC1200_ARG_PTT_POST, 0x1A2B) && sm.view.state == RS_TX);
	run(250);
	CHECK(sm.view.state == RS_IDLE);

	// The roger beep follows the burst at the end
	mdc_channel(CODEPLUG_ANI_POST, 0x1A2B);
	radio_settings_t s = sm.set;
	set_roger(&s);
	radio_sm_set_settings(&sm, &s, now);
	req(RREQ_PTT, 1);
	run(500);
	req(RREQ_PTT, 0);
	CHECK(hw.starts == 1 && !sm.view.roger && hw.tone_hz == 0);
	run(200);
	CHECK(sm.view.state == RS_TX && sm.view.roger && hw.tone_hz == RADIO_ROGER_HZ1 && hw.stops == 1);
	run(1000);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed && hw.tone_hz == 0);

	// No ID on the channel: nothing to send
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0);
	req(RREQ_PTT, 1);
	run(500);
	req(RREQ_PTT, 0);
	run(500);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 0);

	// Decode alone sends nothing
	mdc_channel(CODEPLUG_ANI_DECODE, 0x1A2B);
	req(RREQ_PTT, 1);
	run(500);
	req(RREQ_PTT, 0);
	run(500);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 0);

	// The sender refuses: the transmission is an ordinary one
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1A2B);
	hw.afsk_fail = true;
	req(RREQ_PTT, 1);
	run(500);
	CHECK(sm.view.state == RS_TX && hw.keyed && hw.starts == 0);
	req(RREQ_PTT, 0);
	run(RADIO_POLL_MS);
	CHECK(sm.view.state == RS_IDLE && !hw.keyed);

	// The sender never finishes: stopped after 600 ms, at the start and at the end
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1A2B);
	hw.afsk_stuck = true;
	req(RREQ_PTT, 1);
	run(100 + 575);
	CHECK(hw.starts == 1 && hw.stops == 0);
	run(50);
	CHECK(hw.stops == 1 && sm.view.state == RS_TX);
	req(RREQ_PTT, 0);
	run(575);
	CHECK(hw.starts == 2 && hw.stops == 1 && sm.view.state == RS_TX);
	run(50);
	CHECK(hw.stops == 2 && sm.view.state == RS_IDLE && !hw.keyed);

	// The burst's tones are in the APRS transmit buffer: a beacon afterwards is whole
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_POST, 0x1A2B);
	aprs_set_test_call("N0TST");
	req(RREQ_PTT, 1);
	run(500);
	req(RREQ_PTT, 0);
	run(500);
	CHECK(sm.view.state == RS_IDLE && hw.starts == 2 && nframes == 0);
	configure(60, false);
	run(60u * 1000u);
	CHECK(wait_start(3, 20000) && hw.space == 2200 && nframes == 1 && strncmp(frames[0], "N0TST-7>", 8) == 0);
	wait_idle();
}

#if CONFIG_APRS_RX
// An MDC-1200 burst as the board's receive audio, after what is queued: silence, the burst, silence
static int16_t mdc_audio[8000];
static void mdc_hear(uint8_t arg, uint16_t id)
{
	uint8_t tones[MDC1200_BURST_BYTES];
	uint16_t nbits = mdc1200_tones(MDC1200_OP_PTT_ID, arg, id, tones);
	afsk_mod_t m;
	afsk_mod_init(&m, 8000);
	memset(mdc_audio, 0, sizeof(mdc_audio));
	size_t k = afsk_mod_fsk(&m, tones, nbits, 6000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, mdc_audio + 400, 4000);
	brx.s = mdc_audio;
	brx.pos = 0;
	brx.n = k + 800;
}

static void test_mdc_decode(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;

	// A channel that doesn't decode: the receive audio path is left alone
	memset(&brx, 0, sizeof(brx));
	mdc_channel(CODEPLUG_ANI_PRE, 0x1A2B);
	run(200);
	CHECK(brx.starts == 0 && !sm.mdc_rx);

#if CONFIG_DMR
	// A unit's name: the private contact at RADIO_MDC_NAME_BASE + its ID (an ID without one shows as hex)
	contact_t named;
	memset(&named, 0, sizeof(named));
	named.id = RADIO_MDC_NAME_BASE + 0xBEEFu;
	named.type = CONTACT_PRIVATE;
	strcpy(named.name, "CLARENCE E-1");
	CHECK(codeplug_set_contact(900, &named));
#endif

	// Set to decode: the path runs while the channel is received, the squelch closed. A burst heard is the last ID
	mdc_channel(CODEPLUG_ANI_DECODE, 0);
	run(100);
	CHECK(brx.starts == 1 && sm.mdc_rx && !aprs_rx_listening() && sm.view.mdc.last_ms == 0);
	mdc_hear(MDC1200_ARG_PTT_POST, 0x0644);
	run(400);
	CHECK(sm.view.mdc.last_source == 0x0644 && sm.view.mdc.last_ms != 0 && sm.view.state == RS_IDLE);
#if CONFIG_DMR
	CHECK(sm.view.mdc.last_name[0] == '\0');	// no name for 0644
#endif
	uint32_t heard = sm.view.mdc.last_ms;
	run(3000);
	CHECK(sm.view.mdc.last_source == 0x0644 && sm.view.mdc.last_ms == heard);	// it stays, with its time

	// A reception: the squelch opens, the ID at its start is this caller's; when it ends, only the last ID stays
	hw.noise_on_ch = 10;
	run(100);
	CHECK(sm.view.state == RS_RX && sm.view.mdc.source == 0);	// the ID of 3 s ago is not this one's
	mdc_hear(MDC1200_ARG_PTT_PRE, 0xBEEF);
	run(400);
	CHECK(sm.view.state == RS_RX && sm.view.mdc.source == 0xBEEF && sm.view.mdc.last_source == 0xBEEF);
#if CONFIG_DMR
	CHECK(strcmp(sm.view.mdc.name, "CLARENCE E-1") == 0 && strcmp(sm.view.mdc.last_name, "CLARENCE E-1") == 0);
#endif
	hw.noise_on_ch = 0;
	run(1000);
	CHECK(sm.view.state == RS_IDLE && sm.view.mdc.source == 0 && sm.view.mdc.last_source == 0xBEEF);
#if CONFIG_DMR
	CHECK(sm.view.mdc.name[0] == '\0' && strcmp(sm.view.mdc.last_name, "CLARENCE E-1") == 0);	// the last one keeps it
#endif
	// The speaker during a burst (GPL fork, N2UGS): on through the preamble and sync word, the chirp; off from the
	// sync word to the burst's end, the green LED still on; then back on
	hw.noise_on_ch = 10;
	run(100);
	CHECK(sm.view.state == RS_RX && hw.speaker);
	mdc_hear(MDC1200_ARG_PTT_PRE, 0x2345);
	brx.paced = true;
	brx.paced_ms = now;
	brx.paced_given = 0;
	{
		int first_off = -1, last_off = -1, off_polls = 0;
		bool green = true;
		for (int t = 0; t < 400; t += 25) {
			run(25);
			if (!hw.speaker) {
				if (first_off < 0) first_off = t;
				last_off = t;
				off_polls++;
				green = green && (sm.view.leds & RADIO_LED_GREEN) != 0;
			}
		}
		// The burst starts 50 ms in (the silence before it); its sync word ends 80 ms later, its data 93 ms after. The
		// board hands the samples over up to 32 ms late, so the speaker goes off and on that much after the air.
		// (t is a poll's start: the speaker was seen at t + 25)
		CHECK(first_off + 25 >= 50 + 80 && last_off + 25 <= 50 + 173 + 64 && off_polls >= 2 && off_polls <= 5 && green);
		CHECK(hw.speaker && sm.view.state == RS_RX && sm.view.mdc.source == 0x2345 && !sm.mdc_mute);
	}
	brx.paced = false;
	hw.noise_on_ch = 0;
	run(1000);
	CHECK(sm.view.state == RS_IDLE && !sm.mdc_mute);

	// A burst just before the squelch opens (a slow tone squelch) still names the reception
	mdc_hear(MDC1200_ARG_PTT_PRE, 0x0001);
	run(300);
	CHECK(sm.view.state == RS_IDLE && sm.view.mdc.source == 0x0001);
	hw.noise_on_ch = 10;
	run(100);
	CHECK(sm.view.state == RS_RX && sm.view.mdc.source == 0x0001);
	hw.noise_on_ch = 0;
	run(1000);

	// Transmitting: the path is given back before keying, and taken again after
	int stops = brx.stops, starts = brx.starts;
	req(RREQ_PTT, 1);
	CHECK(sm.view.state == RS_TX && brx.stops == stops + 1 && !sm.mdc_rx);
	run(500);
	CHECK(brx.starts == starts);
	req(RREQ_PTT, 0);
	run(100);
	CHECK(sm.view.state == RS_IDLE && brx.starts == starts + 1 && sm.mdc_rx);
	CHECK(sm.view.mdc.last_source == 0x0001);	// the same channel: the last ID is still there

	// Our own ID on a channel that sends and decodes: both work in turn
	mdc_channel(CODEPLUG_ANI_PRE | CODEPLUG_ANI_DECODE, 0x1A2B);
	run(100);
	CHECK(sm.mdc_rx && sm.view.mdc.last_ms == 0);	// another channel load: no last ID
	req(RREQ_PTT, 1);
	run(400);
	CHECK(hw.starts == 1 && mdc_sent(MDC1200_ARG_PTT_PRE, 0x1A2B) && !sm.mdc_rx);
	req(RREQ_PTT, 0);
	run(100);
	mdc_hear(MDC1200_ARG_PTT_PRE, 0x7777);
	run(400);
	CHECK(sm.mdc_rx && sm.view.mdc.last_source == 0x7777);

	// The board can't start the path now (no memory for the audio): tried again every poll
	mdc_channel(CODEPLUG_ANI_DECODE, 0);
	fake_afsk.rx_start = NULL;
	run(100);
	CHECK(!sm.mdc_rx);

	// APRS listens on this frequency: the audio is APRS's, the decoder stays out
	fake_afsk.rx_start = b_rx_start;
	memset(&brx, 0, sizeof(brx));
	mdc_channel(CODEPLUG_ANI_DECODE, 0);
	run(100);
	CHECK(sm.mdc_rx && brx.starts == 1);
	chan.rx_hz = chan.tx_hz = APRS_HZ;
	radio_sm_init(&sm, now);
	strcpy(cp_name, "N0TST");
	configure(60, false);
	run(200);
	CHECK(aprs_rx_listening() && !sm.mdc_rx);
	// APRS receive off: the decoder takes the path
	aprs_cfg_t c;
	aprs_get_cfg(&c);
	c.rx_on = false;
	c.tx_on = false;
	aprs_set_cfg(&c, now);
	run(200);
	CHECK(!aprs_rx_listening() && sm.mdc_rx);
	mdc_hear(MDC1200_ARG_PTT_PRE, 0x0644);
	run(400);
	CHECK(sm.view.mdc.last_source == 0x0644);
	// ... and gives it back the moment APRS receive is on again, before APRS starts
	int before = brx.stops;
	c.rx_on = true;
	aprs_set_cfg(&c, now);
	run(RADIO_POLL_MS);
	CHECK(!sm.mdc_rx && brx.stops == before + 1 && aprs_rx_listening());
	fake_afsk = saved;
}
#endif
#endif

#if CONFIG_FIRE_TONES
// Fire tones and the scan (N2UGS): the area's CRC is read through once per codeplug, a moving scan reads nothing at
// its stops, and a scan stopped on a signal listens there
static void test_fire_scan(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	memset(&brx, 0, sizeof(brx));
	reset();
	fire_area();
	zone.count = 2;
	zone.channels[1] = 2;
	radio_sm_init(&sm, now);
	flash_reads = 0;
	run(100);
	uint32_t first = flash_reads;
	CHECK(sm.fire_on && sm.fire_ch == 1 && first > 0);
	// Another channel, the same codeplug: the departments without the CRC pass
	flash_reads = 0;
	req(RREQ_ZONE_POS, 1);
	run(100);
	CHECK(sm.fire_on && sm.fire_ch == 2 && flash_reads > 0 && flash_reads < first);
	// A new codeplug: the CRC pass again
	cp_serial++;
	flash_reads = 0;
	req(RREQ_ZONE_POS, 0);
	run(100);
	CHECK(sm.fire_on && sm.fire_ch == 1 && flash_reads == first);
	// A zone scan moving over empty channels reads nothing at its stops, nor listens
	flash_reads = 0;
	brx.starts = 0;
	req(RREQ_SCAN, RSCAN_ZONE);
	run(3000);
	CHECK(sm.scan.kind == SCAN_ZONE && sm.scan.steps > 20 && flash_reads == 0 && brx.starts == 0);
	// A signal stops it: the channel's departments load and the receiver listens for a page there
	hw.noise_on_ch = 30;
	run(500);
	CHECK(sm.scan.phase == SCAN_PH_HOLD);
	CHECK(sm.fire_on && sm.fire_ch == sm.view.channel_number);
	CHECK(brx.starts > 0);
	hw.noise_on_ch = 0;
	req(RREQ_SCAN, RSCAN_STOP);
	run(200);
	// Power save: a channel that listens for pages keeps its receiver awake (a nap would miss the tones) ...
	radio_settings_t rs = sm.set;
	rs.rx_save = 1;
	rs.rx_save_idle_s = 2;
	radio_sm_set_settings(&sm, &rs, now);
	req(RREQ_ZONE_POS, 0);
	rx_sleeps = 0;
	run(8000);
	CHECK(sm.fire_on && sm.mdc_rx && rx_sleeps == 0);
	memset(flash_mem, 0xFF, sizeof flash_mem);	// the tests after this have no fire tones
	cp_serial++;
	// ... and one that doesn't naps as before
	run(8000);
	CHECK(!sm.fire_on && !sm.mdc_rx && rx_sleeps > 0);
	rs.rx_save = 0;
	radio_sm_set_settings(&sm, &rs, now);
	run(200);
	fake_afsk = saved;
}

// N2UGS: the fast scan (radio_sm.c scan_fast_tick) passes a stop 20 ms after the retune. A channel that listens for pages
// keeps the regular poll's longer look: here the receiver shows the signal 22 ms after a retune, which the fast look misses
static uint32_t late_tuned;
static bool late_rx(uint32_t hz, radio_bw_t bw, const subtone_t *t)
{
	late_tuned = now;
	return r_rx(hz, bw, t);
}
static void late_status(radio_status_t *st)
{
	r_status(st);
	if (now - late_tuned < 22u) {
		st->noise = 120;
	}
}
static bool late_scan_status(uint32_t hz, radio_status_t *st)
{
	late_status(st);
	return hz == hw.rx_hz && now - late_tuned >= 7u;
}
static void run_ticks(uint32_t ms)
{
	for (uint32_t end = now + ms; now != end;) {
		now += 5u;
		if (now % RADIO_POLL_MS == 0) {
			radio_sm_poll(&sm, now);
		}
		if (now % RADIO_TICK_MS == 0) {
			radio_sm_tick(&sm, now);
		}
	}
}
static void test_fire_scan_fast(void)
{
	hal_radio_t radio = fake_radio;
	for (int watch = 0; watch < 2; watch++) {
		reset();
		if (watch) {
			fire_area();
		} else {
			memset(flash_mem, 0xFF, sizeof flash_mem);
		}
		cp_serial++;
		zone.count = 2;
		zone.channels[1] = 2;
		fake_radio.rx = late_rx;
		fake_radio.status = late_status;
		fake_radio.scan_status = late_scan_status;
		radio_sm_init(&sm, now);
		run_ticks(100);
		req(RREQ_SCAN, RSCAN_ZONE);
		uint32_t steps = sm.scan.steps;
		run_ticks(1000);
		steps = sm.scan.steps - steps;
		CHECK(watch ? steps >= 35 && steps <= 41 : steps >= 46);	// the fast scan elsewhere, as before
		hw.noise_on_ch = 30;
		run_ticks(500);
		CHECK((sm.scan.phase == SCAN_PH_HOLD) == (watch != 0));
		hw.noise_on_ch = 0;
		req(RREQ_SCAN, RSCAN_STOP);
		run_ticks(200);
	}
	fake_radio = radio;
	memset(flash_mem, 0xFF, sizeof flash_mem);
	cp_serial++;
}

// N2UGS: fire tone page loudness (radio/fire_loud.h). The pager warble at twice a beep's level; with the volume all
// the way down on a radio whose firmware sets the speaker level, the alert volume for the alert and the traffic after
// it, until the channel has been quiet FIRE_LOUD_HOLD_MS, FIRE_LOUD_MAX_MS have passed, or a key or a volume change
#include <math.h>
static int16_t page_pcm[8000 * 5];
static int vol_set = -1;	// the speaker level last given to the board
static void r_volume(uint8_t pct) { vol_set = pct; }
static int8_t p_volume(void) { return -1; }	// no knob: the stored step

static void page_feed(void)
{
	// ENGINE 1 (fire_area): A 349.0 Hz for 1 s, B 600.9 Hz for 3 s, then a second of silence (the decoder's latch
	// waits for the tone to end)
	for (size_t i = 0; i < sizeof page_pcm / sizeof page_pcm[0]; i++) {
		double f = i < 8000 ? 349.0 : 600.9;
		page_pcm[i] = i < 32000 ? (int16_t)(8000.0 * sin(2.0 * M_PI * f * (double)i / 8000.0)) : 0;
	}
	brx.s = page_pcm;
	brx.n = sizeof page_pcm / sizeof page_pcm[0];
	brx.pos = 0;
}

// The peak of the beep's own stream over its next blocks (the alert's level)
static int alert_peak(void)
{
	int peak = 0;
	int16_t spk[AUDIO_BLOCK_SAMPLES], mic[AUDIO_BLOCK_SAMPLES] = { 0 };
	for (int b = 0; b < 100 && pcm.cb != NULL; b++) {
		pcm.cb(mic, spk, pcm.ctx);
		for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
			int v = spk[i] < 0 ? -spk[i] : spk[i];
			peak = v > peak ? v : peak;
		}
	}
	return peak;
}

static bool paged(uint16_t seq0)
{
	for (int i = 0; i < 300 && sm.view.fire.seq == seq0; i++) {
		run(RADIO_POLL_MS);
	}
	return sm.view.fire.seq != seq0;
}

static void test_fire_loud(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	memset(&brx, 0, sizeof(brx));
	reset();
	fire_area();
	cp_serial++;
	radio_sm_init(&sm, now);
	run(200);
	CHECK(sm.fire_on && sm.fire_ch == 1);
	uint8_t beep_level = sm.set.beep_level;

	// A radio whose volume works in analog hardware only. The warble at twice a beep's level, no hold
	beep_reset_stats();
	pcm.cb = NULL;
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq));
	beep_stats_t bs;
	beep_get_stats(&bs);
	CHECK(bs.last == BEEP_FIRE_ALERT);
	int peak = alert_peak();
	int want = fire_alert_level(beep_level) * 160;	// beep.c AMP_PER_LEVEL
	CHECK(peak > want * 97 / 100 && peak <= want);
	CHECK(!sm.fire_loud.on && !sm.view.fire.loud);
	hw.noise_on_ch = 0;
	run(2000);

	// A radio whose firmware sets the level (no knob: the stored step). Volume all the way down: the page holds the
	// alert volume, the alert at twice a beep's level at that volume
	fake_radio.volume = r_volume;
	fake_power.volume = p_volume;
	req(RREQ_VOLUME, 0);
	run(200);
	CHECK(vol_set == 0);
	pcm.cb = NULL;
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq));
	CHECK(sm.fire_loud.on && sm.view.fire.loud);
	CHECK(vol_set == radio_volume_percent(FIRE_ALERT_VOLUME_STEP));
	peak = alert_peak();
	CHECK(peak > want * 97 / 100 && peak <= want);
	// The traffic after it: still loud while it lasts, and for FIRE_LOUD_HOLD_MS after
	run(20000);
	CHECK(sm.fire_loud.on && vol_set == radio_volume_percent(FIRE_ALERT_VOLUME_STEP));
	hw.noise_on_ch = 0;
	run(FIRE_LOUD_HOLD_MS - 1000);
	CHECK(sm.fire_loud.on);
	run(2000);
	CHECK(!sm.fire_loud.on && !sm.view.fire.loud && vol_set == 0);

	// A key gives the volume set back at once
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq) && sm.fire_loud.on);
	req(RREQ_FIRE_QUIET, 0);
	run(100);
	CHECK(!sm.fire_loud.on && vol_set == 0);
	hw.noise_on_ch = 0;
	run(2000);

	// So does a volume change (the new level)
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq) && sm.fire_loud.on);
	req(RREQ_VOLUME, 3);
	run(100);
	CHECK(!sm.fire_loud.on && vol_set == radio_volume_percent(3));
	req(RREQ_VOLUME, 0);
	hw.noise_on_ch = 0;
	run(2000);

	// Endless traffic: let go after FIRE_LOUD_MAX_MS
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq) && sm.fire_loud.on);
	run(FIRE_LOUD_MAX_MS - 5000);
	CHECK(sm.fire_loud.on);
	run(6000);
	CHECK(!sm.fire_loud.on && vol_set == 0);
	hw.noise_on_ch = 0;
	run(2000);

	// Not all the way down: only the alert is louder, the traffic plays at the volume set
	req(RREQ_VOLUME, 4);
	run(200);
	page_feed();
	hw.noise_on_ch = 30;
	CHECK(paged(sm.view.fire.seq));
	CHECK(!sm.fire_loud.on && vol_set == radio_volume_percent(4));
	hw.noise_on_ch = 0;
	run(2000);

	fake_radio.volume = NULL;
	fake_power.volume = NULL;
	memset(flash_mem, 0xFF, sizeof flash_mem);
	cp_serial++;
	run(200);
	fake_afsk = saved;
}
#endif

#if CONFIG_FIRE_TONES && CONFIG_DTMF_RX
// N2UGS DTMF pages (mdc/firetone.h): channel 1 listens for a two-tone department and two DTMF pages whose codes share
// a prefix ("1234", "123")
static void fire_area_dtmf(void)
{
	memset(flash_mem, 0xFF, sizeof flash_mem);
	uint8_t *t = flash_mem + FIRETONE_AREA + FIRETONE_HEADER_BYTES;
	memset(t, 0, 3 * FIRETONE_ENTRY_BYTES);
	t[0] = 3490 & 0xFF; t[1] = 3490 >> 8; t[2] = 6009 & 0xFF; t[3] = 6009 >> 8; t[4] = 10; t[5] = 30;
	memcpy(t + 6, "ENGINE 1", 8);
	uint8_t *d = t + FIRETONE_ENTRY_BYTES;
	d[0] = 4; d[1] = 0xFF; d[2] = 0x21; d[3] = 0x43;	// "1234": a digit a nibble, the first low
	memcpy(d + 6, "STATION 4", 9);
	d += FIRETONE_ENTRY_BYTES;
	d[0] = 3; d[1] = 0xFF; d[2] = 0x21; d[3] = 0x03;	// "123"
	memcpy(d + 6, "STATION 3", 9);
	const uint8_t recs[] = { 1, 0, 3, 0, 0, 1, 2 };		// channel 1: all three
	memcpy(t + 3 * FIRETONE_ENTRY_BYTES, recs, sizeof recs);
	uint32_t len = 3 * FIRETONE_ENTRY_BYTES + sizeof recs;
	uint32_t crc = firetone_crc32(0, t, len);
	uint8_t h[FIRETONE_HEADER_BYTES] = { 'F', 'T', 'N', '1', 3, 0, 1, 0, (uint8_t)crc, (uint8_t)(crc >> 8),
		(uint8_t)(crc >> 16), (uint8_t)(crc >> 24), (uint8_t)len, (uint8_t)(len >> 8), 0, 0 };
	memcpy(flash_mem + FIRETONE_AREA, h, sizeof h);
}

static int16_t dtmf_pcm[8000 * 4];

// digits sent 100 ms on, 100 ms off; gap_ms more silence where the string has a space; then a second of silence (the
// decoder ends a string 600 ms after its last digit)
static void dtmf_feed(const char *digits, unsigned gap_ms)
{
	static const char keys[] = "123A456B789C*0#D";
	static const double row[4] = { 697, 770, 852, 941 }, col[4] = { 1209, 1336, 1477, 1633 };
	size_t at = 0;
	memset(dtmf_pcm, 0, sizeof dtmf_pcm);
	for (const char *c = digits; *c != '\0'; c++) {
		if (*c == ' ') {
			at += (size_t)gap_ms * 8u;
			continue;
		}
		const char *k = strchr(keys, *c);
		int i = (int)(k - keys);
		for (size_t n = 0; n < 800 && at + n < sizeof dtmf_pcm / sizeof dtmf_pcm[0]; n++) {
			double v = 5000.0 * sin(2.0 * M_PI * row[i / 4] * (double)n / 8000.0) +
				   5000.0 * sin(2.0 * M_PI * col[i % 4] * (double)n / 8000.0);
			dtmf_pcm[at + n] = (int16_t)v;
		}
		at += 1600;
	}
	brx.s = dtmf_pcm;
	brx.n = sizeof dtmf_pcm / sizeof dtmf_pcm[0];
	brx.pos = 0;
}

static void test_dtmf_page(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	memset(&brx, 0, sizeof(brx));
	reset();
	fire_area_dtmf();
	memset(kv_dtmf, 0, sizeof kv_dtmf);
	cp_serial++;
	radio_sm_init(&sm, now);
	run(200);
	CHECK(sm.fire_on && sm.fire_ch == 1 && firetone_has_dtmf(&sm.fire));
	char code[FIRETONE_DTMF_MAX + 1];
	firetone_dtmf_code(&sm.fire.e[1], code);
	CHECK(strcmp(code, "1234") == 0);
	firetone_dtmf_code(&sm.fire.e[0], code);
	CHECK(code[0] == '\0');		// a two-tone department has no code

	// A DTMF-only channel decodes for its pages: the code pages its department, with the fire page's banner
	uint16_t seq = sm.view.fire.seq;
	dtmf_feed("1234", 0);
	hw.noise_on_ch = 30;
	CHECK(paged(seq) && strcmp(sm.view.fire.name, "STATION 4") == 0 && sm.view.fire.channel == 1);
	CHECK(sm.view.dtmf_rx.text[0] == '\0');	// the channel doesn't show DTMF: the page doesn't either
	// The shorter code sharing the prefix pages its own department
	seq = sm.view.fire.seq;
	dtmf_feed("123", 0);
	CHECK(paged(seq) && strcmp(sm.view.fire.name, "STATION 3") == 0);
	// A wrong digit, a longer string and a string cut by a long pause page nothing
	seq = sm.view.fire.seq;
	dtmf_feed("1235", 0);
	CHECK(!paged(seq));
	dtmf_feed("12345", 0);
	CHECK(!paged(seq));
	dtmf_feed("12 34", 800);		// over 600 ms between digits: two strings, "12" and "34"
	CHECK(!paged(seq));
	// The two-tone department on the same channel still pages
	page_feed();
	CHECK(paged(seq) && strcmp(sm.view.fire.name, "ENGINE 1") == 0);

	// With the channel's selective call: the page still alerts, and the selective call code still opens the speaker
	kv_dtmf[0] = 1;
	memcpy(kv_dtmf + 1 + 16, "555", 3);		// the selective call code
	chan.dtmf_selcall = true;
	cp_serial++;
	run(200);
	CHECK(sm.view.dtmf_rx.selcall && !sm.view.dtmf_rx.selcall_open);
	seq = sm.view.fire.seq;
	dtmf_feed("1234", 0);
	CHECK(paged(seq) && strcmp(sm.view.fire.name, "STATION 4") == 0);
	CHECK(!sm.view.dtmf_rx.selcall_open);	// a page isn't our selective call
	uint16_t dseq = sm.view.dtmf_rx.seq;
	dtmf_feed("555", 0);
	for (int i = 0; i < 300 && sm.view.dtmf_rx.seq == dseq; i++)
		run(RADIO_POLL_MS);
	run(RADIO_POLL_MS);			// the view follows the gate at the next poll
	CHECK(sm.view.dtmf_rx.selcall_open);
	chan.dtmf_selcall = false;
	memset(kv_dtmf, 0, sizeof kv_dtmf);
	hw.noise_on_ch = 0;
	run(2000);
	memset(flash_mem, 0xFF, sizeof flash_mem);
	cp_serial++;
	run(200);
	fake_afsk = saved;
}
#endif

#if CONFIG_FIRE_TONES && CONFIG_DTMF_RX
// Mute until paged: channel 1's watch record with a FIRETONE_MUTE_*
static void fire_mute_flag(uint8_t mute)
{
	uint8_t *a = flash_mem + FIRETONE_AREA, *t = a + FIRETONE_HEADER_BYTES;
	uint32_t len = (uint32_t)a[12] | (uint32_t)a[13] << 8;
	t[3 * FIRETONE_ENTRY_BYTES + 3] = mute;
	uint32_t crc = firetone_crc32(0, t, len);
	for (int i = 0; i < 4; i++)
		a[8 + i] = (uint8_t)(crc >> (8 * i));
}

static void test_fire_mute(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	memset(&brx, 0, sizeof(brx));
	reset();
	fire_area_dtmf();
	memset(kv_dtmf, 0, sizeof kv_dtmf);
	cp_serial++;
	radio_sm_init(&sm, now);
	run(200);

	// Without the flag traffic is heard as before
	hw.noise_on_ch = 30;
	run(500);
	CHECK(sm.view.state == RS_RX && hw.speaker && sm.view.fire.mute == RADIO_FIRE_MUTE_OFF);
	hw.noise_on_ch = 0;
	run(2000);

	// With it the carrier is received and shown, the speaker stays shut; the monitor opens it
	fire_mute_flag(FIRETONE_MUTE_TIMED);
	cp_serial++;
	run(200);
	CHECK(sm.view.fire.mute == RADIO_FIRE_MUTE_WAIT);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(sm.view.state == RS_RX && !hw.speaker);
	req(RREQ_MONITOR, 1);
	run(100);
	CHECK(hw.speaker);
	req(RREQ_MONITOR, 0);
	run(100);
	CHECK(!hw.speaker);

	// A code of no department here leaves it shut; a DTMF page opens it
	uint16_t seq = sm.view.fire.seq;
	dtmf_feed("1235", 0);
	CHECK(!paged(seq) && !hw.speaker);
	dtmf_feed("1234", 0);
	CHECK(paged(seq) && hw.speaker && sm.view.fire.mute == RADIO_FIRE_MUTE_OPEN);

	// Open for 30 s from the page, through gaps in the traffic; then mute for the next call
	hw.noise_on_ch = 0;
	run(10000);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(hw.speaker);
	hw.noise_on_ch = 0;
	run(21000);
	CHECK(sm.view.fire.mute == RADIO_FIRE_MUTE_WAIT);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(sm.view.state == RS_RX && !hw.speaker);
	// A call going on at 30 s is heard to its end
	seq = sm.view.fire.seq;
	dtmf_feed("1234", 0);
	CHECK(paged(seq) && hw.speaker);
	run(40000);
	CHECK(sm.view.state == RS_RX && hw.speaker);
	hw.noise_on_ch = 0;
	run(2000);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(!hw.speaker);

	// A two-tone page opens it too
	seq = sm.view.fire.seq;
	page_feed();
	CHECK(paged(seq) && hw.speaker);
	hw.noise_on_ch = 0;
	run(32000);

	// With the channel's selective call as well: either opens the speaker
	kv_dtmf[0] = 1;
	memcpy(kv_dtmf + 1 + 16, "555", 3);
	chan.dtmf_selcall = true;
	cp_serial++;
	run(200);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(!hw.speaker);
	seq = sm.view.fire.seq;
	dtmf_feed("1234", 0);
	CHECK(paged(seq) && hw.speaker && !sm.view.dtmf_rx.selcall_open);
	hw.noise_on_ch = 0;
	run(32000);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(!hw.speaker);
	dtmf_feed("555", 0);
	run(2500);
	CHECK(sm.view.dtmf_rx.selcall_open && hw.speaker);

	chan.dtmf_selcall = false;
	memset(kv_dtmf, 0, sizeof kv_dtmf);

	// Until reset: open however long it is quiet, mute again at the reset (a key) or on another channel
	fire_area_dtmf();
	fire_mute_flag(FIRETONE_MUTE_LATCH);
	zone.count = 2;
	zone.channels[1] = 2;
	cp_serial++;
	run(500);
	CHECK(!hw.speaker && !sm.view.fire.latched);
	seq = sm.view.fire.seq;
	dtmf_feed("1234", 0);
	CHECK(paged(seq) && hw.speaker && sm.view.fire.latched);
	hw.noise_on_ch = 0;
	run(120000);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(hw.speaker && sm.view.fire.latched);
	req(RREQ_FIRE_RESET, 0);
	run(100);
	CHECK(sm.view.state == RS_RX && !hw.speaker && !sm.view.fire.latched);
	seq = sm.view.fire.seq;
	page_feed();
	CHECK(paged(seq) && hw.speaker);
	hw.noise_on_ch = 0;
	run(2000);
	req(RREQ_ZONE_POS, 1);
	run(200);
	CHECK(sm.view.channel_number == 2 && sm.view.fire.mute == RADIO_FIRE_MUTE_OFF);
	req(RREQ_ZONE_POS, 0);
	run(200);
	hw.noise_on_ch = 30;
	run(500);
	CHECK(sm.view.channel_number == 1 && sm.view.state == RS_RX && !hw.speaker);

	// A codeplug written without the flag: heard again
	fire_area_dtmf();
	cp_serial++;
	run(500);
	CHECK(sm.view.fire.mute == RADIO_FIRE_MUTE_OFF && hw.speaker);
	hw.noise_on_ch = 0;
	run(2000);
	memset(flash_mem, 0xFF, sizeof flash_mem);
	cp_serial++;
	run(200);
	fake_afsk = saved;
}
#endif

#if CONFIG_SELCALL
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
// N2UGS: CCIR five-tone SelCall (docs/spec/selcall.md). The radio's ID is 12345, tones 70 ms, lead-in 600 ms
static void ccir_feed(const char *syms)
{
	static int16_t pcm[8000 * 2];
	size_t at = 400;
	memset(pcm, 0, sizeof pcm);
	for (; *syms != '\0'; syms++) {
		for (int n = 0; n < 560; n++, at++)
			pcm[at] = (int16_t)(6000.0 * sin(2.0 * M_PI * ccir_hz(*syms) * (double)at / 8000.0));
	}
	brx.s = pcm;
	brx.n = sizeof pcm / sizeof pcm[0];
	brx.pos = 0;
}

static bool called(const char *syms)		// a call on the air for 2 s, then the carrier drops
{
	uint16_t seq = sm.view.dtmf_rx.seq;
	hw.noise_on_ch = 30;
	run(100);
	ccir_feed(syms);
	run(2000);
	return sm.view.dtmf_rx.seq != seq;
}

static bool r_tone_key(bool down)
{
	tone_note(hw.tone_hz, down);
	return true;
}

static void sel_ticks(uint32_t ms)		// the radio task: a tick every 10 ms, a poll every 25
{
	for (uint32_t t = 0; t < ms; t += 5) {
		now += 5;
		if (now % RADIO_TICK_MS == 0)
			radio_sm_tick(&sm, now);
		if (now % RADIO_POLL_MS == 0)
			radio_sm_poll(&sm, now);
	}
}

static void sel_call(int32_t digits, uint32_t hz)
{
	tones_n = 0;
	radio_req_t req = { .type = RREQ_SELCALL, .arg = digits, .arg2 = hz };
	radio_sm_request(&sm, &req, now);
}

static void test_selcall(void)
{
	hal_afsk_t saved = fake_afsk;
	fake_afsk.rx_rate_hz = 8000;
	fake_afsk.rx_start = b_rx_start;
	fake_afsk.rx_read = b_rx_read;
	fake_afsk.rx_stop = b_rx_stop;
	fake_radio.tx_tone_key = r_tone_key;
	memset(&brx, 0, sizeof(brx));
	reset();
	chan.ani_type = CODEPLUG_ANI_CCIR;
	chan.ani_id = CODEPLUG_DTMF_SELCALL;
	codeplug_dtmf_sync(&chan);
	CHECK(chan.sel_ccir && chan.dtmf_selcall && !chan.dtmf_decode && chan.dtmf_pttid == 0);
	cp_serial++;
	radio_sm_init(&sm, now);
	run(200);

	// Shut until called: another's call opens nothing and isn't shown
	CHECK(!called("54321") && sm.view.state == RS_RX && !hw.speaker && !sm.view.dtmf_rx.selcall_open);
	// Ours opens the speaker, which stays open 30 s after the carrier
	CHECK(called("12345") && sm.view.dtmf_rx.event == RADIO_DTMF_EV_SELCALL && strcmp(sm.view.dtmf_rx.text, "12345") == 0);
	CHECK(hw.speaker && sm.view.dtmf_rx.selcall_open);
	hw.noise_on_ch = 0;
	run(25000);
	CHECK(sm.view.dtmf_rx.selcall_open);
	run(7000);
	CHECK(!sm.view.dtmf_rx.selcall_open);
	// A group we are in, one we aren't in
	CHECK(called("123AE") && sm.view.dtmf_rx.selcall_open && strcmp(sm.view.dtmf_rx.text, "123AA") == 0);
	hw.noise_on_ch = 0;
	run(32000);
	CHECK(!called("124AE") && !hw.speaker);
	// The monitor hears the channel uncalled
	sm.view.monitor = true;
	run(100);
	CHECK(hw.speaker);
	sm.view.monitor = false;
	// The channel shows the calls it hears
	hw.noise_on_ch = 0;
	run(1000);
	chan.ani_opts = CODEPLUG_ANI_DECODE;
	codeplug_dtmf_sync(&chan);
	cp_serial++;
	run(200);
	CHECK(called("5432E") && strcmp(sm.view.dtmf_rx.text, "54322") == 0 && sm.view.dtmf_rx.event == RADIO_DTMF_EV_STRING);
	CHECK(!sm.view.dtmf_rx.selcall_open && !hw.speaker);
	hw.noise_on_ch = 0;
	run(1000);

	// A call sent: 60 ms steps would drift, the ticks don't: silent lead-in, five tones back to back, off the air
	now = (now / 50 + 1) * 50;
	CHECK(!hw.keyed);
	sel_call(0x1233A, CH_HZ);
	sel_ticks(10);
	CHECK(hw.keyed && sm.view.state == RS_TX && strcmp(sm.view.dtmf_digits, "1233A") == 0);
	uint32_t keyed_at = now;
	sel_ticks(1500);
	CHECK(!hw.keyed && !sm.ptt && sm.sel_phase == 0 && sm.view.state != RS_TX);
	static const char want[] = "123EA";
	CHECK(tones_n >= 8 && tones_sent[0].keyed && !tones_sent[1].keyed && tones_sent[0].ms == tones_sent[1].ms);
	uint32_t t0 = tones_sent[2].ms;
	CHECK(t0 - keyed_at >= 580 && t0 - keyed_at <= 620);
	for (unsigned i = 0; i < 5; i++) {
		CHECK(tones_sent[2 + i].hz == ccir_hz(want[i]) && tones_sent[2 + i].keyed);
		CHECK(tones_sent[2 + i].ms - t0 >= 70 * i && tones_sent[2 + i].ms - t0 <= 70 * i + 10);
	}
	CHECK(tones_sent[7].hz == 0 && tones_sent[7].ms - t0 >= 350 && tones_sent[7].ms - t0 <= 360);
	CHECK(sm.view.dtmf_rx.selcall_open);	// and the caller hears the answer
	run(32000);
	CHECK(!sm.view.dtmf_rx.selcall_open);

	// PTT during the call takes the transmission over: it goes on after the tones
	sel_call(0x54321, CH_HZ);
	sel_ticks(200);
	radio_req_t ptt = { .type = RREQ_PTT, .arg = 1 };
	radio_sm_request(&sm, &ptt, now);
	sel_ticks(1500);
	CHECK(hw.keyed && sm.sel_phase == 0 && hw.tone_hz == 0);
	ptt.arg = 0;
	radio_sm_request(&sm, &ptt, now);
	sel_ticks(600);
	CHECK(!hw.keyed);
	run(1000);

	// Refused: asked on another channel, a receive-only channel, a channel without SelCall
	unsigned calls = (unsigned)hw.tx_calls;
	sel_call(0x54321, CH2_HZ);
	sel_ticks(100);
	CHECK((unsigned)hw.tx_calls == calls && sm.sel_phase == 0);
	chan.rx_only = true;
	cp_serial++;
	run(200);
	sel_call(0x54321, CH_HZ);
	sel_ticks(100);
	CHECK(sm.view.state == RS_TX_DENIED);
	sel_ticks(2000);
	CHECK((unsigned)hw.tx_calls == calls && sm.view.state != RS_TX_DENIED && !sm.ptt && sm.sel_phase == 0);
	chan.rx_only = false;
	chan.ani_type = CODEPLUG_ANI_NONE;
	codeplug_dtmf_sync(&chan);
	CHECK(!chan.sel_ccir);
	cp_serial++;
	run(200);
	sel_call(0x54321, CH_HZ);
	sel_ticks(200);
	CHECK((unsigned)hw.tx_calls == calls);
	fake_radio.tx_tone_key = NULL;
	fake_afsk = saved;
}
#endif

int main(void)
{
#if CONFIG_SELCALL
	test_selcall();
#endif
#if CONFIG_FIRE_TONES
	test_fire_scan();
	test_fire_scan_fast();
	test_fire_loud();
#endif
#if CONFIG_FIRE_TONES && CONFIG_DTMF_RX
	test_dtmf_page();
	test_fire_mute();
#endif
#if CONFIG_MDC1200
	test_mdc_ptt_id();
	test_mdc_radio_id();
	test_fm_mdc_roger();
#if CONFIG_APRS_RX
	test_mdc_decode();
#endif
#endif
	test_defaults();
	test_beacon_on_air();
	test_brazil_beacon();
	test_tx_limit();
	test_min_interval();
	test_busy_channel();
	test_bcast_channel();
	test_ptt_cuts();
#if CONFIG_DUAL_WATCH
	test_dual_watch_beacon();
	test_dual_receiver_beacon();
	test_dual_watch_beacon_abort();
#endif
	test_ptt_cuts_burst();
	test_not_amateur();
	test_manual_and_ptt_trigger();
	test_tx_power();
	test_tx_power_own();
	test_host_kiss_nmea();
	test_messages();
	test_message_ends_blocked();
	test_third_party_messages();
	test_m17_store();
	test_message_options();
	test_message_replaces_pending();
#if CONFIG_APRS_RX
	test_message_rejection();
#endif
	test_dmr_position();
	test_gps_setting();
	test_gps_status();
	test_cfg_store();
	test_dmr_dst();
	test_codeplug_path();
	test_codeplug_freq();
	test_codeplug_ssid();
	test_codeplug_ssid_first_zero();
	test_rf_failures();
#if CONFIG_APRS_RX
	test_stations_digi_igate();
	test_rx_release_on_retune();
	test_rx_stream();
	test_rx_board_only();
#if CONFIG_DUAL_WATCH
	test_dual_watch_rx_packets();
	test_dual_watch_rx_guards();
#endif
	test_station_lookup();
	test_station_range();
#endif
	printf("# aprsRadioTest: %d checks, %s\n", checks, failures ? "FAILED" : "PASSED");
	return failures ? 1 : 0;
}
