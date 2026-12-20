// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The keypad's frequency digits (ui_app.c): the range of frequencies a prefix can still become, and whether a band
// of the board's table starts so. In a header so a host test checks a board's real table (tests/host/dm32RxExtTest.c)
#ifndef UI_FREQ_ENTRY_H
#define UI_FREQ_ENTRY_H
#include <stdbool.h>
#include <stdint.h>
#include "board.h"

#ifndef UI_ENTRY_MAX
#define UI_ENTRY_MAX	9	// as ui_screens.h
#endif

static inline void ui_freq_entry_range(const char *digits, int len, uint64_t *lo, uint64_t *hi)
{
	// Up to eight digits are positional from 100 MHz down to 10 Hz. A ninth changes all nine to 4+5 MHz/decimals,
	// so existing entries keep their meaning while 112000000 can express 1120.00000 MHz. 64 bits also cover invalid GHz prefixes.
	int total = len == UI_ENTRY_MAX ? UI_ENTRY_MAX : UI_ENTRY_MAX - 1;
	uint64_t v = 0, unit = 10;
	for (int i = 0; i < total; i++)
		v = v * 10u + (uint32_t)(i < len ? digits[i] - '0' : 0);
	uint64_t span = unit;
	for (int i = len; i < total; i++)
		span *= 10u;
	*lo = v * unit;
	*hi = *lo + span - unit;
}

// Some band in force can still start with these digits
static inline bool ui_freq_prefix_ok(const char *digits, int len)
{
	uint64_t lo, hi;
	ui_freq_entry_range(digits, len, &lo, &hi);
	for (int i = 0; i < board_band_count(); i++) {
		if (lo <= board.bands[i].hi_hz && hi >= board.bands[i].lo_hz)
			return true;
	}
	return false;
}

#endif
