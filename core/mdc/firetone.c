// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Fire tones: Quick Call II paging decode (firetone.h)

#include "firetone.h"

#if !defined(CONFIG_FIRE_TONES) || CONFIG_FIRE_TONES	// the firmware passes the switch; host tests take it on

#include <string.h>

enum { FT_IDLE, FT_IN_A, FT_IN_B, FT_LATCH };

#define BLOCK_DIV	10u	// 100 ms blocks: the lengths are in 0.1 s, one block each
#define TOL_PERMILLE	15u	// a tone matches within ±1.5 %
#define GAP_BLOCKS	2u	// blocks without the tone a sequence survives (the A to B change, a fade)
#define LATE_BLOCKS	3u	// a tone A in the first blocks was on before the listening began (the first can be mixed)
#define JITTER_MAX	12u	// a tone's periods agree: their changes add up to at most 12 % of their sum
#define MIN_PERIODS	3u

static uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void firetone_init(firetone_t *f, uint32_t rate)
{
	memset(f, 0, sizeof *f);
	f->rate = rate;
	f->block_len = rate / BLOCK_DIV;
	f->hyst = 64;
	f->entry = -1;
}

void firetone_reset(firetone_t *f)
{
	f->armed = false;
	f->have_last = false;
	f->prev_period = 0;
	f->sum_period = f->sum_jitter = 0;
	f->periods = 0;
	f->block_n = 0;
	f->pos_q8 = 0;
	f->energy = 0;
	f->state = FT_IDLE;
	f->blocks = f->gap = 0;
	f->entry = -1;
	f->last_dhz = 0;
	f->heard = 0;
	f->late = false;
}

void firetone_clear(firetone_t *f, uint32_t mask)
{
	f->count = 0;
	f->mask = mask;
	f->dtmf_mask = 0;
}

static const char dtmf_digits[16] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', '*', '#' };

static bool dtmf_entry(const firetone_entry_t *e)
{
	uint8_t n = (uint8_t)(e->a_dhz & 0xFFu);
	return (e->a_dhz & 0xFF00u) == FIRETONE_DTMF_MARK && n >= 1u && n <= FIRETONE_DTMF_MAX;
}

void firetone_dtmf_code(const firetone_entry_t *e, char out[FIRETONE_DTMF_MAX + 1])
{
	uint8_t n = dtmf_entry(e) ? (uint8_t)(e->a_dhz & 0xFFu) : 0u;
	const uint8_t b[4] = { (uint8_t)e->b_dhz, (uint8_t)(e->b_dhz >> 8), e->a_ds, e->b_ds };
	for (uint8_t i = 0; i < n; i++) {
		out[i] = dtmf_digits[(b[i / 2u] >> ((i & 1u) * 4u)) & 0x0Fu];
	}
	out[n] = '\0';
}

uint8_t firetone_dtmf_match(const firetone_t *f, const char *s)
{
	if (f->dtmf_mask == 0 || s == NULL || s[0] == '\0') {
		return 0;
	}
	char code[FIRETONE_DTMF_MAX + 1];
	for (uint8_t i = 0; i < f->count; i++) {
		if ((f->dtmf_mask >> i & 1ul) == 0) {
			continue;
		}
		firetone_dtmf_code(&f->e[i], code);
		if (strcmp(code, s) == 0) {
			return (uint8_t)(i + 1u);
		}
	}
	return 0;
}

bool firetone_add(firetone_t *f, const uint8_t *p)
{
	if (f->count >= FIRETONE_MAX) {
		return false;
	}
	firetone_entry_t *e = &f->e[f->count++];
	e->a_dhz = get16(p);
	e->b_dhz = get16(p + 2);
	e->a_ds = p[4];
	e->b_ds = p[5];
	memcpy(e->name, p + 6, FIRETONE_NAME_LEN);
	e->name[FIRETONE_NAME_LEN] = '\0';
	uint32_t bit = 1ul << (f->count - 1u);
	if (dtmf_entry(e)) {	// N2UGS: a DTMF page, matched on the strings the DTMF decoder hears, not by pitch
		if ((f->mask & bit) != 0) {
			f->dtmf_mask |= bit;
		}
		f->mask &= ~bit;
		return true;
	}
	bool ok = e->a_dhz >= FIRETONE_MIN_DHZ && e->a_dhz <= FIRETONE_MAX_DHZ && e->a_ds != 0 &&
		  (e->b_dhz == 0 || (e->b_dhz >= FIRETONE_MIN_DHZ && e->b_dhz <= FIRETONE_MAX_DHZ && e->b_ds != 0));
	if (!ok) {
		e->a_dhz = 0;	// kept in place, so the bits of the channels' selection still name the right department
		f->mask &= ~bit;
	}
	return true;
}

