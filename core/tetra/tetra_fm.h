// SPDX-License-Identifier: MIT
// TETRA downlink symbols from an FM discriminator: pi/4-DQPSK (EN 300 392-2 5), 18000 symbols/s, receive only.
//
// A wide discriminator's samples are the carrier's frequency; their running sum is its phase, so the phase step of a
// symbol is the difference of that sum over one symbol: +-45 or +-135 degrees. The sum is kept modulo one turn: where
// the envelope passes next to zero a discriminator counts a whole turn too many (7 % of the symbols on a recorded
// cell), and modulo a turn that is nothing. For the same reason the tap's scale has to be known: a level tracker
// can't tell a turn from a level.
//
// Tap: 25 kHz IF, 32 kHz samples, flat to about 9 kHz, or to about 6 kHz with the board's inverse (eq).
#ifndef TETRA_FM_H
#define TETRA_FM_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_FM_SYM_RATE	18000u
#define TETRA_FM_EQ_MAX		16	// a power of two
#define TETRA_FM_PHASES		8	// sampling instants tried in a symbol while searching

// The tap: samples in, phase out, 2^32 a turn
typedef struct {
	const int16_t *eq;		// Q14, newest sample first; NULL: none
	uint8_t eq_n, eq_pos;
	int16_t eq_in[2 * TETRA_FM_EQ_MAX];	// every sample twice, TETRA_FM_EQ_MAX apart: the newest n in one piece
	uint32_t gain;			// a sample's count to phase
	uint32_t ph;
} tetra_tap_t;

typedef struct {
	tetra_tap_t tap;
	uint32_t ph[8];			// the phase at the last samples
	uint8_t at;
	uint32_t step;			// samples a symbol, Q16
	int32_t next;			// the next symbol's instant, samples from the newest one, Q16
	uint32_t last[3];		// phase at the last symbol: early, on time, late
	int32_t off;			// carrier offset as a phase step a symbol, 2^32 a turn
	int32_t tim;			// early-late average
	uint32_t err;			// average distance from the nearest step
	uint16_t n;			// symbols since the search started
	uint8_t k;			// search: the instant being tried
	bool locked;
	uint32_t s_last[TETRA_FM_PHASES];
	int32_t s_re[TETRA_FM_PHASES], s_im[TETRA_FM_PHASES];	// the steps' fourth power, summed
} tetra_fm_t;

// What tetra_fm_open and tetra_burst_open do for the tap, and the phase after one more sample
bool tetra_tap_open(tetra_tap_t *t, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n);
uint32_t tetra_tap(tetra_tap_t *t, int16_t x);
// Sine, 2^32 a turn, Q12, in 64 steps a turn; and the angle of a sum, to a 64th
int32_t tetra_sin_q12(uint32_t a);
uint32_t tetra_angle(int32_t re, int32_t im);

// counts_per_khz: the tap's samples for 1 kHz of deviation. eq: up to TETRA_FM_EQ_MAX taps, or NULL
bool tetra_fm_open(tetra_fm_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n);
// Samples in, dibits out (first bit of the pair in bit 1); out holds n * 18000 / rate + 1. Returns how many
uint16_t tetra_fm_rx(tetra_fm_t *m, const int16_t *x, uint16_t n, uint8_t *out);
// Average distance of the steps from where they belong, degrees (a random input gives 22)
uint8_t tetra_fm_err_deg(const tetra_fm_t *m);
// The carrier's offset, Hz (+-2250)
int16_t tetra_fm_off_hz(const tetra_fm_t *m);

#endif
