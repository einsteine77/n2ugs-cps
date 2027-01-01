// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA direct mode bursts (tetra_burst.h). Integer only; phases are 2^16 a turn and wrap as one
#include <string.h>
#include "tetra_burst.h"
#include "tetra_code.h"

#define SLOT_SYMS	255
#define FIRST		17		// the burst's symbols in its timeslot
#define SYMS		235
#define TRAIN_LAST	142		// the last symbol of any training sequence
#define FIELD_END	57		// the steady frequency's, less the slack the compared instants have
#define MARGIN		6		// symbols a burst may be off its expected place
#define WINDOW		(SYMS + 2 * MARGIN)
#define POINTS		7		// instants compared, 4.5 symbols apart
#define STEADY_MAX	14u		// symbols in a row the field can look steady; a bare carrier or a mute does for longer
#define STEADY		7300u		// 40 degrees: a second difference a steady frequency's noise stays below
#define NOISE_DEG	21		// average distance of something that isn't a burst
#define MAX_IDLE	288		// empty timeslots before searching again: 4 s
#define N_TRAIN		0x343A74u
#define P_TRAIN		0x1E90DEu
#define Y_TRAIN		0x30673A7067ull
#define DEG45		0x20000000

bool tetra_burst_open(tetra_burst_rx_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
		      tetra_burst_fn fn, void *ctx)
{
	memset(m, 0, sizeof *m);
	if (rate_hz > TETRA_BURST_RATE_MAX || !tetra_tap_open(&m->tap, rate_hz, counts_per_khz, eq, eq_n))
		return false;
	m->step = (uint32_t)(((uint64_t)rate_hz << 16) / TETRA_FM_SYM_RATE);
	m->apart = (uint8_t)((m->step * 9u / 2u) >> 16);
	m->fn = fn;
	m->ctx = ctx;
	return true;
}

void tetra_burst_restart(tetra_burst_rx_t *m)
{
	m->locked = m->pending = false;
	m->idle = 0;
}

int32_t tetra_burst_slots(const tetra_burst_rx_t *m, uint32_t from, uint32_t to)
{
	int64_t slot = (int64_t)m->step * SLOT_SYMS, d = (int64_t)(int32_t)(to - from) << 16;

	return (int32_t)((d + (d < 0 ? -slot / 2 : slot / 2)) / slot);
}

// The phase at sample base + t (Q16): a cubic through the four samples around it. 2^32 a turn
static uint32_t phase_at(const tetra_burst_rx_t *m, uint32_t base, int32_t t)
{
	uint32_t i = base + (uint32_t)(t >> 16);
	int32_t f = (t & 0xFFFF) >> 4;		// Q12, towards the newer sample
	const uint16_t *ph = m->ph;
	uint16_t pa = ph[(i - 1u) & (TETRA_BURST_RING - 1u)], p0 = ph[i & (TETRA_BURST_RING - 1u)];
	uint16_t pb = ph[(i + 1u) & (TETRA_BURST_RING - 1u)], pc = ph[(i + 2u) & (TETRA_BURST_RING - 1u)];
	// Neighbors are less than half a turn apart. Lagrange, y(-1) = a, y(0) = 0, y(1) = b, y(2) = c
	int32_t a = (int16_t)(pa - p0), b = (int16_t)(pb - p0), c = b + (int16_t)(pc - pb);
	int32_t c1 = b - a / 3 - c / 6, c2 = (a + b) / 2, c3 = (c - a) / 6 - b / 2, y;

	y = ((c3 * f) >> 12) + c2;
	y = ((y * f) >> 12) + c1;
	y = y * f;				// Q12 of a 2^16th of a turn
	return ((uint32_t)p0 << 16) + ((uint32_t)y << 4);
}

static uint32_t mag(int32_t v) { return v < 0 ? (uint32_t)-v : (uint32_t)v; }

// The steps' fourth power over the window, sampled from t on: it points one way at the right instant
static uint32_t instant(const tetra_burst_rx_t *m, uint32_t base, int32_t t, int32_t *re, int32_t *im)
{
	uint32_t last = phase_at(m, base, t), a, b;

	*re = *im = 0;
	for (unsigned k = 1; k < WINDOW; k++) {
		uint32_t p = phase_at(m, base, t += (int32_t)m->step), d = (p - last) * 4u;

		last = p;
		*re += tetra_sin_q12(d + 0x40000000u);
		*im += tetra_sin_q12(d);
	}
	a = mag(*re);
	b = mag(*im);
	return a > b ? a + b / 2 : b + a / 2;
}

