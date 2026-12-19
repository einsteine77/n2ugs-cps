// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
#include <stddef.h>
#include "dtmf/dtmf_seq.h"

static char up(char c)
{
	return c >= 'a' && c <= 'd' ? (char)(c - 'a' + 'A') : c;
}

static bool sendable(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'D') || c == '*' || c == '#';
}

uint8_t dtmf_seq_clean(const char *s, char *out)
{
	uint8_t n = 0;
	for (; s != NULL && *s != '\0' && n < DTMF_SEQ_MAX; s++) {
		char c = up(*s);
		if (sendable(c))
			out[n++] = c;
	}
	out[n] = '\0';
	return n;
}

static uint8_t ms_or(uint8_t v, uint8_t def)
{
	return v >= DTMF_TIME_MIN_MS ? v : def;
}

bool dtmf_seq_start(dtmf_seq_t *q, const char *s, uint8_t tone_ms, uint8_t gap_ms, uint32_t now_ms)
{
	q->active = q->on = false;
	q->next = 0;
	if (dtmf_seq_clean(s, q->digits) == 0)
		return false;
	q->tone_ms = ms_or(tone_ms, DTMF_TONE_MS_DEFAULT);
	q->gap_ms = ms_or(gap_ms, DTMF_GAP_MS_DEFAULT);
	q->active = true;
	q->t_ms = now_ms - q->gap_ms;	// the first digit at the first poll
	return true;
}

int dtmf_seq_poll(dtmf_seq_t *q, uint32_t now_ms, char *digit)
{
	if (!q->active)
		return DTMF_SEQ_IDLE;
	uint32_t el = now_ms - q->t_ms;
	if (q->on) {
		if (el < q->tone_ms)
			return DTMF_SEQ_IDLE;
		q->on = false;
		q->t_ms = now_ms;
		return DTMF_SEQ_OFF;
	}
	if (el < q->gap_ms)
		return DTMF_SEQ_IDLE;
	if (q->digits[q->next] == '\0') {
		q->active = false;
		return DTMF_SEQ_DONE;
	}
	*digit = q->digits[q->next++];
	q->on = true;
	q->t_ms = now_ms;
	return DTMF_SEQ_ON;
}

uint32_t dtmf_seq_duration(const char *s, uint8_t tone_ms, uint8_t gap_ms)
{
	char d[DTMF_SEQ_MAX + 1];
	uint8_t n = dtmf_seq_clean(s, d);
	return (uint32_t)n * ((uint32_t)ms_or(tone_ms, DTMF_TONE_MS_DEFAULT) + ms_or(gap_ms, DTMF_GAP_MS_DEFAULT));
}
