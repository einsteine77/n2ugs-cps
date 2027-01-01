// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRA memories (docs/spec/tetra.md "Memories"): a network or a direct mode channel with a name and its groups
#ifndef TETRA_MEM_H
#define TETRA_MEM_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_MEMS		16u
#define TETRA_MEM_NAME		12u	// without the terminator
#define TETRA_MEM_GROUPS	32u	// TETRA_HEARD_MAX

typedef struct {
	char name[TETRA_MEM_NAME + 1];
	uint32_t hz;			// the main carrier, or the channel
	bool direct;
	bool filter;			// only the groups below
	bool private_calls;
	uint8_t n;
	uint32_t group[TETRA_MEM_GROUPS];
} tetra_mem_t;

// The stored record (CODEPLUG_KEY_TETRA + slot), little endian: version u8, flags u8 (bit 0 direct, 1 filter, 2 private
// calls), hz u32, name TETRA_MEM_NAME bytes (NUL padded), the groups' count u8, the groups 3 bytes each; grown by
// appending
#define TETRA_MEM_VERSION	1u
#define TETRA_MEM_HEAD		19u
#define TETRA_MEM_REC		(TETRA_MEM_HEAD + 3u * TETRA_MEM_GROUPS)
uint8_t tetra_mem_encode(const tetra_mem_t *m, uint8_t out[TETRA_MEM_REC]);
bool tetra_mem_decode(const uint8_t *b, int len, tetra_mem_t *m);

#endif
