// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA direct mode bursts (EN 300 396-2 9.4) from an FM discriminator. Each transmitter keys up for a timeslot at a time,
// with its own timing and carrier offset, so there is no loop to keep locked as tetra_fm does: every burst is measured
// and read on its own, once all of it is in.
//
// Search: a synchronization burst has 32 symbols at one steady frequency (its frequency correction field), which on a
// discriminator is a level that stays put. Then the timeslots are known, and each is tried around its expected place
// until the channel has been quiet for 4 s.
// After portapack-tetra's burst demodulator (pyopower), which works on I/Q.
#ifndef TETRA_BURST_H
#define TETRA_BURST_H

#include "tetra_fm.h"

#define TETRA_BURST_RING	512u	// phases kept, a power of two: a burst and its margins
#define TETRA_BURST_RATE_MAX	36000u

typedef enum {
	TETRA_BURST_SYNC,		// synchronization burst: SCH/S, SCH/H
	TETRA_BURST_FULL,		// normal burst: one block
	TETRA_BURST_HALVES,		// normal burst: two half blocks, the first one signaling
} tetra_burst_type_t;

typedef struct {
	uint8_t type;
	uint8_t err_deg;		// average distance of its steps from where they belong, degrees
	int16_t off_hz;			// the transmitter's carrier offset
	uint32_t at;			// the timeslot's start, samples since tetra_burst_open (wraps)
	uint8_t bits[64];		// the timeslot's 510 bits, most significant first: 34 of guard, then the burst
} tetra_burst_t;

typedef void (*tetra_burst_fn)(void *ctx, const tetra_burst_t *b);

typedef struct {
	bool locked;			// the timeslots are known
	uint32_t bursts;

	// Private from here on
	tetra_burst_fn fn;
	void *ctx;
	tetra_tap_t tap;
	uint32_t step;			// samples a symbol, Q16
	uint32_t w;			// samples so far
	uint32_t grid;			// the next timeslot's start, samples
	uint16_t grid_q16, idle;	// its fraction; empty timeslots in a row
	uint32_t found;			// a frequency correction field's burst: its timeslot's start
	uint32_t found_miss;		// how far from steady that field was
	uint32_t run_at, run_miss;	// the steadiest of the samples in a row that look like one
	bool pending;
	uint8_t apart;			// samples between the instants compared
	uint8_t steady;			// how many they are
	uint16_t ph[TETRA_BURST_RING];	// 2^16 is a turn
} tetra_burst_rx_t;

// As tetra_fm_open; rate_hz up to TETRA_BURST_RATE_MAX
bool tetra_burst_open(tetra_burst_rx_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
		      tetra_burst_fn fn, void *ctx);
// A new channel: search again
void tetra_burst_restart(tetra_burst_rx_t *m);
void tetra_burst_rx(tetra_burst_rx_t *m, const int16_t *x, uint16_t n);
// Timeslots between two bursts
int32_t tetra_burst_slots(const tetra_burst_rx_t *m, uint32_t from, uint32_t to);

#endif
