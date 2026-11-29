// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Motorola Connect Plus control channel PDUs (cp_pdu.h).
#include "cp_pdu.h"

#include <string.h>

static uint32_t addr24(const uint8_t *d)
{
	return ((uint32_t)d[0] << 16) | ((uint32_t)d[1] << 8) | d[2];
}

// The on-air logical slot field carries the LSN plus one (SDRTrunk: "always subtract 1 to get the repeater LSN")
static void set_lsn(cp_csbk_t *out, uint8_t field)
{
	out->lsn = field >= 2u ? (uint8_t)(field - 1u) : 0u;
	if (out->lsn != 0) {
		out->lcn = (uint16_t)((out->lsn - 1u) / 2u + 1u);
		out->slot = (uint8_t)((out->lsn - 1u) % 2u + 1u);
	}
}

bool cp_csbk_parse(const uint8_t pdu[12], cp_csbk_t *out)
{
	memset(out, 0, sizeof(*out));
	if (pdu[1] != CP_FID) {
		return false;
	}
	out->op = pdu[0] & 0x3Fu;
	switch (out->op) {
	case CP_OP_VOICE_USER:
		// bits 16-39 source, 40-63 talkgroup, 64-68 logical slot
		out->src = addr24(&pdu[2]);
		out->dst = addr24(&pdu[5]);
		set_lsn(out, (uint8_t)(pdu[8] >> 3));
		out->opt = pdu[9];
		break;
	case CP_OP_DATA_GRANT:
		// bits 16-39 target, 40-44 logical slot
		out->dst = addr24(&pdu[2]);
		set_lsn(out, (uint8_t)(pdu[5] >> 3));
		break;
	case CP_OP_TERMINATE:
		out->dst = addr24(&pdu[2]);
		break;
	default:
		break;
	}
	return true;
}

bool cp_slc_parse(uint32_t slc, cp_slc_t *out)
{
	uint8_t slco = (uint8_t)((slc >> 24) & 0xFu);
	if (slco != CP_SLCO_CONTROL && slco != CP_SLCO_TRAFFIC) {
		return false;
	}
	out->control = slco == CP_SLCO_CONTROL;
	out->network = (uint16_t)((slc >> 12) & 0xFFFu);
	out->site = (uint8_t)((slc >> 4) & 0xFFu);
	return true;
}

bool cp_is_control_op(uint8_t op)
{
	return op != CP_OP_TERMINATE;
}

void cp_csbk_build(uint8_t op, uint8_t pdu[12])
{
	memset(pdu, 0, 12);
	pdu[0] = (uint8_t)(0x80u | (op & 0x3Fu));	// LB set
	pdu[1] = CP_FID;
}

void cp_voice_user_build(uint32_t src, uint32_t tg, uint8_t lsn, uint8_t pdu[12])
{
	cp_csbk_build(CP_OP_VOICE_USER, pdu);
	pdu[2] = (uint8_t)(src >> 16);
	pdu[3] = (uint8_t)(src >> 8);
	pdu[4] = (uint8_t)src;
	pdu[5] = (uint8_t)(tg >> 16);
	pdu[6] = (uint8_t)(tg >> 8);
	pdu[7] = (uint8_t)tg;
	pdu[8] = (uint8_t)(((lsn + 1u) & 0x1Fu) << 3);
	pdu[9] = CP_CALL_GROUP;
}
