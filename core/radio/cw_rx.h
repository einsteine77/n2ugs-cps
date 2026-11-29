// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RADIO_CW_RX_H
#define RADIO_CW_RX_H

#include <stdbool.h>
#include <stdint.h>

// RF envelope decoding for keyed carriers using fresh, unsmoothed RSSI.
// It neither recovers a BFO beat nor distinguishes the source of keying.
struct cw_rx {
	uint32_t sampled_at;
	uint32_t edge_at;
	int16_t threshold_dbm;
	uint16_t dot_ms;
	uint8_t code;
	uint8_t letters;
	uint8_t marks;
	bool initialized;
	bool keyed;
	bool complete_mark;
	bool word_pending;
};

bool cw_rx_init(struct cw_rx *rx, unsigned wpm, int16_t threshold_dbm);
// Returns a letter, a word separator, or zero. Invalid samples break continuity.
char cw_rx_sample(struct cw_rx *rx, uint32_t now_ms, int16_t rssi_dbm, bool valid);
bool cw_rx_evidence(const struct cw_rx *rx);

#endif
