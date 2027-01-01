// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// What a received DTMF string does (N2UGS): open a selective call channel, or the remote stun / kill / revive codes;
// and the selective call gate that keeps such a channel's speaker shut until its code arrives. Pure logic for the
// host tests; the radio core keeps the state.
#ifndef DTMF_SEL_H
#define DTMF_SEL_H

#include <stdbool.h>
#include <stdint.h>
#include "dtmf/dtmf_cfg.h"

#ifndef DTMF_INHIBIT_NONE
#define DTMF_INHIBIT_NONE	0u	// dtmf_cfg_t.inhibit
#define DTMF_INHIBIT_STUN	1u
#define DTMF_INHIBIT_KILL	2u
#endif

enum { DTMF_ACT_NONE, DTMF_ACT_SELCALL, DTMF_ACT_STUN, DTMF_ACT_KILL, DTMF_ACT_REVIVE };

#define DTMF_SEL_HANG_MS	5000u	// the gate stays open this long after the carrier drops

// What string s does: an exact match of a set code. Revive, then kill, then stun, then the selective call code (only
// on a channel that uses selective call)
uint8_t dtmf_sel_match(const dtmf_cfg_t *cfg, const char *s, bool selcall_channel);
// The inhibit state after an action: stun doesn't lighten a kill, revive clears either
uint8_t dtmf_sel_inhibit(uint8_t now, uint8_t act);

typedef struct {
	bool open;
	uint32_t hang_from;		// when the carrier dropped while open, 0 = it hasn't
	uint32_t hang_ms;		// how long it then stays open, 0 = DTMF_SEL_HANG_MS
} dtmf_gate_t;

void dtmf_gate_open(dtmf_gate_t *g);
void dtmf_gate_close(dtmf_gate_t *g);
// Each poll with the carrier (squelch) state: the gate closes its hang time after the carrier drops. The gate's state
bool dtmf_gate_update(dtmf_gate_t *g, bool carrier, uint32_t now_ms);

#endif
