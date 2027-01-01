// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA signals for the host tests (tetraTest, tetraDmoTest): channel coding, and pi/4-DQPSK (root raised cosine 0.35) as
// an FM discriminator's 32 kHz samples
#ifndef TETRA_SIGNAL_H
#define TETRA_SIGNAL_H

#include <complex.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rnd(void)
{
	static uint32_t s = 0x12345678u;

	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return s;
}

static unsigned bits_put(uint8_t *b, unsigned at, uint32_t v, unsigned n)
{
	while (n--)
		b[at++] = (v >> n) & 1u;
	return at;
}

static void scramble(uint8_t *b, unsigned n, uint32_t code)
{
	static const uint8_t taps[14] = { 32, 26, 23, 22, 16, 12, 11, 10, 8, 7, 5, 4, 2, 1 };

	for (unsigned i = 0; i < n; i++) {
		uint32_t f = 0;

		for (unsigned j = 0; j < 14; j++)
			f ^= code >> (32 - taps[j]);
		code = (code >> 1) | (f << 31);
		b[i] ^= f & 1u;
	}
}

// info bits -> CRC, tail, rate 2/3, interleaver, scrambling: n coded bits (8.3.1)
static void encode(const uint8_t *info, unsigned n, unsigned a, uint32_t code, uint8_t *out)
{
	uint8_t d[288] = { 0 }, c[432];
	unsigned nb = n * 2 / 3, ni = nb - 20, k = 0;
	uint16_t crc = 0xFFFF;

	memcpy(d, info, ni);
	for (unsigned i = 0; i < ni; i++) {
		crc ^= (uint16_t)(d[i] << 15);
		crc = (uint16_t)((crc & 0x8000u) ? (crc * 2u) ^ 0x1021u : crc * 2u);
	}
	bits_put(d, ni, (uint16_t)~crc, 16);
	for (unsigned i = 0; i < nb; i++) {
		unsigned u0 = d[i], u1 = i > 0 ? d[i - 1] : 0, u2 = i > 1 ? d[i - 2] : 0, u3 = i > 2 ? d[i - 3] : 0,
			 u4 = i > 3 ? d[i - 4] : 0;

		c[k++] = (uint8_t)(u0 ^ u1 ^ u4);
		if (!(i & 1u))
			c[k++] = (uint8_t)(u0 ^ u2 ^ u3 ^ u4);
	}
	for (unsigned i = 1; i <= n; i++)
		out[(a * i) % n] = c[i - 1];
	scramble(out, n, code);
}

static void train(uint8_t *b, uint64_t v, unsigned n)
{
	while (n--)
		*b++ = (v >> n) & 1u;
}

#define SPS	16	// the modulator's samples a symbol: 288 kHz
#define SPAN	8
static double rrc(double t)
{
	const double a = 0.35;

	if (fabs(t) < 1e-9)
		return 1 - a + 4 * a / M_PI;
	if (fabs(fabs(4 * a * t) - 1) < 1e-9)
		return a / sqrt(2) * ((1 + 2 / M_PI) * sin(M_PI / 4 / a) + (1 - 2 / M_PI) * cos(M_PI / 4 / a));
	return (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
}

static double gauss(void)
{
	double u = (rnd() + 1.0) / 4294967297.0, v = rnd() / 4294967296.0;

	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

// nbits bits as a 32 kHz discriminator gives them, counts a kHz; noise: its share of the samples' scale. amp: each symbol's
// level and hz its own offset, with static as loud as a level of hiss (NULL: all 1, none, no static)
static unsigned modulate(const uint8_t *tx, unsigned nbits, const float *amp, const float *hz, double hiss, int16_t *out,
			 double counts, double off_hz, double noise)
{
	static const double step[4] = { M_PI / 4, 3 * M_PI / 4, -M_PI / 4, -3 * M_PI / 4 };
	unsigned nsym = nbits / 2, n = nsym * SPS, no = 0;
	double complex *s = calloc(nsym, sizeof *s), *x = calloc(n, sizeof *x);
	double ph = 0, acc = 0, lp[2] = { 0 }, taps[2 * SPAN * SPS + 1];
	unsigned in = 0;

	for (unsigned i = 0; i < nsym; i++)
		s[i] = (amp ? amp[i] : 1) * cexp(I * (ph += step[tx[2 * i] * 2 + tx[2 * i + 1]] +
						      (hz ? 2 * M_PI * hz[i] / 18000 : 0)));
	for (int i = 0; i <= 2 * SPAN * SPS; i++)
		taps[i] = rrc((double)(i - SPAN * SPS) / SPS);
	for (unsigned i = 0; i < nsym; i++)
		for (int j = 0; j <= 2 * SPAN * SPS; j++) {
			long at = (long)i * SPS + j - SPAN * SPS;

			if (at >= 0 && at < (long)n)
				x[at] += s[i] * taps[j];
		}
	if (hiss > 0) {			// about 25 kHz wide, as the IF filter leaves it
		double complex f = 0;

		for (unsigned i = 0; i < n; i++)
			x[i] += f += (hiss * 1.87 * (gauss() + I * gauss()) - f) * 0.25;
	}
	// 288 kHz -> 32 kHz: nine samples' phase steps averaged, after two 23 kHz one-pole low-passes
	for (unsigned i = 1; i < n; i++) {
		double f = carg(x[i] * conj(x[i - 1])) * 288.0 / (2 * M_PI) + off_hz / 1000 + noise * gauss();

		lp[0] += (f - lp[0]) * 0.4;
		lp[1] += (lp[0] - lp[1]) * 0.4;
		acc += lp[1];
		if (++in == 9) {
			double v = acc / 9 * counts;

			out[no++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
			in = 0;
			acc = 0;
		}
	}
	free(s);
	free(x);
	return no;
}

#endif
