// SPDX-License-Identifier: MIT
// Copyright (c) 2026 lyra XE1POC
// From the DM32-nxdn-p25 firmware (GPL-3.0-or-later project, these files MIT): https://github.com/donttellmeimcute/DM32-nxdn-p25
// ARC4 with its first 256 octets dropped: DMR Enhanced Privacy (dmrAes.c) and P25 ADP (p25_adp.h)
#ifndef RFOUNDRY_ARC4_H
#define RFOUNDRY_ARC4_H

#include <stdint.h>

// Generate a slice of the ARC4-drop256 stream. The caller supplies the protocol's key/MI layout.
static inline void arc4_drop256(const uint8_t *seed, unsigned seed_len, unsigned skip,
				uint8_t *out, unsigned length)
{
	uint8_t s[256], j = 0;
	for (unsigned i = 0; i < sizeof s; i++)
		s[i] = (uint8_t)i;
	for (unsigned i = 0, k = 0; i < sizeof s; i++) {
		uint8_t x = s[i];
		j = (uint8_t)(j + x + seed[k]);
		s[i] = s[j];
		s[j] = x;
		if (++k == seed_len)
			k = 0;
	}
	j = 0;
	unsigned discard = 256u + skip;
	for (unsigned n = 0; n < discard + length; n++) {
		uint8_t i = (uint8_t)(n + 1), x = s[i];
		j = (uint8_t)(j + x);
		uint8_t y = s[j];
		s[i] = y;
		s[j] = x;
		if (n >= discard)
			*out++ = s[(uint8_t)(x + y)];
	}
	volatile uint8_t *wipe = s;
	for (unsigned i = 0; i < sizeof s; i++)
		wipe[i] = 0;
}
#endif
