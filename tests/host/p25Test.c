// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 data units (core/p25): the NID against the standard's parity table, status symbol places, every field's round
// trip clean and through bit errors, the voice code word, and a whole call through a noisy channel, the framer
// (core/air) and the receive hooks.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p25/p25.h"
#include "air/air_syms.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng_state = 0xC0FFEE;
static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static void fill(uint8_t *p, size_t n)
{
	while (n--)
		*p++ = (uint8_t)rng();
}

// Flip nerr information bits of a unit in [from, to)
static void hit(uint8_t *unit, uint16_t from, uint16_t to, uint16_t nerr)
{
	while (nerr--) {
		uint16_t i = (uint16_t)(from + rng() % (to - from));

		p25_bits_put(unit, i, 1, p25_bits_get(unit, i, 1) ^ 1);
	}
}

static void testNid(void)
{
	// Table 8-4: the 64th bit for each data unit ID, whatever the NAC
	static const uint8_t duid[] = { 0x0, 0x3, 0x5, 0xA, 0xC, 0xF }, parity[] = { 0, 0, 1, 1, 0, 0 };
	uint8_t unit[P25_UNIT_BYTES_MAX];

	for (uint8_t d = 0; d < 6; d++) {
		for (uint16_t k = 0; k < 200; k++) {
			uint16_t nac = (uint16_t)(k < 3 ? (k == 0 ? 0x293 : k == 1 ? 0 : 0xFFF) : rng() & 0xFFF), got_nac;
			uint8_t got_duid;

			p25_unit_begin(unit, P25_TDU_SYMS, nac, duid[d], P25_SS_UNKNOWN);
			CHECK(p25_bits_get(unit, 111, 1) == parity[d], "duid %x nac %03x: parity %u", duid[d], nac, (unsigned)p25_bits_get(unit, 111, 1));
			CHECK(p25_bits_get(unit, 0, 24) == 0x5575F5 && p25_bits_get(unit, 24, 24) == 0xFF77FF, "frame sync");
			CHECK(p25_bits_get(unit, 48, 16) == (uint32_t)((nac << 4) | duid[d]), "NID is systematic");
			CHECK(p25_nid_get(unit, &got_nac, &got_duid) == 0 && got_nac == nac && got_duid == duid[d], "clean NID");
			hit(unit, 48, 111, (uint16_t)(rng() % 12));
			CHECK(p25_nid_get(unit, &got_nac, &got_duid) >= 0 && got_nac == nac && got_duid == duid[d], "NID with errors");
		}
	}
	// The first row of the standard's generator matrix (8.5.2): NAC bit 11 alone gives 6331 1413 6723 5452 octal
	p25_unit_begin(unit, P25_TDU_SYMS, 0x800, 0, 0);
	CHECK(p25_bits_get(unit, 64, 24) == 0xCD930B && p25_bits_get(unit, 88, 24) == 0xDD3B2A, "matrix row 1: %06x %06x",
	      (unsigned)p25_bits_get(unit, 64, 24), (unsigned)p25_bits_get(unit, 88, 24));
}

static void testStatus(void)
{
	static const uint16_t len[] = { P25_HDU_SYMS, P25_LDU_SYMS, P25_TDU_SYMS, P25_TDULC_SYMS };
	static const uint8_t count[] = { 11, 24, 2, 6 };	// 8.2.1-8.2.3
	uint8_t unit[P25_UNIT_BYTES_MAX];

	for (uint8_t k = 0; k < 4; k++) {
		uint16_t n = 0;

		p25_unit_begin(unit, len[k], 0x293, P25_DUID_TDU, P25_SS_IDLE);
		// Everything behind the NID is null but the status symbols
		for (uint16_t a = P25_HEAD_SYMS; a < len[k]; a++)
			if (air_sym_get(unit, a)) {
				CHECK(air_sym_get(unit, a) == P25_SS_IDLE && a % 36 == 35, "symbol %u", a);
				n++;
			}
		CHECK(air_sym_get(unit, 35) == P25_SS_IDLE, "the status symbol inside the NID");
		CHECK(n + 1 == count[k], "unit of %u: %u status symbols", len[k], n + 1);
		for (uint8_t i = 0; i < count[k]; i++)
			CHECK(p25_status_get(unit, i) == P25_SS_IDLE, "status %u", i);
		// The last information bit sits right before the last status symbol: 2 bits after every 70
		CHECK(len[k] % 36 == 0, "length %u", len[k]);
	}
}

static void testFields(void)
{
	uint8_t unit[P25_UNIT_BYTES_MAX], in[16], out[16];

	// 5.6's example: "A" = $41 encodes to $41 1E
	p25_unit_begin(unit, P25_LDU_SYMS, 0x293, P25_DUID_LDU1, P25_SS_UNKNOWN);
	in[0] = 0x41;
	in[1] = 0x00;
	p25_ldu_lsd_put(unit, in);
	CHECK(p25_bits_get(unit, 1504, 16) == 0x411E, "LSD code word %04x", (unsigned)p25_bits_get(unit, 1504, 16));
	for (uint16_t round = 0; round < 300; round++) {
		int r;

		// LDU1: link control through 0-6 wrecked Hamming words (RS(24,12,13) corrects 6 symbols)
		p25_unit_begin(unit, P25_LDU_SYMS, 0x293, P25_DUID_LDU1, P25_SS_UNKNOWN);
		fill(in, sizeof(in));
		p25_ldu_lc_put(unit, in);
		p25_ldu_lsd_put(unit, in + 9);
		for (uint8_t k = (uint8_t)(rng() % 7); k; k--) {
			uint16_t at = (uint16_t)(400 + 184 * (rng() % 6) + 10 * (rng() % 4));

			hit(unit, at, (uint16_t)(at + 10), (uint16_t)(1 + rng() % 3));
		}
		hit(unit, 1504, 1520, 2);
		hit(unit, 1520, 1536, 1);
		memset(out, 0, sizeof(out));
		r = p25_ldu_lc_get(unit, out);
		CHECK(r >= 0 && !memcmp(in, out, P25_LC_BYTES), "LC round %u: %d", round, r);
		CHECK(p25_ldu_lsd_get(unit, out) >= 0 && out[0] == in[9] && out[1] == in[10], "LSD round %u", round);

		// LDU2: encryption sync, RS(24,16,9) corrects 4
		p25_unit_begin(unit, P25_LDU_SYMS, 0x293, P25_DUID_LDU2, P25_SS_UNKNOWN);
		p25_ldu_es_put(unit, in);
		for (uint8_t k = (uint8_t)(rng() % 5); k; k--) {
			uint16_t at = (uint16_t)(400 + 184 * (rng() % 6) + 10 * (rng() % 4));

			hit(unit, at, (uint16_t)(at + 10), (uint16_t)(1 + rng() % 3));
		}
		r = p25_ldu_es_get(unit, out);
		CHECK(r >= 0 && !memcmp(in, out, P25_ES_BYTES), "ES round %u: %d", round, r);

		// HDU: 36 Golay words, 3 errors each corrected; beyond that RS(36,20,17) takes 8 symbols
		p25_unit_begin(unit, P25_HDU_SYMS, 0x293, P25_DUID_HDU, P25_SS_UNKNOWN);
		p25_hdu_put(unit, in);
		for (uint8_t w = 0; w < 36; w++)
			hit(unit, (uint16_t)(112 + 18 * w), (uint16_t)(112 + 18 * w + 18), (uint16_t)(rng() % 3));
		for (uint8_t k = (uint8_t)(rng() % 7); k; k--) {
			uint16_t at = (uint16_t)(112 + 18 * (rng() % 36));

			hit(unit, at, (uint16_t)(at + 18), 6);
		}
		r = p25_hdu_get(unit, out);
		CHECK(r >= 0 && !memcmp(in, out, P25_HDR_BYTES), "HDU round %u: %d", round, r);
		CHECK(p25_bits_get(unit, 112 + 648, 10) == 0, "HDU nulls");

		// TDULC: 12 extended Golay words
		p25_unit_begin(unit, P25_TDULC_SYMS, 0x293, P25_DUID_TDULC, P25_SS_UNKNOWN);
		p25_tdulc_put(unit, in);
		for (uint8_t w = 0; w < 12; w++)
			hit(unit, (uint16_t)(112 + 24 * w), (uint16_t)(112 + 24 * w + 24), (uint16_t)(rng() % 4));
		r = p25_tdulc_get(unit, out);
		CHECK(r >= 0 && !memcmp(in, out, P25_LC_BYTES), "TDULC round %u: %d", round, r);
	}
	// Past what the codes hold: refused, never a wrong word passed as good (random content)
	{
		uint16_t refused = 0;

		for (uint16_t round = 0; round < 300; round++) {
			fill(unit, sizeof(unit));
			if (p25_ldu_lc_get(unit, out) < 0)
				refused++;
		}
		CHECK(refused >= 295, "random LDUs: %u of 300 refused", refused);
	}
}

