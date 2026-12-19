// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// DTMF signaling settings (N2UGS): the radio's ANI and remote codes from the codeplug, and a remote stun or kill kept in
// the radio's settings (docs/spec/codeplug-settings.md, key CODEPLUG_KEY_FORK_DTMF)
#ifndef RFOUNDRY_DTMF_CFG_H
#define RFOUNDRY_DTMF_CFG_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
	char ani[17];          // this radio's ANI / PTT ID digits ("" = none)
	char selcall[17];      // code that opens a selcall channel ("" = none)
	char stun[17], kill[17], revive[17];   // remote codes ("" = disabled)
	uint8_t tone_ms, gap_ms; // TX timing (default 80/80)
	uint8_t inhibit;       // persisted: 0 none, 1 stunned, 2 killed
} dtmf_cfg_t;
const dtmf_cfg_t *dtmf_cfg(void);
void dtmf_cfg_set_inhibit(uint8_t v);  // persists
// per channel (in the radio's channel struct): uint8_t dtmf_pttid (0 off,1 BOT,2 EOT,3 both); bool dtmf_decode; bool dtmf_selcall

#endif
