// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Host tests for the MDC-1200 burst encoder (core/mdc, docs/spec/radio-features.md 3.8): the CRC, the frame against
 * a decoder written here from the format's rules (de-interleave, parity, CRC), the tone sequence, the tones as
 * audio through the 1200 baud modulator, and the receive decoder on that audio as a radio hears it (any sample
 * timing, either polarity, de-emphasized, weak, noisy, with bit errors). The frame of op 01, argument 80, unit 1234 was also decoded by an
 * independent MDC-1200 decoder from its audio at 8 kHz.
 *
 *   make -C tests/host
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "aprs/afsk.h"
#include "mdc/mdc1200.h"

static int failures = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define DATA_AT		(MDC1200_PREAMBLE_BYTES + MDC1200_SYNC_BYTES)
#define DATA_BITS	(8u * MDC1200_DATA_BYTES)

// A receiver's view of the coded bits: what was sent (high bit first) back to 7 bytes and whether parity and CRC hold
static bool decode(const uint8_t *frame, uint8_t *op, uint8_t *arg, uint16_t *unit)
{
	uint8_t sent[DATA_BITS], bits[DATA_BITS];
	for (unsigned n = 0; n < DATA_BITS; n++) {
		sent[n] = (frame[DATA_AT + n / 8u] >> (7u - n % 8u)) & 1u;
	}
	// The interleaver sends the bits down 16 columns of 7: sent position 16 row + column holds bit 7 column + row
	for (unsigned col = 0; col < 16u; col++) {
		for (unsigned row = 0; row < 7u; row++) {
			bits[row + 7u * col] = sent[16u * row + col];
		}
	}
	// bits: 56 data bits, then 56 parity bits, each byte low bit first
	for (unsigned n = 0; n < 56u; n++) {
		unsigned p = bits[n];
		if (n >= 2u) p ^= bits[n - 2u];
		if (n >= 5u) p ^= bits[n - 5u];
		if (n >= 6u) p ^= bits[n - 6u];
		if (p != bits[56u + n]) {
			return false;
		}
	}
	uint8_t d[7] = { 0 };
	for (unsigned n = 0; n < 56u; n++) {
		d[n / 8u] |= (uint8_t)(bits[n] << (n % 8u));
	}
	uint16_t crc = mdc1200_crc(d, 4);
	if (d[4] != (crc & 0xFFu) || d[5] != (crc >> 8) || d[6] != 0) {
		return false;
	}
	*op = d[0];
	*arg = d[1];
	*unit = (uint16_t)((d[2] << 8) | d[3]);
	return true;
}

static void test_crc(void)
{
	// CRC-16/KERMIT of "123456789" is 0x2189; this one is its complement
	CHECK(mdc1200_crc((const uint8_t *)"123456789", 9) == 0xDE76);
	CHECK(mdc1200_crc((const uint8_t *)"", 0) == 0xFFFF);
}

static void test_frame(void)
{
	static const uint8_t lead[DATA_AT] = { 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x07, 0x09, 0x2A, 0x44, 0x6F };
	// PTT ID at the start from unit 1234, and at the end from unit BEEF
	static const uint8_t pre_1234[MDC1200_DATA_BYTES] = {
		0x8E, 0x94, 0x2A, 0x2E, 0x06, 0x99, 0x22, 0x04, 0x00, 0x1C, 0x18, 0xA2, 0x2C, 0x88,
	};
	static const uint8_t post_beef[MDC1200_DATA_BYTES] = {
		0x92, 0x86, 0x0A, 0x01, 0x1A, 0x89, 0x3C, 0x35, 0x3E, 0x20, 0x38, 0x8E, 0x30, 0x96,
	};
	uint8_t f[MDC1200_BURST_BYTES];
	mdc1200_frame(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x1234, f);
	CHECK(memcmp(f, lead, sizeof(lead)) == 0 && memcmp(f + DATA_AT, pre_1234, sizeof(pre_1234)) == 0);
	mdc1200_frame(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_POST, 0xBEEF, f);
	CHECK(memcmp(f, lead, sizeof(lead)) == 0 && memcmp(f + DATA_AT, post_beef, sizeof(post_beef)) == 0);

	// Every field comes back, for IDs across the range
	static const uint16_t ids[] = { 0x0001, 0x1234, 0x8000, 0xA5A5, 0xBEEF, 0xDFFF, 0xFFFF };
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		for (unsigned a = 0; a < 2u; a++) {
			uint8_t op = 0xFF, arg = 0xFF, want = a ? MDC1200_ARG_PTT_PRE : MDC1200_ARG_PTT_POST;
			uint16_t unit = 0;
			mdc1200_frame(MDC1200_OP_PTT_ID, want, ids[i], f);
			CHECK(decode(f, &op, &arg, &unit) && op == MDC1200_OP_PTT_ID && arg == want && unit == ids[i]);
			// One bit wrong in the air is caught
			f[DATA_AT + i] ^= 0x10;
			CHECK(!decode(f, &op, &arg, &unit));
		}
	}
}

