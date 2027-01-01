// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The DM-32UV radio file (boards/dm32/radio_dm32.c) against a fake FD6818, one RF section at a time: on the newer
// section (set-up B) 0x7D, GPIO 5 and 0x24 in FM transmit hold through mode changes, sleep, bursts and aborted
// transmissions; on the classic one none of these writes happen. P25 and NXDN sessions take their own receive words on the
// newer section only, and give the DMR ones back; no other mode's session changes a write on either
#define PLATFORM_HRC7000_H	// platform.h: C-SKY registers and assembly, faked below
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "modem/hrc7000/hrc7000.h"
#undef HRC7000_REG_BASE
#undef HRC7000_BUF_BASE
static uint32_t modem_regs[0x1000];
static uint8_t modem_buf[0x1000];
#define HRC7000_REG_BASE	modem_regs
#define HRC7000_BUF_BASE	modem_buf

static uint32_t DAC_DATA_B, DAC_DATA_C;
#define DAC_MAX			4095u
static bool pin_level[96];
static uint32_t hrc_irq_save(void) { return 0; }
static void hrc_irq_restore(uint32_t s) { (void)s; }
static void hrc_pin_write(uint8_t pin, bool level);
static void hrc_pin_out(uint8_t pin, bool level);
static void hrc_pin_in(uint8_t pin);
static bool hrc_pin_read(uint8_t pin);

void hrc_modem_analog_init(uint16_t dac_c);
void hrc_dac_b_power(bool on);

#include "../radio_dm32.c"
#include "dm32_bands.h"
#include "p25/p25.h"
#include "nxdn/nxdn.h"
#include "ysf/ysf_rx.h"
#include "m17/m17_engine.h"
#include "dstar/dv_engine.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static bool rx_ext_on;
const board_t board = { .bands = bands, .band_count = sizeof bands / sizeof bands[0], .rx_ext_count = 3,
			.rx_ext_on = &rx_ext_on, .power_count = 5, .nfm_rx_band = &bands[LOW_NFM_BAND],
			.manual_fm_tx_band = &bands[BENCH_TX_BAND] };

// ---- The FD6818 on its three pins ----

static struct {
	bool newer;		// the RF section: it locks only with 0x37 bit 15 set (set-up B)
	bool unlock;		// the synthesizer doesn't lock at all
	bool clk, driving, reading;
	uint32_t shift;
	int bits, out_bits;
	uint16_t regs[128];
	int writes[128];	// since start-up
	int bad;		// a TX or RX state entered with 0x24 wrong, or a malformed frame
	bool started;
	bool trace;
	bool logging;		// every write to log[]
	int n;
	struct { uint8_t reg; uint16_t val; } log[1024];
} chip;

static void chip_write(uint8_t reg, uint16_t val)
{
	if (chip.trace) {
		printf("%02X %04X\n", reg, val);
	}
	if (reg == 0x00 && (val & 0x8000u) != 0) {
		// Soft reset: reset words with every bit the read-modify-writes touch wrong, and others to keep
		memset(chip.regs, 0, sizeof chip.regs);
		chip.regs[0x33] = 0xFF02;
		chip.regs[0x34] = 0x5AE9;
	}
	chip.regs[reg] = val;
	chip.writes[reg]++;
	if (chip.logging && chip.n < (int)(sizeof chip.log / sizeof chip.log[0])) {
		chip.log[chip.n].reg = reg;
		chip.log[chip.n++].val = val;
	}
	if (chip.started && chip.newer && reg == FD6818_REG_STATE) {
		bool fm = mode == RADIO_MODE_FM;
#if CONFIG_DSTAR_TX_GMSK
		fm = fm || gmsk_fm;	// a GMSK burst is an FM transmission
#endif
		uint16_t want = val == FD6818_STATE_TX && fm ? 0x0000 : 0x8C7E;
		if ((val == FD6818_STATE_TX || val == FD6818_STATE_RX) && chip.regs[0x24] != want) {
			chip.bad++;
		}
	}
}

static uint16_t chip_read(uint8_t reg)
{
	if (reg == FD6818_REG_CSS_STATUS) {
		bool lock = !chip.unlock && (!chip.newer || (chip.regs[0x37] & 0x8000u) != 0);
		return lock ? FD6818_CSS_PLL_LOCK : 0;
	}
	return chip.regs[reg];
}

