// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// CCIR five-tone selective calling (N2UGS): see ccir.h
#include <string.h>
#include "dtmf/ccir.h"

static const char names[CCIR_TONES] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'E' };
static const uint16_t hz[CCIR_TONES] = { 1981, 1124, 1197, 1275, 1358, 1446, 1540, 1640, 1747, 1860, 2400, 2110 };
// 2 cos(2 pi f / 8000) in Q13
static const int32_t coef[CCIR_TONES] = {
	244, 10404, 9661, 8833, 7916, 6906, 5791, 4571, 3234, 1798, -5063, -1414,
};

// --- The settings record, version 1: u8 1, five ASCII digits (NULs: no ID), u8 tone ms, u16 little endian lead-in ms ---

void ccir_cfg_parse(ccir_cfg_t *c, const uint8_t *v, int len)
{
	memset(c, 0, sizeof(*c));
	c->tone_ms = CCIR_TONE_DEFAULT_MS;
	c->lead_ms = CCIR_LEAD_DEFAULT_MS;
	if (len < (int)CCIR_REC_LEN || v[0] != 1u)
		return;		// absent, short or a later version
	memcpy(c->id, v + 1, CCIR_ID_LEN);
	if (!ccir_id_ok(c->id, false))
		memset(c->id, 0, sizeof(c->id));
	if (v[6] >= CCIR_TONE_MIN_MS && v[6] <= CCIR_TONE_MAX_MS)
		c->tone_ms = v[6];
	uint16_t lead = (uint16_t)(v[7] | (v[8] << 8));
	if (lead <= CCIR_LEAD_MAX_MS)
		c->lead_ms = lead;
}

void ccir_cfg_build(const ccir_cfg_t *c, uint8_t v[CCIR_REC_LEN])
{
	v[0] = 1u;
	memcpy(v + 1, c->id, CCIR_ID_LEN);
	v[6] = c->tone_ms;
	v[7] = (uint8_t)c->lead_ms;
	v[8] = (uint8_t)(c->lead_ms >> 8);
}

// --- IDs ---

bool ccir_id_ok(const char *id, bool group)
{
	bool a = false;
	for (unsigned i = 0; i < CCIR_ID_LEN; i++) {
		if (group && id[i] == 'A' && i != 0)
			a = true;
		else if (a || id[i] < '0' || id[i] > '9')
			return false;
	}
	return id[CCIR_ID_LEN] == '\0';
}

bool ccir_match(const char *own, const char *heard)
{
	if (!ccir_id_ok(own, false) || !ccir_id_ok(heard, true))
		return false;
	for (unsigned i = 0; i < CCIR_ID_LEN; i++) {
		if (heard[i] != 'A' && heard[i] != own[i])
			return false;
	}
	return true;
}

uint16_t ccir_hz(char tone)
{
	for (unsigned i = 0; i < CCIR_TONES; i++) {
		if (names[i] == tone)
			return hz[i];
	}
	return 0;
}

bool ccir_encode(const char *id, char out[CCIR_ID_LEN])
{
	if (!ccir_id_ok(id, true))
		return false;
	for (unsigned i = 0; i < CCIR_ID_LEN; i++)
		out[i] = i != 0 && id[i] == id[i - 1] && out[i - 1] != 'E' ? 'E' : id[i];
	return true;
}

// --- Receive ---

// The samples go in at 1/128 of full scale, so the loop is 32-bit (dtmf_rx.c): a window's state is at most 160 x 256 /
// sin(2 pi 1124 / 8000) < 54000 in size, coef x state < 10405 x 54000 < 2^30, and the energy < 160 x 256^2 < 2^24
#define IN_SHIFT	7
#define IN_FS		(32767 >> IN_SHIFT)

static int64_t power(const ccir_win_t *w, unsigned i)
{
	int64_t a = w->q1[i], b = w->q2[i];
	return a * a + b * b - ((a * b * coef[i]) >> 13);
}