uint8_t firetone_ready(firetone_t *f)
{
	uint32_t in = f->count >= 32u ? 0xFFFFFFFFul : (uint32_t)((1ul << f->count) - 1u);
	f->mask &= in;
	f->dtmf_mask &= in;
	return (f->mask | f->dtmf_mask) != 0 ? f->count : 0;
}

uint32_t firetone_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
		}
	}
	return ~crc;
}

// The header's counts, when they are sane
static bool area_header(firetone_read_t read, void *ctx, uint16_t *tones, uint16_t *watching, uint32_t *crc,
			uint32_t *len)
{
	uint8_t h[FIRETONE_HEADER_BYTES];
	if (!read(ctx, 0, h, sizeof h) || get32(h) != FIRETONE_MAGIC) {
		return false;
	}
	*tones = get16(h + 4);
	*watching = get16(h + 6);
	*crc = get32(h + 8);
	*len = get32(h + 12);
	return *tones != 0 && *tones <= FIRETONE_TABLE_MAX && *len <= FIRETONE_AREA_BYTES - FIRETONE_HEADER_BYTES &&
	       (uint32_t)*tones * FIRETONE_ENTRY_BYTES <= *len;
}

bool firetone_area_ok(firetone_read_t read, void *ctx)
{
	uint16_t tones, watching;
	uint32_t crc, len;
	if (!area_header(read, ctx, &tones, &watching, &crc, &len)) {
		return false;
	}
	// The whole area checked: a half-written one (a write cut off) listens for nothing
	uint8_t buf[64];
	uint32_t c = 0;
	for (uint32_t at = 0; at < len; at += sizeof buf) {
		uint32_t n = len - at < sizeof buf ? len - at : (uint32_t)sizeof buf;
		if (!read(ctx, FIRETONE_HEADER_BYTES + at, buf, n)) {
			return false;
		}
		c = firetone_crc32(c, buf, n);
	}
	return c == crc;
}

uint8_t firetone_area_load(firetone_t *f, firetone_read_t read, void *ctx, uint16_t channel, bool checked)
{
	uint16_t tones, watching;
	uint32_t crc, len;
	firetone_clear(f, 0);
	if (channel == 0 || !area_header(read, ctx, &tones, &watching, &crc, &len) ||
	    (!checked && !firetone_area_ok(read, ctx))) {
		return 0;
	}
	uint32_t at = FIRETONE_HEADER_BYTES + (uint32_t)tones * FIRETONE_ENTRY_BYTES, end = FIRETONE_HEADER_BYTES + len;
	for (uint16_t w = 0; w < watching && at + 4u <= end; w++) {
		uint8_t r[4];
		if (!read(ctx, at, r, sizeof r)) {
			return 0;
		}
		uint8_t n = r[2];
		if (n == 0 || n > FIRETONE_MAX || at + 4u + n > end) {
			return 0;
		}
		if (get16(r) != channel) {
			at += 4u + n;
			continue;
		}
		uint8_t idx[FIRETONE_MAX];
		if (!read(ctx, at + 4u, idx, n)) {
			return 0;
		}
		firetone_clear(f, 0xFFFFFFFFul);
		for (uint8_t i = 0; i < n; i++) {
			uint8_t e[FIRETONE_ENTRY_BYTES] = { 0 };	// an index past the table: a department that never matches
			if (idx[i] < tones) {
				(void)read(ctx, FIRETONE_HEADER_BYTES + (uint32_t)idx[i] * FIRETONE_ENTRY_BYTES, e, sizeof e);
			}
			(void)firetone_add(f, e);
		}
		return firetone_ready(f);
	}
	return 0;
}

