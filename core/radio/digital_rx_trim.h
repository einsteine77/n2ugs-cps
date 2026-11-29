// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
#ifndef RFOUNDRY_DIGITAL_RX_TRIM_H
#define RFOUNDRY_DIGITAL_RX_TRIM_H

#include <stdint.h>
#include "config.h"

#define DIGITAL_RX_TRIM_MAX 3
#define DIGITAL_RX_TRIM_DB 6

#if CONFIG_DIGITAL_RX_TRIM
static inline uint8_t digital_rx_trim_step(uint8_t stored)
{
	return stored <= DIGITAL_RX_TRIM_MAX ? stored : 0;
}

void digital_rx_trim_set(uint8_t step);
// Apply to one decoded receive block before any UI sounds are mixed into it.
void digital_rx_trim_apply(int16_t *speaker);
#else
static inline void digital_rx_trim_apply(int16_t *speaker)
{
	(void)speaker;
}
#endif
#endif
