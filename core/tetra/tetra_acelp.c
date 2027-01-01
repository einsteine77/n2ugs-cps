// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 by arancormonk <180709949+arancormonk@users.noreply.github.com> (mbelib-neo, GPL-2.0-or-later)
// Copyright (c) 2026 M17Forge contributors
// TETRA speech decoder (tetra_acelp.h): mbelib-neo's, which decodes ETSI's conformance streams bit for bit, made smaller
// and with 32-bit arithmetic where it can't overflow. Qn: n fractional bits. Equations and clauses: EN 300 395-2's
#include <string.h>
#include "tetra_acelp.h"

#define M		10		// linear prediction order
#define SUB		60		// samples a subframe, four a frame
#define PIT_MIN		20
#define PIT_MAX		143

// round(32767 * log2(1 + i / 32))
static const int16_t log2_tab[33] = {
	0, 1455, 2866, 4236, 5568, 6863, 8124, 9352, 10549, 11716, 12855, 13967,
	15054, 16117, 17156, 18172, 19167, 20142, 21097, 22033, 22951, 23852, 24735, 25603,
	26455, 27291, 28113, 28922, 29716, 30497, 31266, 32023, 32767,
};
// round(16384 * 2^(i / 32)), the last one limited to 32767
static const int16_t pow2_tab[33] = {
	16384, 16743, 17109, 17484, 17867, 18258, 18658, 19066, 19484, 19911, 20347, 20792,
	21247, 21713, 22188, 22674, 23170, 23678, 24196, 24726, 25268, 25821, 26386, 26964,
	27554, 28158, 28774, 29405, 30048, 30706, 31379, 32066, 32767,
};
// A third of a sample later: a Hamming-windowed sinc over 16 samples a side, Q15. Earlier is the same backwards
static const int16_t interp_p13[32] = {
	-47, 59, -84, 125, -183, 263, -366, 500, -672, 893, -1185, 1587,
	-2182, 3179, -5287, 13496, 27072, -6669, 3688, -2452, 1758, -1304, 981, -739,
	553, -407, 294, -207, 142, -96, 66, -49,
};
// 0.75^i and 0.85^i from i = 1, Q15, each rounded from the one before
static const int16_t gamma1[10] = {
	24576, 18432, 13824, 10368, 7776, 5832, 4374, 3281, 2461, 1846,
};
static const int16_t gamma2[10] = {
	27853, 23675, 20124, 17106, 14540, 12359, 10505, 8929, 7590, 6452,
};

// ---- Saturating arithmetic ----

static int32_t sat16(int32_t x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }

static int32_t sat32(int64_t x)
{
	return x > INT32_MAX ? INT32_MAX : x < INT32_MIN ? INT32_MIN : (int32_t)x;
}

static int norm32(int32_t x)		// left shifts that normalize x > 0
{
	return x > 0 ? __builtin_clz((unsigned)x) - 1 : 0;
}

// ---- The frame's parameters ----

typedef struct {
	const uint8_t *p;
	unsigned at;
} bits_t;

static unsigned take(bits_t *b, unsigned n)
{
	unsigned v = 0;

	for (; n--; b->at++)
		v = (v << 1) | ((b->p[b->at >> 3] >> (7u - (b->at & 7u))) & 1u);
	return v;
}

// ---- Line spectral pairs to the synthesis filter ----

static void widen(int16_t *lsp, int gap)		// a split's two sides, pushed apart to gap
{
	int32_t d = lsp[0] - lsp[1];

	if (d < gap) {
		int32_t t = (gap - d) >> 1;

		lsp[0] = (int16_t)sat16(lsp[0] + t);
		lsp[1] = (int16_t)sat16(lsp[1] - t);
	}
}

// False: they don't make a stable filter, the last ones are used again
static bool lsp_decode(const tetra_tables_t *t, const unsigned index[3], int16_t lsp[M])
{
	memcpy(&lsp[0], t->lsp1[index[0]], sizeof t->lsp1[0]);
	memcpy(&lsp[3], t->lsp2[index[1]], sizeof t->lsp2[0]);
	memcpy(&lsp[6], t->lsp3[index[2]], sizeof t->lsp3[0]);
	widen(&lsp[2], 916);
	widen(&lsp[5], 1244);
	for (int i = 0; i + 1 < M; i++)
		if (lsp[i] <= lsp[i + 1])
			return false;
	return true;
}

// 2 * f * q of a Q24 coefficient and a Q15 cosine: the double-precision product whose low half's top bit is kept whole
static int32_t lsp_mpy(int32_t f, int16_t q)
{
	int32_t hi = f >> 16, lo = (f >> 1) & 0x7FFF;

	return sat32((int64_t)hi * q * 2 + (lo >> 14) * q + 2 * (((lo & 0x3FFF) * q) >> 15));
}

