// SPDX-License-Identifier: MIT
// Copyright (c) 2026 lyra XE1POC
// From the DM32-nxdn-p25 firmware (GPL-3.0-or-later project, these files MIT): https://github.com/donttellmeimcute/DM32-nxdn-p25
// P25 voice encryption with ARC4-40, ALGID 0xAA (CONFIG_P25_ADP; docs/spec/air-encryption.md 2.6)
#ifndef RFOUNDRY_P25_ADP_H
#define RFOUNDRY_P25_ADP_H

#include "crypto/arc4.h"
#include <stdbool.h>
#include <string.h>

#define P25_ADP_KEY_BYTES 5
// Nine 11-byte IMBE words with a two-byte low-speed data interval before the ninth.
#define P25_ADP_LDU_BYTES 101
typedef struct {
	uint8_t mask[P25_ADP_LDU_BYTES];
	uint8_t pos;
} p25_adp_t;

static inline void p25_adp_start(p25_adp_t *s, const uint8_t *key, const uint8_t *mi, bool ldu2)
{
	uint8_t seed[P25_ADP_KEY_BYTES + 8];
	memcpy(seed, key, P25_ADP_KEY_BYTES);
	memcpy(seed + P25_ADP_KEY_BYTES, mi, 8);
	arc4_drop256(seed, sizeof seed, 11u + (ldu2 ? P25_ADP_LDU_BYTES : 0u), s->mask, sizeof s->mask);
	s->pos = 0;
	volatile uint8_t *wipe = seed;
	for (unsigned i = 0; i < sizeof seed; i++)
		wipe[i] = 0;
}

static inline void p25_adp_voice(p25_adp_t *s, uint8_t voice[11], bool after_lsd)
{
	if (after_lsd)
		s->pos += 2;
	for (unsigned i = 0; i < 11; i++)
		voice[i] ^= s->mask[s->pos++];
}
#endif
