// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 EA1NK (the Reed-Muller (30,14) decoder by syndrome, and its test)
// TETRA downlink (core/tetra): a made-up cell is coded, modulated (pi/4-DQPSK, root raised cosine 0.35), turned into
// an FM discriminator's 32 kHz samples and received back; then the parser gets blocks of noise with a right CRC
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetra/tetra_dl.h"
#include "tetra/tetra_fm.h"
#include "tetraSignal.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define MCC	901
#define MNC	9999
#define CC	17
#define BURSTS	300
#define GROUP	1234567u
#define TALKER	7654321u
#define MARKER	21

static uint8_t tx[BURSTS * 510];
static uint32_t ntx;

static uint32_t cell_code(void) { return (((uint32_t)MCC << 20 | (uint32_t)MNC << 6 | CC) << 2) | 3u; }

// The access assignment, Reed-Muller (30,14) coded
static void aach(unsigned v, uint8_t *b)
{
	// Rows of 8.2.3.2's generator, first parity bit on top
	static const char *const row[14] = {
		"1001101101100000", "0010110111100000", "1111110000100000", "1110000000111100",
		"1001100000111010", "0101010000110110", "0010110000101110", "1111111111011111",
		"1000001100111001", "0100001010110101", "0010000110101101", "0001001001110011",
		"0000100101101011", "0000010011100111",
	};
	uint8_t p[16] = { 0 };

	for (unsigned i = 0; i < 14; i++) {
		b[i] = (v >> (13 - i)) & 1u;
		for (unsigned j = 0; j < 16; j++)
			p[j] ^= b[i] & (uint8_t)(row[i][j] - '0');
	}
	memcpy(b + 14, p, 16);
	scramble(b, 30, cell_code());
}

static uint8_t *burst_new(void)
{
	uint8_t *b = tx + ntx;

	for (unsigned i = 0; i < 510; i++)
		b[i] = rnd() & 1u;
	ntx += 510;
	return b;
}

static void sync_burst(unsigned tn, unsigned fn, unsigned mn)
{
	uint8_t *b = burst_new(), d[60] = { 0 };

	bits_put(d, 4, CC, 6);
	bits_put(d, 10, tn - 1, 2);
	bits_put(d, 12, fn, 5);
	bits_put(d, 17, mn, 6);
	bits_put(d, 31, MCC, 10);
	bits_put(d, 41, MNC, 14);
	encode(d, 120, 11, 3, b + 94);
	train(b + 214, 0x30673A7067ull, 38);
}

static void normal_burst(const uint8_t *full, const uint8_t *h1, const uint8_t *h2, unsigned access)
{
	uint8_t *b = burst_new(), c[432], a[30];

	if (full) {
		encode(full, 432, 103, cell_code(), c);
		memcpy(b + 14, c, 216);
		memcpy(b + 282, c + 216, 216);
	}
	if (h1)
		encode(h1, 216, 101, cell_code(), b + 14);
	if (h2)
		encode(h2, 216, 101, cell_code(), b + 282);
	aach(access, a);
	memcpy(b + 230, a, 14);
	memcpy(b + 266, a + 14, 16);
	train(b + 244, h1 ? 0x1E90DEu : 0x343A74u, 22);
}

