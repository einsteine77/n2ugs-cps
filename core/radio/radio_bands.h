// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Which mode a frequency takes: the one rule the radio core and the channel editor share
// (docs/spec/airband-and-broadcast.md 2, docs/spec/ui.md 2.1). Pure, the board descriptor aside.
#ifndef RADIO_BANDS_H
#define RADIO_BANDS_H

#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "codeplug/codeplug_modes.h"
#include "config.h"
#include "radio/radio_am.h"
#include "radio/radio_bcast.h"

// A listen band uses its own analog mode irrespective of the stored mode.
static inline bool radio_listen_band(uint32_t hz)
{
	if (board_nfm_rx_only(hz))
		return true;
#if CONFIG_AM_RX
	if (radio_am_tx_refused(hz))
		return true;
#endif
#if CONFIG_BCAST_FM
	if (radio_bcast_band(hz))
		return true;
#endif
	(void)hz;
	return false;
}

// Apply the receive-only FM profile to the working channel. A stored digital or AM tag stays on disk until edited.
static inline bool radio_apply_nfm_rx(channel_t *ch)
{
	if (!board_nfm_rx_only(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_FM;
	ch->kind = CODEPLUG_KIND_NONE;
	ch->rx_only = true;
	ch->tx_hz = ch->rx_hz;
	return true;
}

#endif
