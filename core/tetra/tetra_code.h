// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA's channel coding for signaling, the same in trunked (EN 300 392-2 8.2) and direct mode (EN 300 396-2 8.2):
// scrambling, interleaving, the punctured convolutional code and its CRC. Bits are packed, most significant first.
// Ported from portapack-tetra (pyopower)
#ifndef TETRA_CODE_H
#define TETRA_CODE_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_CODE_SURV	288		// survivors the longest block needs, one word a step

static inline unsigned tetra_get(const uint8_t *p, uint32_t i) { return (p[i >> 3] >> (7u - (i & 7u))) & 1u; }

static inline void tetra_put(uint8_t *p, uint32_t i, unsigned v)
{
	uint8_t k = (uint8_t)(0x80u >> (i & 7u));

	p[i >> 3] = v ? (uint8_t)(p[i >> 3] | k) : (uint8_t)(p[i >> 3] & ~k);
}

static inline unsigned tetra_pop32(uint32_t x)
{
	x -= (x >> 1) & 0x55555555u;
	x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
	return (((x + (x >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
}

uint32_t tetra_val(const uint8_t *p, unsigned pos, unsigned n);
// The scrambling sequence for a code: n bits from its start
void tetra_scramble(uint8_t *out, unsigned n, uint32_t code);
// A block of n coded bits, descrambled, to its n * 2 / 3 bits in out; n 120, 216 or 432. False: the CRC is wrong
bool tetra_decode(const uint8_t *coded, unsigned n, uint16_t surv[TETRA_CODE_SURV], uint8_t *out);
// A PDU's end without its fill bits (a 1 and zeros)
unsigned tetra_no_fill(const uint8_t *b, unsigned start, unsigned end, bool fill);

#endif
