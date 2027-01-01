// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 by arancormonk <180709949+arancormonk@users.noreply.github.com> (mbelib-neo, GPL-2.0-or-later)
// Copyright (c) 2026 M17Forge contributors
// TETRA full rate speech decoder, ACELP (EN 300 395-2 clause 4): 137 bits to 240 samples at 8 kHz, every 30 ms.
// Needs ETSI's codebooks, which are not in this repository nor in a built image (docs/spec/tetra.md, "Voice")
#ifndef TETRA_ACELP_H
#define TETRA_ACELP_H

#include <stdint.h>
#include <stdbool.h>

#define TETRA_PCM_SAMPLES	240
#define TETRA_EXC_HIST		161		// the longest lag, 143 + 1, and the interpolation filter's 17

#define TETRA_TABLES_MAGIC	0x54545443u	// "CTTT" little-endian
#define TETRA_TABLES_VERSION	1u

// The codebooks as tools/tetra_tables.py writes them, little-endian
typedef struct {
	uint32_t magic, version;
	uint32_t len, crc;		// of what follows: CRC-32 (zlib's)
	int16_t lsp1[256][3], lsp2[512][3], lsp3[512][4];
	int16_t gain[64][2];
} tetra_tables_t;

typedef struct {
	uint8_t pitch, pulse1, pulse2, pulse3, pulse4, sign, shift, gain;
} tetra_sub_t;

typedef struct {
	const tetra_tables_t *tab;
	int16_t lsp_old[10];
	int16_t exc[TETRA_EXC_HIST + 60];	// past excitation, newest last
	int16_t syn_mem[10];			// oldest first
	int16_t energy_p, energy_c;		// Q8 log2
	uint8_t last_pitch;
	bool good_seen;
	tetra_sub_t last[4];			// the last good frame's, for a bad one
} tetra_acelp_t;

// The room an image keeps for them, filled in by tools/tetra_tables.py on the user's computer; as built, empty
const tetra_tables_t *tetra_tables_room(void);
// The codebooks are there and whole
bool tetra_tables_ok(const tetra_tables_t *t);
// At the start of a call
void tetra_acelp_reset(tetra_acelp_t *m, const tetra_tables_t *t);
// frame: 137 bits, most significant first; bad: it is not read, the last one is carried on and fades
void tetra_acelp_decode(tetra_acelp_t *m, const uint8_t *frame, bool bad, int16_t pcm[TETRA_PCM_SAMPLES]);

#endif