void firetone_area_mutes(firetone_read_t read, void *ctx, uint8_t *map, uint16_t map_bytes)
{
	uint16_t tones, watching;
	uint32_t crc, len;
	memset(map, 0, map_bytes);
	if (!area_header(read, ctx, &tones, &watching, &crc, &len)) {
		return;
	}
	uint32_t at = FIRETONE_HEADER_BYTES + (uint32_t)tones * FIRETONE_ENTRY_BYTES, end = FIRETONE_HEADER_BYTES + len;
	for (uint16_t w = 0; w < watching && at + FIRETONE_WATCH_BYTES <= end; w++) {
		uint8_t r[FIRETONE_WATCH_BYTES];
		if (!read(ctx, at, r, sizeof r)) {
			return;
		}
		uint32_t ch = (uint32_t)get16(r) - 1u;		// channel 0: past the map
		uint8_t mute = r[3] & 3u;
		mute = mute == 3u ? FIRETONE_MUTE_LATCH : mute == FIRETONE_MUTE_OFF ? FIRETONE_WATCHES : mute;
		if (r[2] != 0 && ch < (uint32_t)map_bytes * 4u) {
			map[ch / 4u] |= (uint8_t)(mute << ((ch & 3u) * 2u));
		}
		at += FIRETONE_WATCH_BYTES + r[2];
	}
}

static bool near(uint16_t got, uint16_t want)
{
	uint32_t d = got > want ? (uint32_t)(got - want) : (uint32_t)(want - got);
	return want != 0 && d * 1000u <= (uint32_t)want * TOL_PERMILLE;
}

static bool watched(const firetone_t *f, uint8_t i)
{
	return (f->mask >> i & 1ul) != 0;
}

// The department whose A (any, or single only) matches the pitch, the nearest; -1 when none
static int find_a(const firetone_t *f, uint16_t dhz, bool single)
{
	int best = -1;
	uint32_t best_d = UINT32_MAX;
	for (uint8_t i = 0; i < f->count; i++) {
		const firetone_entry_t *e = &f->e[i];
		if (!watched(f, i) || (single && e->b_dhz != 0) || !near(dhz, e->a_dhz)) {
			continue;
		}
		uint32_t d = dhz > e->a_dhz ? (uint32_t)(dhz - e->a_dhz) : (uint32_t)(e->a_dhz - dhz);
		if (d < best_d) {
			best_d = d;
			best = i;
		}
	}
	return best;
}

static uint8_t start(firetone_t *f, uint16_t dhz)
{
	int i = find_a(f, dhz, false);
	if (i >= 0) {
		f->state = FT_IN_A;
		f->tone_dhz = f->e[i].a_dhz;
		f->late = f->heard <= LATE_BLOCKS;
		f->blocks = 1;
		f->gap = 0;
	} else {
		f->state = FT_IDLE;
	}
	return 0;
}

static uint8_t hit(firetone_t *f, int i)
{
	f->state = FT_LATCH;
	f->gap = 0;
	return (uint8_t)(i + 1);
}

// One 100 ms block's pitch (0: no tone) through the sequence
static uint8_t step(firetone_t *f, uint16_t dhz)
{
	if (f->heard <= LATE_BLOCKS) {
		f->heard++;
	}
	switch (f->state) {
	case FT_IDLE:
		return dhz != 0 ? start(f, dhz) : 0;
	case FT_IN_A:
		if (dhz != 0 && near(dhz, f->tone_dhz)) {
			f->blocks++;
			f->gap = 0;
			// A single tone, long enough
			for (uint8_t i = 0; i < f->count; i++) {
				const firetone_entry_t *e = &f->e[i];
				if (watched(f, i) && e->b_dhz == 0 && e->a_dhz == f->tone_dhz && f->blocks * 10u >= e->a_ds * 6u) {
					return hit(f, i);
				}
			}
			return 0;
		}
		if (dhz != 0) {
			// The change to B: a department whose A was this one, held at least half its length, not much longer
			for (uint8_t i = 0; i < f->count; i++) {
				const firetone_entry_t *e = &f->e[i];
				if (watched(f, i) && e->b_dhz != 0 && e->a_dhz == f->tone_dhz && near(dhz, e->b_dhz) &&
				    (f->late || f->blocks * 2u >= e->a_ds) && f->blocks <= e->a_ds * 2u + 3u) {
					f->state = FT_IN_B;
					f->entry = (int8_t)i;
					f->blocks = 1;
					f->gap = 0;
					return 0;
				}
			}
		}
		if (++f->gap > GAP_BLOCKS) {
			return start(f, dhz);	// another tone: maybe the start of another page
		}
		return 0;
	case FT_IN_B: {
		const firetone_entry_t *e = &f->e[f->entry];
		if (dhz != 0 && near(dhz, e->b_dhz)) {
			f->gap = 0;
			if (++f->blocks * 10u >= e->b_ds * 6u) {
				return hit(f, f->entry);
			}
			return 0;
		}
		if (++f->gap > GAP_BLOCKS) {
			return start(f, dhz);
		}
		return 0;
	}
	default:	// FT_LATCH: the page was told; wait for its tone to end
		if (dhz == 0 || (f->gap != 0 && !near(dhz, f->tone_dhz))) {
			if (++f->gap > GAP_BLOCKS) {
				f->state = FT_IDLE;
				f->gap = 0;
			}
		} else {
			f->gap = 0;
		}
		return 0;
	}
}