// A training sequence that ends at symbol k of the decisions turned r quarter turns. Returns its bit errors, 99 none
static unsigned train(const uint8_t *dibit, unsigned k, unsigned r, uint8_t *type)
{
	static const uint8_t turn[4][4] = { { 0, 1, 2, 3 }, { 1, 3, 0, 2 }, { 3, 2, 1, 0 }, { 2, 0, 3, 1 } };
	uint64_t sr = 0;
	unsigned ey, en, ep;

	for (unsigned i = k - 18; i <= k; i++)
		sr = (sr << 2) | turn[r][dibit[i]];
	ey = tetra_pop32((uint32_t)(sr ^ Y_TRAIN)) + tetra_pop32((uint32_t)((sr ^ Y_TRAIN) >> 32) & 0x3Fu);
	en = tetra_pop32(((uint32_t)sr & 0x3FFFFFu) ^ N_TRAIN);
	ep = tetra_pop32(((uint32_t)sr & 0x3FFFFFu) ^ P_TRAIN);
	if (ey <= 4) {
		*type = TETRA_BURST_SYNC;
		return ey;
	}
	*type = en <= ep ? TETRA_BURST_FULL : TETRA_BURST_HALVES;
	return en <= 2 || ep <= 2 ? (en < ep ? en : ep) : 99;
}

// The burst of the timeslot that starts about sample at. False: none there
static bool take(tetra_burst_rx_t *m, uint32_t at, bool sync_only)
{
	tetra_burst_t b;
	uint8_t dibit[WINDOW];
	uint32_t base = at - 2, mags[TETRA_FM_PHASES], err = 0, top = 0, p, last;
	int32_t eighth = (int32_t)(m->step / TETRA_FM_PHASES), re, im, off, t, t0;
	unsigned best = 0, k_at = 0, rot = 0, errs = 99;
	const unsigned expect = TRAIN_LAST - FIRST + MARGIN;

	// The instant, then finer by the parabola through it and its neighbors; the offset, within an eighth of a turn
	t0 = 0x20000 + (int32_t)m->step * (FIRST - MARGIN);
	for (unsigned i = 0; i < TETRA_FM_PHASES; i++) {
		mags[i] = instant(m, base, t0 + (int32_t)i * eighth, &re, &im);
		if (mags[i] > top) {
			top = mags[i];
			best = i;
		}
	}
	t = t0 + (int32_t)best * eighth;
	{
		int32_t a = (int32_t)(mags[(best + TETRA_FM_PHASES - 1u) % TETRA_FM_PHASES] >> 4), c =
			(int32_t)(mags[(best + 1u) % TETRA_FM_PHASES] >> 4), den = a + c - 2 * (int32_t)(mags[best] >> 4);

		if (den < 0)
			t += (a - c) * 256 / den * (eighth / 512);
	}
	instant(m, base, t, &re, &im);
	off = (int32_t)tetra_angle(-re, -im) / 4;

	last = phase_at(m, base, t - (int32_t)m->step);
	for (unsigned k = 0; k < WINDOW; k++) {
		uint32_t d;

		p = phase_at(m, base, t + (int32_t)(k * m->step));
		d = p - last - (uint32_t)off;
		last = p;
		dibit[k] = (uint8_t)((d >> 30) == 0 ? 0 : (d >> 30) == 1 ? 1 : (d >> 30) == 2 ? 3 : 2);
		if (k >= MARGIN && k < MARGIN + SYMS)
			err += mag((int32_t)(d & 0x3FFFFFFFu) - DEG45) / SYMS;
	}
	b.err_deg = (uint8_t)(((uint64_t)err * 360u) >> 32);
	if (b.err_deg >= NOISE_DEG)
		return false;
	// An offset over 2250 Hz shows as quarter turns. Where it is expected first; elsewhere hardly any error is taken: 22
	// bits turn up by chance in a burst's data
	for (unsigned far = 0; far < 2 && errs == 99; far++)
		for (unsigned k = far ? expect - MARGIN : expect - 1; k <= (far ? expect + MARGIN : expect + 1); k++)
			for (unsigned r = 0; r < 4; r++) {
				uint8_t type;
				unsigned e = train(dibit, k, r, &type);

				if (e < errs && (!far || !e || type == TETRA_BURST_SYNC) &&
				    (!sync_only || type == TETRA_BURST_SYNC)) {
					errs = e;
					k_at = k;
					rot = r;
					b.type = type;
				}
			}
	if (errs == 99)
		return false;

	memset(b.bits, 0, sizeof b.bits);
	for (unsigned i = 0; i < SYMS; i++) {
		static const uint8_t turn[4][4] = { { 0, 1, 2, 3 }, { 1, 3, 0, 2 }, { 3, 2, 1, 0 }, { 2, 0, 3, 1 } };
		unsigned v = turn[rot][dibit[k_at + i - (TRAIN_LAST - FIRST)]], pos = FIRST + i;

		b.bits[pos >> 2] |= (uint8_t)(v << (6u - 2u * (pos & 3u)));
	}
	t += ((int32_t)k_at - TRAIN_LAST) * (int32_t)m->step;
	b.at = base + (uint32_t)((t + 0x8000) >> 16);
	// Decisions turned forward: the carrier turned that much less
	b.off_hz = (int16_t)(((int64_t)(int32_t)((uint32_t)off - ((uint32_t)rot << 30)) * (int32_t)TETRA_FM_SYM_RATE) >> 32);
	m->bursts++;
	m->idle = 0;
	if (!m->locked) {
		m->locked = true;
		m->grid = b.at;
		m->grid_q16 = 0;
	} else {
		// Others may be a little off the timing: a quarter of the way
		m->grid += (uint32_t)((int32_t)(b.at - m->grid) / 4);
	}
	m->fn(m->ctx, &b);
	return true;
}

