// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA voice (core/tetra/tetra_speech.c, tetra_acelp.c, and their use in tetra_rx.c). The codebooks are made up here:
// ETSI's are not in this repository. The PCM hashes are mbelib-neo's for the same frames and the same made-up codebooks
#include <stdio.h>
#include <string.h>
#include "tetra/tetra_rx.h"
#include "tetra/tetra_speech.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t seed;
static tetra_tables_t tab;

static uint32_t rnd(void)
{
	seed = seed * 1103515245u + 12345u;
	return seed >> 16;
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
	uint32_t c = ~0u;

	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c;
}

static void codebooks(void)
{
	seed = 7;
	for (unsigned i = 0; i < 512; i++) {
		for (unsigned j = 0; j < 3; j++) {
			if (i < 256)
				tab.lsp1[i][j] = (int16_t)(31800 - 2600 * (int)j - (int)(rnd() % 2500));
			tab.lsp2[i][j] = (int16_t)(22000 - 5500 * (int)j - (int)(rnd() % 6000));
		}
		for (unsigned j = 0; j < 4; j++)
			tab.lsp3[i][j] = (int16_t)(1000 - 7500 * (int)j - (int)(rnd() % 7000));
	}
	for (unsigned i = 0; i < 64; i++) {
		tab.gain[i][0] = (int16_t)((int)(rnd() % 3000) - 600);
		tab.gain[i][1] = (int16_t)((int)(rnd() % 3000) - 600);
	}
	tab.magic = TETRA_TABLES_MAGIC;
	tab.version = TETRA_TABLES_VERSION;
	tab.len = sizeof tab - 16;
	tab.crc = crc32((const uint8_t *)tab.lsp1, tab.len);
}

static uint32_t fnv(uint32_t h, const int16_t *x, unsigned n)
{
	for (; n--; x++) {
		h = (h ^ ((uint16_t)*x & 0xFFu)) * 16777619u;
		h = (h ^ ((uint16_t)*x >> 8)) * 16777619u;
	}
	return h;
}

static void testDecoder(void)
{
	static const struct { unsigned change, lost; uint32_t hash; } run[] = {
		{ 1, 0, 0xf3543e1f },		// every bit random in every frame
		{ 20, 0, 0x683fe6f5 },		// one in 20 changes
		{ 20, 4, 0xacc4a5c0 },		// and one frame in 4 is lost
	};
	static tetra_acelp_t m;
	int16_t pcm[TETRA_PCM_SAMPLES];

	CHECK(tetra_tables_ok(&tab), "good codebooks");
	tab.gain[5][1] ^= 1;
	CHECK(!tetra_tables_ok(&tab), "a wrong one");
	tab.gain[5][1] ^= 1;
	for (unsigned r = 0; r < 3; r++) {
		uint8_t f[TETRA_FRAME_BYTES] = { 0 };
		uint32_t h = 2166136261u;

		seed = 100 + r;
		tetra_acelp_reset(&m, &tab);
		for (unsigned i = 0; i < 2000; i++) {
			bool bad = run[r].lost && (i < 3 || rnd() % run[r].lost == 0);

			for (unsigned k = 0; k < 137; k++)
				if (rnd() % run[r].change == 0)
					f[k >> 3] = (uint8_t)(f[k >> 3] ^ ((rnd() & 1u) << (7 - (k & 7))));
			tetra_acelp_decode(&m, f, bad, pcm);
			h = fnv(h, pcm, TETRA_PCM_SAMPLES);
		}
		CHECK(h == run[r].hash, "run %u: %08x", r, h);
	}
	// Loss fades to nothing
	for (unsigned i = 0; i < 60; i++)
		tetra_acelp_decode(&m, NULL, true, pcm);
	for (unsigned i = 0; i < TETRA_PCM_SAMPLES; i++)
		CHECK(pcm[i] > -100 && pcm[i] < 100, "still %d after 1.8 s lost", pcm[i]);
}

// ---- The channel coder, from the standard's description ----

