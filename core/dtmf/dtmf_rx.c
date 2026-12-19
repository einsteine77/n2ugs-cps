// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// DTMF receive (N2UGS): see dtmf_rx.h
#include <string.h>
#include "dtmf/dtmf_rx.h"

// 2 cos(2 pi f / 8000) in Q13: 697, 770, 852, 941 Hz (rows), 1209, 1336, 1477, 1633 Hz (columns)
static const int32_t coef[8] = { 13990, 13478, 12851, 12109, 9536, 8162, 6542, 4657 };
static const char keys[16] = { '1', '2', '3', 'A', '4', '5', '6', 'B', '7', '8', '9', 'C', '*', '0', '#', 'D' };

// The samples go in at 1/128 of full scale (>> 7, at most 256 in size), so the whole loop is 32-bit (no 64-bit
// multiply per sample, which the CK803S makes a library call): a window's state is at most 205 x 256 / sin(2 pi 1633 /
// 8000) < 101000 in size, coef x state < 14000 x 101000 < 2^31, and the energy < 205 x 256^2 < 2^24
#define IN_SHIFT	7
#define IN_FS		(32767 >> IN_SHIFT)	// 255: full scale after the shift

static void win_reset(dtmf_win_t *w)
{
	memset(w, 0, sizeof(*w));
}

static int64_t power(const dtmf_win_t *w, int i)
{
	int64_t a = w->q1[i], b = w->q2[i];
	return a * a + b * b - ((a * b * coef[i]) >> 13);
}

char dtmf_rx_classify(const int64_t p[8], int64_t energy, uint16_t n)
{
	int r = 0, c = 4;
	for (int i = 1; i < 4; i++) {
		if (p[i] > p[r])
			r = i;
		if (p[4 + i] > p[c])
			c = 4 + i;
	}
	// The minimum level: a tone of amplitude A has power (n A / 2)^2; A at DTMF_RX_MIN_DBFS (-36 dB) of the shifted full
	// scale IN_FS: IN_FS / 63
	int64_t a = (int64_t)n * (IN_FS * 10 / 631) / 2;
	int64_t min = a * a;
	if (p[r] < min || p[c] < min)
		return 0;
	// Each tone 8 dB (6.3x in power) above the others of its group
	for (int i = 0; i < 4; i++) {
		if (i != r && p[i] * 63 > p[r] * 10)
			return 0;
		if (4 + i != c && p[4 + i] * 63 > p[c] * 10)
			return 0;
	}
	// Twist: the column tone from 8 dB below to 4 dB above the row tone
	if (p[c] * 63 < p[r] * 10 || p[c] * 10 > p[r] * 25)
		return 0;
	// The two tones' share of the window: a pair of steady tones carries n / 2 times the energy in power
	if (energy <= 0 || (p[r] + p[c]) * 20 < energy * (int64_t)n * 7)	// (p_r + p_c) / (energy n / 2) >= 0.7
		return 0;
	return keys[r * 4 + (c - 4)];
}

void dtmf_rx_init(dtmf_rx_t *rx)
{
	memset(rx, 0, sizeof(*rx));
}

static uint8_t end_string(dtmf_rx_t *rx)
{
	if (rx->len == 0)
		return 0;
	memcpy(rx->done, rx->str, rx->len);
	rx->done[rx->len] = '\0';
	rx->len = 0;
	rx->str[0] = '\0';
	return DTMF_RX_DONE;
}

uint8_t dtmf_rx_flush(dtmf_rx_t *rx)
{
	uint8_t r = end_string(rx);
	rx->cand = rx->held = 0;
	rx->idle = 0;
	return r;
}

// A window's result: accept, release, or nothing
static uint8_t window_done(dtmf_rx_t *rx, char d)
{
	uint8_t r = 0;
	if (d != 0 && d == rx->cand && rx->held != d) {
		rx->held = d;
		rx->digit = d;
		if (rx->len < DTMF_RX_MAX) {
			rx->str[rx->len++] = d;
			rx->str[rx->len] = '\0';
		}
		r |= DTMF_RX_DIGIT;
	}
	if (d != rx->held)
		rx->held = 0;	// the tone stopped (or changed): the next window starts the next digit
	rx->cand = d;
	if (rx->held != 0)
		rx->idle = 0;
	return r;
}

uint8_t dtmf_rx_feed(dtmf_rx_t *rx, const int16_t *s, uint16_t n)
{
	uint8_t r = 0;
	for (uint16_t k = 0; k < n; k++) {
		if (!rx->started[1] && rx->pos >= DTMF_RX_HOP)
			rx->started[1] = true;
		if (!rx->started[0])
			rx->started[0] = true;
		rx->pos++;
		int32_t x = s[k] >> IN_SHIFT;
		for (int j = 0; j < 2; j++) {
			if (!rx->started[j])
				continue;
			dtmf_win_t *w = &rx->w[j];
			for (int i = 0; i < 8; i++) {
				int32_t q = ((coef[i] * w->q1[i]) >> 13) - w->q2[i] + x;
				w->q2[i] = w->q1[i];
				w->q1[i] = q;
			}
			w->energy += x * x;
			if (++w->n == DTMF_RX_N) {
				int64_t p[8];
				for (int i = 0; i < 8; i++)
					p[i] = power(w, i);
				char d = dtmf_rx_classify(p, w->energy, DTMF_RX_N);
				win_reset(w);
				r |= window_done(rx, d);
			}
		}
		if (rx->len != 0 && rx->held == 0 && ++rx->idle >= DTMF_RX_END_MS * (DTMF_RX_RATE / 1000u))
			r |= end_string(rx);
	}
	return r;
}
