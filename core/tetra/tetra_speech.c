// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA speech channel decoder (tetra_speech.h), as portapack-tetra's: deinterleaving, a Viterbi decoder for the two
// protected classes (16 states, rate 1/3 mother code punctured), the CRC and the order of the speech frame's bits
#include <string.h>
#include "tetra_speech.h"

// The place in the speech frame (1 to 137) of each bit of the three classes of sensitivity
static const uint8_t class0[51] = {
	35, 36, 37, 38, 39, 40, 41, 42, 43, 47, 48, 56, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 74, 75, 83, 88, 89, 90, 91,
	92, 93, 94, 95, 96, 97, 101, 102, 110, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 128, 129, 137 };
static const uint8_t class1[56] = {
	58, 85, 112, 54, 81, 108, 135, 50, 77, 104, 131, 45, 72, 99, 126, 55, 82, 109, 136, 5, 13, 34, 8, 16, 17, 22, 23, 24,
	25, 26, 6, 14, 7, 15, 60, 87, 114, 46, 73, 100, 127, 44, 71, 98, 125, 33, 49, 76, 103, 130, 59, 86, 113, 57, 84, 111 };
static const uint8_t class2[30] = {
	18, 19, 20, 21, 31, 32, 53, 80, 107, 134, 1, 2, 3, 4, 9, 10, 11, 12, 27, 28, 29, 30, 52, 79, 106, 133, 51, 78, 105,
	132 };
// CRC bit j is the parity of class 2's bits in mask j (bit i: the i-th): two words for both frames' 60, one for 30
static const uint32_t crc_full[8][2] = {
	{ 0xC1B5D191, 0x00B79CAC }, { 0x836BA322, 0x016F3959 }, { 0x06D74644, 0x02DE72B3 }, { 0xCC1B5D19, 0x050B79CA },
	{ 0x9836BA32, 0x0A16F395 }, { 0x306D7464, 0x042DE72B }, { 0x60DAE8C8, 0x085BCE56 }, { 0xBF6CB08F, 0x0F928B9B } };
static const uint32_t crc_half[4] = { 0x07AC8F59, 0x08F591EB, 0x11EB23D6, 0x23D647AC };

static unsigned parity(uint32_t x)
{
	x ^= x >> 16;
	x ^= x >> 8;
	x ^= x >> 4;
	return (0x6996u >> (x & 15u)) & 1u;
}

static void set(uint8_t *frame, unsigned place, unsigned v)	// place from 1
{
	if (v)
		frame[(place - 1) >> 3] |= (uint8_t)(0x80u >> ((place - 1) & 7u));
}

// The i-th coded bit in the order they were coded
static unsigned coded(const uint8_t *slot, bool stolen, unsigned i)
{
	unsigned at = stolen ? 216 + 101 * (i + 1) % 216 : i % 18 * 24 + i / 18;

	return (slot[at >> 3] >> (7u - (at & 7u))) & 1u;
}

void tetra_speech_decode(const uint8_t slot[TETRA_SLOT_BYTES], bool stolen, uint16_t surv[TETRA_SPEECH_SURV],
			 uint8_t frame[2][TETRA_FRAME_BYTES], bool bad[2])
{
	// The mother code's three bits for a register (u_k .. u_k-4, u_k on top): generators 0x1F, 0x1B, 0x15
	static const uint8_t branch[32] = { 0, 7, 3, 4, 5, 2, 6, 1, 3, 4, 0, 7, 6, 1, 5, 2,
					    7, 0, 4, 3, 2, 5, 1, 6, 4, 3, 7, 0, 1, 6, 2, 5 };
	static const uint8_t pop3[8] = { 0, 1, 1, 2, 1, 2, 2, 3 };
	const unsigned frames = stolen ? 1 : 2, n1 = 56 * frames, n2 = 30 * frames, ncrc = stolen ? 4 : 8;
	const unsigned steps = n1 + n2 + ncrc + 4;
	uint8_t *f = frame[stolen ? 1 : 0];
	uint16_t metric[16], next[16];
	uint32_t c2[2] = { 0, 0 };
	unsigned at = 51 * frames, st = 0, sum = 0;

	memset(frame, 0, 2 * TETRA_FRAME_BYTES);
	for (unsigned i = 0; i < 51 * frames; i++)		// class 0 is sent as it is
		set(f + (i % frames) * TETRA_FRAME_BYTES, class0[i / frames], coded(slot, stolen, i));
	for (unsigned i = 0; i < 16; i++)
		metric[i] = i ? 0x3FFF : 0;
	for (unsigned k = 0; k < steps; k++) {
		unsigned p = k < n1 ? k & 7u : (k - n1) & 7u, rx = 0, mask;
		uint16_t sv = 0;

		// Class 1 at 2/3: two bits, one, in turn. Class 2 at 8/18 (8/17 alone): two, and a third one now and then
		if (k < n1)
			mask = (p & 1u) ? 1u : 3u;
		else
			mask = p == 0 || (p == 4 && !stolen) ? 7u : 3u;
		for (unsigned j = 0; mask >> j; j++)
			rx |= coded(slot, stolen, at++) << j;
		for (unsigned ns = 0; ns < 16; ns++) {
			unsigned u = (ns >> 3) << 4, q = (ns << 1) & 0xEu;
			uint16_t m0 = (uint16_t)(metric[q] + pop3[(branch[u | q] ^ rx) & mask]);
			uint16_t m1 = (uint16_t)(metric[q | 1u] + pop3[(branch[u | q | 1u] ^ rx) & mask]);

			if (m1 < m0)
				sv |= (uint16_t)(1u << ns);
			next[ns] = m1 < m0 ? m1 : m0;
		}
		surv[k] = sv;
		memcpy(metric, next, sizeof metric);
	}
	for (unsigned k = steps; k-- > 0;) {		// the tail leaves the trellis in state 0
		unsigned bit = st >> 3;

		st = ((st << 1) & 0xEu) | ((surv[k] >> st) & 1u);
		if (k < n1) {
			set(f + (k % frames) * TETRA_FRAME_BYTES, class1[k / frames], bit);
		} else if (k < n1 + n2) {
			unsigned i = k - n1;

			set(f + (i % frames) * TETRA_FRAME_BYTES, class2[i / frames], bit);
			c2[i >> 5] |= (uint32_t)bit << (i & 31u);
		} else if (k < n1 + n2 + ncrc) {
			sum |= bit << (k - n1 - n2);
		}
	}
	bad[0] = stolen;
	bad[1] = false;
	for (unsigned j = 0; j < ncrc; j++) {
		unsigned want = stolen ? parity(c2[0] & crc_half[j]) : parity((c2[0] & crc_full[j][0]) ^ (c2[1] & crc_full[j][1]));

		if (want != ((sum >> j) & 1u))
			bad[1] = true;
	}
	bad[0] = bad[0] || bad[1];
}