static void hrc_pin_write(uint8_t pin, bool level)
{
	bool was = pin_level[pin];
	pin_level[pin] = level;
	if (pin == PIN_FD_CS && was != level) {
		if (level && !chip.reading) {
			if (chip.bits == 24) {
				chip_write((uint8_t)(chip.shift >> 16) & 0x7Fu, (uint16_t)chip.shift);
			} else {
				chip.bad++;
			}
		}
		chip.bits = chip.out_bits = 0;
		chip.shift = 0;
		chip.reading = false;
		chip.driving = true;
	} else if (pin == PIN_FD_CLK && !was && level && !pin_level[PIN_FD_CS]) {
		if (!chip.driving) {
			chip.reading = true;
			chip.out_bits++;
		} else {
			chip.shift = (chip.shift << 1) | pin_level[PIN_FD_DATA];
			chip.bits++;
		}
	}
}

static void hrc_pin_out(uint8_t pin, bool level)
{
	if (pin == PIN_FD_DATA) {
		chip.driving = true;
	}
	hrc_pin_write(pin, level);
}

static void hrc_pin_in(uint8_t pin)
{
	if (pin == PIN_FD_DATA) {
		chip.driving = false;
	}
}

static bool hrc_pin_read(uint8_t pin)
{
	int n = chip.out_bits - 1;
	return pin == PIN_FD_DATA && n >= 0 && n < 16 && ((chip_read((uint8_t)chip.shift & 0x7Fu) >> (15 - n)) & 1u);
}

// ---- What the radio file calls besides the FD6818's driver ----

static uint32_t clock_ms;
uint32_t hal_millis(void) { return clock_ms; }
void hal_delay_ms(uint32_t ms) { (void)ms; }
void hal_delay_us(uint32_t us) { (void)us; }
bool bf_cal_valid(void) { return true; }
uint8_t bf_cal_tx_center(void) { return 128; }
uint16_t bf_cal_modcal(uint32_t hz) { return 0; }
uint16_t bf_cal_power_level(uint32_t hz, uint8_t level) { return (uint16_t)(1000u + 100u * level); }
uint8_t bf_cal_tx_byte(uint32_t hz, bf_cal_row_t row) { return 0x55; }
void hrc7000_attach(hrc7000_t *d, volatile uint32_t *regs, volatile uint8_t *buf) { d->regs = regs; d->buf = buf; }
void hrc7000_power_on_init(hrc7000_t *d, uint8_t c, uint8_t g) {}
void hrc7000_set_rf_tx_lead(hrc7000_t *d, uint8_t lead) {}
void hrc7000_fm_rx(hrc7000_t *d, bool wide) {}
void hrc7000_fm_tx(hrc7000_t *d, bool wide) {}
void hrc7000_fm_idle(hrc7000_t *d) {}
void hrc7000_dmr_enter(hrc7000_t *d, uint32_t b, uint8_t g) {}
void hrc7000_audio_bits(hrc7000_t *d, uint32_t set, uint32_t clear) {}
static bool mic_muted;
void hrc7000_codec_mute(hrc7000_t *d, bool m, bool l) { mic_muted = m; }
void hrc7000_set_subtone(hrc7000_t *d, bool tx, hrc7000_tone_t type, uint16_t value) {}
uint8_t hrc7000_dtmf_dev(uint32_t hz, bool wide) { return 0; }
bool hrc7000_tx_tail(hrc7000_t *d, bool on) { return true; }
void hrc7000_tx_tone(hrc7000_t *d, uint16_t hz, uint8_t dev) {}
void hrc7000_tx_tone_key(hrc7000_t *d, bool down) {}
void hrc7000_tx_tone_side(hrc7000_t *d, bool on) {}
bool hrc7000_tx_dtmf(hrc7000_t *d, char digit, uint8_t dev) { return true; }
void hrc_modem_analog_init(uint16_t dac_c) {}
void hrc_dac_b_power(bool on) {}
void hrc_audio_pcm_attach(hrc7000_t *m, void (*speaker_pcm)(bool on)) {}
void hrc_audio_pcm_ring(hrc7000_t *m, bool want) {}
void hrc_fm_rx_attach(hrc7000_t *m) {}
void hrc_dmr_board_init(hrc7000_t *m, const hrc_dmr_board_t *hooks) {}
void hrc_dmr_enter(void) {}
void hrc_dmr_leave(void) {}
bool hrc_dmr_tx_end(void) { return false; }
static bool armed;
void hrc_rfburst_arm(void) { armed = true; }
void hrc_rfburst_disarm(void) { armed = false; }
bool hrc_rfburst_armed(void) { return armed; }
static void afsk_stop(void) { afsk_tx_route(false); }
const hal_afsk_t hrc_afsk = { .tx_stop = afsk_stop };
void hrc_afsk_attach(hrc7000_t *m, const hrc_afsk_board_t *b) {}