static void build(void)
{
	uint8_t si[124] = { 0 }, mr[268] = { 0 }, enc[268] = { 0 };
	unsigned p, t0;

	ntx = 0;
	bits_put(si, 0, 2, 2);			// broadcast, SYSINFO
	bits_put(si, 4, 3621, 12);		// 490.525 MHz: band 4, 12.5 kHz up
	bits_put(si, 16, 4, 4);
	bits_put(si, 20, 3, 2);
	bits_put(si, 82, 4242, 14);

	// MAC-RESOURCE: group + usage marker, channel allocation, D-TX-GRANTED with the talker
	bits_put(mr, 13, 6, 3);
	p = bits_put(mr, 16, GROUP, 24);
	p = bits_put(mr, p, MARKER, 6);
	p = bits_put(mr, p, 0, 2);
	p = bits_put(mr, p, 1, 1);		// allocation: replace, timeslot 2, both ways, no extension
	p = bits_put(mr, p, 0, 2);
	p = bits_put(mr, p, 4, 4);
	p = bits_put(mr, p, 3, 2);
	p = bits_put(mr, p, 0, 2);
	p = bits_put(mr, p, 3621, 12);
	p = bits_put(mr, p, 0, 1);
	p = bits_put(mr, p, 1, 2);
	t0 = p = bits_put(mr, p, 2, 4) - 0;	// monitoring pattern's end is here: BL-UDATA
	p = bits_put(mr, p, 2, 3);
	p = bits_put(mr, p, TETRA_D_TX_GRANTED, 5);
	p = bits_put(mr, p, 777, 14);
	p = bits_put(mr, p, 0, 5);
	p = bits_put(mr, p, 1, 1);
	p = bits_put(mr, p, 0, 1);
	p = bits_put(mr, p, 1, 1);
	p = bits_put(mr, p, 1, 2);
	p = bits_put(mr, p, TALKER, 24);
	(void)t0;
	if (p & 7u) {				// fill bits to the octet
		mr[2] = 1;
		mr[p++] = 1;
		while (p & 7u)
			p++;
	}
	bits_put(mr, 7, p / 8, 6);

	memcpy(enc, mr, sizeof enc);		// the same under air interface encryption
	bits_put(enc, 4, 2, 2);

	for (unsigned i = 0; i < BURSTS; i++) {
		unsigned tn = i % 4 + 1, fn = i / 4 % 18 + 1, mn = i / 72 + 1;

		if (tn == 1 && i % 8 == 0)
			sync_burst(tn, fn, mn);
		else if (tn == 1)
			normal_burst(i % 16 == 4 ? mr : enc, NULL, NULL, 0);
		else if (tn == 2 && fn != 18)	// frame 18 is control on every timeslot
			normal_burst(NULL, NULL, NULL, 1u << 12 | MARKER << 6 | MARKER);
		else if (tn == 3)
			normal_burst(NULL, si, si, 0);
		else
			normal_burst(mr, NULL, NULL, 1u << 12 | 1u << 6);
	}
}

static struct {
	unsigned n, clear, encr, bad;
} seen;

static void on_res(void *ctx, const tetra_res_t *r)
{
	(void)ctx;
	seen.n++;
	if (r->ssi != GROUP || r->usage_marker != MARKER || r->addr_type != 6)
		seen.bad++;
	if (r->enc) {
		seen.encr++;
		if (r->alloc || r->party || r->pdu != TETRA_PDU_NONE)
			seen.bad++;		// ciphertext read as clear
	} else {
		seen.clear++;
		if (!r->alloc || r->timeslots != 4 || r->carrier != 3621 || r->pdu != TETRA_D_TX_GRANTED ||
		    r->call_id != 777 || r->party != TALKER)
			seen.bad++;
	}
}

static void receive(double counts, double off_hz, double noise, bool good)
{
	static int16_t pcm[BURSTS * 510];
	static tetra_fm_t fm;
	static tetra_dl_t dl;
	uint8_t d[64];
	unsigned n = modulate(tx, ntx, NULL, NULL, 0, pcm, counts, off_hz, noise);

	memset(&seen, 0, sizeof seen);
	CHECK(tetra_fm_open(&fm, 32000, 500, NULL, 0), "open");
	tetra_dl_init(&dl, on_res, NULL);
	for (unsigned i = 0; i + 64 <= n; i += 64) {
		unsigned k = tetra_fm_rx(&fm, pcm + i, 64, d);

		for (unsigned j = 0; j < k; j++)
			tetra_dl_rx(&dl, d[j]);
	}
	if (!good) {
		CHECK(seen.bad == 0, "noise: %u wrong resources", seen.bad);
		return;
	}
	CHECK(dl.valid && dl.mcc == MCC && dl.mnc == MNC && dl.cc == CC, "cell %u/%u/%u", dl.mcc, dl.mnc, dl.cc);
	CHECK(dl.sysinfo && dl.main_hz == 490537500u && dl.la == 4242, "sysinfo %u Hz LA %u", dl.main_hz, dl.la);
	CHECK(dl.bursts > BURSTS - 12 && dl.crc_bad == 0 && dl.crc_good > 250, "%u bursts, crc %u good %u bad", dl.bursts,
	      dl.crc_good, dl.crc_bad);
	CHECK(dl.time_ok && dl.slot[0] == 2 && dl.slot[1] == MARKER && dl.slot[2] == 2 && dl.slot[3] == 1,
	      "timeslots %u %u %u %u", dl.slot[0], dl.slot[1], dl.slot[2], dl.slot[3]);
	CHECK(dl.traffic > 50, "%u traffic slots", dl.traffic);
	CHECK(seen.clear > 70 && seen.encr > 10 && seen.bad == 0, "resources: %u clear, %u encrypted, %u wrong", seen.clear,
	      seen.encr, seen.bad);
	CHECK(abs(tetra_fm_off_hz(&fm) - (int)off_hz) < 150, "offset %d for %.0f Hz", tetra_fm_off_hz(&fm), off_hz);
}

