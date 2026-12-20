// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Baofeng DM-32UV: the band table (board.c), in its own header so a host test can check the real table
#ifndef DM32_BANDS_H
#define DM32_BANDS_H
#include "board.h"
#include "config.h"

enum {
	LOW_NFM_BAND = 2,
	BCAST_BAND = LOW_NFM_BAND + CONFIG_FM,
	BENCH_TX_BAND = BCAST_BAND + CONFIG_BCAST_FM + CONFIG_AM_RX,
	LOW_NFM_HI_HZ = 88000000,
};

static const band_t bands[] = {
	{ 136000000, 174000000, true },
	{ 400000000, 480000000, true },
#if CONFIG_FM
	[LOW_NFM_BAND] = { 66000000, LOW_NFM_HI_HZ, false },
#endif
#if CONFIG_BCAST_FM
	[BCAST_BAND] = { CONFIG_FM ? LOW_NFM_HI_HZ + 1u : 65000000u, 108000000, false },
#endif
#if CONFIG_AM_RX
	{ 108000000, 136000000, false },	// the air band, AM receive only (docs/spec/airband-and-broadcast.md 3)
#endif
	// Conducted bench tests only. The PA has no factory rating for this range.
	[BENCH_TX_BAND] = { 220000000, 230000000, true },
	{ 240000000, 270000000, false },	// UHF satellite memories are available with RX past bands off
#if CONFIG_RX_EXT
	// Receive only past the rated bands, while the user turns it on: the FD6818 band table (hardware-dm32.md 8.3). Keep these last
	{ 16000000, 65000000, false },
	{ 174000000, 400000000, false },
	{ 480000000, 1120000000, false },	// 740-1120 MHz: experimental top-band RX; no sensitivity or lock validated
#endif
};

#endif