// ---- One life of the radio ----

#define SIMPLEX		146520000u
#define SPLIT_RX	442000000u
#define SPLIT_TX	447000000u
#define BENCH		223500000u

static void at_nop(uint32_t us) { (void)us; }

// Receiving: the three words as they must be on this section
static void settled(int line)
{
	bool b = chip.newer;
	bool ok = chip.bad == 0 && chip.regs[FD6818_REG_STATE] == FD6818_STATE_RX && !transmitting &&
		chip.regs[0x7D] == (b ? 0xE92C : 0xE35E) && chip.regs[0x33] == (b ? 0xFD00 : 0xFC00) &&
		chip.regs[0x34] == (b ? 0x5A19 : 0x0019) && chip.regs[0x24] == (b ? 0x8C7E : 0x0000);
	if (!ok) {
		printf("FAIL line %d, section %c: bad %d, 30 %04X 7D %04X 33 %04X 34 %04X 24 %04X\n", line, b ? 'B' : 'A',
			chip.bad, chip.regs[0x30], chip.regs[0x7D], chip.regs[0x33], chip.regs[0x34], chip.regs[0x24]);
		failures++;
	}
	chip.bad = 0;
}
#define SETTLED()	settled(__LINE__)

static void keyed(int line, uint32_t hz)
{
	if (!dm32_radio.tx(hz, RADIO_BW_12K5, 0, NULL) || chip.regs[FD6818_REG_STATE] != FD6818_STATE_TX ||
	    chip.regs[0x24] != 0 || chip.regs[0x7D] != (chip.newer ? 0xE92C : 0xE35E)) {
		printf("FAIL line %d: not keyed as expected\n", line);
		failures++;
	}
}
#define KEYED(hz)	keyed(__LINE__, hz)

static void dmr_over(void)
{
	CHECK(dm32_radio.tx(SPLIT_TX, RADIO_BW_12K5, 1, NULL) && armed);
	for (int i = 0; i < 3; i++) {
		burst_on(at_nop, at_nop);
		CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_TX);
		burst_off();
		CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_RX);
	}
}

#if CONFIG_DSTAR_TX_GMSK
// D-STAR's GMSK over: the FD6818 as in FM transmit for the burst (0x24 cleared, the FM filter), then the DMR receive
// words back, and the next over is an ordinary burst
static void gmsk_over(void)
{
	CHECK(modem.gmsk_rfb_raw == chip.newer && modem.gmsk_rfa_raw == !chip.newer);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	uint16_t bw = chip.regs[0x43], band = chip.regs[0x40], freq = chip.regs[0x38];
	CHECK(dm32_radio.tx(SPLIT_TX, RADIO_BW_12K5, 1, NULL) && armed);
	modem.gmsk_raw_active = true;	// the modem's, from its key-up to the end
	burst_on(at_nop, at_nop);
	CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_TX && chip.regs[0x24] == 0 && chip.regs[0x38] != freq);
	CHECK(chip.regs[0x43] == fm_bw_reg(RADIO_BW_12K5));
	CHECK(!chip.newer || chip.regs[0x50] == 0x3B20);
	modem.gmsk_raw_active = false;	// gone before the RF task switches back
	burst_off();
	CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_RX && chip.regs[0x38] == freq);
	CHECK(chip.regs[0x43] == bw && chip.regs[0x40] == band);
	dmr_tx_end();
	SETTLED();
	dmr_over();
	CHECK(!chip.newer || chip.regs[0x50] == 0x3B18);
	dmr_tx_end();
	SETTLED();
}
#endif