// The block's pitch in 0.1 Hz, 0 when it isn't a steady tone
static uint16_t block_pitch(firetone_t *f)
{
	uint16_t dhz = 0;
	if (f->periods >= MIN_PERIODS && f->sum_period != 0 &&
	    (uint64_t)f->sum_jitter * 100u <= (uint64_t)f->sum_period * JITTER_MAX) {
		// rate / mean period, the period in 1/256 samples: 10 * rate * 256 * periods / sum
		uint64_t v = ((uint64_t)f->rate * 2560u * f->periods + f->sum_period / 2u) / f->sum_period;
		dhz = v >= FIRETONE_MIN_DHZ && v <= FIRETONE_MAX_DHZ ? (uint16_t)v : 0;
	}
	// The next block's hysteresis: a quarter of this one's RMS, so noise doesn't cross and a tone does
	uint32_t ms = (uint32_t)(f->energy / (f->block_n != 0 ? f->block_n : 1u));
	uint32_t rms = 0;
	for (uint32_t bit = 1u << 15; bit != 0; bit >>= 1) {	// integer square root
		uint32_t t = rms | bit;
		if (t * t <= ms) {
			rms = t;
		}
	}
	f->hyst = (int32_t)(rms / 4u) > 32 ? (int32_t)(rms / 4u) : 32;
	f->periods = 0;
	f->sum_period = f->sum_jitter = 0;
	f->prev_period = 0;
	f->energy = 0;
	f->block_n = 0;
	// The sample clock starts over each block; the last crossing moves with it
	if (f->have_last) {
		f->last_q8 -= f->pos_q8;	// before the block's start: it wraps, and the next period still comes out right
	}
	f->pos_q8 = 0;
	f->last_dhz = dhz;
	return dhz;
}

uint8_t firetone_feed(firetone_t *f, const int16_t *pcm, size_t n)
{
	uint8_t got = 0;
	if (f->mask == 0 || f->block_len == 0) {
		return 0;
	}
	for (size_t k = 0; k < n; k++) {
		int32_t x = pcm[k];
		f->dc += ((x << 8) - f->dc) >> 6;
		int32_t y = x - (f->dc >> 8);
		if (y > 32767) {
			y = 32767;
		} else if (y < -32768) {
			y = -32768;
		}
		f->energy += (uint64_t)((int64_t)y * y);
		if (y < -f->hyst) {
			f->armed = true;
		} else if (f->armed && y >= 0 && f->prev < 0) {
			// An upward zero crossing between the last sample and this one: where the line between them crosses
			uint32_t frac = (uint32_t)(((int32_t)(-f->prev) << 8) / (y - f->prev));
			uint32_t at = f->pos_q8 - 256u + frac;
			if (f->have_last) {
				uint32_t period = at - f->last_q8;
				if (period != 0 && period < 256u * 1000u) {
					if (f->prev_period != 0) {
						f->sum_jitter += period > f->prev_period ? period - f->prev_period : f->prev_period - period;
					}
					f->prev_period = period;
					f->sum_period += period;
					f->periods++;
				}
			}
			f->last_q8 = at;
			f->have_last = true;
			f->armed = false;
		}
		f->prev = (int16_t)y;
		f->pos_q8 += 256u;
		if (++f->block_n >= f->block_len) {
			uint8_t r = step(f, block_pitch(f));
			if (r != 0) {
				got = r;
			}
		}
	}
	return got;
}

#endif
