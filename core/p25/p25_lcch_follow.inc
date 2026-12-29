/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 lyra XE1POC (changes) */

enum {
	LCCH_MFID_MOTOROLA = 0x90,
	LCCH_REGROUP_ADD = 0x81, LCCH_REGROUP_DELETE = 0x89, LCCH_REGROUP_VOICE_UPDATE = 0x83,
	LCCH_REGROUP_GRANT = 0xA3, LCCH_REGROUP_GRANT_EXP = 0xA4, LCCH_REGROUP_UPDATE = 0xA5,
};

static unsigned lcch_size(const uint8_t *msg, unsigned left)
{
	if (left >= 2 && msg[1] == LCCH_MFID_MOTOROLA && msg[0] == LCCH_REGROUP_VOICE_UPDATE)
		return 7;
	switch (msg[0]) {
	case 0x40: case 0x42: case 0x61: case 0x67: case 0x70: case 0x73: case 0x74: case 0x75:
	case 0x78: case 0x79: case 0x7A: case 0x7C: case 0x7D:
		return 9;
	case 0x7B: case 0xC0: case 0xFA:
		return 11;
	case 0xC3: return 8;
	case 0xFB: return 13;
	case 0x68: case 0x6C: return left >= 2 && msg[1] == 10 ? 10 : 0;
	case 0xE8: return left >= 2 && msg[1] == 16 ? 16 : 0;
	case 0xEC: return left >= 2 && msg[1] == 13 ? 13 : 0;
	case 0x05: return 16;
	case 0x25: return 15;
	case 0x08: return left >= 2 && (msg[1] & 63u) >= 2 ? msg[1] & 63u : 0;
	default:
		return (msg[0] >> 6) == 2 && left >= 3 && (msg[2] & 63u) >= 3 ? msg[2] & 63u : 0;
	}
}

static void lcch_regroup(p25_follow_t *f, const uint8_t *msg, uint32_t now)
{
	if (f->view.state != P25_FOLLOW_CONTROL || msg[1] != LCCH_MFID_MOTOROLA)
		return;
	unsigned size = msg[2] & 63u;
	switch (msg[0]) {
	case LCCH_REGROUP_GRANT:
	case LCCH_REGROUP_GRANT_EXP: {
		unsigned group_at = msg[0] == LCCH_REGROUP_GRANT ? 6 : 8;
		if (size != group_at + 5)
			return;
		const uint8_t *addr = msg + group_at;
		f->view.blocks++;
		regroup_grant(f, P25_OP_GRP_V_GRANT, (uint16_t)(msg[4] << 8 | msg[5]),
				    (uint16_t)(addr[0] << 8 | addr[1]),
				    (uint32_t)addr[2] << 16 | (uint32_t)addr[3] << 8 | addr[4], true, msg[3], now);
		break;
	}
	case LCCH_REGROUP_UPDATE:
		if (size != 11)
			return;
		f->view.blocks++;
		if (!regroup_grant(f, P25_OP_GRP_V_UPDT, (uint16_t)(msg[3] << 8 | msg[4]),
					 (uint16_t)(msg[5] << 8 | msg[6]), 0, false, 0, now) &&
		    (msg[9] || msg[10]))
			regroup_grant(f, P25_OP_GRP_V_UPDT, (uint16_t)(msg[7] << 8 | msg[8]),
					    (uint16_t)(msg[9] << 8 | msg[10]), 0, false, 0, now);
		break;
	case LCCH_REGROUP_VOICE_UPDATE:
		f->view.blocks++;
		regroup_grant(f, P25_OP_GRP_V_UPDT, (uint16_t)(msg[5] << 8 | msg[6]),
				    (uint16_t)(msg[3] << 8 | msg[4]), 0, true, msg[2], now);
		break;
	case LCCH_REGROUP_ADD:
	case LCCH_REGROUP_DELETE: {
		bool add = msg[0] == LCCH_REGROUP_ADD;
		uint16_t sg = group_word(msg + 3);

		if (size < (add ? 7u : 5u) || size > 17u || !(size & 1u))
			return;
		f->view.blocks++;
		if (size == 5)	// no member named: the whole patch
			regroup_members(f, false, sg, msg + 3, 1, now);
		else
			regroup_members(f, add, sg, msg + 5, (size - 5) / 2, now);
		break;
	}
	default:
		break;
	}
}