// The fast scan's reading: only on the frequency asked for, 7 ms after the retune, with the synthesizer locked, while
// receiving. The same level and noise as the regular poll
static void scan_reading(void)
{
	radio_status_t f = { 0 }, p = { 0 };
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	clock_ms += 6;
	CHECK(!dm32_radio.scan_status(SPLIT_RX, &f));
	clock_ms += 1;
	chip.regs[FD_REG_RSSI] = 0x0090;
	chip.regs[FD_REG_NOISE] = 0x0035;
	CHECK(dm32_radio.scan_status(SPLIT_RX, &f));
	dm32_radio.status(&p);
	CHECK(f.rssi_dbm == p.rssi_dbm && f.noise == p.noise);
	CHECK(!dm32_radio.scan_status(SPLIT_TX, &f));
	chip.unlock = true;
	CHECK(!dm32_radio.scan_status(SPLIT_RX, &f));
	chip.unlock = false;
	CHECK(dm32_radio.scan_status(SPLIT_RX, &f));
	dm32_radio.rx_sleep(true);
	CHECK(!dm32_radio.scan_status(SPLIT_RX, &f));
	dm32_radio.rx_sleep(false);
	clock_ms += 10;
	CHECK(dm32_radio.scan_status(SPLIT_RX, &f));
	KEYED(SPLIT_TX);
	CHECK(!dm32_radio.scan_status(SPLIT_RX, &f));
	dm32_radio.tx_off();
}

// ---- Sessions of the other digital modes (hrc_dmr_board_t.rx_profile) ----

// The receive words in the chip: a P25 or NXDN session's on the newer section, else the section's DMR ones. air_43:
// the filter alone, which a transmission keeps on the DMR word
static void words(int line, bool air, bool air_43)
{
	static const struct { uint8_t reg; uint16_t a, b, b_air; } w[] = {
		{ 0x48, 0xBBBF, 0xB2FD, 0xB2F2 }, { 0x13, 0x037E, 0x03DF, 0x03FF },
		{ 0x4F, 0x302F, 0x2A28, 0x3630 }, { 0x73, 0x0000, 0x6681, 0x6691 },
	};
	for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) {
		uint16_t want = !chip.newer ? w[i].a : air ? w[i].b_air : w[i].b;
		if (chip.regs[w[i].reg] != want) {
			printf("FAIL line %d: %02X = %04X, not %04X\n", line, w[i].reg, chip.regs[w[i].reg], want);
			failures++;
		}
	}
	uint16_t bw = !chip.newer ? 0x4048 : air_43 ? 0x3028 : 0x3048;
	if (chip.regs[0x43] != bw) {
		printf("FAIL line %d: 43 = %04X, not %04X\n", line, chip.regs[0x43], bw);
		failures++;
	}
}
#define WORDS(air, air_43)	words(__LINE__, air, air_43)

// Keyed in a session: the filter's word is the DMR one from the key-up to the end
static void air_over(bool air)
{
	CHECK(dm32_radio.tx(SPLIT_TX, RADIO_BW_12K5, 1, NULL) && armed);
	WORDS(air, false);
	burst_on(at_nop, at_nop);
	CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_TX);
	WORDS(air, false);
	burst_off();
	CHECK(chip.regs[FD6818_REG_STATE] == FD6818_STATE_RX);
}

