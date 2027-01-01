// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Hytera XPT's messages (xpt.h says where the layouts are from)
#include <string.h>
#include "dmr/trunk/xpt.h"

#define CSBKO_STATUS	0x0A
#define SLCO_XPT	0x08
#define FLCO_SETUP	9
#define ID_ALL		0xFFFFFFu

static uint8_t repeater(uint8_t n) { return n <= 8 ? n : 0; }
static uint32_t id16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

bool xpt_status(const uint8_t d[12], xpt_status_t *out)
{
	// The top two bits are the bank, not a CSBK's last block and protect flags
	if (d[1] != XPT_FID || (d[0] & 0x3Fu) != CSBKO_STATUS || (d[0] >> 6) >= XPT_BANKS) {
		return false;
	}
	out->bank = d[0] >> 6;
	out->free = repeater(d[2] >> 4);
	uint16_t st = (uint16_t)(((d[2] & 0x0Fu) << 8) | d[3]);
	for (uint8_t i = 0; i < XPT_BANK; i++) {
		out->state[i] = (st >> (10u - 2u * i)) & 3u;
		out->id[i] = d[4 + i];
	}
	return true;
}

bool xpt_lc_parse(const uint8_t lc[9], xpt_lc_t *out)
{
	uint8_t flco = lc[0] & 0x3Fu;
	memset(out, 0, sizeof(*out));
	out->dst = id16(&lc[4]);
	out->src = id16(&lc[7]);
	if (flco == FLCO_SETUP && lc[1] == XPT_FID) {
		out->setup = true;
		out->slot = (lc[0] & 0x80u) != 0 ? 2 : 1;
		out->group = (lc[0] & 0x40u) != 0;
		out->rep = repeater(lc[2] >> 4);
		out->free = repeater(lc[3] >> 4);
		return out->rep != 0 && out->dst != 0;
	}
	if ((flco != 0 && flco != 3) || (lc[1] != XPT_FID && lc[1] != 0)) {
		return false;
	}
	out->group = flco == 0;
	if ((((uint32_t)lc[3] << 16) | out->dst) == ID_ALL) {
		out->dst = out->group ? XPT_GROUP_ALL : ID_ALL;	// the ETSI all-call
	}
	return true;
}

void xpt_lc_std(uint8_t lc[9])
{
	xpt_lc_t l;
	if (!xpt_lc_parse(lc, &l) || l.setup) {
		return;
	}
	lc[3] = (uint8_t)(l.dst >> 16);
	lc[4] = (uint8_t)(l.dst >> 8);
	lc[5] = (uint8_t)l.dst;
	lc[6] = 0;
}

bool xpt_slc(uint32_t slc, uint8_t *free)
{
	if (((slc >> 24) & 0x0Fu) != SLCO_XPT || ((slc >> 16) & 0xFFu) != XPT_FID) {
		return false;
	}
	*free = repeater((uint8_t)((slc >> 12) & 0x0Fu));
	return true;
}
