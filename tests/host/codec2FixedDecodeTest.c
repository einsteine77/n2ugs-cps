// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The fixed-point Codec 2 3200 decoder (core/codec2/codec2_fixed_3200.c, the one the radio runs) against the
// vendored floating-point reference (codec2_decode_3200): the same frames through both come out at the same level and
// envelope, and voiced speech matches sample for sample while the two decoders' random phase sequences are still in
// step; random bit streams stay in range.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec2/codec2.h"

void codec2_decode_3200(struct CODEC2 *c2, short speech[], const unsigned char *bits);	// the reference (codec2.c)
extern int codec2_float_setup;	// codec2.c: build the float set-up the reference needs

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char arena[3][1 << 16];
static size_t used[3], which;
void *codec2_malloc(size_t n) { void *p = arena[which] + used[which]; used[which] += (n + 15) & ~(size_t)15; return used[which] <= sizeof arena[0] ? p : NULL; }
void *codec2_calloc(size_t a, size_t b) { void *p = codec2_malloc(a * b); if (p) memset(p, 0, a * b); return p; }
void codec2_free(void *p) { (void)p; }

static struct CODEC2 *make(size_t slot)
{
	which = slot;
	codec2_float_setup = 1;
	return codec2_create(CODEC2_MODE_3200);
}

#define NF 400		// 8 s
static short in[NF * 160], fx[NF * 160], fl[NF * 160];
static unsigned char bits[NF][8];

// A test talker: 0.5 s segments of voiced speech (a gliding pitch under two moving formants, a slow level change),
// unvoiced noise every fourth, a quiet one every fifth
static double talker(int n)
{
	static double ph;
	double t = n / 8000.0, v = 0;
	int seg = n / 4000;

	if (seg % 4 == 3)
		return 4000.0 * (rand() / (double)RAND_MAX - 0.5);
	double f0 = 100 + 40 * sin(2 * M_PI * 0.7 * t) + (seg % 3) * 60;
	double f1 = 500 + 300 * sin(2 * M_PI * 0.9 * t), f2 = 1500 + 500 * sin(2 * M_PI * 0.4 * t);
	ph += 2 * M_PI * f0 / 8000;
	for (int h = 1; h * f0 < 3800; h++) {
		double f = h * f0;
		v += (exp(-pow((f - f1) / 150, 2)) + 0.6 * exp(-pow((f - f2) / 250, 2)) + 0.2 * exp(-pow((f - 2600) / 300, 2))) * cos(h * ph);
	}
	return 5000 * v * (seg % 5 == 4 ? 0.05 : 0.5 + 0.5 * sin(2 * M_PI * 0.3 * t));
}

static double energy(const short *p, int n)
{
	double s = 0;

	for (int i = 0; i < n; i++)
		s += (double)p[i] * p[i];
	return s;
}

int main(void)
{
	struct CODEC2 *enc = make(0), *dfx = make(1), *dfl = make(2);

	CHECK(enc && dfx && dfl);
	srand(1);
	for (int i = 0; i < NF * 160; i++) {
		double v = talker(i);
		in[i] = (short)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
	}
	for (int f = 0; f < NF; f++)
		codec2_encode(enc, bits[f], in + 160 * f);
	// The fixed decoder first, then the reference: each uses the same random sequence from its start
	for (int f = 0; f < NF; f++)
		codec2_decode(dfx, fx + 160 * f, bits[f]);
	for (int f = 0; f < NF; f++)
		codec2_decode_3200(dfl, fl + 160 * f, bits[f]);

	// Level and the 10 ms energy envelope, over everything
	double efx = energy(fx, NF * 160), efl = energy(fl, NF * 160);
	double level = 10 * log10(efx / efl);
	double ex[NF * 2], ey[NF * 2], mx = 0, my = 0, dsum = 0;
	int nd = 0;
	for (int s = 0; s < NF * 2; s++) {
		ex[s] = 10 * log10(energy(fl + 80 * s, 80) / 80 + 1);
		ey[s] = 10 * log10(energy(fx + 80 * s, 80) / 80 + 1);
		mx += ex[s];
		my += ey[s];
		if (ex[s] > 30) {
			dsum += fabs(ex[s] - ey[s]);
			nd++;
		}
	}
	mx /= NF * 2;
	my /= NF * 2;
	double sxy = 0, sxx = 0, syy = 0;
	for (int s = 0; s < NF * 2; s++) {
		sxy += (ex[s] - mx) * (ey[s] - my);
		sxx += (ex[s] - mx) * (ex[s] - mx);
		syy += (ey[s] - my) * (ey[s] - my);
	}
	double corr = sxy / sqrt(sxx * syy), dmean = dsum / nd;

	// Waveform match over the first 0.5 s (voiced, the random sequences still in step): median segmental SNR
	double snr[48];
	for (int s = 0; s < 48; s++) {
		double e = 0, d = 0;
		for (int i = 0; i < 80; i++) {
			double a = fl[80 * (s + 2) + i], b = fx[80 * (s + 2) + i];
			e += a * a;
			d += (a - b) * (a - b);
		}
		snr[s] = 10 * log10(e / (d + 1e-9));
	}
	for (int i = 0; i < 48; i++)
		for (int j = i + 1; j < 48; j++)
			if (snr[j] < snr[i]) {
				double t = snr[i];
				snr[i] = snr[j];
				snr[j] = t;
			}
	double median = (snr[23] + snr[24]) / 2;
	printf("codec2 fixed decode: level %+.2f dB, envelope corr %.4f, mean |dE| %.2f dB, voiced segSNR median %.1f dB\n",
	       level, corr, dmean, median);
	CHECK(fabs(level) < 0.5);
	CHECK(corr > 0.99);
	CHECK(dmean < 1.0);
	CHECK(median > 25);

	// Random bit streams (what bit errors make) stay in range, near the reference's overall level
	{
		short o[160];
		double zx = 0, zl = 0;
		int bad = 0;
		srand(7);
		for (int f = 0; f < 5000; f++) {
			unsigned char b[8];
			for (int i = 0; i < 8; i++)
				b[i] = (unsigned char)rand();
			codec2_decode(dfx, o, b);
			zx += energy(o, 160);
			for (int i = 0; i < 160; i++)
				bad += o[i] < -32767;
			codec2_decode_3200(dfl, o, b);
			zl += energy(o, 160);
		}
		printf("codec2 fixed decode: random frames %.0f rms, reference %.0f rms\n", sqrt(zx / 800000), sqrt(zl / 800000));
		CHECK(bad == 0);
		CHECK(fabs(10 * log10((zx + 1) / (zl + 1))) < 3);
	}
	printf("codec2FixedDecodeTest: %s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