static const uint8_t c0[51] = {
	35, 36, 37, 38, 39, 40, 41, 42, 43, 47, 48, 56, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 74, 75, 83, 88, 89, 90, 91,
	92, 93, 94, 95, 96, 97, 101, 102, 110, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 128, 129, 137 };
static const uint8_t c1[56] = {
	58, 85, 112, 54, 81, 108, 135, 50, 77, 104, 131, 45, 72, 99, 126, 55, 82, 109, 136, 5, 13, 34, 8, 16, 17, 22, 23, 24,
	25, 26, 6, 14, 7, 15, 60, 87, 114, 46, 73, 100, 127, 44, 71, 98, 125, 33, 49, 76, 103, 130, 59, 86, 113, 57, 84, 111 };
static const uint8_t c2[30] = {
	18, 19, 20, 21, 31, 32, 53, 80, 107, 134, 1, 2, 3, 4, 9, 10, 11, 12, 27, 28, 29, 30, 52, 79, 106, 133, 51, 78, 105,
	132 };

static unsigned bit(const uint8_t *p, unsigned i) { return (p[i >> 3] >> (7u - (i & 7u))) & 1u; }

static void encode(uint8_t fr[2][TETRA_FRAME_BYTES], bool stolen, uint8_t slot[TETRA_SLOT_BYTES])
{
	static const uint64_t crc[8] = { 0x00B79CACC1B5D191, 0x016F3959836BA322, 0x02DE72B306D74644, 0x050B79CACC1B5D19,
					 0x0A16F3959836BA32, 0x042DE72B306D7464, 0x085BCE5660DAE8C8, 0x0F928B9BBF6CB08F };
	static const uint32_t crc1[4] = { 0x07AC8F59, 0x08F591EB, 0x11EB23D6, 0x23D647AC };
	unsigned F = stolen ? 1 : 2, n = 0, m = 0, reg = 0;
	uint8_t in[184], out[432];
	uint64_t w = 0;

	for (unsigned i = 0; i < 51 * F; i++)
		out[n++] = (uint8_t)bit(fr[stolen ? 1 : i % F], c0[i / F] - 1u);
	for (unsigned i = 0; i < 56 * F; i++)
		in[m++] = (uint8_t)bit(fr[stolen ? 1 : i % F], c1[i / F] - 1u);
	for (unsigned i = 0; i < 30 * F; i++) {
		in[m] = (uint8_t)bit(fr[stolen ? 1 : i % F], c2[i / F] - 1u);
		w |= (uint64_t)in[m++] << i;
	}
	for (unsigned j = 0; j < (stolen ? 4u : 8u); j++)
		in[m++] = (uint8_t)(__builtin_popcountll(w & (stolen ? crc1[j] : crc[j])) & 1);
	for (unsigned i = 0; i < 4; i++)
		in[m++] = 0;
	for (unsigned k = 0; k < m; k++) {
		unsigned p = k < 56 * F ? k & 7u : (k - 56 * F) & 7u;
		bool one = k < 56 * F;

		reg = (unsigned)in[k] << 4 | reg >> 1;
		out[n++] = (uint8_t)(__builtin_popcount(reg & 0x1F) & 1);
		if (!one || !(p & 1u))
			out[n++] = (uint8_t)(__builtin_popcount(reg & 0x1B) & 1);
		if (!one && (p == 0 || (p == 4 && !stolen)))
			out[n++] = (uint8_t)(__builtin_popcount(reg & 0x15) & 1);
	}
	CHECK(n == 216 * F, "%u coded bits", n);
	memset(slot, 0x5A, TETRA_SLOT_BYTES);
	for (unsigned i = 0; i < n; i++) {
		unsigned at = stolen ? 216 + 101 * (i + 1) % 216 : i % 18 * 24 + i / 18;

		slot[at >> 3] = (uint8_t)((slot[at >> 3] & ~(0x80u >> (at & 7u))) | (unsigned)out[i] << (7u - (at & 7u)));
	}
}

static void frames(uint8_t fr[2][TETRA_FRAME_BYTES])
{
	for (unsigned i = 0; i < 2 * TETRA_FRAME_BYTES; i++)
		fr[i / TETRA_FRAME_BYTES][i % TETRA_FRAME_BYTES] = (uint8_t)rnd();
	fr[0][17] &= 0x80;
	fr[1][17] &= 0x80;
}

