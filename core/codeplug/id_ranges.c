// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// ID ranges (N2UGS): see id_ranges.h
#include "codeplug/id_ranges.h"

#include <string.h>

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_add(uint32_t crc, const uint8_t *p, uint32_t n)
{
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
		}
	}
	return crc;
}

uint16_t idrange_check(idrange_read_t read, void *ctx)
{
	uint8_t h[IDRANGE_HDR];
	if (!read(ctx, 0, h, sizeof h) || memcmp(h, "RFIR", 4) != 0 || h[4] != 1u || h[5] != IDRANGE_REC) {
		return 0;
	}
	uint16_t n = (uint16_t)(h[6] | (h[7] << 8));
	if (n == 0 || n > IDRANGE_MAX) {
		return 0;
	}
	uint32_t crc = 0xFFFFFFFFu, left = (uint32_t)n * IDRANGE_REC, off = IDRANGE_HDR;
	uint8_t buf[96];
	while (left != 0) {
		uint32_t k = left < sizeof buf ? left : sizeof buf;
		if (!read(ctx, off, buf, k)) {
			return 0;
		}
		crc = crc32_add(crc, buf, k);
		off += k;
		left -= k;
	}
	return ~crc == get32(&h[8]) ? n : 0;
}

bool idrange_name(idrange_read_t read, void *ctx, uint16_t n, uint32_t id, char *out)
{
	out[0] = '\0';
	if (id == 0 || id > IDRANGE_ID_MAX || n > IDRANGE_MAX) {
		return false;
	}
	uint32_t best_span = 0;
	bool found = false;
	uint8_t buf[4u * IDRANGE_REC];
	for (uint16_t i = 0; i < n; i += 4u) {
		uint16_t k = (uint16_t)((uint32_t)n - i < 4u ? (uint32_t)n - i : 4u);
		if (!read(ctx, IDRANGE_HDR + (uint32_t)i * IDRANGE_REC, buf, (uint32_t)k * IDRANGE_REC)) {
			return found;
		}
		for (uint16_t j = 0; j < k; j++) {
			const uint8_t *r = &buf[j * IDRANGE_REC];
			uint32_t lo = get32(r), hi = get32(r + 4);
			bool named = r[8] != 0 && r[8] != 0xFF;
			if (lo == 0 || lo > hi || hi > IDRANGE_ID_MAX || id < lo || id > hi || !named) {
				continue;
			}
			uint32_t span = hi - lo;
			if (!found || span < best_span) {	// the narrowest; the first of equal ones
				found = true;
				best_span = span;
				memcpy(out, r + 8, IDRANGE_NAME);
				out[IDRANGE_NAME] = '\0';
			}
		}
	}
	return found;
}
