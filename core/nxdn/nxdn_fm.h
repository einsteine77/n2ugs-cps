// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 14): an NXDN 4800 bit/s call as 8 kHz PCM for an FM modulator. The air interface's 4FSK
// path sends 2400 symbols/s as doubled 4800 symbols/s through the chip's DMR pulse filter, about twice as wide as
// NXDN's own filter; here each symbol is shaped with root raised cosine 0.2 at 2400 symbols/s (TS 1-A 4.4) and the
// samples go to the FM modulator instead. The call is nxdn_call_tx's (header, superframes, release), its voice the
// silence frame for now. Interrupt context safe: no allocation, fixed work per sample.
#ifndef NXDN_FM_H
#define NXDN_FM_H

#include <stdint.h>
#include <stdbool.h>
#include "nxdn.h"

#define NXDN_FM_RATE		8000u	// samples a second
#define NXDN_FM_LEAD		200u	// samples of carrier before the first symbol (25 ms): the transmitter settles
#define NXDN_FM_TAPS		8u	// the pulse's span in symbols

typedef struct {
	nxdn_call_tx_t tx;
	const uint8_t *silence;		// the voice frame sent (NXDN_EHR_BYTES)
	int16_t amp;			// PCM of an outer (+-3) symbol at its center
	bool invert;			// the modulator's sense the other way round
	volatile bool end_req;		// PTT let go: the call ends (any task)
	bool ending;
	uint8_t flush;			// symbols of nothing after the call, to empty the filter
	int8_t sym[16];			// the levels (+-1, +-3, 0 after the end), a ring by symbol index
	uint32_t have;			// symbols taken so far
	uint32_t n;			// samples made
	uint16_t lead;
	bool done;
} nxdn_fm_t;

// A call: v (VCALL) with ran, the frames' RF channel type rf (NXDN_RF_RDCH or NXDN_RF_RTCH) and extra header frames;
// amp the PCM of an outer symbol
void nxdn_fm_begin(nxdn_fm_t *m, const nxdn_vcall_t *v, uint8_t ran, uint8_t rf, uint8_t extra_heads,
		   const uint8_t *silence, int16_t amp, bool invert);
// Up to n samples into out; returns how many (0 once the call and the filter's tail are out)
uint16_t nxdn_fm_samples(nxdn_fm_t *m, int16_t *out, uint16_t n);
// PTT let go: the voice frame in hand is finished with silence, then the release frame
static inline void nxdn_fm_end(nxdn_fm_t *m) { m->end_req = true; }

#endif