// One session from open to close, from DMR receive back to it. p NULL: the same steps with no session. air: it takes
// the P25 and NXDN words
static void session(const air_profile_t *p, bool air)
{
	void (*profile)(const air_profile_t *) = dmr_board.rx_profile;
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	WORDS(false, false);
	profile(p);
	WORDS(air, air);
	// Retunes, a trunked call's or the scan's; sleep on the channel
	CHECK(dm32_radio.rx(SPLIT_RX + 1000000u, RADIO_BW_12K5, NULL));
	WORDS(air, air);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	dm32_radio.rx_sleep(true);
	dm32_radio.rx_sleep(false);
	WORDS(air, air);
	SETTLED();
	// Overs: the receiver kept on the channel, and tuned again
	air_over(air);
	dmr_tx_end();
	WORDS(air, air);
	air_over(air);
	dm32_radio.tx_off();
	WORDS(air, air);
	SETTLED();
	// P25 Phase 2: the engine closes, the raw tap listens on the DMR words, the engine opens again
	profile(NULL);
	WORDS(false, false);
	CHECK(dm32_radio.rx(SPLIT_RX + 2000000u, RADIO_BW_12K5, NULL));
	WORDS(false, false);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	profile(p);
	WORDS(air, air);
	// Out of DMR under an open session and back: FM on its own words, then the session's
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_25K, NULL));
	CHECK(chip.regs[0x48] == (chip.newer ? 0xB386 : 0xBBBF) && chip.regs[0x43] == 0x3028);
	CHECK(chip.regs[0x13] == (chip.newer ? 0x03DF : 0x037E) && chip.regs[0x73] == (chip.newer ? 0x6681 : 0));
	CHECK(chip.regs[0x4F] == (chip.newer ? 0x2A28 : 0x302F));
	KEYED(SIMPLEX);
	dm32_radio.tx_off();
	SETTLED();
	dm32_radio.set_mode(RADIO_MODE_DMR);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	WORDS(air, air);
	// Closed with a transmission on: DMR receive after it
	air_over(air);
	profile(NULL);
	WORDS(false, false);
	dm32_radio.tx_off();
	WORDS(false, false);
	// Opened and closed in FM (the radio left DMR first): nothing left for the next DMR channel
	profile(p);
	dm32_radio.set_mode(RADIO_MODE_FM);
	profile(NULL);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	dm32_radio.set_mode(RADIO_MODE_DMR);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	WORDS(false, false);
	dmr_over();
	dmr_tx_end();
	WORDS(false, false);
	SETTLED();
}

static void sessions(void)
{
	static const struct { const air_mode_t *mode; bool air; } modes[] = {
		{ &p25_air_mode, true }, { &nxdn_air_mode, true }, { &nxdn_air_mode_9600, true },
		{ &ysf_air_mode, false }, { &m17_air_mode, false }, { &dstar_air_mode, false },
	};
	static __typeof__(chip.log) plain;
	dm32_radio.set_mode(RADIO_MODE_DMR);
	session(NULL, false);
	chip.logging = true;
	chip.n = 0;
	session(NULL, false);
	int plain_n = chip.n;
	memcpy(plain, chip.log, sizeof plain);
	CHECK(plain_n > 100 && plain_n < (int)(sizeof plain / sizeof plain[0]));
	for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) {
		bool air = modes[i].air && chip.newer;
		chip.n = 0;
		session(&modes[i].mode->profile, air);
		// Without words of its own the session changes no write at all
		bool same = chip.n == plain_n && memcmp(plain, chip.log, sizeof plain[0] * (size_t)plain_n) == 0;
		if (same == air) {
			printf("FAIL: %s, %d writes against %d\n", modes[i].mode->name, chip.n, plain_n);
			failures++;
		}
	}
	chip.logging = false;
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();
}

static void life(bool newer)
{
	static const subtone_t ctcss = { TONE_CTCSS, 1000 }, dcs = { TONE_DCS, 023 };
	chip.newer = newer;
	pin_level[PIN_FD_CS] = true;
	dm32_radio.init();
	CHECK(rf_b == newer && !rf_unlocked);
	int boot_7d = chip.writes[0x7D], boot_33 = chip.writes[0x33], boot_34 = chip.writes[0x34], boot_24 = chip.writes[0x24];
	chip.started = true;

	// A transmission before any receive: nothing to go back to until the first tune, and a second key-up keeps the word
	KEYED(SIMPLEX);
	dm32_radio.tx_off();
	KEYED(SIMPLEX);
	dm32_radio.tx_off();
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();
	// The same, then straight into DMR transmit without a receive tune
	KEYED(SIMPLEX);
	dm32_radio.set_mode(RADIO_MODE_DMR);
	dmr_over();
	dm32_radio.tx_off();
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	SETTLED();
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();

	// FM overs: simplex and split, with tones; keyed twice; ended by a receive tune
	KEYED(SIMPLEX);
	dm32_radio.tx_off();
	SETTLED();
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_25K, &ctcss));
	KEYED(SPLIT_TX);
	KEYED(SPLIT_TX);
	dm32_radio.tx_off();
	SETTLED();
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_25K, &dcs));
	KEYED(SPLIT_TX);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();
#if CONFIG_TONE_SCAN
	CHECK(dm32_radio.rx_tone_test(&ctcss));
	SETTLED();