static void lcch_block(p25_follow_t *f, const uint8_t *msg, uint16_t nac, uint32_t now)
{
	uint8_t blk[P25_TSBK_BYTES] = { 0 };
	int32_t inbound = -1;
	blk[0] = P25_TSBK_LB | (msg[0] & 63u);
	switch (msg[0]) {
	case 0x40: case 0x42: case 0x73: case 0x74:
	case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D:
		memcpy(blk + 2, msg + 1, 8);
		break;
	case 0xC0:
		memcpy(blk + 2, msg + 1, 3);
		memcpy(blk + 5, msg + 6, 5);
		inbound = msg[4] << 8 | msg[5];
		break;
	case 0xC3:
		blk[2] = msg[1];
		memcpy(blk + 4, msg + 2, 6);
		break;
	case LCCH_REGROUP_ADD: case LCCH_REGROUP_DELETE: case LCCH_REGROUP_VOICE_UPDATE:
	case LCCH_REGROUP_GRANT: case LCCH_REGROUP_GRANT_EXP: case LCCH_REGROUP_UPDATE:
		lcch_regroup(f, msg, now);
		return;
	case 0xFA: case 0xFB:
		memcpy(blk + 2, msg + 1, 7);
		blk[9] = msg[10];
		inbound = msg[8] << 8 | msg[9];
		break;
	case 0x61: case 0x67: {
		unsigned svc = msg[1] & 63u;
		if (svc != 1 && svc != P25_ISP_U_REG_REQ && svc != P25_ISP_GRP_AFF_REQ)
			return;
		memcpy(blk + 2, msg + 1, 8);
		if (svc == 1)
			blk[2] &= 0xC0u; // The TDMA group voice request's MCO differs from the FDMA ISP.
		break;
	}
	case 0x68: case 0x6C:
		memcpy(blk + 2, msg + 2, 8);
		break;
	case 0xEC: {
		uint32_t wacn = (uint32_t)msg[3] << 12 | (uint32_t)msg[4] << 4 | msg[5] >> 4;
		if (wacn != f->view.wacn)
			return;
		blk[2] = (uint8_t)((msg[2] & 3u) << 4 | (msg[5] & 15u));
		memcpy(blk + 3, msg + 6, 7);
		break;
	}
	case 0xE8: {
		uint32_t wacn = (uint32_t)msg[7] << 12 | (uint32_t)msg[8] << 4 | msg[9] >> 4;
		uint16_t sysid = (uint16_t)((msg[9] & 15u) << 8 | msg[10]);
		uint16_t group = (uint16_t)(msg[11] << 8 | msg[12]);
		if (wacn != f->view.wacn || sysid != f->view.sysid || group != f->cfg->talk_group)
			return;
		memcpy(blk + 2, msg + 2, 5);
		memcpy(blk + 7, msg + 13, 3);
		break;
	}
	default:
		return;
	}
	f->view.blocks++;
	on_block(f, blk, inbound, nac, now);
}

void p25_follow_lcch(p25_follow_t *f, const uint8_t pdu[21], uint32_t now)
{
	if (f->tuning || !f->view.cc_tdma || (pdu[0] & 0xE1u) ||
	    (f->view.state != P25_FOLLOW_HUNT && f->view.state != P25_FOLLOW_CONTROL))
		return;
	uint16_t nac = (uint16_t)(pdu[19] << 4 | pdu[20] >> 4);
	if (f->view.state == P25_FOLLOW_CONTROL && nac != f->view.nac)
		return;
	view_begin(f);
	if (f->view.state == P25_FOLLOW_CONTROL) {
		f->t_good = now;
		if (f->phase == PH_LCCH_RETURN)
			f->phase = PH_IDENT;
	} else if (f->phase == PH_DWELL && (f->cfg->nac == P25_NAC_ANY || f->cfg->nac == nac)) {
		f->phase = PH_IDENT;
		f->t_state = now;
	}
	// shortcut: skip unknown/message fragments until an extended control service is needed.
	for (unsigned at = 1; at < 19 && !f->tuning && f->view.cc_tdma && f->view.state != P25_FOLLOW_VOICE;) {
		const uint8_t *msg = pdu + at;
		unsigned left = 19 - at;
		unsigned size = lcch_size(msg, left);
		if (!size || size > left)
			break;
		if (msg[0] == 0x05 || msg[0] == 0x25) {
			unsigned step = msg[0] == 0x05 ? 5 : 7;
			for (unsigned offset = 1; offset < size && !f->tuning && f->view.state != P25_FOLLOW_VOICE;
			     offset += step) {
				const uint8_t *call = msg + offset;
				uint8_t grant[8] = { 0xC3, call[0], call[1], call[2], 0, 0, call[step - 2], call[step - 1] };
				lcch_block(f, grant, nac, now);
			}
		} else {
			lcch_block(f, msg, nac, now);
		}
		at += size;
	}
	view_end(f);
}
