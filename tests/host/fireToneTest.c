// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
/*
 * Host tests for the fire tone decoder (core/mdc/firetone.c): Quick Call II pages synthesized at the receive audio's
 * 8 kHz, clean, noisy, weak and de-emphasized, at both ends of the tone range; and what must not page: an adjacent
 * Motorola tone, a B tone too short, the wrong order, noise, a voice-like signal, a department not watched. One page
 * is told once however long its tone lasts.
 *
 *   make -C tests/host
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mdc/firetone.h"

static int failures = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define RATE	8000u
#define MAXS	(RATE * 30u)

static int16_t buf[MAXS];
static size_t len;
static double ph;
static uint32_t rng = 12345;

static double noise(void)
{
	rng = rng * 1103515245u + 12345u;
	return ((double)((rng >> 8) & 0xFFFF) / 32768.0) - 1.0;
}

static void reset_buf(void)
{
	len = 0;
	ph = 0;
}

static void push(double v)
{
	if (len < MAXS) {
		buf[len++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

static void tone(double hz, double sec, double amp, double noise_amp)
{
	for (unsigned i = 0; i < (unsigned)(sec * RATE); i++) {
		ph += 2.0 * M_PI * hz / RATE;
		push(amp * sin(ph) + noise_amp * noise() + 300.0);	// a little DC, as the audio has
	}
}

static void hiss(double sec, double amp)
{
	for (unsigned i = 0; i < (unsigned)(sec * RATE); i++) {
		push(amp * noise());
	}
}

// Speech-like: a gliding fundamental with harmonics
static void voice(double sec)
{
	double p1 = 0, p2 = 0, p3 = 0;
	for (unsigned i = 0; i < (unsigned)(sec * RATE); i++) {
		double f0 = 140.0 + 60.0 * sin(2.0 * M_PI * 3.0 * i / RATE);
		p1 += 2.0 * M_PI * f0 / RATE;
		p2 += 2.0 * M_PI * 2.0 * f0 / RATE;
		p3 += 2.0 * M_PI * 3.7 * f0 / RATE;
		push(6000.0 * sin(p1) + 4000.0 * sin(p2) + 2500.0 * sin(p3) + 800.0 * noise());
	}
}

// The table as the codeplug holds it
static uint8_t table[FIRETONE_MAX * FIRETONE_ENTRY_BYTES];
static int table_len;

static void add(double a, double b, double a_s, double b_s, const char *name)
{
	uint8_t *p = table + table_len;
	uint16_t ad = (uint16_t)lround(a * 10.0), bd = (uint16_t)lround(b * 10.0);
	p[0] = (uint8_t)ad; p[1] = (uint8_t)(ad >> 8);
	p[2] = (uint8_t)bd; p[3] = (uint8_t)(bd >> 8);
	p[4] = (uint8_t)lround(a_s * 10.0);
	p[5] = (uint8_t)lround(b_s * 10.0);
	memset(p + 6, 0, FIRETONE_NAME_LEN);
	memcpy(p + 6, name, strlen(name) < FIRETONE_NAME_LEN ? strlen(name) : FIRETONE_NAME_LEN);
	table_len += FIRETONE_ENTRY_BYTES;
}


// N2UGS: a DTMF page department (firetone.h): the mark with the digit count, the code a nibble a digit
static void add_dtmf(const char *code, const char *name)
{
	static const char keys[] = "0123456789ABCD*#";
	uint8_t *p = table + table_len;
	memset(p, 0, FIRETONE_ENTRY_BYTES);
	size_t n = strlen(code);
	p[0] = (uint8_t)n;
	p[1] = 0xFF;
	for (size_t i = 0; i < n; i++) {
		uint8_t v = (uint8_t)(strchr(keys, code[i]) - keys);
		p[2 + i / 2] |= (uint8_t)(v << ((i & 1u) * 4u));
	}
	memcpy(p + 6, name, strlen(name) < FIRETONE_NAME_LEN ? strlen(name) : FIRETONE_NAME_LEN);
	table_len += FIRETONE_ENTRY_BYTES;
}

static firetone_t ft;

// The buffer through the decoder in the board's chunks: the departments paged, as a bit set; *times the hits
static uint32_t area_reads;	// reads of the area, to see the checked load skip the CRC pass

static bool area_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
	area_reads++;
	if (off + len > FIRETONE_AREA_BYTES)
		return false;
	memcpy(buf, (const uint8_t *)ctx + off, len);
	return true;
}

static uint32_t run(uint32_t mask, int *times)
{
	firetone_init(&ft, RATE);
	firetone_clear(&ft, mask);
	for (int at = 0; at + (int)FIRETONE_ENTRY_BYTES <= table_len; at += FIRETONE_ENTRY_BYTES) {
		(void)firetone_add(&ft, table + at);
	}
	(void)firetone_ready(&ft);
	uint32_t got = 0;
	int n = 0;
	for (size_t at = 0; at < len; at += 160) {
		size_t k = len - at < 160 ? len - at : 160;
		uint8_t r = firetone_feed(&ft, buf + at, k);
		if (r != 0) {
			got |= 1u << (r - 1);
			n++;
		}
	}
	if (times) {
		*times = n;
	}
	return got;
}

// One-pole de-emphasis, as the speaker path softens the highs
static void deemphasize(void)
{
	double y = 0;
	for (size_t i = 0; i < len; i++) {
		y += (buf[i] - y) * 0.35;
		buf[i] = (int16_t)y;
	}
}

int main(void)
{
	int times;
	// Departments: Motorola-style pairs, two sharing a tone A, a long single tone, and the range's ends
	add(349.0, 368.5, 1.0, 3.0, "Amherst FD");	// 0
	add(349.0, 389.0, 1.0, 3.0, "Getzvl FD");	// 1: the same A, another B
	add(1011.6, 1062.9, 1.0, 3.0, "Snyder FD");	// 2
	add(2468.0, 0, 8.0, 0, "All Call");		// 3: a single long tone
	add(288.5, 2468.0, 1.0, 3.0, "Range");		// 4
	const uint16_t all = 0x1F;

	// A clean page, its department only, told once
	reset_buf(); hiss(0.5, 300); tone(349.0, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0); hiss(1.0, 300);
	CHECK(run(all, &times) == 1u << 0);
	CHECK(times == 1);
	// The same A, the other B: the other department
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(389.0, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 1u << 1);
	// Noisy (about 10 dB), weak, de-emphasized, a slightly long tone A
	reset_buf(); hiss(0.3, 2000); tone(1011.6, 1.3, 7000, 2200); tone(1062.9, 3.0, 7000, 2200); hiss(0.5, 2000);
	CHECK(run(all, NULL) == 1u << 2);
	reset_buf(); tone(1011.6, 1.0, 900, 0); tone(1062.9, 3.0, 900, 0);
	CHECK(run(all, NULL) == 1u << 2);
	reset_buf(); tone(1011.6, 1.0, 9000, 300); tone(1062.9, 3.0, 9000, 300); deemphasize();
	CHECK(run(all, NULL) == 1u << 2);
	// The range's ends: 288.5 Hz then 2468 Hz
	reset_buf(); tone(288.5, 1.0, 9000, 200); tone(2468.0, 3.0, 9000, 200);
	CHECK(run(all, NULL) == 1u << 4);
	// A long single tone: the all call, once however long it lasts
	reset_buf(); tone(2468.0, 10.0, 9000, 300);
	CHECK(run(all, &times) == 1u << 3);
	CHECK(times == 1);
	// Pitch measured right: a steady 1062.9 Hz block reads within 0.3 %
	reset_buf(); tone(1062.9, 0.5, 9000, 0);
	(void)run(all, NULL);
	CHECK(fabs(ft.last_dhz / 10.0 - 1062.9) < 1062.9 * 0.003);

	// Must not page: an adjacent Motorola tone (about 2.7 % off) for A or for B
	reset_buf(); tone(339.6, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(378.6, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	// B too short (1 s of 3), the tones the wrong way round, A far too long
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(368.5, 1.0, 9000, 0); hiss(2.0, 300);
	CHECK(run(all, NULL) == 0);
	reset_buf(); tone(368.5, 1.0, 9000, 0); tone(349.0, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	reset_buf(); tone(349.0, 5.0, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	// Noise, a squelch tail, a voice
	reset_buf(); hiss(20.0, 12000);
	CHECK(run(all, NULL) == 0);
	reset_buf(); voice(20.0);
	CHECK(run(all, NULL) == 0);
	// A scan that stops on the channel late in tone A: what is left of A and the whole B are enough ...
	reset_buf(); tone(349.0, 0.25, 9000, 200); tone(368.5, 3.0, 9000, 200); hiss(1.0, 300);
	CHECK(run(all, &times) == 1u << 0);
	CHECK(times == 1);
	reset_buf(); hiss(0.1, 300); tone(1011.6, 0.25, 9000, 0); tone(1062.9, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 1u << 2);
	// ... but not on a channel already listened to, nor B alone, nor with a B too short
	reset_buf(); hiss(1.0, 300); tone(349.0, 0.25, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	reset_buf(); tone(368.5, 3.0, 9000, 0);
	CHECK(run(all, NULL) == 0);
	reset_buf(); tone(349.0, 0.25, 9000, 0); tone(368.5, 1.0, 9000, 0); hiss(2.0, 300);
	CHECK(run(all, NULL) == 0);
	// A department this channel doesn't watch
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(all & ~1u, NULL) == 0);
	// Two pages in a row, both told
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0); hiss(1.0, 300);
	tone(1011.6, 1.0, 9000, 0); tone(1062.9, 3.0, 9000, 0);
	CHECK(run(all, &times) == ((1u << 0) | (1u << 2)));
	CHECK(times == 2);

	// The codeplug area: departments by index for the channel, nothing for a channel not there or a bad CRC
	{
		static uint8_t area[FIRETONE_AREA_BYTES];
		memset(area, 0xFF, sizeof area);
		uint8_t *t = area + FIRETONE_HEADER_BYTES;
		const char *names[3] = { "ONE", "TWO", "THREE" };
		for (int i = 0; i < 3; i++) {
			uint8_t *e = t + 16 * i;
			memset(e, 0, 16);
			uint16_t a = (uint16_t)(3490 + 100 * i), b = 6009;
			e[0] = a & 0xFF; e[1] = a >> 8; e[2] = b & 0xFF; e[3] = b >> 8; e[4] = 10; e[5] = 30;
			memcpy(e + 6, names[i], strlen(names[i]));
		}
		uint8_t *w = t + 48;
		const uint8_t recs[] = { 12, 0, 2, 0, 2, 0, 44, 1, 1, 0, 1 };	// ch 12: THREE, ONE; ch 300: TWO
		memcpy(w, recs, sizeof recs);
		uint32_t len = 48 + sizeof recs;
		uint32_t crc = firetone_crc32(0, t, len);
		uint8_t h[16] = { 'F', 'T', 'N', '1', 3, 0, 2, 0, (uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16),
				  (uint8_t)(crc >> 24), (uint8_t)len, (uint8_t)(len >> 8), 0, 0 };
		memcpy(area, h, sizeof h);
		firetone_t g;
		firetone_init(&g, RATE);
		CHECK(firetone_area_ok(area_read, area));
		CHECK(firetone_area_load(&g, area_read, area, 12, false) == 2);
		CHECK(strcmp(g.e[0].name, "THREE") == 0 && strcmp(g.e[1].name, "ONE") == 0 && g.e[1].a_dhz == 3490);
		CHECK(firetone_area_load(&g, area_read, area, 300, false) == 1 && strcmp(g.e[0].name, "TWO") == 0);
		CHECK(firetone_area_load(&g, area_read, area, 13, false) == 0);
		// Mute until paged: the watch records' flags, a bit a channel; the departments load the same
		{
			uint8_t mutes[256], was = w[9];
			memset(mutes, 0xFF, sizeof mutes);
			firetone_area_mutes(area_read, area, mutes, sizeof mutes);
			unsigned marked = 0;		// the two watching channels are marked, nothing else
			for (unsigned i = 0; i < sizeof mutes * 4u; i++)
				marked += (mutes[i / 4] >> (i % 4 * 2) & 3u) == FIRETONE_WATCHES;
			CHECK(marked == 2 && mutes[11 / 4] == 3u << (11 % 4 * 2) && mutes[299 / 4] == 3u << (299 % 4 * 2));
			w[9] = FIRETONE_MUTE_TIMED;		// channel 300's flags
			firetone_area_mutes(area_read, area, mutes, sizeof mutes);
			CHECK(mutes[299 / 4] == 1u << (299 % 4 * 2) && mutes[11 / 4] == 3u << (11 % 4 * 2));
			w[9] = FIRETONE_MUTE_LATCH;
			firetone_area_mutes(area_read, area, mutes, sizeof mutes);
			CHECK(mutes[299 / 4] == 2u << (299 % 4 * 2));
			w[9] = 3;				// reads as until reset
			firetone_area_mutes(area_read, area, mutes, sizeof mutes);
			CHECK(mutes[299 / 4] == 2u << (299 % 4 * 2));
			firetone_area_mutes(area_read, area, mutes, 16);	// a map too short for it
			w[9] = was;
		}
		// checked (the CRC passed once for this codeplug): the same departments without reading the area through
		area_reads = 0;
		CHECK(firetone_area_load(&g, area_read, area, 12, true) == 2 && strcmp(g.e[0].name, "THREE") == 0);
		uint32_t fast = area_reads;
		area_reads = 0;
		CHECK(firetone_area_load(&g, area_read, area, 12, false) == 2);
		CHECK(fast < area_reads);
		area[FIRETONE_HEADER_BYTES + 7] ^= 1;
		CHECK(!firetone_area_ok(area_read, area));
		CHECK(firetone_area_load(&g, area_read, area, 12, false) == 0);
		CHECK(firetone_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);	// zlib's
	}
	// The WNY list's lengths (A 1.5 s, B 2 s): a Plectron page (A 2.5 s, B 4 s) and a Quick Call II one (1 s, 3 s)
	table_len = 0;
	add(2688.0, 1232.0, 1.5, 2.0, "AKRON");
	add(346.7, 524.8, 1.5, 2.0, "GETZVILLE");
	reset_buf(); tone(2688.0, 2.5, 9000, 0); tone(1232.0, 4.0, 9000, 0);
	CHECK(run(0x3, NULL) == 1u << 0);
	reset_buf(); tone(346.7, 1.0, 9000, 0); tone(524.8, 3.0, 9000, 0);
	CHECK(run(0x3, NULL) == 1u << 1);
	// 32 departments on a channel: the last one pages
	table_len = 0;
	for (int i = 0; i < 31; i++) {
		add(330.5 + 3 * i, 2000.0, 1.0, 3.0, "FILL");
	}
	add(1153.4, 1285.8, 1.0, 3.0, "LAST");
	reset_buf(); tone(1153.4, 1.0, 9000, 0); tone(1285.8, 3.0, 9000, 0);
	CHECK(run(0xFFFFFFFFu, NULL) == 1u << 31);
	// A bad entry (0 Hz) keeps its place, so the bits still name the right departments
	table_len = 0;
	add(0, 0, 1.0, 3.0, "Empty");
	add(349.0, 368.5, 1.0, 3.0, "Amherst FD");
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(0x3, NULL) == 1u << 1);
	CHECK(strcmp(ft.e[1].name, "Amherst FD") == 0);


	// N2UGS DTMF pages: matched on whole strings, beside two-tone departments in the same table
	table_len = 0;
	add(349.0, 368.5, 1.0, 3.0, "Amherst FD");
	add_dtmf("1234", "Sta 4");
	add_dtmf("123", "Sta 3");
	add_dtmf("A*#D9", "Sta X");
	reset_buf(); tone(349.0, 1.0, 9000, 0); tone(368.5, 3.0, 9000, 0);
	CHECK(run(0xFu, NULL) == 1u << 0);		// the two-tone department still pages by pitch
	CHECK(firetone_has_dtmf(&ft) && ft.mask == 0x1u && ft.dtmf_mask == 0xEu);
	CHECK(firetone_dtmf_match(&ft, "1234") == 2 && firetone_dtmf_match(&ft, "123") == 3);
	CHECK(firetone_dtmf_match(&ft, "A*#D9") == 4);
	CHECK(firetone_dtmf_match(&ft, "12") == 0 && firetone_dtmf_match(&ft, "12345") == 0);
	CHECK(firetone_dtmf_match(&ft, "1235") == 0 && firetone_dtmf_match(&ft, "") == 0);
	{
		char code[FIRETONE_DTMF_MAX + 1];
		firetone_dtmf_code(&ft.e[3], code);
		CHECK(strcmp(code, "A*#D9") == 0);
		firetone_dtmf_code(&ft.e[0], code);
		CHECK(code[0] == '\0');
	}
	// The channel's selection: a page it doesn't listen for never matches
	(void)run(0x5u, NULL);
	CHECK(firetone_dtmf_match(&ft, "123") == 3 && firetone_dtmf_match(&ft, "1234") == 0);
	// DTMF pages alone: the channel listens (firetone_ready counts it), no pitch work
	table_len = 0;
	add_dtmf("4321", "Only");
	reset_buf(); hiss(1.0, 300);
	CHECK(run(0x1u, NULL) == 0 && firetone_dtmf_match(&ft, "4321") == 1);
	firetone_init(&ft, RATE);
	firetone_clear(&ft, 0x1u);
	(void)firetone_add(&ft, table);
	CHECK(firetone_ready(&ft) == 1);
	// A digit count of 0 or over FIRETONE_DTMF_MAX isn't a page (and its tone A is out of range: never a tone)
	table_len = 0;
	add_dtmf("", "Zero");
	table[0] = 0;
	add_dtmf("1", "Nine");
	table[FIRETONE_ENTRY_BYTES] = 9;
	(void)run(0x3u, NULL);
	CHECK(ft.mask == 0 && ft.dtmf_mask == 0 && firetone_dtmf_match(&ft, "1") == 0);

	printf("fireToneTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