// The frequency correction field: the phase at instants 4.5 symbols apart moves the same from one to the next. The
// steadiest moment counts, once it is over and if it was no longer than a field
static void look(tetra_burst_rx_t *m)
{
	uint32_t miss = 0, i = m->w - 1u;
	uint16_t p[3];

	p[0] = m->ph[i & (TETRA_BURST_RING - 1u)];
	p[1] = m->ph[(i - m->apart) & (TETRA_BURST_RING - 1u)];
	for (unsigned k = 2; k < POINTS; k++) {
		uint32_t d;

		p[2] = m->ph[(i - k * m->apart) & (TETRA_BURST_RING - 1u)];
		d = mag((int16_t)(p[0] - 2u * p[1] + p[2]));
		if (d > STEADY) {
			if (m->steady && m->steady <= (STEADY_MAX * m->step) >> 16 &&
			    (!m->pending || m->run_miss < m->found_miss)) {
				m->pending = true;
				m->found_miss = m->run_miss;
				m->found = m->run_at - ((FIELD_END * m->step) >> 16);
			}
			m->steady = 0;
			return;
		}
		miss += d;
		p[0] = p[1];
		p[1] = p[2];
	}
	if (!m->steady || miss < m->run_miss) {
		m->run_miss = miss;
		m->run_at = i;
	}
	if (m->steady < 0xFF)
		m->steady++;
}

static void next_slot(tetra_burst_rx_t *m)
{
	uint32_t v = m->grid_q16 + m->step * SLOT_SYMS;

	m->grid += v >> 16;
	m->grid_q16 = (uint16_t)v;
}

void tetra_burst_rx(tetra_burst_rx_t *m, const int16_t *x, uint16_t n)
{
	const uint32_t due = (((FIRST + SYMS + MARGIN + 1) * m->step) >> 16) + 4;

	for (uint16_t i = 0; i < n; i++) {
		m->ph[m->w++ & (TETRA_BURST_RING - 1u)] = (uint16_t)(tetra_tap(&m->tap, x[i]) >> 16);
		look(m);
		if (m->locked && (int32_t)(m->w - m->grid - due) >= 0) {
			uint32_t at = m->grid;

			// The same burst the field announced
			if (m->pending && mag((int32_t)(m->found - at)) <= ((MARGIN * m->step) >> 16))
				m->pending = false;
			if (!take(m, at, false) && ++m->idle >= MAX_IDLE)
				tetra_burst_restart(m);
			next_slot(m);
		}
		if (m->pending && (int32_t)(m->w - m->found - due) >= 0) {
			bool was = m->locked;

			// Someone else's timing: the timeslots are theirs from now on
			m->pending = m->locked = false;
			if (take(m, m->found, true))
				next_slot(m);
			else
				m->locked = was;
		}
	}
}
