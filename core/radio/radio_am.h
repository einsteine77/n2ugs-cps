// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// AM receive (CONFIG_AM_RX; docs/spec/airband-and-broadcast.md 3): automatic in the air band, explicit on AM
// memory channels, and selectable on the VFO where the board supports it. All AM reception is receive only.
#ifndef RADIO_AM_H
#define RADIO_AM_H

#include <stdint.h>
#include <stdbool.h>
#include "codeplug/codeplug.h"

// The aeronautical VHF band (ITU Radio Regulations: 108-117.975 MHz radio navigation, 117.975-137 MHz aeronautical
// mobile), AM everywhere in the world. hi is exclusive
#define RADIO_AM_LO_HZ		108000000u
#define RADIO_AM_HI_HZ		137000000u

// Air band channel steps: 25 kHz, and the 8.33 kHz spacing (25 kHz / 3) used in Europe. RADIO_AM_STEP_833 is the
// step value that means "the 8.33 kHz grid" (radio_am_step keeps the frequency on the exact grid)
#define RADIO_AM_STEP_25K	25000u
#define RADIO_AM_STEP_833	8333u

// hz is in the air band
bool radio_am_band(uint32_t hz);
// This radio receives AM (CAP_AM_RX and board.radio->rx_am)
bool radio_am_capable(void);
// The board offers manual VFO AM at hz. Air band AM stays automatic.
bool radio_am_vfo_allowed(uint32_t hz);
// The channel (or the VFO's settings) is received in AM here: a channel of the AM kind (CODEPLUG_KIND_AM) wherever it
// is tuned, or an FM channel in the air band, on a radio that can
bool radio_am_channel(const channel_t *ch);
// A channel of the AM kind as the radio runs it: FM (the stored record is the safe stand-in of channel-modes.md 2.3),
// received in AM by radio_am_channel. False, and ch as it was, for any other channel or a radio that can't
bool radio_am_take(channel_t *ch);
// Transmitting on hz is refused because it is in the air band of a radio that receives AM there
bool radio_am_tx_refused(uint32_t hz);
// One VFO step from hz in dir with step_hz. The 8.33 kHz step moves on the exact 25/3 kHz grid (rounded to the Hz,
// snapping an off-grid frequency to the nearest grid point first); other steps add step_hz
uint32_t radio_am_step(uint32_t hz, int dir, uint32_t step_hz);

#endif