static void test_tones(void)
{
	uint8_t f[MDC1200_BURST_BYTES], t[MDC1200_BURST_BYTES];
	mdc1200_frame(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x1234, f);
	CHECK(mdc1200_tones(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x1234, t) == MDC1200_BURST_BITS);
	// The preamble's bits alternate: every one sends the changing tone
	for (unsigned i = 0; i < MDC1200_PREAMBLE_BYTES; i++) {
		CHECK(t[i] == 0);
	}
	// After it: the repeating tone where a bit equals the one before, in the modulator's bit order
	bool ok = true;
	for (unsigned n = 1; n < MDC1200_BURST_BITS; n++) {
		unsigned bit = (f[n / 8u] >> (7u - n % 8u)) & 1u, before = (f[(n - 1u) / 8u] >> (7u - (n - 1u) % 8u)) & 1u;
		ok = ok && hdlc_tone_bit(t, n) == (bit == before);
	}
	CHECK(ok);
}

// The level of hz in n samples (a single-bin DFT)
static double level(const int16_t *s, size_t n, double hz, double rate)
{
	double re = 0, im = 0;
	for (size_t i = 0; i < n; i++) {
		re += s[i] * cos(2.0 * M_PI * hz * (double)i / rate);
		im += s[i] * sin(2.0 * M_PI * hz * (double)i / rate);
	}
	return sqrt(re * re + im * im) / (double)n;
}

static void test_audio(void)
{
	uint8_t t[MDC1200_BURST_BYTES];
	static int16_t pcm[2000], bell[2000], same[2000];
	uint16_t nbits = mdc1200_tones(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x1234, t);
	afsk_mod_t m;
	afsk_mod_init(&m, 8000);
	size_t n = afsk_mod_fsk(&m, t, nbits, 10000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, pcm, 2000);
	CHECK(n == 1387);	// 208 bits at 1200 baud, 8 kHz
	CHECK(afsk_mod_fsk(&m, t, nbits, 10000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, pcm + n, 2000 - n) == 0);
	// The preamble (56 bits, 373 samples) is the 1800 Hz tone at the amplitude asked for
	CHECK(level(pcm, 373, 1800, 8000) > 4500 && level(pcm, 373, 1200, 8000) < 300 && level(pcm, 373, 2200, 8000) < 300);
	// A run of bits that repeat is 1200 Hz
	memset(t, 0xFF, sizeof(t));
	afsk_mod_init(&m, 8000);
	n = afsk_mod_fsk(&m, t, 56, 10000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, pcm, 2000);
	CHECK(level(pcm, n, 1200, 8000) > 4500 && level(pcm, n, 1800, 8000) < 300);
	// No step where the tone changes: neighbors never differ by more than 1800 Hz moves the sine in a sample
	memset(t, 0x33, sizeof(t));
	afsk_mod_init(&m, 8000);
	n = afsk_mod_fsk(&m, t, 200, 10000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, pcm, 2000);
	int worst = 0;
	for (size_t i = 1; i < n; i++) {
		int d = pcm[i] - pcm[i - 1];
		worst = d < 0 ? (-d > worst ? -d : worst) : (d > worst ? d : worst);
	}
	CHECK(worst <= 10000 * 2 * sin(M_PI * 1800.0 / 8000.0) + 100);
	// The APRS modulator is the same one with Bell 202's tones
	afsk_mod_init(&m, 8000);
	size_t a = afsk_mod(&m, t, 200, 10000, bell, 2000);
	afsk_mod_init(&m, 8000);
	size_t b = afsk_mod_fsk(&m, t, 200, 10000, AFSK_MARK_HZ, AFSK_SPACE_HZ, same, 2000);
	CHECK(a == b && a != 0 && memcmp(bell, same, a * sizeof(int16_t)) == 0);
}

// --- The receive decoder ---