static void testLc(void)
{
	p25_lc_t lc = { .lcf = P25_LCF_GROUP, .emergency = true, .tgid = 0xBEEF, .src = 0x123456 }, got;
	uint8_t raw[P25_LC_BYTES];

	p25_lc_build(&lc, raw);
	CHECK(raw[0] == 0 && raw[1] == 0 && raw[2] == 0x80 && raw[4] == 0xBE && raw[5] == 0xEF && raw[6] == 0x12 && raw[8] == 0x56, "group LC");
	CHECK(p25_lc_parse(raw, &got) && got.emergency && got.tgid == 0xBEEF && got.src == 0x123456, "group LC back");
	lc.lcf = P25_LCF_UNIT;
	lc.dst = 0xABCDEF;
	p25_lc_build(&lc, raw);
	CHECK(raw[0] == 3 && raw[3] == 0xAB && raw[5] == 0xEF, "unit LC");
	CHECK(p25_lc_parse(raw, &got) && got.dst == 0xABCDEF && got.src == 0x123456, "unit LC back");
	raw[1] = 0x90;
	CHECK(!p25_lc_parse(raw, &got) && got.mfid == 0x90, "a manufacturer's LC");
}

static void testVoice(void)
{
	uint8_t unit[P25_UNIT_BYTES_MAX], in[P25_VOICE_FRAMES][P25_IMBE_BYTES], out[P25_IMBE_BYTES];

	for (uint16_t round = 0; round < 200; round++) {
		p25_unit_begin(unit, P25_LDU_SYMS, 0x293, P25_DUID_LDU1, P25_SS_UNKNOWN);
		for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++) {
			fill(in[n], P25_IMBE_BYTES);
			p25_ldu_voice_put(unit, n, in[n]);
		}
		for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++) {
			CHECK(p25_ldu_voice_get(unit, n, out) == 0 && !memcmp(in[n], out, P25_IMBE_BYTES), "voice %u clean", n);
		}
		// One error anywhere in a voice code word but its 7 unprotected bits is corrected
		for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++) {
			static const uint16_t at[] = { 112, 256, 440, 624, 808, 992, 1176, 1360, 1536 };
			// Symbols 53, 56, 59, 62, 65, 68, 71 carry u_7 (table 5-1): bits 106, 113, 118, 125, 130, 137, 142
			uint16_t b;

			do
				b = (uint16_t)(rng() % 144);
			while (b == 106 || b == 113 || b == 118 || b == 125 || b == 130 || b == 137 || b == 142);
			p25_bits_put(unit, (uint16_t)(at[n] + b), 1, p25_bits_get(unit, (uint16_t)(at[n] + b), 1) ^ 1);
			CHECK(P25_VOICE_ERRS_TOTAL(p25_ldu_voice_get(unit, n, out)) == 1 && !memcmp(in[n], out, P25_IMBE_BYTES), "voice %u, bit %u wrong", n, b);
		}
	}
	// The whole LDU is used exactly once: voice, the 24 words, low speed data
	memset(unit, 0, sizeof(unit));
	p25_unit_begin(unit, P25_LDU_SYMS, 0, 0, 0);
	{
		uint8_t ones[16];
		uint16_t set = 0;

		memset(ones, 0xFF, sizeof(ones));
		for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++) {
			uint8_t before[P25_UNIT_BYTES_MAX], after_n = 0;

			memcpy(before, unit, sizeof(before));
			// A frame of ones: every bit of its code word is written, ones or not; mark its 144 bits by hand
			for (uint16_t i = 0; i < 144; i++) {
				static const uint16_t at[] = { 112, 256, 440, 624, 808, 992, 1176, 1360, 1536 };

				CHECK(p25_bits_get(unit, (uint16_t)(at[n] + i), 1) == 0, "voice %u bit %u already taken", n, i);
				p25_bits_put(unit, (uint16_t)(at[n] + i), 1, 1);
				set++;
			}
			(void)after_n;
		}
		for (uint8_t w = 0; w < 6; w++)
			for (uint8_t i = 0; i < 40; i++) {
				uint16_t at = (uint16_t)(400 + 184 * w + i);

				CHECK(p25_bits_get(unit, at, 1) == 0, "word bit %u taken", at);
				p25_bits_put(unit, at, 1, 1);
				set++;
			}
		for (uint8_t i = 0; i < 32; i++) {
			CHECK(p25_bits_get(unit, (uint16_t)(1504 + i), 1) == 0, "LSD bit taken");
			p25_bits_put(unit, (uint16_t)(1504 + i), 1, 1);
			set++;
		}
		CHECK(set == 1680 - 112, "%u bits behind the NID", set);
		for (uint16_t i = 112; i < 1680; i++)
			if (!p25_bits_get(unit, i, 1)) {
				CHECK(false, "information bit %u belongs to no field", i);
				break;
			}
	}
}

// ── A call through the framer ──
#define AIR_MAX		8000
static uint8_t air[AIR_MAX];		// one dibit per byte
static uint32_t air_n;
static p25_rx_unit_t got[40];
static uint8_t got_air[40][P25_UNIT_BYTES_MAX];
static uint8_t ngot, nlost;

static void on_unit(const p25_rx_unit_t *u, void *ctx)
{
	if (ngot < 40) {
		got[ngot] = *u;
		memcpy(got_air[ngot], u->air, (size_t)(u->nsyms + 3) / 4);
		ngot++;
	}
}

static void on_lost(void *ctx) { nlost++; }

static void air_add(const uint8_t *unit, uint16_t nsyms)
{
	for (uint16_t i = 0; i < nsyms; i++)
		air[air_n++] = air_sym_get(unit, i);
}

static void air_noise(uint16_t n)
{
	while (n--)
		air[air_n++] = (uint8_t)(rng() & 3);
}

// The air through a discriminator: gain_pct of nominal, an offset, noise (peak, soft counts), in chunks of any size
static void run(air_framer_t *fr, int gain_pct, int off, int noise)
{
	uint8_t hard[AIR_CHUNK_SYMS_MAX / 4];
	int8_t soft[AIR_CHUNK_SYMS_MAX];

	for (uint32_t from = 0; from < air_n;) {
		air_chunk_t c;
		uint16_t n = (uint16_t)(1 + rng() % AIR_CHUNK_SYMS_MAX);

		if (n > air_n - from)
			n = (uint16_t)(air_n - from);
		memset(&c, 0, sizeof(c));
		for (uint16_t i = 0; i < n; i++) {
			int v = off + (32 * air_sym_level(air[from + i]) * gain_pct) / 100 + (noise ? (int)(rng() % (2 * noise + 1)) - noise : 0);

			v = v > 127 ? 127 : v < -127 ? -127 : v;
			soft[i] = (int8_t)v;
			air_sym_put(hard, i, v >= 64 ? 1 : v >= 0 ? 0 : v > -64 ? 2 : 3);
		}
		c.t_us = (uint32_t)(((uint64_t)from * 1000000) / 4800);
		c.nsyms = n;
		c.sync_at = -1;
		c.hard = hard;
		c.soft = soft;
		air_framer_rx(fr, &c);
		from += n;
	}
}

