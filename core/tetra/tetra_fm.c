// SPDX-License-Identifier: MIT
// TETRA symbols from an FM discriminator (tetra_fm.h). Integer only: 2^32 is a turn of phase, and wraps as one
#include <stddef.h>
#include <string.h>
#include "tetra_fm.h"

#define DEG45		0x20000000
#define SEARCH_SYMS	128		// symbols an instant is judged over
#define LOST_DEG	19		// average distance that means no signal, or the wrong instant
#define LOST_SYMS	512
#define EL_Q16(m)	((int32_t)((m)->step / 8))	// early and late: an eighth of a symbol

// sin(2 pi i / 64), Q12
static const int16_t sin64[17] = { 0, 401, 799, 1189, 1567, 1931, 2276, 2598, 2896, 3166, 3406, 3612, 3784, 3920, 4017,
	4076, 4096 };

int32_t tetra_sin_q12(uint32_t a)
{
	uint32_t i = a >> 26, q = i >> 4, r = i & 15u;
	int32_t v = (q & 1u) ? sin64[16 - r] : sin64[r];

	return (q & 2u) ? -v : v;
}

static void search_start(tetra_fm_t *m)
{
	m->locked = false;
	m->k = 0;
	m->n = 0;
	memset(m->s_re, 0, sizeof m->s_re);
	memset(m->s_im, 0, sizeof m->s_im);
}

uint32_t tetra_angle(int32_t re, int32_t im)
{
	uint32_t ang = 0;

	for (uint32_t bit = 0x40000000u; bit >= 0x04000000u; bit >>= 1) {
		int32_t s = (im >> 6) * tetra_sin_q12(ang + 0x40000000u) - (re >> 6) * tetra_sin_q12(ang);

		ang = s >= 0 ? ang + bit : ang - bit;
	}
	return ang;
}

bool tetra_tap_open(tetra_tap_t *t, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n)
{
	uint32_t sum = 0;

	if (rate_hz < 24000 || rate_hz > 48000 || !counts_per_khz || (eq && (!eq_n || eq_n > TETRA_FM_EQ_MAX)))
		return false;
	for (unsigned i = 0; eq && i < eq_n; i++)
		sum += (uint32_t)(eq[i] < 0 ? -(int32_t)eq[i] : eq[i]);
	if (sum > 65535u)			// times a full-scale sample: 31 bits
		return false;
	memset(t, 0, sizeof *t);
	t->eq = eq;
	t->eq_n = eq_n;
	t->gain = (uint32_t)(((uint64_t)1000u << 32) / ((uint64_t)counts_per_khz * rate_hz));
	return true;
}

uint32_t tetra_tap(tetra_tap_t *t, int16_t x)
{
	int32_t v = x;

	if (t->eq) {
		const int16_t *c = t->eq, *e = c + t->eq_n, *s;
		int32_t a = 0;			// tetra_tap_open checked that it can't overflow

		t->eq_pos = (uint8_t)((t->eq_pos - 1u) & (TETRA_FM_EQ_MAX - 1u));
		s = &t->eq_in[t->eq_pos];
		t->eq_in[t->eq_pos] = t->eq_in[t->eq_pos + TETRA_FM_EQ_MAX] = x;
		while (c < e)
			a += (int32_t)*c++ * *s++;
		v = a >> 14;
	}
	return t->ph += (uint32_t)v * t->gain;
}

bool tetra_fm_open(tetra_fm_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n)
{
	memset(m, 0, sizeof *m);
	if (!tetra_tap_open(&m->tap, rate_hz, counts_per_khz, eq, eq_n))
		return false;
	m->step = (uint32_t)(((uint64_t)rate_hz << 16) / TETRA_FM_SYM_RATE);
	search_start(m);
	return true;
}

// The phase at back samples (Q16, 1 to 5) before the newest: a cubic through the four samples around it
static uint32_t phase_at(const tetra_fm_t *m, int32_t back)
{
	unsigned i = (unsigned)back >> 16;
	int32_t f = (back & 0xFFFF) >> 4;	// Q12, towards the older sample
	uint32_t p0 = m->ph[(m->at - i) & 7u], p1 = m->ph[(m->at - i - 1u) & 7u];
	// Differences between neighbors, 2^16 a turn (0.005 degrees): the products below fit 32 bits, as some of these CPUs
	// have no 64-bit product
	int32_t a = (int32_t)(m->ph[(m->at - i + 1u) & 7u] - p0) >> 16;
	int32_t b = (int32_t)(p1 - p0) >> 16;
	int32_t c = b + ((int32_t)(m->ph[(m->at - i - 2u) & 7u] - p1) >> 16);
	// Lagrange, y(-1) = a, y(0) = 0, y(1) = b, y(2) = c
	int32_t c1 = b - ((a * 21845 + c * 10923) >> 16), c2 = (a + b) >> 1, c3 = (((c - a) >> 1) * 21845 >> 16) - (b >> 1);
	int32_t y = (c3 * f) >> 12;

	y = ((y + c2) * f) >> 12;
	y = ((y + c1) * f) >> 8;		// 2^20 a turn
	return p0 + ((uint32_t)y << 12);
}

