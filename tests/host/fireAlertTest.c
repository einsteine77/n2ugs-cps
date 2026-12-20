// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
/*
 * Host tests for the fire tone page alert (N2UGS): the pager warble (beep.c BEEP_FIRE_ALERT) and its loudness
 * (radio/fire_loud.h). The warble's steps and length, its two pitches and their timing, no clicks where the pitch
 * changes, the level at twice a beep's capped at BEEP_LEVEL_LOUD_MAX, and the hold of the alert volume and its ends.
 * The radio core's part (the page, the speaker level, a key) is in aprsRadioFireTest.
 *
 *   make -C tests/host fireAlertTest && ./fireAlertTest [out.wav]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "radio/beep.h"
#include "radio/fire_loud.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define RATE		8000
#define MAX_SAMPLES	(RATE * 4)
static int16_t pcm[MAX_SAMPLES];

// The whole alert at a level, as the beep engine's generator makes it: its length in samples
static unsigned render(uint8_t level)
{
	const beep_seg_t *segs;
	uint8_t n = beep_pattern(BEEP_FIRE_ALERT, &segs);
	beep_gen_t g;
	beep_gen_start(&g, segs, n, (int32_t)level * 160);	// beep.c AMP_PER_LEVEL
	unsigned len = 0;
	while (len < MAX_SAMPLES) {
		bool more = beep_gen_block(&g, &pcm[len], 160);
		len += 160;
		if (!more) {
			break;
		}
	}
	// The block's tail past the end is zero: trim it
	while (len > 0 && pcm[len - 1] == 0) {
		len--;
	}
	return len;
}

static void test_pattern(void)
{
	const beep_seg_t *segs;
	uint8_t n = beep_pattern(BEEP_FIRE_ALERT, &segs);
	CHECK(n == 1);
	uint32_t ms = 0, warble_ms = 0;
	for (uint8_t i = 0; i < n; i++) {
		ms += segs[i].ms;
		warble_ms += segs[i].hz == BEEP_HZ_WARBLE ? segs[i].ms : 0;
		CHECK(segs[i].hz == BEEP_HZ_WARBLE || segs[i].hz == 0);
	}
	CHECK(ms == 1500 && warble_ms == 1500);	// one ring, 1.5 s
	CHECK(segs[0].hz == BEEP_HZ_WARBLE && segs[n - 1].hz == BEEP_HZ_WARBLE);
}

// Its pitch over a stretch, from the zero crossings
static double pitch(unsigned from, unsigned len)
{
	unsigned up = 0;
	for (unsigned i = from + 1; i < from + len; i++) {
		up += pcm[i - 1] < 0 && pcm[i] >= 0;
	}
	return (double)up * RATE / len;
}

static void test_sound(void)
{
	unsigned len = render(100);
	CHECK(len > 1490 * 8 && len <= 1500 * 8);
	// The first warble: 1000 Hz and 1500 Hz in turn, 30 ms each (240 samples); measured inside each half
	unsigned half = BEEP_WARBLE_HALF_MS * 8;
	for (unsigned h = 1; h < 20; h++) {
		double p = pitch(h * half + 20, half - 40);
		double want = (h & 1) ? BEEP_WARBLE_HI_HZ : BEEP_WARBLE_LO_HZ;
		CHECK(p > want * 0.9 && p < want * 1.1);
	}
	// One ring: no silent stretch (10 ms or more) inside it
	unsigned zeros = 0, longest = 0;
	for (unsigned i = 0; i < len; i++) {
		zeros = pcm[i] == 0 ? zeros + 1 : 0;
		longest = zeros > longest ? zeros : longest;
	}
	CHECK(longest < 80);
	// No click where the pitch changes (phase continuous): sample to sample, never more than the faster tone's
	// steepest slope
	int amp = 100 * 160, worst = 0;
	for (unsigned i = 1; i < len; i++) {
		int d = abs(pcm[i] - pcm[i - 1]);
		worst = d > worst ? d : worst;
	}
	double slope = amp * 2.0 * 3.14159265 * BEEP_WARBLE_HI_HZ / RATE;
	CHECK(worst <= (int)(slope * 1.05));
	// The edges fade (2 ms): the first sample is quiet
	CHECK(abs(pcm[0]) < 200 && abs(pcm[1]) < amp / 8);
}

static void test_level(void)
{
	CHECK(fire_alert_level(50) == 100);
	CHECK(fire_alert_level(1) == 2);
	CHECK(fire_alert_level(100) == BEEP_LEVEL_LOUD_MAX);
	CHECK(fire_alert_level(150) == BEEP_LEVEL_LOUD_MAX);
	CHECK(fire_alert_level(0) == 0);
	// At the top level the peak stays inside full scale
	unsigned len = render(BEEP_LEVEL_LOUD_MAX);
	int peak = 0;
	for (unsigned i = 0; i < len; i++) {
		int v = abs(pcm[i]);
		peak = v > peak ? v : peak;
	}
	CHECK(peak >= 31000 && peak <= 32767);
	// Twice the level is twice the amplitude
	render(50);
	int p50 = 0;
	for (unsigned i = 0; i < len; i++) {
		p50 = abs(pcm[i]) > p50 ? abs(pcm[i]) : p50;
	}
	render(100);
	int p100 = 0;
	for (unsigned i = 0; i < len; i++) {
		p100 = abs(pcm[i]) > p100 ? abs(pcm[i]) : p100;
	}
	CHECK(abs(p100 - 2 * p50) <= 2);
}

static void test_hold(void)
{
	fire_loud_t f = { 0 };
	CHECK(FIRE_ALERT_VOLUME_STEP == RADIO_VOLUME_MAX);
	// Not settable, or the volume not all the way down: no hold
	CHECK(!fire_loud_page(&f, false, 0, 1000) && !f.on);
	CHECK(!fire_loud_page(&f, true, 25, 1000) && !f.on);
	CHECK(!fire_loud_page(&f, true, -1, 1000) && !f.on);
	// All the way down: held while the traffic lasts, and FIRE_LOUD_HOLD_MS after
	CHECK(fire_loud_page(&f, true, 0, 1000) && f.on);
	uint32_t t = 1000;
	for (; t < 31000; t += 25) {
		CHECK(fire_loud_poll(&f, true, t));
		if (!f.on) {
			break;
		}
	}
	uint32_t last = t - 25;	// the last poll that heard the channel
	CHECK(fire_loud_poll(&f, false, last + FIRE_LOUD_HOLD_MS - 1));
	CHECK(!fire_loud_poll(&f, false, last + FIRE_LOUD_HOLD_MS) && !f.on);
	// Nothing heard after the page at all: let go FIRE_LOUD_HOLD_MS after it
	fire_loud_page(&f, true, 0, 50000);
	CHECK(fire_loud_poll(&f, false, 50000 + FIRE_LOUD_HOLD_MS - 1));
	CHECK(!fire_loud_poll(&f, false, 50000 + FIRE_LOUD_HOLD_MS));
	// Endless traffic: FIRE_LOUD_MAX_MS at most
	fire_loud_page(&f, true, 0, 100000);
	CHECK(fire_loud_poll(&f, true, 100000 + FIRE_LOUD_MAX_MS - 1));
	CHECK(!fire_loud_poll(&f, true, 100000 + FIRE_LOUD_MAX_MS));
	// A second page during a hold keeps it (whatever the volume reads then: the alert volume)
	fire_loud_page(&f, true, 0, 300000);
	CHECK(fire_loud_page(&f, true, 100, 302000) && f.on);
	// The user
	fire_loud_stop(&f);
	CHECK(!f.on && !fire_loud_poll(&f, true, 303000));
	// Across the millisecond counter's wrap
	fire_loud_page(&f, true, 0, 0xFFFFF000u);
	CHECK(fire_loud_poll(&f, true, 0x00000F00u));
	CHECK(!fire_loud_poll(&f, false, 0x00000F00u + FIRE_LOUD_HOLD_MS));
}

static void write_wav(const char *path)
{
	unsigned len = render(100);
	FILE *fp = fopen(path, "wb");
	if (fp == NULL) {
		return;
	}
	uint32_t data = len * 2u, riff = 36u + data, rate = RATE, brate = RATE * 2u, fmt = 16;
	uint16_t pcm_fmt = 1, ch = 1, align = 2, bits = 16;
	fwrite("RIFF", 1, 4, fp); fwrite(&riff, 4, 1, fp); fwrite("WAVEfmt ", 1, 8, fp); fwrite(&fmt, 4, 1, fp);
	fwrite(&pcm_fmt, 2, 1, fp); fwrite(&ch, 2, 1, fp); fwrite(&rate, 4, 1, fp); fwrite(&brate, 4, 1, fp);
	fwrite(&align, 2, 1, fp); fwrite(&bits, 2, 1, fp); fwrite("data", 1, 4, fp); fwrite(&data, 4, 1, fp);
	fwrite(pcm, 2, len, fp);
	fclose(fp);
	printf("# wrote %s (%u samples)\n", path, len);
}

int main(int argc, char **argv)
{
	test_pattern();
	test_sound();
	test_level();
	test_hold();
	if (argc > 1) {
		write_wav(argv[1]);
	}
	printf("# fireAlertTest: %d checks, %s\n", checks, failures ? "FAILED" : "PASSED");
	return failures ? 1 : 0;
}