static void testCall(void)
{
	static uint8_t fbuf[P25_UNIT_BYTES_MAX];
	uint8_t unit[P25_UNIT_BYTES_MAX], hdr[P25_HDR_BYTES], lcraw[P25_LC_BYTES], es[P25_ES_BYTES], out[16];
	uint8_t voice[4][P25_VOICE_FRAMES][P25_IMBE_BYTES];
	p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = 1001, .src = 3101276 }, lcgot;
	air_framer_t fr;
	p25_rx_t rx;
	uint32_t at[8];

	fill(hdr, sizeof(hdr));
	fill(es, sizeof(es));
	p25_lc_build(&lc, lcraw);
	air_n = 0;
	air_noise(333);
	// HDU, LDU1, LDU2, LDU1, LDU2, TDULC, then another system's TDU, then noise
	at[0] = air_n;
	p25_unit_begin(unit, P25_HDU_SYMS, 0x293, P25_DUID_HDU, P25_SS_UNKNOWN);
	p25_hdu_put(unit, hdr);
	air_add(unit, P25_HDU_SYMS);
	for (uint8_t k = 0; k < 4; k++) {
		at[1 + k] = air_n;
		p25_unit_begin(unit, P25_LDU_SYMS, 0x293, k & 1 ? P25_DUID_LDU2 : P25_DUID_LDU1, P25_SS_UNKNOWN);
		for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++) {
			fill(voice[k][n], P25_IMBE_BYTES);
			p25_ldu_voice_put(unit, n, voice[k][n]);
		}
		if (k & 1)
			p25_ldu_es_put(unit, es);
		else
			p25_ldu_lc_put(unit, lcraw);
		// The third LDU's frame sync and NID are lost in a fade: it is placed by the call's order
		if (k == 2)
			for (uint16_t i = 0; i < P25_HEAD_SYMS; i++)
				air_sym_put(unit, i, (uint8_t)(rng() & 3));
		air_add(unit, P25_LDU_SYMS);
	}
	at[5] = air_n;
	p25_unit_begin(unit, P25_TDULC_SYMS, 0x293, P25_DUID_TDULC, P25_SS_UNKNOWN);
	p25_tdulc_put(unit, lcraw);
	air_add(unit, P25_TDULC_SYMS);
	air_noise(500);
	p25_unit_begin(unit, P25_TDU_SYMS, 0x555, P25_DUID_TDU, P25_SS_UNKNOWN);
	air_add(unit, P25_TDU_SYMS);
	air_noise(400);

	for (uint8_t pass = 0; pass < 3; pass++) {
		// Nominal; 0.93 of nominal (1800 Hz into a receiver scaled for 1944) with an offset and noise; hot
		static const int gain[] = { 100, 93, 125 }, off[] = { 0, 14, -20 }, noise[] = { 0, 9, 6 };
		uint8_t bad_voice = 0;

		ngot = nlost = 0;
		p25_rx_init(&rx, 0x293, on_unit, on_lost, NULL);
		air_framer_init(&fr, &p25_air_mode, &rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
		run(&fr, gain[pass], off[pass], noise[pass]);
		CHECK(ngot == 6, "pass %u: %u units", pass, ngot);
		if (ngot != 6)
			continue;
		CHECK(got[0].duid == P25_DUID_HDU && got[0].nsyms == P25_HDU_SYMS && got[0].nac == 0x293 && got[0].nid_errs == 0, "HDU");
		CHECK(p25_hdu_get(got_air[0], out) == 0 && !memcmp(out, hdr, P25_HDR_BYTES), "HDU content");
		for (uint8_t k = 0; k < 4; k++) {
			const p25_rx_unit_t *u = &got[1 + k];

			CHECK(u->duid == (k & 1 ? P25_DUID_LDU2 : P25_DUID_LDU1) && u->nsyms == P25_LDU_SYMS, "pass %u LDU %u: duid %x", pass, k, u->duid);
			// To a few microseconds: the chunk times and the symbol period are whole microseconds
			CHECK(abs((int)(u->t_us - (uint32_t)(((uint64_t)at[1 + k] * 1000000) / 4800))) <= 3, "LDU %u time", k);
			CHECK((u->nid_errs < 0) == (k == 2) && !(u->flags & AIR_FRAME_NO_SYNC) == (k != 2), "LDU %u placed: errs %d flags %x", k, u->nid_errs, u->flags);
			if (k & 1)
				CHECK(p25_ldu_es_get(got_air[1 + k], out) >= 0 && !memcmp(out, es, P25_ES_BYTES), "ES %u", k);
			else
				CHECK(p25_ldu_lc_get(got_air[1 + k], out) >= 0 && p25_lc_parse(out, &lcgot) && lcgot.tgid == 1001 && lcgot.src == 3101276, "LC %u", k);
			for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++)
				if (p25_ldu_voice_get(got_air[1 + k], n, out) < 0 || memcmp(out, voice[k][n], P25_IMBE_BYTES))
					bad_voice++;
		}
		CHECK(bad_voice == 0, "pass %u: %u voice frames wrong", pass, bad_voice);
		CHECK(got[5].duid == P25_DUID_TDULC && p25_tdulc_get(got_air[5], out) >= 0 && !memcmp(out, lcraw, P25_LC_BYTES), "TDULC");
		// The other system's terminator was refused by its NAC; the end of the call was reported once
		CHECK(nlost == 1 && fr.stats.rejects >= 1, "pass %u: lost %u rejects %u", pass, nlost, fr.stats.rejects);
	}
	// Any NAC: the other system's unit comes through too
	ngot = nlost = 0;
	p25_rx_init(&rx, P25_NAC_ANY, on_unit, on_lost, NULL);
	air_framer_init(&fr, &p25_air_mode, &rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	run(&fr, 100, 0, 0);
	CHECK(ngot == 7 && got[6].nac == 0x555 && got[6].duid == P25_DUID_TDU && got[6].nsyms == P25_TDU_SYMS, "any NAC: %u units", ngot);
	(void)at;
}

// ── The call layer: a transmitter's units through the framer to a receiver's call ──
static struct {
	uint8_t starts, updates, ends;
	p25_call_t call;
	uint8_t voice[64][P25_IMBE_BYTES];
	uint8_t nvoice, worst;
} cs;

static void cs_start(const p25_call_t *c, void *ctx) { cs.starts++; cs.call = *c; }
static void cs_update(const p25_call_t *c, void *ctx) { cs.updates++; cs.call = *c; }
static void cs_end(void *ctx) { cs.ends++; }
static void cs_voice(const uint8_t imbe[P25_IMBE_BYTES], uint8_t errs, void *ctx)
{
	if (cs.nvoice < 64)
		memcpy(cs.voice[cs.nvoice++], imbe, P25_IMBE_BYTES);
	if (errs > cs.worst)
		cs.worst = errs;
}
static const p25_call_sink_t cs_sink = { cs_start, cs_update, cs_voice, cs_end };

// Bit 87 is the air interface's sync bit, overwritten by the transmitter; the 87 vocoder bits must survive
static bool same_voice(const uint8_t *a, const uint8_t *b)
{
	return memcmp(a, b, P25_IMBE_BYTES - 1) == 0 && (a[P25_IMBE_BYTES - 1] & 0xFEu) == (b[P25_IMBE_BYTES - 1] & 0xFEu);
}

// A transmission of nframes voice frames onto air[]; the symbols go out in pulls of any size, a voice frame comes
// only when nothing else can go out (so a symbol sent before its frame was in would show as a wrong frame)
static uint8_t tx_voice[64][P25_IMBE_BYTES];
static const uint8_t silence[P25_IMBE_BYTES] = { 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A };
static uint32_t tx_at[8];	// where each unit starts on air
static uint8_t tx_units;

static void transmit(p25_call_tx_t *t, const p25_lc_t *lc, uint8_t nframes)
{
	uint8_t given = 0;
	uint16_t first, n;

	p25_call_tx_begin(t, 0x293, lc, P25_SS_UNKNOWN);
	tx_units = 0;
	if (!nframes)
		p25_call_tx_end(t, silence);	// PTT let go while the header is still going out
	for (uint32_t guard = 0; guard < 100000 && !p25_call_tx_done(t); guard++) {
		n = p25_call_tx_ready(t, &first);
		if (n) {
			uint16_t take = (uint16_t)(1 + rng() % 97);

			if (take > n)
				take = n;
			if (first == 0 && tx_units < 8)
				tx_at[tx_units++] = air_n;
			for (uint16_t i = 0; i < take; i++)
				air[air_n++] = air_sym_get(t->unit, (uint16_t)(first + i));
			p25_call_tx_sent(t, take);
		} else if (given < nframes) {
			CHECK(p25_call_tx_wants_voice(t), "nothing to send and no voice wanted");
			fill(tx_voice[given], P25_IMBE_BYTES);
			p25_call_tx_voice(t, tx_voice[given++]);
		} else {
			p25_call_tx_end(t, silence);
		}
	}
	CHECK(p25_call_tx_done(t), "the transmission ended");
}