static void testNoiseBlocks(void)
{
	static tetra_dl_t dl;
	uint8_t d[268];

	tetra_dl_init(&dl, NULL, NULL);
	for (unsigned k = 0; k < 60; k++) {
		ntx = 0;
		sync_burst(1, 1, 1);
		while (ntx < sizeof tx - 510) {
			for (unsigned i = 0; i < sizeof d; i++)
				d[i] = rnd() & 1u;
			d[0] = 0;			// MAC-RESOURCE, or a fragment
			d[4] = d[5] = 0;		// clear: the parser goes all the way
			d[1] = (rnd() & 3u) == 0;
			if (rnd() & 1u)
				normal_burst(d, NULL, NULL, 0);
			else
				normal_burst(NULL, d, d + 124, 0);
		}
		for (unsigned i = 0; i < ntx / 2; i++)
			tetra_dl_rx(&dl, (uint8_t)(tx[2 * i] * 2 + tx[2 * i + 1]));
	}
	CHECK(dl.crc_good > 15000 && dl.resources > 1500 && dl.nb_n <= TETRA_NB_MAX, "%u blocks, %u resources", dl.crc_good,
	      dl.resources);
}

// The access assignment's code corrects any three errors (distance 8): the majority vote it had missed one in five
// single errors
static void testRm3014(void)
{
	static const char *const row[14] = {
		"1001101101100000", "0010110111100000", "1111110000100000", "1110000000111100",
		"1001100000111010", "0101010000110110", "0010110000101110", "1111111111011111",
		"1000001100111001", "0100001010110101", "0010000110101101", "0001001001110011",
		"0000100101101011", "0000010011100111",
	};
	unsigned bad[4] = { 0 }, tried3 = 0;

	for (unsigned v = 0; v < 16384; v += 97) {
		uint32_t w = 0;

		for (unsigned i = 0; i < 14; i++) {
			unsigned b = (v >> (13 - i)) & 1u;

			w |= (uint32_t)b << i;
			for (unsigned j = 0; j < 16 && b; j++)
				w ^= (uint32_t)(row[i][j] - '0') << (14 + j);
		}
		bad[0] += tetra_dl_rm3014(w) != v;
		for (unsigned a = 0; a < 30; a++) {
			bad[1] += tetra_dl_rm3014(w ^ 1u << a) != v;
			for (unsigned b = a + 1; b < 30; b++) {
				bad[2] += tetra_dl_rm3014(w ^ 1u << a ^ 1u << b) != v;
				unsigned c = (a * 7u + b * 13u + v) % 30u;

				if (c != a && c != b) {
					bad[3] += tetra_dl_rm3014(w ^ 1u << a ^ 1u << b ^ 1u << c) != v;
					tried3++;
				}
			}
		}
	}
	CHECK(!bad[0] && !bad[1] && !bad[2] && !bad[3] && tried3 > 50000, "Reed-Muller (30,14): up to three errors corrected");
}

int main(void)
{
	static tetra_fm_t fm;
	static const int16_t eq[1] = { 16384 };

	CHECK(!tetra_fm_open(&fm, 8000, 500, NULL, 0), "8 kHz can't carry 18000 symbols/s");
	CHECK(!tetra_fm_open(&fm, 32000, 0, NULL, 0), "no scale");
	CHECK(!tetra_fm_open(&fm, 32000, 500, eq, TETRA_FM_EQ_MAX + 1), "too many taps");
	build();
	receive(500, 0, 0, true);
	receive(500, 1500, 0, true);
	receive(500, -1500, 0, true);
	receive(500, 2000, 0, true);	// the search finds it there, the tracking has no time to
	receive(460, 0, 0, true);	// the scale 8 % low, and high
	receive(540, 0, 0, true);
	receive(500, 0, 60, false);	// mostly noise: nothing made up
	testNoiseBlocks();
	testRm3014();
	printf("tetraTest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
