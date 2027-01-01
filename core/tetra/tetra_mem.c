// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRA memories' stored form (tetra_mem.h)
#include <string.h>
#include "tetra_mem.h"

static void put(uint8_t *p, uint32_t v, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static uint32_t get(const uint8_t *p, unsigned n)
{
	uint32_t v = 0;

	for (unsigned i = 0; i < n; i++)
		v |= (uint32_t)p[i] << (8u * i);
	return v;
}

uint8_t tetra_mem_encode(const tetra_mem_t *m, uint8_t out[TETRA_MEM_REC])
{
	uint8_t n = m->n < TETRA_MEM_GROUPS ? m->n : TETRA_MEM_GROUPS;

	memset(out, 0, TETRA_MEM_REC);
	out[0] = TETRA_MEM_VERSION;
	out[1] = (uint8_t)(m->direct | m->filter << 1 | m->private_calls << 2);
	put(out + 2, m->hz, 4);
	for (unsigned i = 0; i < TETRA_MEM_NAME && m->name[i]; i++)
		out[6 + i] = (uint8_t)m->name[i];
	out[18] = n;
	for (unsigned i = 0; i < n; i++)
		put(out + TETRA_MEM_HEAD + 3u * i, m->group[i], 3);
	return (uint8_t)(TETRA_MEM_HEAD + 3u * n);
}

bool tetra_mem_decode(const uint8_t *b, int len, tetra_mem_t *m)
{
	memset(m, 0, sizeof *m);
	if (len < (int)TETRA_MEM_HEAD || b[0] != TETRA_MEM_VERSION || b[18] > TETRA_MEM_GROUPS ||
	    len < (int)(TETRA_MEM_HEAD + 3u * b[18]) || get(b + 2, 4) == 0)
		return false;
	m->direct = b[1] & 1u;
	m->filter = (b[1] & 2u) != 0;
	m->private_calls = (b[1] & 4u) != 0;
	m->hz = get(b + 2, 4);
	memcpy(m->name, b + 6, TETRA_MEM_NAME);
	for (unsigned i = 0; i < b[18]; i++) {
		uint32_t g = get(b + TETRA_MEM_HEAD + 3u * i, 3);

		if (g)
			m->group[m->n++] = g;
	}
	if (!m->n)
		m->filter = false;
	return true;
}