static void testCallLayer(void)
{
	static uint8_t fbuf[P25_UNIT_BYTES_MAX];
	static p25_call_tx_t t;
	p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = 4321, .src = 7654321 };
	p25_call_rx_t c;
	air_framer_t fr;
	uint8_t bad = 0;

	// 23 voice frames: header, LDU1, LDU2, an LDU1 filled up with 4 silence frames, terminator
	air_n = 0;
	air_noise(100);
	transmit(&t, &lc, 23);
	air_noise(300);
	CHECK(tx_units == 5 && tx_at[1] - tx_at[0] == P25_HDU_SYMS && tx_at[2] - tx_at[1] == P25_LDU_SYMS && tx_at[4] - tx_at[3] == P25_LDU_SYMS, "units on air: %u", tx_units);
	CHECK(air_n == 100 + P25_HDU_SYMS + 3 * P25_LDU_SYMS + P25_TDU_SYMS + 300, "symbols on air: %u", air_n);
	// A conventional group call ends in a single basic terminator, with 28 null information bits after the NID.
	uint8_t term[P25_TDU_SYMS / 4] = { 0 }, duid = 0xFF;
	uint16_t nac = 0;
	for (uint16_t i = 0; i < P25_TDU_SYMS; i++)
		air_sym_put(term, i, air[tx_at[4] + i]);
	CHECK(p25_nid_get(term, &nac, &duid) == 0 && nac == 0x293 && duid == P25_DUID_TDU,
	      "the final unit is a basic TDU on the selected NAC");
	CHECK(p25_bits_get(term, 112, 28) == 0, "the TDU has null bits after its NID");
	memset(&cs, 0, sizeof(cs));
	p25_call_rx_init(&c, 0x293, &cs_sink, &c);
	air_framer_init(&fr, &p25_air_mode, &c.rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	run(&fr, 100, 0, 0);
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.updates == 1, "starts %u ends %u updates %u", cs.starts, cs.ends, cs.updates);
	CHECK(!cs.call.late && cs.call.nac == 0x293 && cs.call.have_lc && cs.call.lc.tgid == 4321 && cs.call.lc.src == 7654321 && cs.call.have_alg && cs.call.algid == P25_ALGID_CLEAR, "call fields");
	CHECK(cs.nvoice == 27 && cs.worst == 0, "voice frames %u, worst %u", cs.nvoice, cs.worst);
	bool sync_ok = true;
	for (uint8_t i = 0; i < 27 && i < cs.nvoice; i++) {
		if (!same_voice(cs.voice[i], i < 23 ? tx_voice[i] : silence))
			bad++;
		if ((cs.voice[i][P25_IMBE_BYTES - 1] & 1u) != ((i % 9 + (i / 9) % 2) & 1u))
			sync_ok = false;
	}
	CHECK(bad == 0, "%u voice frames differ", bad);
	CHECK(sync_ok, "IMBE sync bit alternates through LDU1 and LDU2");
	CHECK(c.stats.units == 5 && c.stats.voice == 27 && c.stats.calls == 1 && !c.active, "stats: units %u voice %u", c.stats.units, c.stats.voice);

	// Late entry: the receiver comes on the channel inside the first LDU. The call starts with the LDU2, the link
	// control arrives with the next LDU1. The voice ends on an LDU's last frame: the terminator follows it, no LDU of
	// silence
	air_n = 0;
	transmit(&t, &lc, 36);
	air_noise(200);
	CHECK(tx_units == 6 && air_n == P25_HDU_SYMS + 4 * P25_LDU_SYMS + P25_TDU_SYMS + 200, "36 frames: %u units, %u symbols", tx_units, air_n);
	memset(&cs, 0, sizeof(cs));
	p25_call_rx_init(&c, 0x293, &cs_sink, &c);
	air_framer_init(&fr, &p25_air_mode, &c.rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	memmove(air, air + tx_at[1] + 200, air_n - tx_at[1] - 200);
	air_n -= tx_at[1] + 200;
	run(&fr, 100, 0, 0);
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.call.late && cs.call.have_lc && cs.call.lc.src == 7654321, "late entry: starts %u ends %u late %d lc %d", cs.starts, cs.ends, cs.call.late, cs.call.have_lc);
	CHECK(cs.nvoice == 27 && same_voice(cs.voice[0], tx_voice[9]) && same_voice(cs.voice[26], tx_voice[35]), "late entry: %u voice frames", cs.nvoice);

	// PTT let go during the header: no LDU is sent
	air_n = 0;
	transmit(&t, &lc, 0);
	CHECK(tx_units == 2 && air_n == P25_HDU_SYMS + P25_TDU_SYMS, "header and terminator only: %u units, %u symbols", tx_units, air_n);

	// A unit to unit call, and an encrypted call from another radio: its fields are shown, its voice is not played
	lc.lcf = P25_LCF_UNIT;
	lc.dst = 1234;
	air_n = 0;
	transmit(&t, &lc, 18);
	{
		uint8_t unit[P25_UNIT_BYTES_MAX], es[P25_ES_BYTES] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xAA, 0x12, 0x34 };

		// Its LDU2 again with an encryption sync, then one more LDU1 as it is
		for (uint16_t i = 0; i < P25_LDU_SYMS; i++)
			air_sym_put(unit, i, air[tx_at[2] + i]);
		p25_ldu_es_put(unit, es);
		for (uint16_t i = 0; i < P25_LDU_SYMS; i++)
			air[tx_at[2] + i] = air_sym_get(unit, i);
		memmove(air + tx_at[3] + P25_LDU_SYMS, air + tx_at[3], air_n - tx_at[3]);
		memcpy(air + tx_at[3], air + tx_at[1], P25_LDU_SYMS);
		air_n += P25_LDU_SYMS;
	}
	air_noise(200);
	memset(&cs, 0, sizeof(cs));
	p25_call_rx_init(&c, P25_NAC_ANY, &cs_sink, &c);
	air_framer_init(&fr, &p25_air_mode, &c.rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	run(&fr, 100, 0, 0);
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.call.lc.lcf == P25_LCF_UNIT && cs.call.lc.dst == 1234 && cs.call.lc.src == 7654321, "unit call fields");
	CHECK(cs.call.algid == 0xAA && cs.call.kid == 0x1234 && cs.updates == 2, "encryption seen: algid %02x kid %04x updates %u", cs.call.algid, cs.call.kid, cs.updates);
	CHECK(cs.nvoice == 9, "only the LDU before the encryption sync was played: %u frames", cs.nvoice);
}

#if CONFIG_P25_ALIAS
// ── The caller's name in the low speed data (p25_lsd.h, p25.md 4.1) ──
// A stream of low speed data octets, two to an LDU, into a collector. What a receiver sees of it:
static struct {
	p25_lsd_name_t s;
	char name[P25_LSD_NAME_MAX + 1];
	unsigned ldus, told, told_at;	// LDUs in; times a name was told; the LDU of the last time
} ln;

static void ln_reset(void)
{
	memset(&ln, 0, sizeof ln);
	memset(&ln.s, 0xA5, sizeof ln.s);	// (whatever the memory held: the reset must do)
	p25_lsd_name_reset(&ln.s);
}

static void ln_ldu(uint8_t a, uint8_t b)
{
	const uint8_t lsd[2] = { a, b };

	ln.ldus++;
	if (p25_lsd_name_put(&ln.s, lsd, ln.name)) {
		ln.told++;
		ln.told_at = ln.ldus;
	}
}

// n octets (even) of a stream that repeats msg (len octets) without a gap, from its octet at
static void ln_stream(const uint8_t *msg, unsigned len, unsigned at, unsigned n)
{
	for (unsigned i = 0; i < n; i += 2)
		ln_ldu(msg[(at + i) % len], msg[(at + i + 1) % len]);
}