// The sum or difference polynomial of five pairs (every other one), Q24
static void polynomial(const int16_t *lsp, int32_t f[6])
{
	f[0] = 1 << 24;
	f[1] = -lsp[0] * 1024;
	for (int i = 2; i <= 5; i++) {
		int16_t q = lsp[2 * (i - 1)];

		f[i] = f[i - 2];
		for (int j = i; j > 1; j--)
			f[j] = sat32((int64_t)sat32((int64_t)f[j] + f[j - 2]) - sat32(2 * (int64_t)lsp_mpy(f[j - 1], q)));
		f[1] = sat32((int64_t)f[1] - q * 1024);
	}
}

static void lsp_to_lpc(const int16_t lsp[M], int16_t a[M + 1])		// Q12
{
	int32_t f1[6], f2[6];

	polynomial(&lsp[0], f1);
	polynomial(&lsp[1], f2);
	a[0] = 4096;
	for (int i = 5; i > 0; i--) {
		int32_t s = sat32((int64_t)f1[i] + f1[i - 1]), d = sat32((int64_t)f2[i] - f2[i - 1]);

		a[i] = (int16_t)(((int64_t)sat32((int64_t)s + d) + 4096) >> 13);
		a[M + 1 - i] = (int16_t)(((int64_t)sat32((int64_t)s - d) + 4096) >> 13);
	}
}

// 1 / A(z) over a subframe; buf: the filter's memory in the first M, the output after it
static void synthesis(const int16_t a[M + 1], const int16_t x[SUB], int16_t buf[M + SUB])
{
	int32_t sum = 4096;

	for (int i = 1; i <= M; i++)
		sum += a[i] < 0 ? -a[i] : a[i];
	for (int n = 0; n < SUB; n++) {
		int16_t *y = &buf[M + n];

		if (sum <= 65535) {			// no input can overflow 32 bits
			int32_t acc = x[n] * 4096;

			for (int i = 1; i <= M; i++)
				acc -= a[i] * y[-i];
			// acc + 2048 may be one step past the top: before the shift, so is the saturation
			*y = (int16_t)(acc > INT32_MAX - 2048 ? 32767 : sat16((acc + 2048) >> 12));
		} else {
			int32_t acc = x[n] * 4096;

			for (int i = 1; i <= M; i++)
				acc = sat32((int64_t)acc - a[i] * y[-i]);
			*y = (int16_t)(sat32((int64_t)sat32((int64_t)acc * 16) + 0x8000) >> 16);
		}
	}
}

static int32_t energy(const int16_t *x, int32_t init)
{
	uint64_t sum = (uint32_t)init;

	for (int n = 0; n < SUB; n++)
		sum += (uint32_t)(x[n] * x[n]);
	return sum > INT32_MAX ? INT32_MAX : (int32_t)sum;
}

// ---- The excitation ----

// The adaptive codebook: the past excitation t0 and frac thirds of a sample ago, over exc[0..59]
static void adaptive(int16_t *exc, int t0, int frac)
{
	const int16_t *tap = frac > 0 ? interp_p13 : interp_p13 + 31;
	int step = frac > 0 ? 1 : -1;

	for (int n = 0; n < SUB; n++) {
		const int16_t *x = &exc[n - t0], *c = tap;
		int32_t acc = 0;

		if (!frac) {
			exc[n] = x[0];
			continue;
		}
		x -= frac > 0 ? 16 : 15;
		for (int k = 0; k < 18; k++, c += step)		// these can't overflow: their sizes add up to 65535 at most
			acc += x[k] * *c;
		for (int k = 18; k < 32; k++, c += step) {
			int32_t p = x[k] * *c;

			if (__builtin_add_overflow(acc, p, &acc))
				acc = p > 0 ? INT32_MAX : INT32_MIN;
		}
		exc[n] = (int16_t)(sat32((int64_t)sat32(2 * (int64_t)acc) + 0x8000) >> 16);
	}
}

