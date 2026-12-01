// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The styles' power words (core/ui/ui_screens.h ui_w2_power_word; docs/spec/w2wfp.md's layout table): D while the
// channel takes the radio's own power, else L, M or H across the board's levels, the lowest L and the highest H
#include <stdio.h>
#include <string.h>
#include "ui/ui_screens.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

// Every level of a board with count levels, against the word it must read, for a channel whose record names the level
static void levels(uint8_t count, const char *const *want)
{
	for (uint8_t l = 0; l < count; l++) {
		const char *got = ui_w2_power_word(l, count, l, 0);
		if (strcmp(got, want[l]) != 0) {
			printf("FAIL %u levels, level %u: \"%s\", want \"%s\"\n", (unsigned)count, (unsigned)l, got, want[l]);
			failures++;
		}
	}
}

int main(void)
{
	// A channel whose record asks for the default level, with no temporary change in force, reads D wherever the radio
	// lands: that is what makes D reach the screen (ui_w2_facts passes the record's power and the view's temp bits)
	static const uint8_t counts[] = { 2, 5, 9 };
	for (size_t i = 0; i < sizeof counts / sizeof counts[0]; i++) {
		for (uint8_t l = 0; l < counts[i]; l++)
			CHECK(strcmp(ui_w2_power_word(l, counts[i], CODEPLUG_POWER_DEFAULT, 0), "D") == 0);
	}
	// A temporary power change (the power key) names the level, though the record still says default
	CHECK(strcmp(ui_w2_power_word(0, 5, CODEPLUG_POWER_DEFAULT, RADIO_TEMP_POWER), "L") == 0);
	CHECK(strcmp(ui_w2_power_word(2, 5, CODEPLUG_POWER_DEFAULT, RADIO_TEMP_POWER), "M") == 0);
	CHECK(strcmp(ui_w2_power_word(4, 5, CODEPLUG_POWER_DEFAULT, RADIO_TEMP_POWER), "H") == 0);
	// ... while the other temporary changes (squelch, bandwidth, ...) leave a default channel reading D
	CHECK(strcmp(ui_w2_power_word(4, 9, CODEPLUG_POWER_DEFAULT, 0xFEu), "D") == 0);
	// A level the record names reads its letter with or without a temporary change beside it
	CHECK(strcmp(ui_w2_power_word(8, 9, 8, 0), "H") == 0);
	CHECK(strcmp(ui_w2_power_word(8, 9, 8, RADIO_TEMP_POWER), "H") == 0);
	CHECK(strcmp(ui_w2_power_word(0, 5, 0, 0), "L") == 0);
	// The level counts the styles run on: a two level radio, a five level one and a nine level one
	static const char *const two[] = { "L", "H" };
	static const char *const five[] = { "L", "L", "M", "M", "H" };
	static const char *const nine[] = { "L", "L", "L", "L", "M", "M", "M", "M", "H" };
	levels(2, two);
	levels(5, five);
	levels(9, nine);
	// The ends hold: a level past the board's top reads H, a board with one level (or none to choose) has only its top
	CHECK(strcmp(ui_w2_power_word(9, 5, 9, 0), "H") == 0);
	CHECK(strcmp(ui_w2_power_word(255, 9, 8, 0), "H") == 0);
	CHECK(strcmp(ui_w2_power_word(0, 1, 0, 0), "H") == 0);
	CHECK(strcmp(ui_w2_power_word(0, 0, 0, 0), "H") == 0);
	// The word fits ui_w2_facts_t.power: four bytes, so three characters at most
	for (uint8_t l = 0; l < 9; l++)
		CHECK(strlen(ui_w2_power_word(l, 9, l, 0)) <= 3);
	CHECK(strlen(ui_w2_power_word(0, 9, CODEPLUG_POWER_DEFAULT, 0)) <= 3);
	if (failures) {
		printf("w2PowerTest: %d failures\n", failures);
		return 1;
	}
	printf("w2PowerTest: all passed\n");
	return 0;
}