static void testLsdName(void)
{
	uint8_t a[P25_LSD_NAME_BYTES], b[P25_LSD_NAME_BYTES], m[P25_LSD_NAME_BYTES], k[2];
	static const uint8_t blank[P25_LSD_NAME_BYTES] = { 0x02, 0x08, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x81, 0xFA };
	static const uint8_t zeros[2] = { 0, 0 }, seven[7] = { 0x82, 0x88, 0xF1, 0x70, 0xAA, 0xAA, 0xAA };

	CHECK(sizeof(p25_lsd_name_t) <= 12, "the collector is %u bytes", (unsigned)sizeof(p25_lsd_name_t));
	// The check octets: the two worked examples (docs/spec/p25.md 4.1), and the messages built with them
	p25_lsd_name_check((const uint8_t *)"N0CALL  ", k);
	CHECK(k[0] == 0x63 && k[1] == 0xB7, "N0CALL: %02X %02X", k[0], k[1]);
	p25_lsd_name_check((const uint8_t *)"        ", k);
	CHECK(k[0] == 0x81 && k[1] == 0xFA, "eight spaces: %02X %02X", k[0], k[1]);
	p25_lsd_name_message("N0CALL", a);
	static const uint8_t a_is[P25_LSD_NAME_BYTES] = { 0x02, 0x08, 'N', '0', 'C', 'A', 'L', 'L', ' ', ' ', 0x63, 0xB7 };
	CHECK(!memcmp(a, a_is, sizeof a), "the message built");
	p25_lsd_name_message("", m);
	CHECK(!memcmp(m, blank, sizeof m), "the blank name built");
	p25_lsd_name_message("UNIT 7", b);
	CHECK(b[10] == 0x34 && b[11] == 0x40, "UNIT 7: %02X %02X", b[10], b[11]);
	p25_lsd_name_message("LONGERTHAN8", m);
	p25_lsd_name_check((const uint8_t *)"LONGERTH", k);
	CHECK(!memcmp(m + 2, "LONGERTH", 8) && m[10] == k[0] && m[11] == k[1], "a long name is cut at eight");
	p25_lsd_name_message("q\x01\x7F\xE9~ z", m);
	CHECK(!memcmp(m + 2, "q???~ z ", 8), "outside 0x20-0x7E is '?': \"%.8s\"", (const char *)m + 2);
	// Any single octet changed changes a check octet (the code's distance is 3)
	{
		unsigned same = 0;

		for (unsigned i = 0; i < P25_LSD_NAME_MAX; i++)
			for (unsigned v = 0x20; v <= 0x7E; v++) {
				uint8_t c[P25_LSD_NAME_MAX];

				memcpy(c, a + 2, sizeof c);
				if (c[i] == v)
					continue;
				c[i] = (uint8_t)v;
				p25_lsd_name_check(c, k);
				if (k[0] == a[10] || k[1] == a[11])
					same++;
			}
		CHECK(same == 0, "one character changed, a check octet the same: %u", same);
	}

	// The stream entered at every octet of the message (a late entry; an odd one puts the message's first octet
	// second in an LDU): the name is told once, with the LDU that completes the first whole copy, and never
	// before. From octet at, the first whole copy starts (12 - at) % 12 octets in
	for (unsigned at = 0; at < P25_LSD_NAME_BYTES; at++) {
		unsigned need = ((P25_LSD_NAME_BYTES - at) % P25_LSD_NAME_BYTES + P25_LSD_NAME_BYTES + 1) / 2;

		ln_reset();
		ln_stream(a, sizeof a, at, 2 * (need - 1));
		CHECK(ln.told == 0 && ln.name[0] == '\0', "entry at %u: nothing before LDU %u", at, need);
		ln_stream(a, sizeof a, at + 2 * (need - 1), 2);
		CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "entry at %u: told %u, \"%s\"", at, ln.told, ln.name);
		// ... and not again, however long the call goes on
		ln_stream(a, sizeof a, at + 2 * need, 600);
		CHECK(ln.told == 1 && ln.told_at == need && !strcmp(ln.name, "N0CALL"), "entry at %u: told once, at %u", at, ln.told_at);
	}
	// Whatever came before (noise read as octets, another stream), at either alignment
	for (unsigned lead = 0; lead < 40; lead++) {
		uint8_t st[40 + 2 * P25_LSD_NAME_BYTES + 1];

		fill(st, lead);
		for (unsigned i = 0; i < 2 * P25_LSD_NAME_BYTES + 1; i++)
			st[lead + i] = a[i % P25_LSD_NAME_BYTES];
		ln_reset();
		for (unsigned i = 0; i + 1 < lead + 2 * P25_LSD_NAME_BYTES + 1; i += 2)
			ln_ldu(st[i], st[i + 1]);
		CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "after %u other octets: told %u, \"%s\"", lead, ln.told, ln.name);
	}
	// A start that breaks off right before the message (02 08 and two characters, then the message's own 02)
	static const uint8_t broken[4] = { 0x02, 0x08, 'Q', 'R' };
	for (unsigned odd = 0; odd < 2; odd++) {
		uint8_t st[1 + sizeof broken + P25_LSD_NAME_BYTES + 1] = { 0 };

		memcpy(st + odd, broken, sizeof broken);
		memcpy(st + odd + sizeof broken, a, sizeof a);
		ln_reset();
		for (unsigned i = 0; i + 1 < sizeof st; i += 2)
			ln_ldu(st[i], st[i + 1]);
		CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "a broken start before it (%u): told %u", odd, ln.told);
	}

	// One whole copy is enough, whatever follows it
	ln_reset();
	ln_stream(a, sizeof a, 0, sizeof a);
	CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "one copy: told %u", ln.told);
	for (unsigned i = 0; i < 50; i++)
		ln_ldu(0, 0);
	CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "... and zeros after it: the name stays");

	// A copy with any one octet wrong (a character, or a check octet): no name from it. The next copy is right
	for (unsigned i = 2; i < P25_LSD_NAME_BYTES; i++) {
		for (unsigned v = 0; v < 3; v++) {
			memcpy(m, a, sizeof m);
			m[i] = i < 10 ? (uint8_t)"Z0 "[v] : (uint8_t)(m[i] ^ (0x01u << (3 * v)));
			if (m[i] == a[i])
				continue;
			ln_reset();
			ln_stream(m, sizeof m, 0, sizeof m);
			CHECK(ln.told == 0 && ln.name[0] == '\0', "octet %u wrong (%02X): told %u", i, m[i], ln.told);
			ln_stream(a, sizeof a, 0, sizeof a);
			CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "... then a right copy: \"%s\"", ln.name);
		}
	}
	// Two check octets swapped, the check octets of another name: no name
	memcpy(m, a, sizeof m);
	m[10] = a[11];
	m[11] = a[10];
	ln_reset();
	ln_stream(m, sizeof m, 0, 10 * sizeof m);
	m[10] = b[10];
	m[11] = b[11];
	ln_stream(m, sizeof m, 0, 10 * sizeof m);
	CHECK(ln.told == 0 && ln.name[0] == '\0', "wrong check octets, again and again: told %u", ln.told);

	// A character that is not printable ASCII, in any place, with check octets that are right for it: no name
	static const uint8_t unprintable[] = { 0x00, 0x02, 0x08, 0x1F, 0x7F, 0x80, 0xC1, 0xFF };
	for (unsigned i = 2; i < 10; i++) {
		for (unsigned j = 0; j < sizeof unprintable; j++) {
			memcpy(m, a, sizeof m);
			m[i] = unprintable[j];
			p25_lsd_name_check(m + 2, m + 10);
			ln_reset();
			ln_stream(m, sizeof m, 0, 10 * sizeof m);
			CHECK(ln.told == 0 && ln.name[0] == '\0', "character %u is %02X: told %u", i - 2, unprintable[j], ln.told);
		}
	}
	// The ends of the printable range are taken
	p25_lsd_name_message("~!AZaz09", m);
	ln_reset();
	ln_stream(m, sizeof m, 0, sizeof m);
	CHECK(ln.told == 1 && !strcmp(ln.name, "~!AZaz09"), "eight printable characters: \"%s\"", ln.name);
	// Only the spaces at the end are cut
	p25_lsd_name_message(" A B", m);
	ln_reset();
	ln_stream(m, sizeof m, 0, sizeof m);
	CHECK(ln.told == 1 && !strcmp(ln.name, " A B"), "spaces inside stay: \"%s\"", ln.name);
	// Other first octets are other messages
	memcpy(m, a, sizeof m);
	m[0] = 0x82;
	ln_reset();
	ln_stream(m, sizeof m, 0, 10 * sizeof m);
	m[0] = 0x02;
	m[1] = 0x06;
	ln_stream(m, sizeof m, 0, 10 * sizeof m);
	CHECK(ln.told == 0, "other marks: told %u", ln.told);

	// A radio with no name set sends eight spaces: no name. After a real one it does not take that away
	ln_reset();
	ln_stream(blank, sizeof blank, 0, 20 * sizeof blank);
	CHECK(ln.told == 0 && ln.name[0] == '\0', "a blank name: told %u", ln.told);
	ln_stream(a, sizeof a, 0, sizeof a);
	ln_stream(blank, sizeof blank, 0, 4 * sizeof blank);
	CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "a blank one after a name: told %u, \"%s\"", ln.told, ln.name);

	// The streams of radios that send no name: zeros, and the seven-octet message, which walks through every
	// alignment
	ln_reset();
	ln_stream(zeros, 2, 0, 2000);
	ln_stream(seven, 7, 0, 7 * 2 * 200);
	ln_stream(seven, 7, 1, 7 * 2 * 200);
	CHECK(ln.told == 0 && ln.name[0] == '\0', "zeros and the short message: told %u", ln.told);
	// ... and noise read as octets (a name would take 12 octets falling right, two of them the check)
	for (unsigned i = 0; i < 200000; i++)
		ln_ldu((uint8_t)rng(), (uint8_t)rng());
	CHECK(ln.told == 0 && ln.name[0] == '\0', "random octets: told %u", ln.told);
	// ... and messages of random printable characters with random check octets: about one in 65536 passes
	{
		unsigned told = 0, right = 0;

		for (unsigned i = 0; i < 20000; i++) {
			m[0] = 0x02;
			m[1] = 0x08;
			for (unsigned j = 2; j < 10; j++)
				m[j] = (uint8_t)(0x21 + rng() % 94);
			m[10] = (uint8_t)rng();
			m[11] = (uint8_t)rng();
			p25_lsd_name_check(m + 2, k);
			right += k[0] == m[10] && k[1] == m[11];
			ln_reset();
			ln_stream(m, sizeof m, 0, sizeof m);
			told += ln.told;
		}
		CHECK(told == right, "random messages: told %u, %u with right check octets", told, right);
	}

	// An LDU lost, at every place in the stream, and the receiver knows (p25_lsd_name_gap): the copy it broke is
	// dropped, and the name comes with the first whole copy after the gap
	for (unsigned at = 0; at < P25_LSD_NAME_BYTES; at++) {
		for (unsigned lost = 0; lost < 12; lost++) {
			unsigned after = at + 2 * (lost + 1);	// the stream's octet after the lost LDU
			unsigned need = ((P25_LSD_NAME_BYTES - after % P25_LSD_NAME_BYTES) % P25_LSD_NAME_BYTES + P25_LSD_NAME_BYTES + 1) / 2;
			unsigned before;

			ln_reset();
			ln_stream(a, sizeof a, at, 2 * lost);
			before = ln.told;	// (where a whole copy came before the loss)
			p25_lsd_name_gap(&ln.s);
			ln.ldus = 0;
			ln_stream(a, sizeof a, after, 2 * (need - 1));
			CHECK(ln.told == before, "entry %u, LDU %u lost: nothing until a whole copy after it", at, lost);
			ln_stream(a, sizeof a, after + 2 * (need - 1), 2);
			CHECK(!strcmp(ln.name, "N0CALL") && ln.told == 1, "entry %u, LDU %u lost: told %u, \"%s\"", at, lost, ln.told, ln.name);
		}
	}
	// ... and the receiver does not know (one LDU, or more, gone without a trace): octets that are not neighbors
	// are then read as if they were. Never a wrong name: the name is none or the right one at every step
	for (unsigned at = 0; at < P25_LSD_NAME_BYTES; at++) {
		for (unsigned lost = 0; lost < 14; lost++) {
			for (unsigned gone = 1; gone <= 7; gone++) {
				unsigned wrong = 0;

				ln_reset();
				ln_stream(a, sizeof a, at, 2 * lost);
				for (unsigned i = 0; i < 60; i += 2) {
					ln_stream(a, sizeof a, at + 2 * (lost + gone) + i, 2);
					if (ln.name[0] != '\0' && strcmp(ln.name, "N0CALL"))
						wrong++;
				}
				CHECK(wrong == 0 && ln.told == 1 && !strcmp(ln.name, "N0CALL"), "entry %u, %u LDUs gone at %u unseen: wrong %u told %u",
				      at, gone, lost, wrong, ln.told);
			}
		}
	}
	// A gap keeps a name already taken, and the same name after it is not told again
	ln_reset();
	ln_stream(a, sizeof a, 0, sizeof a);
	p25_lsd_name_gap(&ln.s);
	CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "a gap keeps the name");
	ln_stream(a, sizeof a, 0, 3 * sizeof a);
	CHECK(ln.told == 1, "the same name after a gap: told %u", ln.told);

	// The name changes: within a stream (never seen on the air, but nothing forbids it) the new one replaces the
	// old with its first whole copy
	ln_reset();
	ln_stream(a, sizeof a, 0, 3 * sizeof a);
	ln_stream(b, sizeof b, 0, sizeof b - 2);
	CHECK(ln.told == 1 && !strcmp(ln.name, "N0CALL"), "the other name, not whole: still \"%s\"", ln.name);
	ln_stream(b, sizeof b, sizeof b - 2, 2);
	CHECK(ln.told == 2 && !strcmp(ln.name, "UNIT 7"), "the other name whole: \"%s\"", ln.name);
	// ... and between calls: the call layer resets the collector and clears the name. Half a copy left over from
	// the call before is not the first half of a copy in the next
	ln_reset();
	ln_stream(a, sizeof a, 0, sizeof a + 6);
	CHECK(ln.told == 1, "the first call's name");
	p25_lsd_name_reset(&ln.s);
	ln.name[0] = '\0';
	ln.told = 0;
	ln_stream(b, sizeof b, 6, 6);
	CHECK(ln.told == 0 && ln.name[0] == '\0', "the next call starts with no name");
	ln_stream(b, sizeof b, 0, sizeof b);
	CHECK(ln.told == 1 && !strcmp(ln.name, "UNIT 7"), "the next call's name, from a copy of its own: \"%s\"", ln.name);
	// The same radio again in the next call: told again, since the call layer's name was cleared
	p25_lsd_name_reset(&ln.s);
	ln.name[0] = '\0';
	ln_stream(b, sizeof b, 0, sizeof b);
	CHECK(ln.told == 2 && !strcmp(ln.name, "UNIT 7"), "the same name in the call after: told %u", ln.told);
}
#endif

