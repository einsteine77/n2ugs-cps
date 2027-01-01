// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA's channel coding for signaling (tetra_code.h). Clauses are EN 300 392-2's
#include <string.h>
#include "tetra_code.h"

uint32_t tetra_val(const uint8_t *p, unsigned pos, unsigned n)
{
	uint32_t v = 0;

	while (n--)
		v = (v << 1) | tetra_get(p, pos++);
	return v;
}

// 8.2.5.2
void tetra_scramble(uint8_t *out, unsigned n, uint32_t code)
{
	for (unsigned i = 0; i < n; i++) {
		// 1 + X + X^2 + X^4 + X^5 + X^7 + X^8 + X^10 + X^11 + X^12 + X^16 + X^22 + X^23 + X^26 + X^32
		unsigned b = tetra_pop32(code & 0xDB710641u) & 1u;

		code = (code >> 1) | ((uint32_t)b << 31);
		tetra_put(out, i, b);
	}
}

// Deinterleaved (8.2.4, factor a), the rate 2/3 puncturing of the 16-state rate 1/4 mother code undone (8.2.3.1) and
// decoded in one pass, hard decisions
bool tetra_decode(const uint8_t *coded, unsigned n, uint16_t surv[TETRA_CODE_SURV], uint8_t *out)
{
	// The mother code's four bits for a register (u_k .. u_k-4, u_k on top)
	static const uint8_t branch[32] = { 0, 15, 10, 5, 6, 9, 12, 3, 13, 2, 7, 8, 11, 4, 1, 14,
					    15, 0, 5, 10, 9, 6, 3, 12, 2, 13, 8, 7, 4, 11, 14, 1 };
	static const uint8_t pop2[4] = { 0, 1, 1, 2 };
	uint16_t metric[16], next[16];
	unsigned a = n == 432 ? 103 : n == 216 ? 101 : 11, nbits = n * 2 / 3, at = 0, st = 0;
	uint16_t crc = 0xFFFF;

	for (unsigned i = 0; i < 16; i++)
		metric[i] = i ? 0x3FFF : 0;
	for (unsigned k = 0; k < nbits; k++) {
		// Of each pair of steps, the first sent two of its four bits and the second one
		unsigned rx, mask = (k & 1u) ? 1u : 3u;
		uint16_t sv = 0;

		rx = tetra_get(coded, (a * ++at) % n);
		if (!(k & 1u))
			rx |= tetra_get(coded, (a * ++at) % n) << 1;
		for (unsigned ns = 0; ns < 16; ns++) {
			unsigned u = (ns >> 3) << 4, p = (ns << 1) & 0xEu;
			uint16_t m0 = (uint16_t)(metric[p] + pop2[(branch[u | p] ^ rx) & mask]);
			uint16_t m1 = (uint16_t)(metric[p | 1u] + pop2[(branch[u | p | 1u] ^ rx) & mask]);

			if (m1 < m0)
				sv |= (uint16_t)(1u << ns);
			next[ns] = m1 < m0 ? m1 : m0;
		}
		surv[k] = sv;
		memcpy(metric, next, sizeof metric);
	}
	for (unsigned k = nbits; k-- > 0;) {	// the tail leaves the trellis in state 0
		tetra_put(out, k, st >> 3);
		st = ((st << 1) & 0xEu) | ((surv[k] >> st) & 1u);
	}
	for (unsigned i = 0; i < nbits - 4; i++) {
		crc ^= (uint16_t)(tetra_get(out, i) << 15);
		crc = (uint16_t)((crc & 0x8000u) ? (crc * 2u) ^ 0x1021u : crc * 2u);
	}
	return crc == 0x1D0F;
}

unsigned tetra_no_fill(const uint8_t *b, unsigned start, unsigned end, bool fill)
{
	if (!fill)
		return end;
	while (end > start && !tetra_get(b, end - 1))
		end--;
	return end > start ? end - 1 : start;
}
