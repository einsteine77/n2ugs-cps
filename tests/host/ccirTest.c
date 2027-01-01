// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
/*
 * Host tests for CCIR five-tone selective calling (core/dtmf/ccir.c): the settings record, IDs and group calls, the
 * tones of a call, and the decoder: every digit at 40, 70 and 100 ms, noisy, weak and off frequency, repeats, group
 * calls sent either way, a lead-in tone, six-tone and cut-off calls refused, voice, music and noise.
 *
 *   make -C tests/host
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "dtmf/ccir.h"

static int failures = 0, checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static int16_t buf[8000 * 40];
static size_t len;
static uint32_t rng = 12345;
static double phase;

static double noise(void)
{
	double s = 0;
	for (int i = 0; i < 12; i++) {
		rng = rng * 1103515245u + 12345u;
		s += (double)((rng >> 8) & 0xFFFF) / 65536.0;
	}
	return s - 6.0;
}

static void put(double v)
{
	if (len < sizeof buf / sizeof buf[0])
		buf[len++] = (int16_t)lrint(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

// f Hz (0: silence) for ms at db dBFS, with noise at ndb dBFS RMS
static void tone(double f, double ms, double db, double ndb)
{
	double a = f > 0 ? 32767 * pow(10, db / 20) : 0, na = 32767 * pow(10, ndb / 20);
	for (int i = (int)(ms * 8); i > 0; i--) {
		phase += 2 * M_PI * f / 8000;
		put(a * sin(phase) + na * noise());
	}
}

static void syms(const char *s, double ms, double db, double ndb, double off)
{
	for (; *s != '\0'; s++)
		tone(ccir_hz(*s) * (1 + off), ms, db, ndb);
}

// The calls heard in the buffer: how many, the last one in out. chunk: samples a feed
static int run(char out[CCIR_ID_LEN + 1], unsigned chunk)
{
	static ccir_rx_t rx;
	int n = 0;
	ccir_rx_init(&rx);
	out[0] = '\0';
	for (size_t i = 0; i < len; i += chunk) {
		if (ccir_rx_feed(&rx, buf + i, (uint16_t)(len - i < chunk ? len - i : chunk))) {
			n++;
			strcpy(out, rx.done);
		}
	}
	len = 0;
	return n;
}

static bool hears(const char *id, double ms, double db, double ndb, double off)
{
	char t[CCIR_ID_LEN + 1] = "", got[CCIR_ID_LEN + 1];
	CHECK(ccir_encode(id, t));
	rng = rng * 7 + 1;
	tone(0, 100 + rng % 40, 0, ndb);
	syms(t, ms, db, ndb, off);
	tone(0, 300, 0, ndb);
	int n = run(got, 200);
	return n == 1 && strcmp(got, id) == 0;
}

static bool silent(void)
{
	char got[CCIR_ID_LEN + 1];
	return run(got, 200) == 0;
}

static void test_ids(void)
{
	char t[CCIR_ID_LEN + 1] = "";
	CHECK(ccir_id_ok("12345", false) && ccir_id_ok("00000", false));
	CHECK(!ccir_id_ok("1234", false) && !ccir_id_ok("123456", false) && !ccir_id_ok("", false) && !ccir_id_ok("1234A", false));
	CHECK(ccir_id_ok("1234A", true) && ccir_id_ok("1AAAA", true) && !ccir_id_ok("AAAAA", true) && !ccir_id_ok("12A45", true));
	CHECK(ccir_match("12345", "12345") && !ccir_match("12345", "12346"));
	CHECK(ccir_match("12345", "1234A") && ccir_match("12345", "12AAA") && !ccir_match("12345", "13AAA"));
	CHECK(!ccir_match("", "12345") && !ccir_match("", "1AAAA") && !ccir_match("12345", "") && !ccir_match("12345", "AAAAA"));
	CHECK(ccir_encode("12334", t) && strcmp(t, "123E4") == 0);
	CHECK(ccir_encode("12333", t) && strcmp(t, "123E3") == 0);
	CHECK(ccir_encode("11111", t) && strcmp(t, "1E1E1") == 0);
	CHECK(ccir_encode("123AA", t) && strcmp(t, "123AE") == 0);
	CHECK(!ccir_encode("123", t) && !ccir_encode("12B45", t));
	CHECK(ccir_hz('0') == 1981 && ccir_hz('A') == 2400 && ccir_hz('E') == 2110 && ccir_hz('x') == 0);
}

static void test_cfg(void)
{
	ccir_cfg_t c, d;
	uint8_t v[CCIR_REC_LEN];
	ccir_cfg_parse(&c, v, 0);
	CHECK(c.id[0] == '\0' && c.tone_ms == 100 && c.lead_ms == 500);
	strcpy(c.id, "40321");
	c.tone_ms = 40;
	c.lead_ms = 2000;
	ccir_cfg_build(&c, v);
	static const uint8_t want[CCIR_REC_LEN] = { 1, '4', '0', '3', '2', '1', 40, 0xD0, 0x07 };	// the CPS writes the same
	CHECK(memcmp(v, want, sizeof v) == 0);
	ccir_cfg_parse(&d, v, sizeof v);
	CHECK(strcmp(d.id, "40321") == 0 && d.tone_ms == 40 && d.lead_ms == 2000);
	v[3] = 'A';
	v[6] = 10;
	v[8] = 0xFF;
	ccir_cfg_parse(&d, v, sizeof v);
	CHECK(d.id[0] == '\0' && d.tone_ms == 100 && d.lead_ms == 500);
	v[0] = 2;
	ccir_cfg_parse(&d, v, sizeof v);
	CHECK(d.id[0] == '\0');
}

static void test_decode(void)
{
	static const double times[] = { 40, 70, 100 };
	static const char *ids[] = { "12345", "67890", "09876", "12334", "12333", "11111", "55055", "1234A", "123AA", "1AAAA", "98989" };
	for (unsigned t = 0; t < 3; t++) {
		for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) {
			CHECK(hears(ids[i], times[t], -12, -90, 0));
			CHECK(hears(ids[i], times[t], -30, -60, 0));		// weak
			CHECK(hears(ids[i], times[t], -12, -90, 0.01));		// 1 % off
			CHECK(hears(ids[i], times[t], -12, -90, -0.01));
		}
	}
	// 10 dB of signal over noise
	int ok = 0;
	for (int i = 0; i < 200; i++) {
		char id[6];
		snprintf(id, sizeof id, "%05u", (unsigned)(rng >> 8) % 100000u);
		ok += hears(id, times[i % 3], -13, -26, 0);
	}
	printf("10 dB: %d of 200\n", ok);
	CHECK(ok >= 196);
	// Every start of the call against the windows
	for (int o = 0; o < 160; o += 7) {
		char got[6];
		tone(0, 50 + o / 8.0, 0, -90);
		syms("19283", 40, -12, -90, 0);
		tone(0, 200, 0, -90);
		CHECK(run(got, 33) == 1 && strcmp(got, "19283") == 0);
	}
}

static void test_forms(void)
{
	char got[CCIR_ID_LEN + 1];
	// A lead-in tone of 1 to 4 s, its digit then the call's first or another
	tone(ccir_hz('1'), 1000, -12, -80);
	syms("23456", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 1 && strcmp(got, "23456") == 0);
	tone(ccir_hz('1'), 4000, -12, -80);
	syms("12345", 40, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 1 && strcmp(got, "12345") == 0);
	// A group's tones as one long tone
	syms("123", 100, -12, -80, 0);
	tone(ccir_hz('A'), 200, -12, -80);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 1 && strcmp(got, "123AA") == 0);
	// The first group tone three times as long
	syms("123", 40, -12, -80, 0);
	tone(ccir_hz('A'), 120, -12, -80);
	tone(ccir_hz('E'), 40, -12, -80);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 1 && strcmp(got, "123AA") == 0);
	// Not calls: six tones, a digit lost, a repeat first, two tones, one long tone
	syms("123456", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(silent());
	syms("124A", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(silent());
	syms("1245", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(silent());
	syms("E1234", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(silent());
	tone(1750, 3000, -12, -80);
	tone(0, 200, 0, -80);
	CHECK(silent());
	syms("1234567890", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(silent());
	// Two calls one after another
	syms("12345", 70, -12, -80, 0);
	tone(0, 500, 0, -80);
	syms("54321", 70, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 2 && strcmp(got, "54321") == 0);
	// A 25 ms dropout inside a tone doesn't double its digit
	syms("12", 100, -12, -80, 0);
	tone(ccir_hz('3'), 50, -12, -80);
	tone(0, 25, 0, -80);
	tone(ccir_hz('3'), 50, -12, -80);
	syms("45", 100, -12, -80, 0);
	tone(0, 200, 0, -80);
	CHECK(run(got, 200) == 1 && strcmp(got, "12345") == 0);
}

static void test_talkoff(void)
{
	// Noise, a voice-like buzz gliding in pitch, and chords
	tone(0, 30000, 0, -12);
	CHECK(silent());
	double p = 0;
	for (int i = 0; i < 8000 * 30; i++) {
		double t = i / 8000.0, f0 = 140 + 50 * sin(2 * M_PI * 0.7 * t), v = 0;
		p += 2 * M_PI * f0 / 8000;
		for (int h = 1; h < 18; h++)
			v += sin(h * p) / h * (1 + sin(2 * M_PI * 3 * t + h));
		put(4000 * v);
	}
	CHECK(silent());
	static const double notes[] = { 523.3, 659.3, 784.0, 1046.5, 1318.5, 1568.0, 1760.0, 1975.5 };
	for (int k = 0; k < 150; k++) {
		for (int i = 0; i < 1600; i++) {
			double v = 0;
			for (int h = 0; h < 3; h++)
				v += 4000 * sin(2 * M_PI * notes[(k * 3 + h * 2) % 8] * i / 8000);
			put(v);
		}
	}
	CHECK(silent());
}

int main(void)
{
	test_ids();
	test_cfg();
	test_decode();
	test_forms();
	test_talkoff();
	printf("ccirTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
