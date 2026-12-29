// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
#ifndef RFOUNDRY_DIGITAL_RX_TRIM_H
#define RFOUNDRY_DIGITAL_RX_TRIM_H

#include <stdint.h>
#include "config.h"

#define DIGITAL_RX_TRIM_MAX 3
#define DIGITAL_RX_BOOST_MAX 2
#define DIGITAL_RX_TRIM_DB 6
// The stored step: 0 unity, 1-3 attenuation, 4-5 boost, 6 "Auto boost" (a gain that rises only for a quiet voice), 7
// "Auto level" (a gain that also falls for a loud one, so every talker plays at one level); see digital_rx_trim.c. The
// settings list and the debug link carry the last two as these out-of-range dB values, which no level can be
#define DIGITAL_RX_AUTO_STEP (DIGITAL_RX_TRIM_MAX + DIGITAL_RX_BOOST_MAX + 1)
#define DIGITAL_RX_AUTO_LEVEL_STEP (DIGITAL_RX_AUTO_STEP + 1)
#define DIGITAL_RX_AUTO_VALUE 127
#define DIGITAL_RX_AUTO_LEVEL_VALUE 126

#if CONFIG_DIGITAL_RX_TRIM
static inline uint8_t digital_rx_trim_step(uint8_t stored)
{
	return stored <= DIGITAL_RX_AUTO_LEVEL_STEP ? stored : 0;
}

// The settings list's value of a stored step: dB, or one of the two Auto values
static inline int8_t digital_rx_trim_db(uint8_t stored)
{
	uint8_t step = digital_rx_trim_step(stored);
	if (step == DIGITAL_RX_AUTO_STEP)
		return DIGITAL_RX_AUTO_VALUE;
	if (step == DIGITAL_RX_AUTO_LEVEL_STEP)
		return DIGITAL_RX_AUTO_LEVEL_VALUE;
	return (int8_t)((step <= DIGITAL_RX_TRIM_MAX ? -(int)step : step - DIGITAL_RX_TRIM_MAX) * DIGITAL_RX_TRIM_DB);
}

void digital_rx_trim_set(uint8_t step);
// Apply to one decoded receive block before any UI sounds are mixed into it.
void digital_rx_trim_apply(int16_t *speaker);
// Call just before a digital voice stream starts: the next voice begins at unity in an Auto setting
void digital_rx_trim_restart(void);
// The gain an Auto setting last applied, Q8 (256 = unity); 256 in every other setting. For tests and diagnostics
uint16_t digital_rx_trim_auto_gain(void);
#else
static inline void digital_rx_trim_restart(void) {}
static inline void digital_rx_trim_apply(int16_t *speaker)
{
	(void)speaker;
}
#endif
#endif
