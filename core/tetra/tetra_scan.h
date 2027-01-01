// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Copyright (c) 2026 EA1NK (the search every 12.5 kHz, for carriers off the 25 kHz raster, and its test)
// Searches and scans with the TETRA receiver, as portapack-tetra's (docs/spec/tetra.md "Searching"). For networks: the
// cells used before, then the level of every channel of a band, and the strong ones tried, the strongest first. It stays
// on the first cell, which the receiver then follows to its neighbors, or lists them all. For direct mode: a list of
// channels or a band, round and round, staying where somebody talks. The owner calls tetra_scan_tick instead of
// tetra_rx_tick, whatever runs
#ifndef TETRA_SCAN_H
#define TETRA_SCAN_H

#include "tetra_rx.h"

// Every 12.5 kHz: a carrier is on the 25 kHz raster or 12.5 kHz above it (EN 300 392-2 6.2: offsets 0, +-6.25 and +12.5
// kHz), and many networks use +12.5. Measured every 25 kHz, such a carrier showed the same level on its two neighbors and
// was tried 12.5 kHz off its center, past what the receiver pulls in (+-2.25 kHz): it was never found
#define TETRA_SCAN_CHANS	801	// 10 MHz every 12.5 kHz
#define TETRA_SCAN_STEP_HZ	12500u
#define TETRA_SCAN_FOUND	12
#define TETRA_SCAN_LIST		16
#define TETRA_SCAN_KNOWN	6

typedef enum {
	TETRA_SCAN_OFF,			// nothing: the receiver is where it was put
	TETRA_SCAN_LEVELS,		// measuring the band
	TETRA_SCAN_TRYING,		// on a channel: is it a network?
	TETRA_SCAN_DONE,		// listing: the band is through
	TETRA_SCAN_ROUND,		// direct mode: going round
	TETRA_SCAN_HOLD,		// direct mode: somebody talks here
} tetra_scan_phase_t;

typedef struct {
	uint32_t hz;			// the cell's main carrier (the one found, while the cell didn't say)
	uint16_t mcc, mnc, la;
	int8_t dbm;
	uint8_t cc;
	bool air_enc;
} tetra_scan_cell_t;

typedef struct {
	uint32_t lo, hi;		// the band; lo 0: none set
	bool again;			// network: search by itself when the cell is lost (else only when asked)
	bool stay;			// the owner tuned it: no search by itself before a cell was kept there
	uint32_t known[TETRA_SCAN_KNOWN];	// main carriers of the cells used, the latest first; 0 free. The owner keeps them
	// What it does now
	uint8_t phase;			// tetra_scan_phase_t
	uint8_t percent;
	uint8_t found_n;
	uint32_t hz;			// tuned now
	tetra_scan_cell_t found[TETRA_SCAN_FOUND];	// listing: the strongest first

	// Private from here on
	bool listing, levels_done, band;
	uint32_t since, bursts, quiet, steady;
	uint16_t n, at, strong, tried;
	uint8_t known_at;
	int16_t dbm, peak;
	int8_t level[TETRA_SCAN_CHANS];
	uint32_t list[TETRA_SCAN_LIST];
} tetra_scan_t;

// The bands TETRA uses, for a choice: the downlinks, as portapack-tetra's
typedef struct { uint32_t lo_hz, hi_hz; } tetra_band_t;
#define TETRA_BANDS		8
extern const tetra_band_t tetra_bands[TETRA_BANDS];

// The band searched: false (and no band) when it has more than TETRA_SCAN_CHANS channels
bool tetra_scan_set_band(tetra_scan_t *s, uint32_t lo_hz, uint32_t hi_hz);
// Network: the cells known, then the band, until one answers. An empty band is searched again and again
void tetra_scan_search(tetra_scan_t *s, tetra_rx_t *m, uint32_t now_ms);
// Network: the whole band, every cell listed
void tetra_scan_cells(tetra_scan_t *s, tetra_rx_t *m, uint32_t now_ms);
// Direct mode: the channels given, or the band with n 0. False where the receiver or the band can't
bool tetra_scan_direct(tetra_scan_t *s, tetra_rx_t *m, const uint32_t *hz, uint8_t n, uint32_t now_ms);
// Direct mode: leave the call it stays on
void tetra_scan_skip(tetra_scan_t *s, tetra_rx_t *m, uint32_t now_ms);
// Nothing more: the receiver stays on the channel it is on
void tetra_scan_stop(tetra_scan_t *s);
void tetra_scan_tick(tetra_scan_t *s, tetra_rx_t *m, uint32_t now_ms, int16_t rssi_dbm);

#endif
