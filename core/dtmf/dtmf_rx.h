// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// DTMF receive (N2UGS): touch tones decoded from an FM channel's receive audio at 8000 samples/s, and the strings they
// spell.
//
// Detection: the eight DTMF tones are measured with the Goertzel algorithm over 205-sample (25.6 ms) windows, two sets
// of windows half a window apart, so a result comes every 12.8 ms. A window holds a digit when the strongest row tone
// and the strongest column tone are both above DTMF_RX_MIN_DBFS, each beats the other tones of its group by 8 dB, the
// column tone is between 8 dB below and 4 dB above the row tone (twist), and the two tones carry at least 70 % of the
// window's energy (voice, music and noise spread theirs, so they don't). A digit is accepted after two windows in a
// row agree (about 40 ms of tone) and released after a window without it (about 40 ms of gap); the same digit twice
// needs that gap between. A string ends DTMF_RX_END_MS after its last digit. Integer only, no allocation: the host
// tests run it as the radio does.
#ifndef DTMF_RX_H
#define DTMF_RX_H

#include <stdbool.h>
#include <stdint.h>

#define DTMF_RX_RATE		8000u
#define DTMF_RX_N		205u	// samples a window
#define DTMF_RX_HOP		102u	// the second set starts this far into the first one's window
#define DTMF_RX_MAX		16u	// digits a string keeps
#define DTMF_RX_END_MS		600u	// no digit this long ends a string
#define DTMF_RX_MIN_DBFS	(-36)

// dtmf_rx_feed's result bits
#define DTMF_RX_DIGIT		0x01u	// a digit was accepted (dtmf_rx_t.digit)
#define DTMF_RX_DONE		0x02u	// a string ended (dtmf_rx_t.done)

typedef struct {
	int32_t q1[8], q2[8];
	int32_t energy;
	uint16_t n;
} dtmf_win_t;

typedef struct {
	dtmf_win_t w[2];
	bool started[2];		// the second set starts DTMF_RX_HOP samples after the first
	uint32_t pos;			// samples fed since the reset (until the second set has started)
	char cand;			// the last window's digit, 0 none
	char held;			// the digit accepted and still sounding, 0 none
	uint32_t idle;			// samples since the last accepted digit's window, while a string is open
	char str[DTMF_RX_MAX + 1];	// the string being received
	uint8_t len;
	char digit;			// the last digit accepted
	char done[DTMF_RX_MAX + 1];	// the last string ended
} dtmf_rx_t;

void dtmf_rx_init(dtmf_rx_t *rx);
// The receive audio, in order: DTMF_RX_* bits for what happened in these samples
uint8_t dtmf_rx_feed(dtmf_rx_t *rx, const int16_t *s, uint16_t n);
// The string so far ends now (the audio stops: carrier lost, the channel changed). DTMF_RX_DONE when there was one
uint8_t dtmf_rx_flush(dtmf_rx_t *rx);

// One window's verdict from its eight tone powers and its energy (exposed for the tests): the digit, or 0
char dtmf_rx_classify(const int64_t p[8], int64_t energy, uint16_t n);

#endif