// ── The name through the call layer: LDUs made one by one and handed to it as the framer would ──
#define NAME_MSG	12	// octets of the name message (P25_LSD_NAME_BYTES, which a build without the switch has not)
static uint16_t lsd_bit[32];	// where low speed data bits are in an LDU (found, not assumed), the first word's first
static uint16_t lsd_spoil;	// which of the first twelve of them to flip for a word its code refuses
static void lsd_find(void)
{
	uint8_t u0[P25_UNIT_BYTES_MAX], u1[P25_UNIT_BYTES_MAX], back[2], n = 0;
	static const uint8_t lo[2] = { 0, 0 }, hi[2] = { 0xFF, 0xFF };

	p25_unit_begin(u0, P25_LDU_SYMS, 0x293, P25_DUID_LDU1, P25_SS_UNKNOWN);
	memcpy(u1, u0, sizeof u1);
	p25_ldu_lsd_put(u0, lo);
	p25_ldu_lsd_put(u1, hi);
	// (the code word of FF differs from that of 00 in its eight data bits and some of its eight check bits: both
	// words of the field are found by their data bits)
	for (uint16_t i = 0; i < P25_LDU_SYMS * 2 && n < 32; i++)
		if (p25_bits_get(u0, i, 1) != p25_bits_get(u1, i, 1))
			lsd_bit[n++] = i;
	CHECK(n >= 16, "low speed data bits found: %u", n);
	// A word four bits off can be one bit from another word (the code's distance is 5): look for a pattern that is
	// more than two bits from every word
	for (lsd_spoil = 1; lsd_spoil < 0x1000; lsd_spoil++) {
		memcpy(u1, u0, sizeof u1);
		for (uint8_t i = 0; i < 12; i++)
			if (lsd_spoil & (1u << i))
				p25_bits_put(u1, lsd_bit[i], 1, p25_bits_get(u1, lsd_bit[i], 1) ^ 1);
		if (p25_ldu_lsd_get(u1, back) < 0)
			break;
	}
	CHECK(lsd_spoil < 0x1000, "a pattern the low speed data code refuses");
}

#define NAME_CALL_ENC	0x01u	// the header and the encryption sync say AES-256, key 7
#define NAME_CALL_LATE	0x02u	// no header: the call is entered at its first LDU
static struct {
	p25_call_rx_t c;
	uint8_t k;		// LDUs of the call so far: even an LDU1 next, odd an LDU2
	unsigned what;
	uint16_t tg;
	uint32_t src;
} nc;

static void nc_unit(uint8_t duid, const uint8_t *unit, uint16_t nsyms)
{
	p25_rx_unit_t u = { .duid = duid, .nac = 0x293, .nsyms = nsyms, .air = unit, .rssi_dbm = -80 };

	nc.c.rx.unit(&u, nc.c.rx.ctx);
}

static void nc_begin(uint32_t src, uint16_t tg, unsigned what)
{
	uint8_t unit[P25_UNIT_BYTES_MAX];
	uint8_t hdr[P25_HDR_BYTES] = { 0 };

	nc.k = 0;
	nc.what = what;
	nc.src = src;
	nc.tg = tg;
	if (what & NAME_CALL_LATE)
		return;
	hdr[10] = (what & NAME_CALL_ENC) ? 0x84 : P25_ALGID_CLEAR;
	hdr[12] = (what & NAME_CALL_ENC) ? 7 : 0;
	hdr[13] = (uint8_t)(tg >> 8);
	hdr[14] = (uint8_t)tg;
	if (what & NAME_CALL_ENC)
		hdr[0] = 1;	// (a message indicator that is not all zeros)
	p25_unit_begin(unit, P25_HDU_SYMS, 0x293, P25_DUID_HDU, P25_SS_UNKNOWN);
	p25_hdu_put(unit, hdr);
	nc_unit(P25_DUID_HDU, unit, P25_HDU_SYMS);
}

