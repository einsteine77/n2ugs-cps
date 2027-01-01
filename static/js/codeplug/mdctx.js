// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// MDC-1200 PTT ID on FM channels (N2UGS firmware). An FM channel's signaling ID takes the DMR ID's bytes of its record
// (open-firmware-cps.md 7.3.3.2): byte 0x27 is 0x80 | options << 4 | type (type 1: MDC-1200; options bit 0 send at the
// start of a transmission, bit 1 at its end, bit 2 decode the IDs heard), bytes 0x28-0x29 the unit ID, big endian,
// 0 for none. A channel set to send with no ID of its own sends the radio's: the settings area's key 0x7E04 (u16 LE),
// else the FM roger MDC ID set in the radio's menu.
//
// In the model an FM channel carries mdcTx (0 off, 1 at the start, 2 at the end, 3 both), mdcDecode (bool) and mdcId
// (0-0xFFFF, 0: the radio's); its dmrId is 0. A signaling ID of a type this editor doesn't know stays in dmrId as read.

export const MDC_ID_KEY = 0x7E04;
const MARK = 0x80;
const TYPE_MDC = 1;
const TYPE_DTMF = 2;	// N2UGS DTMF PTT ID (dtmfsig.js): the radio's ANI; bytes 0x28-0x29 are flags, bit 0 selective call
const TYPE_CCIR = 3;	// N2UGS five-tone SelCall (selcall.js); bytes 0x28-0x29 are flags, bit 0 muted until called
const DTMF_SELCALL = 1;
const OPT_PRE = 1, OPT_POST = 2, OPT_DECODE = 4;

// After the modes are decoded (a channel of a kind keeps its unit ID in dmrId): split the plain FM channels' MDC IDs out
export function decodeChannelMdc(m) {
	for (const c of m.channels) {
		if (c.mode !== "fm" || c.kind) continue;
		const b = (c.dmrId >>> 16) & 0xFF;
		c.sel5 = 0;
		c.sel5Show = true;
		if (c.dmrId && (b & MARK) && (b & 0x0F) === TYPE_CCIR) {
			c.sel5 = c.dmrId & DTMF_SELCALL ? 2 : 1;
			c.sel5Show = ((b >> 4) & OPT_DECODE) !== 0;
			c.sel5Raw = c.dmrId;	// written back as read while nothing changes
			c.dmrId = 0;
		}
		if (c.dmrId && (b & MARK) && (b & 0x0F) === TYPE_MDC) {
			const opts = (b >> 4) & 7;
			c.mdcTx = (opts & OPT_PRE ? 1 : 0) | (opts & OPT_POST ? 2 : 0);
			c.mdcDecode = (opts & OPT_DECODE) !== 0;
			c.mdcId = c.dmrId & 0xFFFF;
			c.dmrId = 0;
			c.dtmfTx = 0;
			c.dtmfDecode = c.dtmfSelcall = false;
		} else if (c.dmrId && (b & MARK) && (b & 0x0F) === TYPE_DTMF) {
			const opts = (b >> 4) & 7;
			c.dtmfTx = (opts & OPT_PRE ? 1 : 0) | (opts & OPT_POST ? 2 : 0);
			c.dtmfDecode = (opts & OPT_DECODE) !== 0;
			c.dtmfSelcall = (c.dmrId & DTMF_SELCALL) !== 0;
			c.dtmfRaw = c.dmrId;	// written back as read while nothing changes (other flag bits kept)
			c.dmrId = 0;
			c.mdcTx = 0;
			c.mdcDecode = false;
			c.mdcId = 0;
		} else {
			c.mdcTx = 0;
			c.mdcDecode = false;
			c.mdcId = 0;
			c.dtmfTx = 0;
			c.dtmfDecode = c.dtmfSelcall = false;
		}
	}
}

// The dmrId a plain FM channel stores for its MDC settings (a channel without them: as it is)
export function mdcDmrId(c) {
	if (c.mode !== "fm" || c.kind || c.mdcTx === undefined) return c.dmrId;
	const opts = (c.mdcTx & 1 ? OPT_PRE : 0) | (c.mdcTx & 2 ? OPT_POST : 0) | (c.mdcDecode ? OPT_DECODE : 0);
	if (!opts && c.sel5) {
		const raw = c.sel5Raw ?? 0;
		const b = MARK | (((raw >>> 20) & (OPT_PRE | OPT_POST)) << 4) | (c.sel5Show ? OPT_DECODE << 4 : 0) | TYPE_CCIR;
		return (((b << 16) | (raw & 0xFFFE) | (c.sel5 === 2 ? DTMF_SELCALL : 0)) >>> 0);
	}
	if (!opts) {
		// N2UGS: a DTMF signaling ID (one type a channel: MDC wins, validation says so)
		const dopts = (c.dtmfTx & 1 ? OPT_PRE : 0) | (c.dtmfTx & 2 ? OPT_POST : 0) | (c.dtmfDecode ? OPT_DECODE : 0);
		if (!dopts && !c.dtmfSelcall) return c.dmrId;
		const flags = ((c.dtmfRaw ?? 0) & 0xFFFE) | (c.dtmfSelcall ? DTMF_SELCALL : 0);
		return ((((MARK | (dopts << 4) | TYPE_DTMF) << 16) | flags) >>> 0);
	}
	return ((((MARK | (opts << 4) | TYPE_MDC) << 16) | ((c.mdcId ?? 0) & 0xFFFF)) >>> 0);
}

export const mdcHex = (id) => (id ? id.toString(16).toUpperCase().padStart(4, "0") : "");

// "1A2B" → 0x1A2B; "" → 0; null if it isn't 1-4 hex digits
export function parseMdcId(s) {
	const v = String(s ?? "").trim().replace(/^0x/i, "");
	if (v === "") return 0;
	return /^[0-9a-f]{1,4}$/i.test(v) ? parseInt(v, 16) : null;
}

export function validateChannelMdc(m, err, warn) {
	const radio = m.general?.mdcId;
	for (const c of m.channels) {
		if (c.mode !== "fm" || c.kind) continue;
		if (c.mdcId != null && (!Number.isInteger(c.mdcId) || c.mdcId < 0 || c.mdcId > 0xFFFF))
			err("channels", c, "mdcId", "mdc_unit");
		else if (c.mdcTx && !c.mdcId && !radio) warn("channels", c, "mdcTx", "mdc_no_id");
	}
}