// The algebraic codebook: four pulses through F(z) = A(z/0.75) / A(z/0.85), sharpened at a short lag
static void innovation(const int16_t a[M + 1], int t0, const tetra_sub_t *s, int16_t code[SUB], int16_t buf[M + SUB])
{
	const int pos[4] = { 2 * s->pulse1 + s->shift, 2 + 8 * s->pulse2 + s->shift, 4 + 8 * s->pulse3 + s->shift,
			     6 + 8 * s->pulse4 + s->shift };
	int16_t den[M + 1], *f = &buf[M];

	memset(code, 0, SUB * sizeof *code);
	code[0] = den[0] = a[0];
	for (int i = 1; i <= M; i++) {
		code[i] = (int16_t)sat16((a[i] * gamma1[i - 1] + 0x4000) >> 15);
		den[i] = (int16_t)sat16((a[i] * gamma2[i - 1] + 0x4000) >> 15);
	}
	memset(buf, 0, M * sizeof *buf);
	synthesis(den, code, buf);
	for (int n = t0; n < SUB; n++)
		f[n] = (int16_t)sat16(f[n] + ((f[n - t0] * 26216) >> 15));		// 0.8
	for (int n = 0; n < SUB; n++) {
		// 1.4142, -1, 1, -1 in Q14. A pulse past the subframe is none. Only the low 16 bits are kept, so wrapping is right
		uint32_t acc = n >= pos[0] ? (uint32_t)(f[n - pos[0]] * 23168) : 0;

		if (n >= pos[1])
			acc -= (uint32_t)f[n - pos[1]] << 14;
		if (n >= pos[2])
			acc += (uint32_t)f[n - pos[2]] << 14;
		if (n >= pos[3])
			acc -= (uint32_t)f[n - pos[3]] << 14;
		if (s->sign)
			acc = 0u - acc;
		code[n] = (int16_t)(uint16_t)(acc >> 14);
	}
}

// ---- The gains (4.2.2.6) ----

static int32_t log2_q15(int32_t x)
{
	int n, i;

	if (x <= 0)
		return 0;
	n = norm32(x);
	x <<= n;
	i = (x >> 25) & 31;
	return (30 - n) * 32768 + (int32_t)((log2_tab[i] * 65536 + (log2_tab[i + 1] - log2_tab[i]) * 2 * ((x >> 10) & 0x7FFF)) >> 16);
}

// 2^(z / 512) in Q0 as the gain in Q12, z = energy - the energy product's log2 (Q15), with the Q formats' offset
static int32_t gain(int32_t energy_q8, int32_t log_q15)
{
	int32_t z = energy_q8 + 4434 - (log_q15 >> 7), e = z >> 9, f = (z & 511) << 6;
	int32_t x = pow2_tab[f >> 10] * 65536 + (pow2_tab[(f >> 10) + 1] - pow2_tab[f >> 10]) * 2 * ((f & 0x3FF) << 5);
	int n = 30 - e;

	return n > 31 ? 0 : n <= 0 ? sat32((int64_t)x << (n < -31 ? 31 : -n)) : (int32_t)(((int64_t)x + (1ll << (n - 1))) >> n);
}

static int32_t predicted(int32_t own, int32_t other, int32_t error)
{
	int32_t e = ((2 * own + other) >> 2) - 768;

	return (e > 0 ? e : 0) + error;
}

static void energies(tetra_acelp_t *m, unsigned index, bool bad)
{
	int32_t ep = m->energy_p, ec = m->energy_c;

	if (bad) {			// half a step down, not below none
		ep = ep > 128 ? ep - 128 : 0;
		ec = ec > 128 ? ec - 128 : 0;
	} else {
		ep = predicted(m->energy_p, m->energy_c, m->tab->gain[index][0]);
		ec = predicted(m->energy_c, m->energy_p, m->tab->gain[index][1]);
	}
	m->energy_p = (int16_t)(ep < 6912 ? sat16(ep) : 6912);
	m->energy_c = (int16_t)(ec < 6400 ? sat16(ec) : 6400);
}

// ---- A subframe, a frame ----

static void subframe(tetra_acelp_t *m, const int16_t a[M + 1], const tetra_sub_t *s, int t0, int frac, bool bad,
		     int16_t pcm[SUB])
{
	int16_t *exc = &m->exc[TETRA_EXC_HIST], buf[M + SUB], code[SUB];
	int32_t pg, ev, gp, gc;
	int16_t mpg;
	int npg, nv;

	adaptive(exc, t0, frac);
	innovation(a, t0, s, code, buf);
	energies(m, s->gain, bad);

	// The synthesis filter's own gain: the energy of its answer to one pulse
	memset(buf, 0, M * sizeof *buf);
	memset(pcm, 0, SUB * sizeof *pcm);
	pcm[0] = 1024;
	synthesis(a, pcm, buf);
	pg = energy(&buf[M], 0);
	npg = norm32(pg);
	mpg = (int16_t)((pg << npg) >> 16);
	ev = energy(exc, 1);
	nv = norm32(ev);
	gp = gain(m->energy_p, log2_q15((int16_t)((ev << nv) >> 16) * mpg) - (nv + npg) * 32768);
	if (gp > 4915)
		gp = 4915;		// 1.2
	gc = (int16_t)(uint16_t)gain(m->energy_c, log2_q15((int16_t)(energy(code, 0) >> 16) * mpg) - npg * 32768);

	for (int n = 0; n < SUB; n++)
		exc[n] = (int16_t)(uint16_t)((exc[n] * gp + code[n] * gc + 2048) >> 12);
	memcpy(buf, m->syn_mem, sizeof m->syn_mem);
	synthesis(a, exc, buf);
	memcpy(m->syn_mem, &buf[SUB], sizeof m->syn_mem);
	for (int n = 0; n < SUB; n++)
		pcm[n] = (int16_t)sat16(2 * buf[M + n]);
	memmove(m->exc, &m->exc[SUB], TETRA_EXC_HIST * sizeof m->exc[0]);
}