// The call's next LDU with these low speed data octets. spoil: its low speed data arrive past what their code
// corrects. skip: the LDU is not received at all (the call's order moves on)
static void nc_ldu(uint8_t l0, uint8_t l1, bool spoil, bool skip)
{
	uint8_t unit[P25_UNIT_BYTES_MAX], lsd[2] = { l0, l1 }, back[2];
	bool ldu2 = (nc.k++ & 1u) != 0;

	if (skip)
		return;
	p25_unit_begin(unit, P25_LDU_SYMS, 0x293, ldu2 ? P25_DUID_LDU2 : P25_DUID_LDU1, P25_SS_UNKNOWN);
	for (uint8_t n = 0; n < P25_VOICE_FRAMES; n++)
		p25_ldu_voice_put(unit, n, silence);
	if (ldu2) {
		uint8_t es[P25_ES_BYTES] = { 0 };

		es[9] = (nc.what & NAME_CALL_ENC) ? 0x84 : P25_ALGID_CLEAR;
		es[11] = (nc.what & NAME_CALL_ENC) ? 7 : 0;
		es[0] = (nc.what & NAME_CALL_ENC) ? 1 : 0;
		p25_ldu_es_put(unit, es);
	} else {
		p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = nc.tg, .src = nc.src };
		uint8_t raw[P25_LC_BYTES];

		p25_lc_build(&lc, raw);
		if (nc.what & NAME_CALL_ENC)
			raw[2] |= P25_SERVICE_ENCRYPTED;
		p25_ldu_lc_put(unit, raw);
	}
	p25_ldu_lsd_put(unit, lsd);
	if (spoil) {
		// Bits of the first word wrong, more than its code corrects (the code is linear: the pattern found on
		// the word of zeros does for every word)
		for (uint8_t i = 0; i < 12; i++)
			if (lsd_spoil & (1u << i))
				p25_bits_put(unit, lsd_bit[i], 1, p25_bits_get(unit, lsd_bit[i], 1) ^ 1);
		CHECK(p25_ldu_lsd_get(unit, back) < 0, "spoiled low speed data are refused");
	} else {
		CHECK(p25_ldu_lsd_get(unit, back) == 0 && back[0] == l0 && back[1] == l1, "low speed data in the LDU");
	}
	nc_unit(ldu2 ? P25_DUID_LDU2 : P25_DUID_LDU1, unit, P25_LDU_SYMS);
}

// n LDUs of a stream that repeats msg, from its octet at
static void nc_stream(const uint8_t *msg, unsigned len, unsigned at, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		nc_ldu(msg[(at + 2 * i) % len], msg[(at + 2 * i + 1) % len], false, false);
}

static void nc_end(void)
{
	uint8_t unit[P25_UNIT_BYTES_MAX];

	p25_unit_begin(unit, P25_TDU_SYMS, 0x293, P25_DUID_TDU, P25_SS_UNKNOWN);
	nc_unit(P25_DUID_TDU, unit, P25_TDU_SYMS);
}

#if CONFIG_P25_ALIAS
#define ALIAS_IS(s)	(!strcmp(cs.call.alias, s))
#define ALIAS_UPDATES	1u	// the updates a name makes
#else
#define ALIAS_IS(s)	true
#define ALIAS_UPDATES	0u
#endif

// A radio that sends its name repeats a 12-octet message in the low speed data (p25.md 4.1). The call is what it was
// without: its fields and every voice frame. With CONFIG_P25_ALIAS the name is a field of the call, told once, one
// whole copy in; without, nothing of the stream is looked at
static void testCallAlias(void)
{
	static const uint8_t a[NAME_MSG] = { 0x02, 0x08, 'N', '0', 'C', 'A', 'L', 'L', ' ', ' ', 0x63, 0xB7 };
	static const uint8_t b[NAME_MSG] = { 0x02, 0x08, 'U', 'N', 'I', 'T', ' ', '7', ' ', ' ', 0x34, 0x40 };
	static const uint8_t zeros[2] = { 0, 0 }, seven[7] = { 0x82, 0x88, 0xF1, 0x70, 0xAA, 0xAA, 0xAA };

	lsd_find();
	// A call from its header: the message starts in the first LDU1. Nothing after five LDUs, the name with the
	// sixth, no further update for the copies after
	memset(&cs, 0, sizeof cs);
	p25_call_rx_init(&nc.c, 0x293, &cs_sink, &nc.c);
	nc_begin(7654321, 4321, 0);
	nc_stream(a, sizeof a, 0, 5);
	CHECK(cs.starts == 1 && cs.updates == 1 && cs.call.have_lc && ALIAS_IS(""), "five LDUs: updates %u", cs.updates);
	nc_stream(a, sizeof a, 10, 1);
	CHECK(cs.updates == 1 + ALIAS_UPDATES && ALIAS_IS("N0CALL"), "the sixth LDU: updates %u", cs.updates);
	nc_stream(a, sizeof a, 12, 24);
	nc_end();
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.updates == 1 + ALIAS_UPDATES && ALIAS_IS("N0CALL"), "the call: updates %u", cs.updates);
	CHECK(cs.call.lc.src == 7654321 && cs.call.lc.tgid == 4321 && cs.call.algid == P25_ALGID_CLEAR && nc.c.stats.voice == 30 * 9 &&
	      nc.c.stats.lc_fail == 0 && nc.c.stats.es_fail == 0, "its fields and voice: %u frames", (unsigned)nc.c.stats.voice);

	// The next call has no name until its own stream gave one; this one's stream is zeros and it never does
	memset(&cs, 0, sizeof cs);
	nc_begin(7654322, 4321, 0);
	CHECK(cs.starts == 1 && ALIAS_IS(""), "the next call starts without a name");
	nc_stream(zeros, 2, 0, 30);
	nc_end();
	CHECK(cs.updates == 1 && cs.call.lc.src == 7654322 && ALIAS_IS(""), "a call with zeros: updates %u", cs.updates);
	// ... nor does the seven-octet message make one
	memset(&cs, 0, sizeof cs);
	nc_begin(7654322, 4321, 0);
	nc_stream(seven, 7, 0, 70);
	nc_end();
	CHECK(cs.updates == 1 && ALIAS_IS(""), "a call with the short message: updates %u", cs.updates);

	// A late entry in the middle of a copy, at an LDU2 (so the name may come before the link control that says
	// whose it is, or with it): the first whole copy starts 5 LDUs in and is whole after 11
	memset(&cs, 0, sizeof cs);
	nc_begin(7654323, 4321, NAME_CALL_LATE);
	nc.k = 1;
	nc_stream(b, sizeof b, 2, 10);
	CHECK(cs.starts == 1 && cs.call.late && cs.call.have_lc && ALIAS_IS(""), "late: ten LDUs");
	nc_stream(b, sizeof b, 2 + 20, 1);
	CHECK(ALIAS_IS("UNIT 7") && cs.call.lc.src == 7654323, "late: the name with the eleventh");
	nc_end();

	// An encrypted call without its key: no voice is handed on, and the name is read all the same (the low speed
	// data are in the clear)
	memset(&cs, 0, sizeof cs);
	nc_begin(7654324, 4321, NAME_CALL_ENC);
	nc_stream(a, sizeof a, 0, 14);
	nc_end();
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.call.algid == 0x84 && cs.call.kid == 7 && !cs.call.decrypt && cs.nvoice == 0,
	      "encrypted: algorithm %02X, %u voice frames", cs.call.algid, cs.nvoice);
	CHECK(ALIAS_IS("N0CALL") && cs.call.lc.src == 7654324, "encrypted: the name");

	// An LDU lost in the middle of the first copy (the fourth: an LDU2, so two LDU1 come in a row): the copy it
	// broke does not count. The next whole copy: LDUs 7 to 12
	memset(&cs, 0, sizeof cs);
	nc_begin(7654325, 4321, 0);
	for (unsigned i = 0; i < 11; i++)
		nc_ldu(a[(2 * i) % 12], a[(2 * i + 1) % 12], false, i == 3);
	CHECK(ALIAS_IS(""), "an LDU lost: no name from the copy it broke");
	nc_ldu(a[10], a[11], false, false);
	CHECK(ALIAS_IS("N0CALL") && cs.updates == 1 + ALIAS_UPDATES, "an LDU lost: the name with the next whole copy");
	nc_end();
	// Low speed data that failed their code (the fourth LDU's): not used, and what was collected is dropped
	memset(&cs, 0, sizeof cs);
	nc_begin(7654325, 4321, 0);
	for (unsigned i = 0; i < 11; i++)
		nc_ldu(a[(2 * i) % 12], a[(2 * i + 1) % 12], i == 3, false);
	CHECK(ALIAS_IS(""), "spoiled octets: no name from the copy around them");
	nc_ldu(a[10], a[11], false, false);
	CHECK(ALIAS_IS("N0CALL"), "spoiled octets: the name with the next whole copy");
	// The radio's name changes between calls: the next call brings the new one, and starts without the old
	nc_end();
	memset(&cs, 0, sizeof cs);
	nc_begin(7654325, 4321, 0);
	CHECK(ALIAS_IS(""), "the name does not carry over");
	nc_stream(b, sizeof b, 0, 12);
	nc_end();
	CHECK(ALIAS_IS("UNIT 7"), "the new name");
	// A header on top of a call whose terminator was missed starts a call too: no name left over
	nc_begin(7654326, 4321, 0);
	nc_stream(a, sizeof a, 0, 12);
	CHECK(ALIAS_IS("N0CALL"), "a call's name");
	memset(&cs, 0, sizeof cs);
	nc_begin(7654327, 4321, 0);
	nc_stream(a, sizeof a, 0, 5);
	CHECK(cs.starts == 1 && cs.call.lc.src == 7654327 && ALIAS_IS(""), "a header without a terminator before it: no name yet");
	nc_end();
}