// A step's distance from the nearest of +-45, +-135 degrees
static int32_t dist(uint32_t d)
{
	return (int32_t)(d & 0x3FFFFFFFu) - DEG45;
}

static uint32_t mag(int32_t v) { return v < 0 ? (uint32_t)-v : (uint32_t)v; }

// One instant of the search: the steps' fourth power points one way at the right instant
static void search(tetra_fm_t *m, uint32_t p)
{
	uint32_t d = (p - m->s_last[m->k]) * 4u;
	unsigned best = 0;
	uint32_t top = 0;

	m->s_last[m->k] = p;
	m->s_re[m->k] += tetra_sin_q12(d + 0x40000000u);
	m->s_im[m->k] += tetra_sin_q12(d);
	if (++m->k < TETRA_FM_PHASES)
		return;
	m->k = 0;
	if (++m->n < SEARCH_SYMS)
		return;
	for (unsigned i = 0; i < TETRA_FM_PHASES; i++) {
		uint32_t a = mag(m->s_re[i]), b = mag(m->s_im[i]), v = a > b ? a + b / 2 : b + a / 2;

		if (v > top) {
			top = v;
			best = i;
		}
	}
	// The offset: the angle of the sum, less the half turn the steps' fourth power has, over four. A 64th of a turn is
	// fine enough: the tracking does the rest
	m->off = (int32_t)tetra_angle(-m->s_re[best], -m->s_im[best]) / 4;
	m->next += (int32_t)(best * (m->step / TETRA_FM_PHASES));
	m->last[0] = m->last[1] = m->last[2] = m->s_last[best];
	m->locked = true;
	m->n = 0;
	m->err = 0;
	m->tim = 0;
}

uint16_t tetra_fm_rx(tetra_fm_t *m, const int16_t *x, uint16_t n, uint8_t *out)
{
	uint16_t no = 0;

	for (uint16_t i = 0; i < n; i++) {
		m->at = (uint8_t)((m->at + 1u) & 7u);
		m->ph[m->at] = tetra_tap(&m->tap, x[i]);
		m->next -= 0x10000;
		// next: an instant at or before the newest sample less two is ready (one newer is the cubic's)
		while (m->next <= -0x20000 - EL_Q16(m)) {
			if (!m->locked) {
				search(m, phase_at(m, -m->next));
				if (!m->locked)
					m->next += (int32_t)(m->step / TETRA_FM_PHASES);
				continue;
			}
			uint32_t p[3], d;
			int32_t e[3];

			for (int j = 0; j < 3; j++) {
				p[j] = phase_at(m, -(m->next + (j - 1) * EL_Q16(m)));
				e[j] = dist(p[j] - m->last[j] - (uint32_t)m->off);
			}
			d = p[1] - m->last[1] - (uint32_t)m->off;
			memcpy(m->last, p, sizeof p);
			m->off += e[1] / 64;
			m->err += (mag(e[1]) >> 8) - (m->err >> 8);
			// The eye is as open a little early as a little late at the right instant
			m->tim += ((int32_t)(mag(e[0]) >> 8) - (int32_t)(mag(e[2]) >> 8) - m->tim) / 32;
			out[no++] = (uint8_t)((d >> 30) == 0 ? 0 : (d >> 30) == 1 ? 1 : (d >> 30) == 2 ? 3 : 2);
			m->next += (int32_t)m->step + m->tim / 4096;
			if (m->n < LOST_SYMS) {
				m->n++;
			} else if (tetra_fm_err_deg(m) >= LOST_DEG) {
				search_start(m);
			}
		}
	}
	return no;
}

uint8_t tetra_fm_err_deg(const tetra_fm_t *m) { return (uint8_t)(((uint64_t)m->err * 360u) >> 32); }

int16_t tetra_fm_off_hz(const tetra_fm_t *m)
{
	return (int16_t)(((int64_t)m->off * (int32_t)TETRA_FM_SYM_RATE) >> 32);
}
