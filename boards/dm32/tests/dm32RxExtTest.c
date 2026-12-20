// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The DM-32UV's receive-only range past its bands (700, 800 and 900 MHz and up to 1120 MHz) on the board's real
// band table (boards/dm32/dm32_bands.h) and the FD6818's real band select and frequency words (drivers/rf/fd6818):
// in band for receive only while RX past bands is on, never for transmit; each frequency picks a band row and
// splits into the two 16-bit frequency registers in 10 Hz units; the reference trim keeps 32 bits at 1120 MHz
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "dm32_bands.h"
#include "rf/fd6818/fd6818.h"
#include "radio/ref_trim.h"
#include "ui/ui_freq_entry.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static bool rx_ext_on;
const board_t board = { .bands = bands, .band_count = sizeof bands / sizeof bands[0], .rx_ext_count = 3,
			.rx_ext_on = &rx_ext_on };

static const uint32_t past[] = { 770106250u, 851012500u, 935500000u, 1100000000u, 1120000000u };

int main(void)
{
	// RX past bands off: none of them tunes
	board_rx_ext_set(false);
	for (size_t i = 0; i < sizeof past / sizeof past[0]; i++)
		CHECK(!board_in_band(past[i], false) && !board_in_band(past[i], true));
	// On: receive only, and no transmit band covers them
	board_rx_ext_set(true);
	for (size_t i = 0; i < sizeof past / sizeof past[0]; i++) {
		uint32_t hz = past[i];
		CHECK(board_in_band(hz, false));
		CHECK(!board_in_band(hz, true) && board_tx_band(hz) < 0);
		// The FD6818: the top band row (from 740 MHz) or the one below it, and the 10 Hz frequency words
		uint16_t r1a = 0, r40 = 0;
		uint32_t f = (hz + 5u) / 10u;
		CHECK(fd6818_band_words(f, &r1a, &r40));
		if (hz >= 740000000u)
			CHECK(r1a == 0x1F80 && r40 == 0x3AF0);
		else
			CHECK(r1a == 0x2F50 && r40 == 0x39F0);
		uint16_t lo = (uint16_t)(f & 0xFFFFu), hi = (uint16_t)(f >> 16);
		CHECK(((uint32_t)hi << 16 | lo) * 10u == hz);
		// The reference trim at its limits stays within 32 bits and within 10 ppm of the frequency
		uint32_t up = ref_trim_tune_hz(hz, REF_TRIM_MAX_PPB), down = ref_trim_tune_hz(hz, -REF_TRIM_MAX_PPB);
		CHECK(up > hz && up - hz <= hz / 100000u + 1u);
		CHECK(down < hz && hz - down <= hz / 100000u + 1u);
	}
	CHECK(!board_in_band(1120000001u, false));
	// The keypad on this table (release config: broadcast FM and the air band on): every prefix of 851.01250,
	// 935.50000, 770.10625 and the nine-digit 1100.00000 may be typed, and each whole entry is that frequency
	static const struct { const char *digits; uint32_t hz; } typed[] = {
		{ "85101250", 851012500u }, { "93550000", 935500000u }, { "77010625", 770106250u },
		{ "110000000", 1100000000u }, { "112000000", 1120000000u },
	};
	for (size_t i = 0; i < sizeof typed / sizeof typed[0]; i++) {
		int n = (int)strlen(typed[i].digits);
		for (int k = 1; k <= n; k++)
			CHECK(ui_freq_prefix_ok(typed[i].digits, k));
		uint64_t lo, hi;
		ui_freq_entry_range(typed[i].digits, n, &lo, &hi);
		CHECK(lo == typed[i].hz && hi == typed[i].hz && board_in_band((uint32_t)lo, false));
	}
	CHECK(!ui_freq_prefix_ok("112000001", 9));	// past 1120 MHz
	// The rated bands still transmit, and the edges of the extension
	CHECK(board_in_band(146520000u, true) && board_in_band(446000000u, true));
	CHECK(board_in_band(480000001u, false) && !board_in_band(480000001u, true));
	board_rx_ext_set(false);
	CHECK(!board_in_band(851012500u, false) && board_in_band(446000000u, true));
	if (failures) {
		printf("dm32RxExtTest: %d failures\n", failures);
		return 1;
	}
	printf("dm32RxExtTest: all passed\n");
	return 0;
}