// The tones of a frame as it is (mdc1200_tones makes its own frame; this one takes a damaged one)
static void frame_tones(const uint8_t *f, uint8_t *t)
{
	unsigned last = 1;
	memset(t, 0, MDC1200_BURST_BYTES);
	for (unsigned n = 0; n < MDC1200_BURST_BITS; n++) {
		unsigned bit = (f[n / 8u] >> (7u - n % 8u)) & 1u;
		if (bit == last) {
			t[n / 8u] |= (uint8_t)(1u << (n % 8u));
		}
		last = bit;
	}
}

static uint32_t lcg = 1;
static double noise(void)	// about a unit normal: 12 uniform numbers
{
	double g = 0;
	for (int j = 0; j < 12; j++) {
		lcg = lcg * 1103515245u + 12345u;
		g += (double)((lcg >> 8) & 0xFFFFu) / 65536.0 - 0.5;
	}
	return g;
}

// What a receiver hears of the tones: made at 48 kHz and taken every 6th sample from offset (so a bit's end falls
// anywhere between samples), scaled, inverted, de-emphasized (750 us), with noise of sigma, between two silences.
// Returns the samples written to out
static size_t heard(const uint8_t *tones, int offset, double gain, bool invert, bool deemph, double sigma, int16_t *out)
{
	static int16_t hi[9000];
	afsk_mod_t m;
	afsk_mod_init(&m, 48000);
	size_t n = afsk_mod_fsk(&m, tones, MDC1200_BURST_BITS, 20000, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, hi, 9000);
	size_t k = 0;
	double y = 0, a = 1.0 / (1.0 + 8000.0 * 750e-6);
	for (int i = 0; i < 400; i++) {
		out[k++] = 0;
	}
	for (size_t i = (size_t)offset; i < n; i += 6) {
		double x = hi[i] * gain * (invert ? -1.0 : 1.0);
		if (deemph) {
			y += a * (x * 6.0 - y);	// the gain makes up for the level the filter takes at these tones
			x = y;
		}
		out[k++] = (int16_t)x;
	}
	for (int i = 0; i < 400; i++) {
		out[k++] = 0;
	}
	for (size_t i = 0; i < k && sigma > 0; i++) {
		double v = out[i] + noise() * sigma;
		out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
	return k;
}

// One burst through a fresh decoder: 1 when exactly that packet came out, 0 when nothing did, -1 for anything else
static int hear(uint8_t arg, uint16_t unit, int offset, double gain, bool invert, bool deemph, double sigma)
{
	static int16_t pcm[2400];
	uint8_t t[MDC1200_BURST_BYTES];
	mdc1200_tones(MDC1200_OP_PTT_ID, arg, unit, t);
	size_t n = heard(t, offset, gain, invert, deemph, sigma, pcm);
	mdc1200_dec_t d;
	mdc1200_packet_t p = { 0, 0, 0 };
	mdc1200_dec_init(&d);
	unsigned found = mdc1200_dec(&d, pcm, n, &p);
	if (found == 0) {
		return 0;
	}
	return found == 1 && p.op == MDC1200_OP_PTT_ID && p.arg == arg && p.unit == unit ? 1 : -1;
}

static void test_decode(void)
{
	static const uint16_t ids[] = { 0x0001, 0x0644, 0x1234, 0x8000, 0xA5A5, 0xBEEF, 0xFFFF };
	// Every sample timing, both polarities, flat and de-emphasized
	int ok = 0, total = 0;
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		for (int off = 0; off < 6; off++) {
			for (int k = 0; k < 4; k++) {
				total++;
				ok += hear(i & 1u ? MDC1200_ARG_PTT_PRE : MDC1200_ARG_PTT_POST, ids[i], off, 0.5, k & 1, k & 2, 0) == 1;
			}
		}
	}
	CHECK(ok == total);
	// From a whisper to full scale
	for (double gain = 0.002; gain < 1.7; gain *= 5) {
		for (int off = 0; off < 6; off++) {
			CHECK(hear(MDC1200_ARG_PTT_PRE, 0x0644, off, gain, false, true, 0) == 1);
		}
	}
	// Noise at 40 % of the tones' peak: every burst still, and never another packet
	lcg = 1;
	ok = total = 0;
	for (int run = 0; run < 60; run++) {
		int r = hear(MDC1200_ARG_PTT_PRE, 0x0644, run % 6, 0.5, false, true, 4000);
		CHECK(r >= 0);
		total++;
		ok += r == 1;
	}
	CHECK(ok == total);
	// Noise as strong as the tones: some are lost, none is wrong
	ok = 0;
	for (int run = 0; run < 60; run++) {
		int r = hear(MDC1200_ARG_PTT_PRE, 0x0644, run % 6, 0.5, false, true, 10000);
		CHECK(r >= 0);
		ok += r == 1;
	}
	CHECK(ok < 60);

	// Bits wrong in the air: the parity corrects two anywhere, and a burst (the interleave spreads it); more than it
	// can correct gives nothing, never another unit
	static int16_t pcm[2400];
	uint8_t f[MDC1200_BURST_BYTES], t[MDC1200_BURST_BYTES];
	static const struct { uint8_t at[6]; uint8_t n; bool decodes; } hits[] = {
		{ { 0 }, 1, true }, { { 111 }, 1, true }, { { 5, 70 }, 2, true }, { { 40, 41, 42 }, 3, true },
		{ { 16, 17, 18, 19, 20 }, 5, true }, { { 0, 16, 32, 48, 64, 80 }, 6, false },
	};
	for (unsigned h = 0; h < sizeof(hits) / sizeof(hits[0]); h++) {
		mdc1200_frame(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x0644, f);
		for (unsigned k = 0; k < hits[h].n; k++) {
			f[DATA_AT + hits[h].at[k] / 8u] ^= (uint8_t)(0x80u >> (hits[h].at[k] % 8u));
		}
		frame_tones(f, t);
		mdc1200_dec_t d;
		mdc1200_packet_t p = { 0, 0, 0 };
		mdc1200_dec_init(&d);
		unsigned found = mdc1200_dec(&d, pcm, heard(t, 2, 0.5, false, true, 0, pcm), &p);
		CHECK(found == (hits[h].decodes ? 1u : 0u) && (found == 0 || p.unit == 0x0644));
	}
	// A few sync bits wrong: still found
	mdc1200_frame(MDC1200_OP_PTT_ID, MDC1200_ARG_PTT_PRE, 0x0644, f);
	f[8] ^= 0x10;
	f[10] ^= 0x01;
	frame_tones(f, t);
	mdc1200_dec_t d;
	mdc1200_packet_t p = { 0, 0, 0 };
	mdc1200_dec_init(&d);
	CHECK(mdc1200_dec(&d, pcm, heard(t, 4, 0.5, false, true, 0, pcm), &p) == 1 && p.unit == 0x0644);

	// The start and the end burst of one transmission, fed in a radio's 25 ms pieces: two packets, in order
	mdc1200_dec_init(&d);
	unsigned found = 0;
	uint16_t units[2] = { 0, 0 };
	uint8_t args[2] = { 0xFF, 0xFF };
	for (int b = 0; b < 2; b++) {
		mdc1200_tones(MDC1200_OP_PTT_ID, b == 0 ? MDC1200_ARG_PTT_PRE : MDC1200_ARG_PTT_POST, 0xBEEF, t);
		size_t n = heard(t, 1 + b, 0.3, false, true, 500, pcm);
		for (size_t at = 0; at < n; at += 200) {
			if (mdc1200_dec(&d, pcm + at, n - at < 200 ? n - at : 200, &p) != 0 && found < 2) {
				units[found] = p.unit;
				args[found++] = p.arg;
			}
		}
	}
	CHECK(found == 2 && units[0] == 0xBEEF && units[1] == 0xBEEF && d.bursts == 2);
	CHECK(args[0] == MDC1200_ARG_PTT_PRE && args[1] == MDC1200_ARG_PTT_POST);

	// Ten minutes of an open squelch's noise at full scale, and of silence: nothing
	mdc1200_dec_init(&d);
	lcg = 7;
	found = 0;
	for (int block = 0; block < 600 * 40; block++) {
		for (int i = 0; i < 200; i++) {
			double v = noise() * 9000;
			pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		}
		found += mdc1200_dec(&d, pcm, 200, &p);
	}
	memset(pcm, 0, sizeof(pcm));
	found += mdc1200_dec(&d, pcm, 2400, &p);
	CHECK(found == 0);
}

int main(void)
{
	test_crc();
	test_frame();
	test_tones();
	test_audio();
	test_decode();
	printf("# mdc1200Test: %d checks, %s\n", checks, failures ? "FAILED" : "PASSED");
	return failures ? 1 : 0;
}