// The window's tone, 0 none: above -36 dBFS, 6 dB above every other, and 35 % of the window's energy (a tone 1 % off
// frequency still has 40 %; voice and noise spread theirs)
static char classify(const ccir_win_t *w)
{
	int64_t top = 0, next = 0;
	unsigned at = 0;
	for (unsigned i = 0; i < CCIR_TONES; i++) {
		int64_t p = power(w, i);
		if (p > top) {
			next = top;
			top = p;
			at = i;
		} else if (p > next) {
			next = p;
		}
	}
	const int64_t a = (int64_t)CCIR_RX_N * (IN_FS * 10 / 631) / 2;	// a tone of amplitude A has power (n A / 2)^2
	if (top < a * a || top < next * 4 || top * 40 < (int64_t)w->energy * (int64_t)CCIR_RX_N * 7)
		return 0;	// top / (energy n / 2) >= 0.35
	return names[at];
}

void ccir_rx_init(ccir_rx_t *rx)
{
	memset(rx, 0, sizeof(*rx));
	rx->skip = CCIR_RX_HOP;
}

// The call that just ended, into done. False when it isn't one
static bool finish(ccir_rx_t *rx)
{
	const char *s = rx->sym;
	const uint8_t *d = rx->dur;
	unsigned n = rx->n;
	rx->n = 0;
	rx->idle = 0;
	if (n == CCIR_ID_LEN + 1u && d[0] >= 2u * d[1]) {
		s++;		// a lead-in tone, long enough to wake a receiver that sleeps
		d++;
		n--;
	}
	if (n < 2 || n > CCIR_ID_LEN)
		return false;
	unsigned k;
	for (k = 0; k < n; k++) {
		char c = s[k];
		if (c == 'E')
			c = k == 0 ? 0 : rx->done[k - 1];
		rx->done[k] = c;
	}
	if (n < CCIR_ID_LEN) {
		// Some radios send 123AA with one long group tone in place of A and repeat
		if (s[n - 1] != 'A' || (d[n - 1] + 1u) * 2u < d[n - 2] * 3u)
			return false;
		while (k < CCIR_ID_LEN)
			rx->done[k++] = 'A';
	}
	rx->done[k] = '\0';
	return ccir_id_ok(rx->done, true);
}

static void window_done(ccir_rx_t *rx, char t)
{
	if (t != 0 && t == rx->cand && t != rx->held) {
		rx->held = t;
		// The tone before again: a dropout in it. A real repeat is sent as 'E'
		if (rx->n == 0 || rx->sym[rx->n - 1] != t) {
			if (rx->n < CCIR_RX_SYMS) {
				rx->sym[rx->n] = t;
				rx->dur[rx->n] = 1;
				rx->n++;
			}
		}
	}
	if (t != rx->held)
		rx->held = 0;
	else if (t != 0 && rx->dur[rx->n - 1] != 0xFF)
		rx->dur[rx->n - 1]++;
	rx->cand = t;
	if (rx->held != 0)
		rx->idle = 0;
}

bool ccir_rx_feed(ccir_rx_t *rx, const int16_t *s, uint16_t n)
{
	bool done = false;
	for (uint16_t k = 0; k < n; k++) {
		int32_t x = s[k] >> IN_SHIFT;
		for (unsigned j = 0; j < 2; j++) {
			ccir_win_t *w = &rx->w[j];
			if (j == 1 && rx->skip != 0) {
				rx->skip--;
				continue;
			}
			for (unsigned i = 0; i < CCIR_TONES; i++) {
				int32_t q = ((coef[i] * w->q1[i]) >> 13) - w->q2[i] + x;
				w->q2[i] = w->q1[i];
				w->q1[i] = q;
			}
			w->energy += x * x;
			if (++w->n == CCIR_RX_N) {
				window_done(rx, classify(w));
				memset(w, 0, sizeof(*w));
			}
		}
		if (rx->n != 0 && rx->held == 0 && ++rx->idle >= CCIR_RX_END_MS * 8u)
			done = finish(rx) || done;
	}
	return done;
}
