// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// A string of DTMF digits sent one after another (N2UGS PTT ID): each digit sounds tone_ms, then gap_ms of silence.
// Pure timing, no hardware: the caller turns the pair on and off as dtmf_seq_poll says
#ifndef RFOUNDRY_DTMF_SEQ_H
#define RFOUNDRY_DTMF_SEQ_H

#include <stdint.h>
#include <stdbool.h>

#define DTMF_SEQ_MAX		16u
#define DTMF_TONE_MS_DEFAULT	80u
#define DTMF_GAP_MS_DEFAULT	80u
#define DTMF_TIME_MIN_MS	40u	// shorter is read as the default (a receiver needs about 40 ms of a pair)

typedef struct {
	char digits[DTMF_SEQ_MAX + 1];
	uint8_t next;		// the next digit's index
	uint8_t tone_ms, gap_ms;
	bool on;		// a digit sounds
	bool active;
	uint32_t t_ms;		// when the current tone or gap began
} dtmf_seq_t;

enum { DTMF_SEQ_IDLE, DTMF_SEQ_ON, DTMF_SEQ_OFF, DTMF_SEQ_DONE };

// The digits of s that DTMF can send (0-9, A-D, *, #; lower case a-d as upper), at most DTMF_SEQ_MAX: the count kept
uint8_t dtmf_seq_clean(const char *s, char *out);
// Start sending: false (and nothing to send) when s has no digit
bool dtmf_seq_start(dtmf_seq_t *q, const char *s, uint8_t tone_ms, uint8_t gap_ms, uint32_t now_ms);
// Every poll while sending: DTMF_SEQ_ON with *digit to sound, DTMF_SEQ_OFF to silence it, DTMF_SEQ_DONE once the last
// gap has passed (the sequence is then idle), else DTMF_SEQ_IDLE (nothing to change)
int dtmf_seq_poll(dtmf_seq_t *q, uint32_t now_ms, char *digit);
static inline void dtmf_seq_stop(dtmf_seq_t *q) { q->active = q->on = false; }
// The time a whole string takes, ms
uint32_t dtmf_seq_duration(const char *s, uint8_t tone_ms, uint8_t gap_ms);

#endif