#if CONFIG_P25_ALIAS
// ── Our name in what we send (p25_call_tx_name, p25.md 4.1): a transmission of nframes voice frames, the low speed
// data of each LDU recorded in the order sent; to_air: its symbols onto air[] as well ──
#define TXN_LDUS	40
static struct {
	uint8_t n;			// LDUs sent
	uint8_t duid[TXN_LDUS];
	uint8_t lsd[TXN_LDUS][2];
	uint8_t units;			// units of any kind
} txn;

static void tx_named(p25_call_tx_t *t, const char *name, bool enc, unsigned nframes, bool to_air)
{
	const p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = 4321, .src = 7654321 };
	unsigned given = 0;
	uint16_t first, n;

	if (enc) {
#if CONFIG_AIR_AES
		static const uint8_t key[32] = { 1, 2, 3 }, mi[P25_MI_CIPHER_BYTES] = { 9, 8, 7, 6, 5, 4, 3, 2 };

		p25_call_tx_begin_enc(t, 0x293, &lc, P25_SS_UNKNOWN, key, 7, P25_ALGID_AES256, mi);
#endif
	} else {
		p25_call_tx_begin(t, 0x293, &lc, P25_SS_UNKNOWN);
	}
	p25_call_tx_name(t, name);
	memset(&txn, 0, sizeof txn);
	for (uint32_t guard = 0; guard < 400000 && !p25_call_tx_done(t); guard++) {
		n = p25_call_tx_ready(t, &first);
		if (n) {
			if (first == 0) {
				uint16_t nac;
				uint8_t duid = 0xFF;

				txn.units++;
				if (p25_nid_get(t->unit, &nac, &duid) >= 0 && (duid == P25_DUID_LDU1 || duid == P25_DUID_LDU2) &&
				    txn.n < TXN_LDUS) {
					txn.duid[txn.n] = duid;
					CHECK(p25_ldu_lsd_get(t->unit, txn.lsd[txn.n]) == 0, "our low speed data decode");
					txn.n++;
				}
			}
			if (to_air)
				for (uint16_t i = 0; i < n && air_n < AIR_MAX; i++)
					air[air_n++] = air_sym_get(t->unit, (uint16_t)(first + i));
			p25_call_tx_sent(t, n);
		} else if (given < nframes) {
			p25_call_tx_voice(t, silence);
			given++;
		} else {
			p25_call_tx_end(t, silence);
		}
	}
	CHECK(p25_call_tx_done(t), "the transmission ended");
}

static void testCallTxName(void)
{
	static p25_call_tx_t t;
	static uint8_t fbuf[P25_UNIT_BYTES_MAX];
	uint8_t msg[P25_LSD_NAME_BYTES];
	p25_call_rx_t c;
	air_framer_t fr;
	unsigned wrong = 0;

	// The name message from the first LDU1 after the header, two octets to an LDU, copy after copy for the whole
	// transmission (35 LDUs: almost six copies)
	p25_lsd_name_message("N0CALL", msg);
	CHECK(msg[10] == 0x63 && msg[11] == 0xB7, "the message's check octets");
	tx_named(&t, "N0CALL", false, 35 * P25_VOICE_FRAMES, false);
	CHECK(txn.n == 35 && txn.units == 37 && txn.duid[0] == P25_DUID_LDU1, "35 LDUs after the header: %u, %u units", txn.n,
	      txn.units);
	for (unsigned i = 0; i < txn.n; i++) {
		if (txn.duid[i] != (i & 1 ? P25_DUID_LDU2 : P25_DUID_LDU1) || txn.lsd[i][0] != msg[(2 * i) % 12] ||
		    txn.lsd[i][1] != msg[(2 * i + 1) % 12])
			wrong++;
	}
	CHECK(wrong == 0, "the octets of each LDU: %u wrong", wrong);
	CHECK(txn.lsd[0][0] == 0x02 && txn.lsd[0][1] == 0x08 && txn.lsd[6][0] == 0x02 && txn.lsd[5][0] == 0x63 &&
	      txn.lsd[5][1] == 0xB7, "02 08 in LDUs 1 and 7, the check octets in LDU 6");
	// The next transmission starts again at octet 0, also after one that ended inside a copy
	tx_named(&t, "N0CALL", false, 4 * P25_VOICE_FRAMES, false);
	tx_named(&t, "UNIT 7", false, 8 * P25_VOICE_FRAMES, false);
	p25_lsd_name_message("UNIT 7", msg);
	CHECK(txn.n == 8 && txn.lsd[0][0] == 0x02 && txn.lsd[0][1] == 0x08 && txn.lsd[2][0] == 'I' && txn.lsd[5][0] == 0x34 &&
	      txn.lsd[5][1] == 0x40 && txn.lsd[6][0] == 0x02, "the next transmission: from the start of its own name");
	// A name cut at eight characters, and characters outside 0x20-0x7E sent as '?'
	tx_named(&t, "Q0\x01LONGERNAME", false, 6 * P25_VOICE_FRAMES, false);
	p25_lsd_name_message("Q0?LONGE", msg);
	wrong = 0;
	for (unsigned i = 0; i < txn.n; i++)
		wrong += txn.lsd[i][0] != msg[(2 * i) % 12] || txn.lsd[i][1] != msg[(2 * i + 1) % 12];
	CHECK(txn.n == 6 && wrong == 0 && txn.lsd[2][0] == '?', "a long name with a control character: %u wrong", wrong);

	// No name, and an encrypted call: 00 00 in every LDU, as before
	tx_named(&t, "", false, 14 * P25_VOICE_FRAMES, false);
	wrong = 0;
	for (unsigned i = 0; i < txn.n; i++)
		wrong += txn.lsd[i][0] != 0 || txn.lsd[i][1] != 0;
	CHECK(txn.n == 14 && wrong == 0, "no name: 00 00 (%u wrong)", wrong);
#if CONFIG_AIR_AES
	tx_named(&t, "N0CALL", true, 14 * P25_VOICE_FRAMES, false);
	wrong = 0;
	for (unsigned i = 0; i < txn.n; i++)
		wrong += txn.lsd[i][0] != 0 || txn.lsd[i][1] != 0;
	CHECK(txn.n == 14 && wrong == 0, "encrypted: 00 00 (%u wrong)", wrong);
#endif
	// ... nor does a name given to a transmission begun before carry into the next one
	tx_named(&t, "N0CALL", false, 2 * P25_VOICE_FRAMES, false);
	p25_call_tx_begin(&t, 0x293, &(p25_lc_t){ .lcf = P25_LCF_GROUP, .tgid = 1, .src = 2 }, P25_SS_UNKNOWN);
	CHECK(t.lsd_msg[0] == 0, "a new transmission has no name until given one");

	// Round trip: what we send, through the framer and another radio's call layer, gives our name, from the
	// first whole copy (six LDUs: 1.08 s), once
	air_n = 0;
	air_noise(100);
	tx_named(&t, "Q0TEST", false, 7 * P25_VOICE_FRAMES, true);
	air_noise(100);
	CHECK(air_n < AIR_MAX, "the call fits the air buffer: %u symbols", air_n);
	memset(&cs, 0, sizeof cs);
	p25_call_rx_init(&c, 0x293, &cs_sink, &c);
	air_framer_init(&fr, &p25_air_mode, &c.rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	run(&fr, 100, 0, 0);
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.updates == 2 && !strcmp(cs.call.alias, "Q0TEST") && cs.call.lc.src == 7654321,
	      "heard: \"%s\", %u updates", cs.call.alias, cs.updates);
	// ... six LDUs are just one copy, five are none
	air_n = 0;
	air_noise(100);
	tx_named(&t, "Q0TEST", false, 5 * P25_VOICE_FRAMES, true);
	air_noise(100);
	memset(&cs, 0, sizeof cs);
	p25_call_rx_init(&c, 0x293, &cs_sink, &c);
	air_framer_init(&fr, &p25_air_mode, &c.rx, fbuf, NULL, P25_UNIT_SYMS_MAX);
	run(&fr, 100, 0, 0);
	CHECK(cs.starts == 1 && cs.ends == 1 && cs.call.alias[0] == '\0', "five LDUs: no name");
}
#endif

int main(void)
{
	testNid();
	testStatus();
	testFields();
	testLc();
	testVoice();
	testCall();
	testCallLayer();
#if CONFIG_P25_ALIAS
	testLsdName();
#endif
	testCallAlias();
#if CONFIG_P25_ALIAS
	testCallTxName();
#endif
	printf("p25Test: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