// t1: the first subframe's lag, which the others are told from
static int pitch(int k, int index, int t1, int *frac)
{
	int tmin, i;

	*frac = 0;
	if (k == 0) {
		int t0 = (index + 2) / 3 + 19;

		if (index >= 197)
			return index - 112;
		*frac = index - 3 * t0 + 58;
		return t0;
	}
	tmin = t1 - 5 < PIT_MIN ? PIT_MIN : t1 - 5 > PIT_MAX - 9 ? PIT_MAX - 9 : t1 - 5;
	i = (index + 2) / 3 - 1;
	*frac = index - 2 - 3 * i;
	return tmin + i;
}

void tetra_acelp_decode(tetra_acelp_t *m, const uint8_t *frame, bool bad, int16_t pcm[TETRA_PCM_SAMPLES])
{
	int16_t lsp[M], a[M + 1];
	int t1 = 0;

	if (bad && !m->good_seen) {		// nothing to carry on. What the reference decoder does to its state, too
		m->lsp_old[0] = 0;
		memset(pcm, 0, TETRA_PCM_SAMPLES * sizeof *pcm);
		return;
	}
	if (!bad) {
		bits_t b = { frame, 0 };
		unsigned index[3];

		index[0] = take(&b, 8);
		index[1] = take(&b, 9);
		index[2] = take(&b, 9);
		for (int k = 0; k < 4; k++) {
			tetra_sub_t *s = &m->last[k];

			s->pitch = (uint8_t)take(&b, k ? 5 : 8);
			s->pulse4 = (uint8_t)take(&b, 3);
			s->pulse3 = (uint8_t)take(&b, 3);
			s->pulse2 = (uint8_t)take(&b, 3);
			s->pulse1 = (uint8_t)take(&b, 5);
			s->sign = (uint8_t)take(&b, 1);
			s->shift = (uint8_t)take(&b, 1);
			s->gain = (uint8_t)take(&b, 6);
		}
		bad = false;
		if (!lsp_decode(m->tab, index, lsp))
			memcpy(lsp, m->lsp_old, sizeof lsp);
		m->good_seen = true;
	} else {
		memcpy(lsp, m->lsp_old, sizeof lsp);
	}
	for (int k = 0; k < 4; k++) {
		int16_t mix[M];
		int t0 = m->last_pitch, frac = 0;

		for (int i = 0; i < M; i++)		// from the last frame's to this one's, a quarter a subframe
			mix[i] = (int16_t)((m->lsp_old[i] * (3 - k) + lsp[i] * (k + 1)) >> 2);
		if (!bad) {
			t0 = pitch(k, m->last[k].pitch, t1, &frac);
			if (k == 0)
				t1 = t0;
		}
		lsp_to_lpc(mix, a);
		subframe(m, a, &m->last[k], t0, frac, bad, &pcm[k * SUB]);
		if (!bad && k == 3)
			m->last_pitch = (uint8_t)t0;
	}
	memcpy(m->lsp_old, lsp, sizeof lsp);
}

void tetra_acelp_reset(tetra_acelp_t *m, const tetra_tables_t *t)
{
	static const int16_t first[M] = { 30000, 26000, 21000, 15000, 8000, 0, -8000, -15000, -21000, -26000 };

	memset(m, 0, sizeof *m);
	m->tab = t;
	m->last_pitch = PIT_MIN;
	memcpy(m->lsp_old, first, sizeof first);
}

bool tetra_tables_ok(const tetra_tables_t *t)
{
	const uint8_t *p = (const uint8_t *)t->lsp1;
	uint32_t n = sizeof *t - 16, c = ~0u;

	if (t->magic != TETRA_TABLES_MAGIC || t->version != TETRA_TABLES_VERSION || t->len != n)
		return false;
	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c == t->crc;
}