static void testChannel(void)
{
	uint8_t fr[2][TETRA_FRAME_BYTES], got[2][TETRA_FRAME_BYTES], slot[TETRA_SLOT_BYTES];
	uint16_t surv[TETRA_SPEECH_SURV];
	unsigned caught = 0;
	bool bad[2];

	seed = 1;
	for (unsigned r = 0; r < 200; r++) {
		bool stolen = r & 1u;

		frames(fr);
		encode(fr, stolen, slot);
		tetra_speech_decode(slot, stolen, surv, got, bad);
		CHECK(!bad[1] && bad[0] == stolen, "run %u: bad %d %d", r, bad[0], bad[1]);
		CHECK(!memcmp(got[1], fr[1], sizeof fr[1]) && (stolen || !memcmp(got[0], fr[0], sizeof fr[0])), "run %u", r);
		// Noise instead: the CRC says so, but for one in 256 (16 when stolen)
		for (unsigned i = 0; i < sizeof slot; i++)
			slot[i] = (uint8_t)rnd();
		tetra_speech_decode(slot, stolen, surv, got, bad);
		caught += bad[1];
	}
	CHECK(caught > 180, "%u of 200 noise slots told", caught);
	// A burst of errors spread over the slot by the interleaving, in the protected classes
	frames(fr);
	encode(fr, false, slot);
	for (unsigned i = 102; i < 432; i += 33) {
		unsigned at = i % 18 * 24 + i / 18;

		slot[at >> 3] ^= (uint8_t)(0x80u >> (at & 7u));
	}
	tetra_speech_decode(slot, false, surv, got, bad);
	CHECK(!bad[0] && !bad[1] && !memcmp(got, fr, sizeof fr), "10 errors corrected");
}

// ---- In the receiver ----

static unsigned heard;

static void tune(void *ctx, uint32_t hz) { (void)ctx; (void)hz; }

static void on_pcm(void *ctx, const int16_t *pcm)
{
	(void)ctx;
	(void)pcm;
	heard++;
}

static void testReceiver(void)
{
	static tetra_rx_t m;
	const tetra_tables_t *none = tetra_tables_room();
	uint8_t fr[2][TETRA_FRAME_BYTES], slot[TETRA_SLOT_BYTES];
	uint32_t now = 1000;
	tetra_view_t v;

	seed = 3;
	frames(fr);
	encode(fr, false, slot);
	CHECK(tetra_rx_open(&m, 32000, 349, NULL, 0, tune, NULL), "open");
	CHECK(!tetra_rx_voice(&m, none, on_pcm, NULL), "no codebooks, no voice");
	tetra_rx_view(&m, &v);
	CHECK(!v.voice && !m.dl.on_slot, "and the slots are not even read");
	CHECK(tetra_rx_voice(&m, &tab, on_pcm, NULL), "voice");
	tetra_rx_start(&m, 391012500, now);
	for (unsigned i = 0; i < 10; i++) {
		tetra_res_t r = { .ssi = 10, .usage_marker = 20, .addr_type = 6, .pdu = TETRA_D_SETUP, .service = 0x04 };

		m.dl.valid = true;
		m.dl.bursts++;
		m.dl.um_seen[0] |= 1u << 20;
		if (i == 5)
			m.dl.on_res(m.dl.res_ctx, &r);
		tetra_rx_tick(&m, now += 20, -80);
	}
	m.dl.on_slot(m.dl.res_ctx, 21, slot, false);
	CHECK(heard == 0, "another call's slot");
	m.dl.on_slot(m.dl.res_ctx, 20, slot, false);
	CHECK(heard == 2 && m.acelp.good_seen, "two frames a slot");
	tetra_rx_view(&m, &v);
	CHECK(v.voice && v.playing, "the view");
	tetra_dl_retune(&m.dl, false);
	CHECK(m.dl.on_slot, "voice stays after a change of cell");
}

int main(void)
{
	codebooks();
	testDecoder();
	testChannel();
	testReceiver();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
