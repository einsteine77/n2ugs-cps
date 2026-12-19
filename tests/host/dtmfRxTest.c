// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
/*
 * Host tests for DTMF receive (core/dtmf): all 16 digits clean, noisy, weak and with ±4 dB twist; 40 ms tones and gaps;
 * strings and their 600 ms end; talk-off (a voice-like signal, music-like chords, a single tone, noise) must give no
 * digit; the selective call and stun / kill / revive matching, the inhibit state and the selective call gate's hang.
 *
 *   make -C tests/host
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dtmf/dtmf_rx.h"
#include "dtmf/dtmf_sel.h"

static int failures = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define RATE	8000
#define MAXS	(RATE * 40)

static int16_t buf[MAXS];
static size_t len;
static uint32_t rng = 12345;

static double noise(void)
{
	// about Gaussian, unit variance (sum of 12 uniforms)
	double s = 0;
	for (int i = 0; i < 12; i++) {
		rng = rng * 1103515245u + 12345u;
		s += (double)((rng >> 8) & 0xFFFF) / 65536.0;
	}
	return s - 6.0;
}

static const double rows[4] = { 697, 770, 852, 941 }, cols[4] = { 1209, 1336, 1477, 1633 };
static const char *keys = "123A456B789C*0#D";

static void put(double v)
{
	if (len >= MAXS)
		return;
	if (v > 32767) v = 32767;
	if (v < -32768) v = -32768;
	buf[len++] = (int16_t)lrint(v);
}

// A digit: amplitudes in dBFS for the row and column tones, plus noise at noise_db (dBFS RMS, -200 none)
static void tone(char d, double ms, double row_db, double col_db, double noise_db)
{
	const char *p = strchr(keys, d);
	int k = (int)(p - keys);
	double fr = rows[k / 4], fc = cols[k % 4];
	double ar = 32767 * pow(10, row_db / 20), ac = 32767 * pow(10, col_db / 20), an = 32767 * pow(10, noise_db / 20);
	int n = (int)(ms * RATE / 1000);
	static double t;
	for (int i = 0; i < n; i++, t += 1.0 / RATE)
		put(ar * sin(2 * M_PI * fr * t) + ac * sin(2 * M_PI * fc * t + 1.0) + (noise_db > -199 ? an * noise() : 0));
}

static void silence(double ms, double noise_db)
{
	int n = (int)(ms * RATE / 1000);
	double an = 32767 * pow(10, noise_db / 20);
	for (int i = 0; i < n; i++)
		put(noise_db > -199 ? an * noise() : 0);
}

// Runs the buffer through a fresh receiver in odd-sized chunks: the digits accepted and the strings ended
static void run(char *digits, size_t dmax, char strings[][DTMF_RX_MAX + 1], int *nstr)
{
	static dtmf_rx_t rx;
	dtmf_rx_init(&rx);
	size_t nd = 0;
	*nstr = 0;
	for (size_t off = 0; off < len;) {
		uint16_t n = (uint16_t)(len - off < 97 ? len - off : 97);
		uint8_t r = dtmf_rx_feed(&rx, buf + off, n);
		if ((r & DTMF_RX_DIGIT) && nd + 1 < dmax)
			digits[nd++] = rx.digit;
		if (r & DTMF_RX_DONE)
			strcpy(strings[(*nstr)++], rx.done);
		off += n;
	}
	if (dtmf_rx_flush(&rx) & DTMF_RX_DONE)
		strcpy(strings[(*nstr)++], rx.done);
	digits[nd] = '\0';
}

static void expect(const char *want_digits, int want_strings, const char *what)
{
	char d[64], s[8][DTMF_RX_MAX + 1];
	int ns;
	run(d, sizeof d, s, &ns);
	checks++;
	if (strcmp(d, want_digits) != 0 || (want_strings >= 0 && ns != want_strings)) {
		failures++;
		printf("FAIL %s: digits \"%s\" (want \"%s\"), %d strings (want %d)\n", what, d, want_digits, ns, want_strings);
	}
}

static void test_digits(void)
{
	// Each digit alone, clean, -10 dBFS, 80 ms
	for (int k = 0; k < 16; k++) {
		char w[2] = { keys[k], 0 };
		len = 0;
		silence(50, -200);
		tone(keys[k], 80, -10, -10, -200);
		silence(700, -200);
		expect(w, 1, "single digit");
	}
	// All 16 as one string, 80 / 80 ms, with noise 20 dB down
	len = 0;
	silence(50, -60);
	for (int k = 0; k < 16; k++) {
		tone(keys[k], 80, -12, -12, -32);
		silence(80, -32);
	}
	silence(700, -32);
	expect("123A456B789C*0#D", 1, "16 digits noisy");
	// Weak: -30 dBFS each tone
	len = 0;
	tone('5', 100, -30, -30, -200);
	silence(700, -200);
	expect("5", 1, "weak");
	// Twist +4 and -4 dB (column relative to row), and too much twist (+10 dB) is no digit
	len = 0;
	tone('9', 100, -14, -10, -200);
	silence(100, -200);
	tone('1', 100, -10, -14, -200);
	silence(700, -200);
	expect("91", 1, "twist ±4 dB");
	len = 0;
	tone('9', 100, -20, -10, -200);
	silence(700, -200);
	expect("", 0, "twist +10 dB");
	// 40 ms tones with 40 ms gaps, the same digit repeated
	len = 0;
	for (int i = 0; i < 4; i++) {
		tone('7', 40, -10, -10, -200);
		silence(40, -200);
	}
	silence(700, -200);
	expect("7777", 1, "40 ms tones and gaps");
	// A long tone is one digit
	len = 0;
	tone('#', 1500, -10, -10, -200);
	silence(700, -200);
	expect("#", 1, "long tone once");
	// Two strings: the 600 ms end
	len = 0;
	tone('1', 80, -10, -10, -200); silence(80, -200);
	tone('2', 80, -10, -10, -200); silence(800, -200);
	tone('3', 80, -10, -10, -200); silence(800, -200);
	expect("123", 2, "two strings");
	// Too weak (-45 dBFS) is no digit
	len = 0;
	tone('4', 100, -45, -45, -200);
	silence(700, -200);
	expect("", 0, "too weak");
}

static void test_talkoff(void)
{
	// Voice-like: a 120 Hz pulse train through two moving formants, 10 s
	len = 0;
	double t = 0, f1 = 500, f2 = 1500;
	double y1 = 0, y1b = 0, y2 = 0, y2b = 0;
	for (int i = 0; i < RATE * 10; i++, t += 1.0 / RATE) {
		double pitch = 110 + 30 * sin(2 * M_PI * 0.7 * t);
		double x = fmod(t * pitch, 1.0) < 0.05 ? 8000 : 0;
		f1 = 450 + 300 * sin(2 * M_PI * 1.3 * t);
		f2 = 1400 + 600 * sin(2 * M_PI * 0.9 * t + 1);
		double r = 0.97;
		double c1 = 2 * r * cos(2 * M_PI * f1 / RATE), c2 = 2 * r * cos(2 * M_PI * f2 / RATE);
		double o1 = x + c1 * y1 - r * r * y1b; y1b = y1; y1 = o1;
		double o2 = x + c2 * y2 - r * r * y2b; y2b = y2; y2 = o2;
		put(0.05 * o1 + 0.04 * o2 + 300 * noise());
	}
	expect("", 0, "voice-like talk-off");
	// Music-like: chords of three tones with harmonics, changing every 250 ms
	len = 0;
	static const double notes[] = { 261.6, 329.6, 392.0, 440.0, 523.3, 587.3, 659.3, 698.5, 784.0, 880.0, 987.8 };
	t = 0;
	for (int c = 0; c < 40; c++) {
		double a = notes[(c * 3) % 11], b = notes[(c * 5 + 2) % 11], d = notes[(c * 7 + 4) % 11];
		for (int i = 0; i < RATE / 4; i++, t += 1.0 / RATE) {
			double v = 0;
			for (int h = 1; h <= 4; h++)
				v += (sin(2 * M_PI * a * h * t) + sin(2 * M_PI * b * h * t) + sin(2 * M_PI * d * h * t)) / h;
			put(2500 * v);
		}
	}
	expect("", 0, "music-like talk-off");
	// One tone of a pair alone, and a 1 kHz tone
	len = 0;
	for (int i = 0; i < RATE; i++)
		put(10000 * sin(2 * M_PI * 770 * i / (double)RATE));
	for (int i = 0; i < RATE; i++)
		put(10000 * sin(2 * M_PI * 1000 * i / (double)RATE));
	expect("", 0, "single tones");
	// Noise, loud
	len = 0;
	silence(5000, -10);
	expect("", 0, "noise");
	// Full-scale square waves at each tone and DC steps: no overflow (the 32-bit bound), no digit
	len = 0;
	static const double sq[] = { 697, 770, 852, 941, 1209, 1336, 1477, 1633, 50 };
	for (int f = 0; f < 9; f++)
		for (int i = 0; i < RATE / 2; i++)
			put(fmod(i * sq[f] / RATE, 1.0) < 0.5 ? 32767 : -32768);
	for (int i = 0; i < RATE; i++)
		put(i % 410 < 205 ? 32767 : -32768);
	expect("", 0, "full-scale square waves");
	// A full-scale digit still decodes
	len = 0;
	tone('8', 100, -6.1, -6.1, -200);
	silence(700, -200);
	expect("8", 1, "full-scale digit");
}

static void test_sel(void)
{
	dtmf_cfg_t c;
	memset(&c, 0, sizeof c);
	strcpy(c.selcall, "123");
	strcpy(c.stun, "9999");
	strcpy(c.kill, "6666");
	strcpy(c.revive, "1111");
	CHECK(dtmf_sel_match(&c, "123", true) == DTMF_ACT_SELCALL);
	CHECK(dtmf_sel_match(&c, "123", false) == DTMF_ACT_NONE);
	CHECK(dtmf_sel_match(&c, "1234", true) == DTMF_ACT_NONE);	// exact only
	CHECK(dtmf_sel_match(&c, "9999", false) == DTMF_ACT_STUN);
	CHECK(dtmf_sel_match(&c, "6666", true) == DTMF_ACT_KILL);
	CHECK(dtmf_sel_match(&c, "1111", false) == DTMF_ACT_REVIVE);
	CHECK(dtmf_sel_match(&c, "", true) == DTMF_ACT_NONE);
	// Codes left empty never match
	dtmf_cfg_t e;
	memset(&e, 0, sizeof e);
	CHECK(dtmf_sel_match(&e, "123", true) == DTMF_ACT_NONE);
	// The inhibit state
	CHECK(dtmf_sel_inhibit(DTMF_INHIBIT_NONE, DTMF_ACT_STUN) == DTMF_INHIBIT_STUN);
	CHECK(dtmf_sel_inhibit(DTMF_INHIBIT_STUN, DTMF_ACT_KILL) == DTMF_INHIBIT_KILL);
	CHECK(dtmf_sel_inhibit(DTMF_INHIBIT_KILL, DTMF_ACT_STUN) == DTMF_INHIBIT_KILL);
	CHECK(dtmf_sel_inhibit(DTMF_INHIBIT_KILL, DTMF_ACT_REVIVE) == DTMF_INHIBIT_NONE);
	CHECK(dtmf_sel_inhibit(DTMF_INHIBIT_STUN, DTMF_ACT_SELCALL) == DTMF_INHIBIT_STUN);
	// The gate: shut until opened, open while the carrier is up, 5 s hang after it drops
	dtmf_gate_t g;
	memset(&g, 0, sizeof g);
	CHECK(!dtmf_gate_update(&g, true, 1000));
	dtmf_gate_open(&g);
	CHECK(dtmf_gate_update(&g, true, 1100));
	CHECK(dtmf_gate_update(&g, false, 2000));
	CHECK(dtmf_gate_update(&g, false, 6999));
	CHECK(dtmf_gate_update(&g, true, 6999));	// the carrier back: the hang starts over
	CHECK(dtmf_gate_update(&g, false, 8000));
	CHECK(dtmf_gate_update(&g, false, 12999));
	CHECK(!dtmf_gate_update(&g, false, 13000));
	CHECK(!dtmf_gate_update(&g, true, 13100));	// closed stays closed until the code again
	dtmf_gate_open(&g);
	dtmf_gate_close(&g);
	CHECK(!g.open);
}

int main(void)
{
	test_digits();
	test_talkoff();
	test_sel();
	if (failures) {
		printf("dtmfRxTest: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("dtmfRxTest: all passed (%d checks)\n", checks);
	return 0;
}
