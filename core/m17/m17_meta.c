// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// M17 text in the LSF's META field (m17_meta.h)
#include "m17_meta.h"

#include <string.h>

uint8_t m17_meta_text_blocks(const char *text)
{
	size_t n = text != NULL ? strlen(text) : 0;

	if (n > M17_META_TEXT_MAX)
		n = M17_META_TEXT_MAX;
	return (uint8_t)((n + M17_META_BLOCK - 1u) / M17_META_BLOCK);
}

void m17_meta_text_block(const char *text, uint8_t n, uint8_t k, uint8_t meta[M17_META_BYTES])
{
	size_t len = strlen(text), at = (size_t)k * M17_META_BLOCK;

	memset(meta, 0, M17_META_BYTES);
	meta[0] = (uint8_t)((((1u << n) - 1u) << 4) | (1u << k));
	for (size_t i = 0; i < M17_META_BLOCK && at + i < len && at + i < M17_META_TEXT_MAX; i++)
		meta[1 + i] = (uint8_t)text[at + i];
}

void m17_meta_rx_reset(m17_meta_rx_t *r)
{
	memset(r, 0, sizeof *r);
}

// The block's number and the message's count from its control byte; false when it is neither form
static bool control(uint8_t c, uint8_t *k, uint8_t *n)
{
	uint8_t hi = (uint8_t)(c >> 4), lo = (uint8_t)(c & 15u);

	// a mask of 1-4 blocks and a single bit inside it
	if ((hi == 1u || hi == 3u || hi == 7u || hi == 15u) && lo != 0 && (lo & (lo - 1u)) == 0 && (lo & hi) == lo) {
		*n = (uint8_t)(hi == 1u ? 1 : hi == 3u ? 2 : hi == 7u ? 3 : 4);
		*k = (uint8_t)(lo == 1u ? 0 : lo == 2u ? 1 : lo == 4u ? 2 : 3);
		return true;
	}
	// a count of 1-15 and a block number from 1
	if (hi != 0 && lo != 0 && lo <= hi) {
		*n = hi;
		*k = (uint8_t)(lo - 1u);
		return true;
	}
	return false;
}

bool m17_meta_rx(m17_meta_rx_t *r, const uint8_t meta[M17_META_BYTES])
{
	uint8_t k, n;

	if (!control(meta[0], &k, &n))
		return false;
	if (n > M17_META_BLOCKS)
		n = M17_META_BLOCKS;	// kept: the first four
	if (k >= n)
		return false;
	uint8_t need = (uint8_t)((1u << n) - 1u);
	if (need != r->need) {
		m17_meta_rx_reset(r);	// another message
		r->need = need;
	}
	char *t = r->text + (size_t)k * M17_META_BLOCK;
	for (unsigned i = 0; i < M17_META_BLOCK; i++) {
		uint8_t c = meta[1 + i];
		// ASCII kept; a UTF-8 lead byte as '?', its continuation bytes as nothing (a space keeps the block's place)
		t[i] = (char)(c == 0 ? 0 : c < 0x20u || c == 0x7Fu ? '?' : c < 0x80u ? c : (c & 0xC0u) == 0x80u ? ' ' : '?');
	}
	bool was = r->have == r->need;
	r->have |= (uint8_t)(1u << k);
	if (r->have != r->need)
		return false;
	// Whole: the text up to its first NUL (blocks' padding), ended
	r->text[M17_META_TEXT_MAX] = '\0';
	size_t len = 0;
	while (len < (size_t)n * M17_META_BLOCK && r->text[len] != '\0')
		len++;
	r->text[len] = '\0';
	return !was;
}