#endif

	// Squelch, APRS listening, and AFSK over an FM transmission
	dm32_radio.audio(true);
	aprs_listen_route(true);
	KEYED(SIMPLEX);
	CHECK(afsk_tx_route(true) && chip.regs[0x24] == 0);
	dm32_radio.tx_off();
	aprs_listen_route(false);
	dm32_radio.audio(false);
	SETTLED();

	// Sleep and wake, and a key-up from sleep
	dm32_radio.rx_sleep(true);
	dm32_radio.rx_sleep(false);
	SETTLED();
	dm32_radio.rx_sleep(true);
	KEYED(SIMPLEX);
	dm32_radio.tx_off();
	SETTLED();

	// The bench band's transmission given up when the synthesizer doesn't lock; a refused one
	chip.unlock = true;
	CHECK(!dm32_radio.tx(BENCH, RADIO_BW_12K5, 0, NULL));
	chip.unlock = false;
	SETTLED();
	CHECK(!dm32_radio.tx(100000000u, RADIO_BW_12K5, 0, NULL));
	SETTLED();

	// FM transmit straight to DMR receive, DMR overs kept on the channel and not, and back to FM
	KEYED(SIMPLEX);
	dm32_radio.set_mode(RADIO_MODE_DMR);
	CHECK(dm32_radio.rx(SPLIT_RX, RADIO_BW_12K5, NULL));
	SETTLED();
	dmr_over();
	dmr_tx_end();
	SETTLED();
	dmr_over();
	dm32_radio.tx_off();
	SETTLED();
	dm32_radio.rx_sleep(true);
	dm32_radio.rx_sleep(false);
	SETTLED();
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();

#if CONFIG_DSTAR_TX_GMSK
	dm32_radio.set_mode(RADIO_MODE_DMR);
	gmsk_over();
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	SETTLED();
#endif
	sessions();

	// Nothing after start-up writes 0x7D and GPIO 5; the classic section never writes 0x24
	CHECK(chip.writes[0x7D] == boot_7d && chip.writes[0x33] == boot_33 && chip.writes[0x34] == boot_34);
	CHECK(newer || (boot_24 == 0 && chip.writes[0x24] == 0));
}

// The CTCSS tail (radio-features.md 3.3b): the microphone is off while it goes out, back with PTT again and at the end.
// A transmission without one, or with DCS, leaves the microphone alone
static void ctcss_tail(void)
{
	const subtone_t ctcss = { TONE_CTCSS, 1000 }, dcs = { TONE_DCS, 19 };
	dm32_radio.set_mode(RADIO_MODE_FM);
	CHECK(dm32_radio.rx(SIMPLEX, RADIO_BW_12K5, NULL));
	dm32_radio.tx_ctcss_tail(CTCSS_TAIL_180);
	CHECK(modem.ctcss_tail == HRC7000_CTCSS_TAIL_180 && !dm32_radio.tx_tail(true));
	CHECK(dm32_radio.tx(SIMPLEX, RADIO_BW_12K5, 0, &ctcss) && !mic_muted);
	CHECK(dm32_radio.tx_tail(true) && mic_muted);
	CHECK(dm32_radio.tx_tail(false) && !mic_muted);
	CHECK(dm32_radio.tx_tail(true) && mic_muted);
	dm32_radio.tx_off();
	CHECK(!mic_muted);
	CHECK(dm32_radio.tx(SIMPLEX, RADIO_BW_12K5, 0, &dcs) && dm32_radio.tx_tail(true) && !mic_muted);
	dm32_radio.tx_off();
	dm32_radio.tx_ctcss_tail(CTCSS_TAIL_OFF);
	CHECK(dm32_radio.tx(SIMPLEX, RADIO_BW_12K5, 0, &ctcss));
	CHECK(dm32_radio.tx_tail(true) && !mic_muted);
	dm32_radio.tx_off();
}

// One section a run: the radio file's state is static. "trace" prints every FD6818 write
int main(int argc, char **argv)
{
	bool newer = argc > 1 && argv[1][0] == 'B';
	chip.trace = argc > 2 && strcmp(argv[2], "trace") == 0;
	life(newer);
	scan_reading();
	ctcss_tail();
	if (failures) {
		printf("dm32RfBTest %c: %d failures\n", newer ? 'B' : 'A', failures);
		return 1;
	}
	if (!chip.trace) {
		printf("dm32RfBTest %c: all passed\n", newer ? 'B' : 'A');
	}
	return 0;
}
