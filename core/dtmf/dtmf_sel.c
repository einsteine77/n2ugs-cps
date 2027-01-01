// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// DTMF selective call and remote codes (N2UGS): see dtmf_sel.h
#include <string.h>
#include "dtmf/dtmf_sel.h"

static bool is(const char *code, const char *s)
{
	return code[0] != '\0' && strcmp(code, s) == 0;
}

uint8_t dtmf_sel_match(const dtmf_cfg_t *cfg, const char *s, bool selcall_channel)
{
	if (cfg == NULL || s == NULL || s[0] == '\0')
		return DTMF_ACT_NONE;
	if (is(cfg->revive, s))
		return DTMF_ACT_REVIVE;
	if (is(cfg->kill, s))
		return DTMF_ACT_KILL;
	if (is(cfg->stun, s))
		return DTMF_ACT_STUN;
	if (selcall_channel && is(cfg->selcall, s))
		return DTMF_ACT_SELCALL;
	return DTMF_ACT_NONE;
}

uint8_t dtmf_sel_inhibit(uint8_t now, uint8_t act)
{
	switch (act) {
	case DTMF_ACT_REVIVE: return DTMF_INHIBIT_NONE;
	case DTMF_ACT_KILL: return DTMF_INHIBIT_KILL;
	case DTMF_ACT_STUN: return now == DTMF_INHIBIT_KILL ? DTMF_INHIBIT_KILL : DTMF_INHIBIT_STUN;
	default: return now;
	}
}

void dtmf_gate_open(dtmf_gate_t *g)
{
	g->open = true;
	g->hang_from = 0;
}

void dtmf_gate_close(dtmf_gate_t *g)
{
	g->open = false;
	g->hang_from = 0;
}

bool dtmf_gate_update(dtmf_gate_t *g, bool carrier, uint32_t now_ms)
{
	if (!g->open)
		return false;
	if (carrier) {
		g->hang_from = 0;
	} else if (g->hang_from == 0) {
		g->hang_from = now_ms != 0 ? now_ms : 1;
	} else if (now_ms - g->hang_from >= (g->hang_ms != 0 ? g->hang_ms : DTMF_SEL_HANG_MS)) {
		dtmf_gate_close(g);
	}
	return g->open;
}
