// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// What the codeplug editor shows for each kind of record: table columns, the full form of a record, and the
// membership editor for zones and RX group lists. Setters parse what was typed and return an error text, or
// nothing when the value was taken.

import { unitHex } from "../codeplug/mdcunits.js?v=2f7643dc8e";
import { mdcHex, parseMdcId } from "../codeplug/mdctx.js?v=0279d31f35";
import { FIRE_NAME, FIRE_HZ_MIN, FIRE_HZ_MAX, FIRE_S_MAX, FIRE_PER_CHANNEL, fireDtmfOk, FIRE_DTMF_MIN, FIRE_DTMF_MAX } from "../codeplug/firetones.js?v=868c54c298";
import { ID_RANGE_NAME, ID_MAX, idRangeSize } from "../codeplug/idranges.js?v=f9fbec4b54";
import { WX_ROOM_NAME, WX_ID_MAX } from "../codeplug/wxrooms.js?v=a6464a9815";
import { h, button } from "../flasher/dom.js?v=e2c534bcab";
import { parseFreq, parseTone, mhz, CHANNEL_MAX_HZ } from "../codeplug/fields.js?v=bf17be22b4";
import { LIMITS, POWER_NAMES, DMR_PRIV, FM_SQUELCH_OPEN } from "../codeplug/records.js?v=35cfc1ecc9";
import { refNumber, listenBand, applyLowFm } from "../codeplug/model.js?v=8e54b41c33";
import { keyValid } from "../codeplug/kv.js?v=c53c22b580";
import { kindRow, kindName, offeredKinds } from "../codeplug/modes.js?v=b5c0111e64";
import { KEY_ALGS, keyAlg, p25Keys, validKeyHex, setKind } from "../codeplug/channelmodes.js?v=f2a90a5c1f";
import { specField } from "./modefields.js?v=d0798eeb21";

// --- Parsers shared by the columns and the forms ---

const name = (max) => (t) => (r, k, v) => {
	v = String(v ?? "").trim();
	if (!v) return t("editor.err.no_name");
	if (v.length > max) return t("editor.err.too_long", { max });
	r[k] = v;
};

const int = (lo, hi) => (t) => (r, k, v) => {
	const n = Number(String(v).trim());
	if (!Number.isInteger(n) || n < lo || n > hi) return t("editor.err.range", { min: lo, max: hi });
	r[k] = n;
};

// TX timeout in seconds: 0 (blank, or the default label) is the radio's own, the rest rounds up to the 15 s the
// record stores, so the form shows what will be saved
const tot = (t) => (r, k, v) => {
	const s = String(v ?? "").trim();
	if (!s || /^(0|default)$/i.test(s) || s.toLowerCase() === t("editor.tot.default").toLowerCase()) {
		r[k] = 0;
		return;
	}
	const n = Number(s);
	if (!Number.isInteger(n) || n < 1 || n > 3825) return t("editor.err.tot");
	r[k] = Math.ceil(n / 15) * 15;
};

const freq = (t, max) => (r, k, v) => {
	const hz = parseFreq(v, max);
	if (hz === null) return t("editor.err.bad_freq");
	r[k] = hz;
};

// An RX frequency in a receive-only band (model.js listenBand) makes the channel RX only, with TX on RX (no stray TX
// frequency left from before)
const rxFreq = (m, t) => (r, k, v) => {
	const err = freq(t, CHANNEL_MAX_HZ)(r, k, v);
	if (!err && ownFreqs(r) && listenBand(r.rxHz)) {
		r.rxOnly = true;
		r.txHz = r.rxHz;
		applyLowFm(m, r);
	}
	return err;
};
const listening = (value) => !!listenBand(parseFreq(value("rxHz"), CHANNEL_MAX_HZ));
const isLowFm = (r) => ownFreqs(r) && listenBand(r.rxHz) === "low_fm";
const typingLowFm = (r, value) => ownFreqs(r) &&
	listenBand(value ? parseFreq(value("rxHz"), CHANNEL_MAX_HZ) : r.rxHz) === "low_fm";

// The mode as the radio shows it: an FM channel in the air band is received in AM
// A channel of a kind (channel-modes.md): the kind's short name
// a kind's full name, or its short one where the text is missing
const kindText = (id, t) => {
	const key = `editor.mode_name.${kindRow(id)?.token}`, s = kindRow(id) ? t(key) : key;
	return s === key ? kindName(id) : s;
};
const modeText = (r, t) => {
	const band = listenBand(r.rxHz);
	if (isLowFm(r)) return "FM";
	if (r.kind) return kindText(r.kind, t);
	if (r.mode === "dmr") return "DMR";
	return band === "air" || band === "bcast" ? t(`editor.mode.${band}`) : "FM";
};

// A channel's Mode, in its form and in the table: FM, DMR and the kinds offered (modes.js), the channel's own kind too.
// The value is "fm", "dmr" or "k<kind>"
function modeColumn(m, t, features) {
	const kinds = offeredKinds(m, features);
	return {
		options: (r) => {
			const out = [["fm", "FM"], ["dmr", "DMR"], ...kinds.map((k) => [`k${k.id}`, kindText(k.id, t)])];
			if (r?.kind && !kinds.some((k) => k.id === r.kind)) out.push([`k${r.kind}`, kindText(r.kind, t)]);
			return out;
		},
		get: (r) => (r.kind ? `k${r.kind}` : r.mode),
		set: (r, v) => {
			if (v === (r.kind ? `k${r.kind}` : r.mode)) return;
			if (v.startsWith("k")) setKind(m, r, Number(v.slice(1)));
			else setKind(m, r, 0, v);
		},
	};
}
const kindMod = (r) => (r.kind ? kindRow(r.kind)?.module ?? null : null);
// A channel of a kind keeps the record's fields its module lists (a talk target, a unit ID); the rest of FM and DMR
// stays as stored and is not shown
const recordField = (r, key) => !r.kind || !!kindMod(r)?.recordFields?.includes(key);
// Frequencies of its own: a trunked kind's are its system's
const ownFreqs = (r) => !r.kind || kindMod(r)?.ownFreqs !== false;
// Receive only: for a channel of a kind, its tag's transmit allowed turned round (the record is receive only)
// A channel whose own key makes it receive only (a P25 trunked one)
const keyedRxOnly = (r) => !!(r.kind && kindRow(r.kind)?.module.rxKeyOnly && (r.params?.aes || r.params?.des || r.params?.adp));
// A kind that only receives (dPMR, AUTO, TETRA): TX follows RX, and nothing makes it transmit
const receiveOnly = (r) => !!kindMod(r)?.receiveOnly;
const rxOnlyGet = (r) => receiveOnly(r) || isLowFm(r) || keyedRxOnly(r) || (r.kind ? !r.tagTx : r.rxOnly);
const rxOnlySet = (r, v) => {
	// Column setters return an error string or nothing, never the assigned Boolean: Bulk Edit treats truthy as an error.
	if (r.kind) r.tagTx = !v && !receiveOnly(r);
	else r.rxOnly = !!v;
};

const tone = (t) => (r, k, v) => {
	const s = parseTone(v);
	if (s === null) return t("editor.err.bad_tone");
	r[k] = s;
};

const dmrId = (t) => (r, k, v) => {
	const s = String(v ?? "").trim();
	if (s === "" || s === "0") {
		r[k] = 0;
		return;
	}
	const n = Number(s);
	if (!Number.isInteger(n) || n < 1 || n > 0xFFFFFF) return t("editor.err.id_range");
	r[k] = n;
};

// A settings area key that is a number (kv.js KEYS: a uint, int, enum or id row; codeplug-settings.md 3) as typed on
// the Radio tab: {value} or {error}. Empty is an absent key (null: the radio keeps its own setting); for an ID, 0
// turns the setting off
export function parseAreaKey(row, v, t) {
	const s = String(v ?? "").trim();
	if (s === "") return { value: null };
	const n = Number(s);
	return keyValid(row, n) ? { value: n } : { error: t("editor.err.range", { min: row.min, max: row.max }) };
}

const pick = (r, k, v) => {
	r[k] = v;
};

const bool = (r, k, v) => {
	r[k] = !!v;
};

export const toneText = (v, t) => v || t("editor.none");

export function powerOptions(t) {
	const opts = [[0, t("editor.power.default")]];
	for (let n = 1; n <= 10; n++) opts.push([n, POWER_NAMES[n] ? t(`editor.power.${POWER_NAMES[n].toLowerCase()}`) : t("editor.power.level", { n: n - 1 })]);
	return opts;
}

function refOptions(list, t, label = (x) => x.name) {
	return [[null, t("editor.none")], ...list.map((x) => [x, label(x)])];
}

const refLabel = (v, t) => (v == null ? "" : typeof v === "number" ? t("editor.missing", { n: v }) : v.name);

// --- Columns per table ---

// The columns Bulk Edit can set: every editable one but the name and number, which must differ per record. None on a
// table whose members are edited in its own dialog (zones, RX lists): Bulk Edit isn't offered there
export function bulkColumns(table, m, t, { rows = [], ...opts } = {}) {
	const out = columns(table, m, t, opts).filter((c) => c.readOnly !== true && c.key !== "name" && c.key !== "number");
	if (table !== "channels" || rows.length === 0) return out;
	const first = rows[0];
	const same = rows.every((r) => first.kind ? r.kind === first.kind : !r.kind && r.mode === "dmr");
	// The whole Encryption menu of P25 channels, conventional or trunked
	const ciphers = first.kind && same ? kindRow(first.kind)?.module.fields?.().find((f) => f.ciphers) : null;
	if (ciphers) {
		const menu = cipherMenu(m, t, ciphers, opts.features ?? null);
		out.push({ key: "bulkEncryption", label: t(ciphers.label), type: "select", options: menu.options, currentBulk: menu.get, set: (r, v) => { menu.set(r, v); } });
	}
	const token = first.kind ? kindRow(first.kind)?.token.toLowerCase() : first.mode;
	const alg = ["dmr", "p25", "nxdn"].includes(token) ? KEY_ALGS.find((a) => a.token === token) : undefined;
	if (!alg || !same) return out;
	const dmr = !first.kind;
	if (dmr) out.push({
		key: "bulkDmrPrivacy", label: t("editor.col.dmr_privacy"), type: "select",
		currentBulk: (r) => `${dmrPrivacy(r)}:${dmrKeyId(r) ?? 0}`,
		options: () => dmrPrivacyChoices(t).flatMap(([kind, label]) => (kind === DMR_PRIV.default || kind === DMR_PRIV.off ? [[`${kind}:0`, label]] :
			dmrKeyOptions(m, t, kind, null).slice(1).map(([id, text]) => [`${kind}:${id}`, `${label} · ${text}`]))),
		set: (r, v) => {
			const [kind, id] = v.split(":").map(Number);
			r.dmrPrivacy = kind;
			r.dmrPrivacyKey = id;
			delete r.dmrAesKid;
		},
	});
	const choices = dmr ? [alg, KEY_ALGS.find((a) => a.token === "dmr128")] : [alg];
	for (const a of choices) {
		const is128 = a.token === "dmr128";
		const privacy = is128 ? DMR_PRIV.aes128 : DMR_PRIV.aes;
		out.push({
			key: is128 ? "bulkAes128" : "bulkAes", label: t(`editor.keys.alg.${a.token}`), type: "select",
			options: () => aesOptions(m, t, a, null, "editor.none"),
			set: (r, id) => {
				if (!dmr) {
					// None takes AES away, not another cipher the channel uses
					if (id == null && (r.params?.des || r.params?.adp)) return;
					r.params = { ...r.params, aes: id != null, keyId: id ?? 0 };
					if (token === "p25") r.params.des = r.params.adp = false;
				} else if (id != null || r.dmrPrivacy === privacy || (!is128 && r.dmrAesKid)) {
					r.dmrPrivacy = id != null ? privacy : DMR_PRIV.off;
					r.dmrPrivacyKey = id ?? 0;
					delete r.dmrAesKid;
				}
			},
		});
	}
	if (first.kind === 2) out.push(p25AliasField(t));
	return out;
}

export function columns(table, m, t, { features = null } = {}) {
	const col = (key, label, type, parse, extra = {}) => ({
		key, label: t(label), type,
		get: (r) => r[key],
		set: parse ? (r, v) => parse(r, key, v) : undefined,
		readOnly: !parse,
		...extra,
	});
	// a column of one mode only: blank and locked on a channel of the other mode (its value is kept), and on a
	// channel of a kind that doesn't use the record's field
	const only = (mode, c) => {
		const format = c.format;
		const off = (r) => r.mode !== mode || !recordField(r, c.key);
		return { ...c, readOnly: off, format: (v, r) => (off(r) ? "" : format ? format(v, r) : c.type === "select" ? c.options(r).find(([k]) => k === v)?.[1] ?? "" : v) };
	};
	const own = (c) => ({ ...c, readOnly: (r) => !ownFreqs(r) });
	const num = { key: "number", label: "#", type: "number", get: (r) => r.number, readOnly: true, width: "3.5rem", format: (v) => v ?? "–" };
	switch (table) {
	case "channels": {
		const mode = modeColumn(m, t, features);
		return [
			num,
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
			{
				...col("mode", "editor.col.mode", "select", pick), ...mode, readOnly: isLowFm,
				set: (r, v) => { if (!isLowFm(r)) mode.set(r, v); }, format: (v, r) => modeText(r, t),
			},
			own(col("rxHz", "editor.col.rx", "text", (r, k, v) => {
				// a simplex channel stays simplex: TX follows RX when they were the same
				const was = r.rxHz;
				const err = rxFreq(m, t)(r, k, v);
				if (!err && r.txHz === was) r.txHz = r.rxHz;
				return err;
			}, { format: mhz, numeric: true })),
			col("txHz", "editor.col.tx", "text", (r, k, v) => {
				if (!isLowFm(r) && !receiveOnly(r)) return freq(t, CHANNEL_MAX_HZ)(r, k, v);
			}, { format: mhz, numeric: true, readOnly: (r) => !ownFreqs(r) || isLowFm(r) || receiveOnly(r) }),
			col("power", "editor.col.power", "select", pick, { options: () => powerOptions(t) }),
			only("fm", col("bw", "editor.col.bw", "select", pick, { options: () => [[12.5, "12.5"], [25, "25"]] })),
			only("fm", col("rxTone", "editor.col.rx_tone", "text", tone(t), { format: (v) => toneText(v, t), editValue: (v) => v })),
			only("fm", col("txTone", "editor.col.tx_tone", "text", tone(t), { format: (v) => toneText(v, t), editValue: (v) => v })),
			only("dmr", col("colorCode", "editor.col.cc", "select", pick, { options: () => [...Array(16).keys()].map((n) => [n, String(n)]) })),
			only("dmr", col("timeslot", "editor.col.ts", "select", pick, { options: () => [[1, "1"], [2, "2"]] })),
			only("dmr", col("contact", "editor.col.contact", "select", pick, { options: () => refOptions(m.contacts, t), format: (v) => refLabel(v, t), sortValue: (r) => refLabel(r.contact, t) })),
			only("dmr", col("rxList", "editor.col.rx_list", "select", pick, { options: () => refOptions(m.rxLists, t), format: (v) => refLabel(v, t), sortValue: (r) => refLabel(r.rxList, t) })),
			{
				...col("rxOnly", "editor.col.rx_only", "bool", bool), get: rxOnlyGet, readOnly: (r) => isLowFm(r) || keyedRxOnly(r) || receiveOnly(r),
				set: (r, v) => { if (!isLowFm(r) && !keyedRxOnly(r)) rxOnlySet(r, v); },
			},
			col("zoneSkip", "editor.col.zone_skip", "bool", bool),
			// N2UGS: send the MDC-1200 PTT ID (the channel's own ID or the radio's, in the channel dialog)
			only("fm", col("mdcTx", "editor.col.mdc", "select", pick, { options: () => [[0, t("editor.general.off")],
				[1, t("editor.mdc.short1")], [2, t("editor.mdc.short2")], [3, t("editor.mdc.short3")]] })),
			// N2UGS: DTMF PTT ID (the radio's ANI)
			only("fm", col("dtmfTx", "editor.col.dtmf", "select", pick, { options: () => [[0, t("editor.general.off")],
				[1, t("editor.mdc.short1")], [2, t("editor.mdc.short2")], [3, t("editor.mdc.short3")]] })),
			// N2UGS: five-tone SelCall
			only("fm", col("sel5", "editor.col.sel5", "select", pick, { options: () => [0, 1, 2].map((n) => [n, t(`editor.selcall.mode${n}`)]) })),
			...((m.fireTones || []).length ? [{
				key: "fire", label: t("editor.col.fire"), type: "text", readOnly: true,
				get: (r) => {
					const on = r.mode === "fm" && !r.kind ? (r.fire || []).filter((d) => m.fireTones.includes(d)) : [];
					const groups = [...new Set(on.map((d) => d.group).filter(Boolean))];
					return on.length ? (groups.length === 1 ? `${groups[0]} (${on.length})` : on.map((d) => d.name).join(", ")) : "";
				},
			}] : []),
		];
	}
	case "mdcUnits": {
		// the list a unit is in: the shared one (every zone) or a zone's, which wins on that zone
		const zoneLabel = (z) => (z == null ? t("editor.mdc.shared") : z.gone ? t("editor.mdc.zone_gone") : z.name);
		const zoneOptions = () => {
			const gone = [...new Set(m.mdcUnits.map((u) => u.zone).filter((z) => z?.gone))];
			return [[null, t("editor.mdc.shared")], ...m.zones.map((z) => [z, z.name]), ...gone.map((z) => [z, zoneLabel(z)])];
		};
		return [
			col("zone", "editor.col.mdc_list", "select", (r, k, v) => { r[k] = v ?? null; }, {
				options: zoneOptions, format: (v) => zoneLabel(v), sortValue: (r) => (r.zone == null ? "" : zoneLabel(r.zone)),
			}),
			col("unit", "editor.col.mdc_unit", "text", (r, k, v) => {
				const s = String(v ?? "").trim().replace(/^0x/i, "");
				if (!/^[0-9a-f]{1,4}$/i.test(s)) return t("editor.err.mdc_unit");
				r[k] = parseInt(s, 16);
			}, { format: (v) => unitHex(v), sortValue: (r) => r.unit, mono: true }),
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
		];
	}
	case "fireTones": {
		// tones in Hz, one decimal; lengths in seconds, one decimal (the radio keeps tenths)
		const hz = (blank) => (r, k, v) => {
			v = String(v ?? "").trim().replace(",", ".");
			if (blank && v === "") {
				r[k] = 0;
				return;
			}
			const n = Math.round(Number(v) * 10) / 10;
			if (!Number.isFinite(n) || n < FIRE_HZ_MIN || n > FIRE_HZ_MAX) return t("editor.err.fire_hz");
			r[k] = n;
			if (k === "b" && !r.bS) r.bS = 3;
		};
		const secs = (r, k, v) => {
			const n = Math.round(Number(String(v ?? "").trim().replace(",", ".")) * 10) / 10;
			if (!Number.isFinite(n) || n < 0.1 || n > FIRE_S_MAX) return t("editor.err.fire_len");
			r[k] = n;
		};
		const fix = (v) => (v ? Number(v).toFixed(1) : "");
		// a DTMF page's code: 3 to 8 of 0-9, A-D, * and #; blank makes it a tone department again
		const dtmf = (r, k, v) => {
			v = String(v ?? "").trim().toUpperCase().replace(/\s+/g, "");
			if (v === "") {
				r[k] = "";
				if (!(r.a > 0)) Object.assign(r, { a: 349.0, b: 600.9, aS: 1.0, bS: 3.0 });
				return;
			}
			if (!fireDtmfOk(v)) return t("editor.err.fire_dtmf", { min: FIRE_DTMF_MIN, max: FIRE_DTMF_MAX });
			r[k] = v;
		};
		return [
			{ ...num, get: (r) => m.fireTones.indexOf(r) + 1 },	// the radio's department number is the order
			col("name", "editor.col.name", "text", (r, k, v) => name(FIRE_NAME)(t)(r, k, String(v ?? "").toUpperCase())),
			col("group", "editor.col.fire_group", "text", (r, k, v) => { r[k] = String(v ?? "").trim().slice(0, 40); }),
			// N2UGS: a DTMF code makes the department a DTMF page (cp33 firmware): its tones go unused
			col("dtmf", "editor.col.fire_dtmf", "text", dtmf, { mono: true }),
			col("a", "editor.col.fire_a", "text", hz(false), { format: (v, r) => (r.dtmf ? "" : fix(v)), numeric: true, readOnly: (r) => !!r.dtmf }),
			col("b", "editor.col.fire_b", "text", hz(true), { format: (v, r) => (r.dtmf ? "" : fix(v)), numeric: true, readOnly: (r) => !!r.dtmf }),
			col("aS", "editor.col.fire_as", "text", secs, { format: (v, r) => (r.dtmf ? "" : fix(v)), numeric: true, readOnly: (r) => !!r.dtmf }),
			col("bS", "editor.col.fire_bs", "text", secs, { format: (v, r) => (r.b && !r.dtmf ? fix(v) : ""), numeric: true, readOnly: (r) => !r.b || !!r.dtmf }),
			{ key: "type", label: t("editor.col.fire_type"), type: "text", readOnly: true,
				get: (r) => (r.dtmf ? t("editor.fire.dtmf_type") : r.b ? t("editor.fire.two") : t("editor.fire.long_type")) },
			{ key: "watch", label: t("editor.col.fire_watch"), type: "number", readOnly: true, width: "7rem",
				get: (r) => m.channels.filter((c) => c.mode === "fm" && !c.kind && c.fire?.includes(r)).length },
		];
	}
	case "wxRooms": {
		// N2UGS: WIRES-X favorite rooms; the radio lists them in this order
		const room = (r, k, v) => {
			const n = Number(String(v ?? "").trim());
			if (!Number.isInteger(n) || n < 1 || n > WX_ID_MAX) return t("editor.err.wx_room_id", { max: WX_ID_MAX });
			r[k] = n;
		};
		return [
			{ ...num, get: (r) => m.wxRooms.indexOf(r) + 1 },
			col("name", "editor.col.name", "text", (r, k, v) => { r[k] = String(v ?? "").trim().slice(0, WX_ROOM_NAME); }),
			col("room", "editor.col.wx_room", "text", room, { format: (v) => (Number.isInteger(v) ? String(v).padStart(5, "0") : ""), numeric: true, mono: true }),
		];
	}
	case "idRanges": {
		// N2UGS: a name for a span of unit IDs; the narrowest range holding an ID names it
		const id = (r, k, v) => {
			const n = Number(String(v ?? "").trim());
			if (!Number.isInteger(n) || n < 1 || n > ID_MAX) return t("editor.err.id_range_id", { max: ID_MAX });
			r[k] = n;
			if (k === "lo" && !(r.hi >= n)) r.hi = n;
		};
		const inside = (r) => (m.idRanges || []).filter((o) => o !== r && o.lo <= r.hi && r.lo <= o.hi)
			.map((o) => o.name).join(", ");
		return [
			{ ...num, get: (r) => m.idRanges.indexOf(r) + 1 },
			col("name", "editor.col.name", "text", name(ID_RANGE_NAME)(t)),
			col("lo", "editor.col.id_first", "text", id, { numeric: true, mono: true }),
			col("hi", "editor.col.id_last", "text", id, { numeric: true, mono: true }),
			{ key: "size", label: t("editor.col.id_count"), type: "number", readOnly: true, width: "7rem", get: (r) => idRangeSize(r) },
			{ key: "overlap", label: t("editor.col.id_overlap"), type: "text", readOnly: true, get: inside },
		];
	}
	case "zones":
		return [
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
			{ key: "count", label: t("editor.col.channels"), type: "number", readOnly: true, get: (r) => r.channels.length, width: "7rem" },
			{ key: "list", label: t("editor.col.members"), type: "text", readOnly: true, get: (r) => r.channels.map((c) => refLabel(c, t)).join(", ") },
		];
	case "contacts":
		return [
			num,
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
			col("id", "editor.col.id", "text", int(1, 0xFFFFFF)(t), { numeric: true, readOnly: false }),
			col("type", "editor.col.call_type", "select", pick, { options: () => [["group", t("editor.call.group")], ["private", t("editor.call.private")], ["all", t("editor.call.all")]] }),
			col("timeslot", "editor.col.ts_override", "select", pick, { options: () => [[0, t("editor.none")], [1, "1"], [2, "2"]] }),
		];
	case "rxLists":
		return [
			num,
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
			{ key: "count", label: t("editor.col.contacts"), type: "number", readOnly: true, get: (r) => r.contacts.length, width: "7rem" },
			{ key: "list", label: t("editor.col.members"), type: "text", readOnly: true, get: (r) => r.contacts.map((c) => refLabel(c, t)).join(", ") },
		];
	case "dtmfContacts":
		return [
			num,
			col("name", "editor.col.name", "text", name(LIMITS.name)(t)),
			col("code", "editor.col.dtmf_code", "text", (r, k, v) => {
				v = String(v ?? "").trim().toUpperCase();
				if (!/^[0-9A-D*#]{1,16}$/.test(v)) return t("editor.err.bad_dtmf");
				r[k] = v;
			}),
		];
	case "aprs":
		return [
			num,
			col("name", "editor.col.name", "text", name(LIMITS.aprsName)(t)),
			col("ssid", "editor.col.ssid", "select", pick, { options: () => [...Array(16).keys()].map((n) => [n, String(n)]) }),
			col("path1", "editor.col.path1", "text", (r, k, v) => setPath(r, k, v, t)),
			col("path2", "editor.col.path2", "text", (r, k, v) => setPath(r, k, v, t)),
			col("comment", "editor.col.comment", "text", (r, k, v) => {
				v = String(v ?? "");
				if (v.length > LIMITS.aprsComment) return t("editor.err.too_long", { max: LIMITS.aprsComment });
				r[k] = v;
			}),
			col("txHz", "editor.col.aprs_freq", "text", (r, k, v) => {
				if (!String(v ?? "").trim()) {
					r[k] = 0;
					return;
				}
				return freq(t)(r, k, v);
			}, { format: (v) => (v ? mhz(v) : t("editor.aprs.channel_freq")), numeric: true }),
		];
	}
	return [];
}

function setPath(r, k, v, t) {
	v = String(v ?? "").trim().toUpperCase();
	if (v && !/^[A-Z0-9]{1,6}(-([0-9]|1[0-5]))?$/.test(v)) return t("editor.err.bad_path");
	r[k] = v;
}

// --- The full form of a record ---

// SFR byte A (open-firmware-cps.md 7.3.3): role bits 0-2, framing 3-4, inbound slot 5, hang time 6-7; byte B: bit 7
// outbound color code set, bits 0-3 the color code
const sfrField = (key, shift, mask, byte = "sfrA") => ({
	get: (r) => (r[byte] >> shift) & mask,
	set: (r, v) => {
		r[byte] = (r[byte] & ~(mask << shift)) | ((Number(v) & mask) << shift);
	},
	key,
});

// The channels a fallback may name (channel-modes.md 7.3): plain ones, but the record being edited (self, or the
// form's copy of it); the current one stays listed when it isn't one of them
export function fallbackOptions(m, t, current, self = null, none = t("editor.modes.fallback_system")) {
	const list = m.channels.filter((c) => !c.kind && c !== self && !(self?.number && c.number === self.number)).sort((a, b) => a.number - b.number);
	const out = [[null, none], ...list.map((c) => [c, `${c.number} · ${c.name}`])];
	if (current != null && !list.includes(current)) out.push([current, typeof current === "number" ? t("editor.missing", { n: current }) : `${current.number} · ${current.name}`]);
	return out;
}

// The systems of a type a channel may name; a number as read stays listed
export function systemOptions(m, t, type, current) {
	const out = (m.systems ?? []).filter((s) => s.type === type).sort((a, b) => a.number - b.number).map((s) => [s, s.name]);
	if (current == null) out.unshift([null, t("editor.none")]);
	else if (typeof current === "number") out.push([current, t("editor.missing", { n: current })]);
	return out;
}

// The installed IDs are selectable without rendering key material. Keep an existing
// reference where the image was deliberately exported without keys.
function aesOptions(m, t, alg, current, fallback) {
	const format = (id) => alg.hex ? `${id} (0x${id.toString(16).toUpperCase().padStart(4, "0")})` : String(id);
	const ids = new Set((m.keyring ?? []).filter((k) => k.alg === alg.alg && validKeyHex(k.alg, k.key) &&
		Number.isInteger(k.id) && k.id >= (alg.idMin ?? 0) && k.id <= alg.idMax).map((k) => k.id));
	if (current != null) ids.add(current);
	return [[null, t(fallback)], ...[...ids].sort((a, b) => a - b).map((id) => [id, format(id)])];
}

const dmrPrivacy = (r) => r.dmrPrivacy ?? (r.dmrAesKid ? DMR_PRIV.aes : DMR_PRIV.default);
const dmrKeyId = (r) => (r.dmrPrivacyKey ?? r.dmrAesKid) || null;
// Each privacy by the name its key has under Traffic keys
const dmrPrivacyChoices = (t) => [
	[DMR_PRIV.default, t("editor.tot.default")], [DMR_PRIV.off, t("editor.alias.off")],
	[DMR_PRIV.basic, "Motorola Basic Privacy"], [DMR_PRIV.enhanced, t("editor.keys.alg.arc4")],
	[DMR_PRIV.aes, "AES-256"], [DMR_PRIV.aes128, "AES-128"],
];
function dmrKeyOptions(m, t, kind, current) {
	if (kind === DMR_PRIV.basic) return [[null, t("editor.none")], ...Array.from({ length: 255 }, (_, n) => [n + 1, String(n + 1)])];
	const token = kind === DMR_PRIV.enhanced ? "arc4" : kind === DMR_PRIV.aes128 ? "dmr128" : "dmr";
	return aesOptions(m, t, KEY_ALGS.find((a) => a.token === token), current, "editor.none");
}

// The Encryption menu of a mode with several ciphers (spec.ciphers): off, or a key by its type and ID, as "flag:id". On a
// trunked channel whose system plays with every key, no key of its own means those
function cipherMenu(m, t, spec, features) {
	const have = Array.isArray(features) ? features : String(features ?? "").split(",");
	const ciphers = spec.ciphers.map(([flag, token]) => ({ flag, alg: KEY_ALGS.find((a) => a.token === token) }));
	return {
		options: (r) => [
			[null, t(r.system?.fields?.playEnc ? "editor.p25.trunk_key_system" : "editor.alias.off")],
			...ciphers.flatMap(({ flag, alg }) => {
				const current = r.params?.[flag] ? r.params.keyId : null;
				if (alg.feature && features != null && !have.includes(alg.feature) && current == null) return [];
				return aesOptions(m, t, alg, current, "editor.alias.off").slice(1)
					.map(([id, text]) => [`${flag}:${id}`, `${text} · ${t(`editor.keys.alg.${alg.token}`)}`]);
			}),
		],
		get: (r) => {
			const active = ciphers.find(({ flag }) => r.params?.[flag]);
			return active ? `${active.flag}:${r.params.keyId}` : null;
		},
		set: (r, v) => {
			const [selected, id] = (v ?? "").split(":");
			r.params = { ...r.params, keyId: id == null ? 0 : Number(id) };
			for (const { flag } of ciphers) r.params[flag] = flag === selected;
			if (keyedRxOnly(r)) r.tagTx = false;
		},
	};
}

// N2UGS: the P25 keys a trunked system can use, by type and ID, or where to add one
export function p25KeysNote(m, t) {
	const keys = p25Keys(m).map((k) => `${t(`editor.keys.alg.${keyAlg(k.alg).token}`)} · ${k.id.toString(16).toUpperCase().padStart(4, "0")}`);
	return keys.length ? t("editor.p25.keys_list", { keys: keys.join(", ") }) : t("editor.p25.keys_none");
}

// features: the connected radio's (null: none), which says the kinds a channel may be made
// FM squelch stores the qdmr scale. The DM-32 shows levels 0–9, with 0 explicitly open.
function fmSquelchLevel({ squelch }) {
	if (!squelch) return null;
	if (squelch === FM_SQUELCH_OPEN) return 0;
	return Math.min(9, Math.ceil(squelch / 2));
}

export function channelForm(m, t, { features = null, record = null } = {}) {
	const sel = (key, label, options, extra = {}) => ({ key, label: t(label), type: "select", options, ...extra });
	const chk = (key, label) => ({ key, label: t(label), type: "bool" });
	const txt = (key, label, parse, format) => ({ key, label: t(label), type: "text", parse, format });
	// the FM and DMR parts show only for a channel of that mode; the other mode's values are kept as they are. A
	// channel of a kind shows the DMR record fields its module uses
	const fm = (f) => ({ ...f, show: (r, value) => typingLowFm(r, value) || (r.mode === "fm" && !r.kind) });
	const dmr = (f) => ({ ...f, show: (r, value) => !typingLowFm(r, value) && r.mode === "dmr" && recordField(r, f.key) && (!f.show || f.show(r)) });
	const sfr = (f, label, options) => dmr({ ...sfrField(...f), label: t(label), type: "select", options, show: (r) => r.sfr && !r.kind });
	const kinds = offeredKinds(m, features);
	const mode = modeColumn(m, t, features);
	const kindFields = [];
	for (const k of kinds) {
		const mod = k.module, on = (r) => r.kind === k.id;
		const holder = { on, get: (r) => r.params, put: (r, key, v) => (r.params = { ...r.params, [key]: v }) };
		if (mod.systemType) kindFields.push({ ...sel("system", "editor.modes.system", (r) => systemOptions(m, t, mod.systemType, r.system)), key: `k${k.id}.system`, get: (r) => r.system, set: (r, v) => on(r) && (r.system = v), show: on });
		for (const flag of Object.keys(mod.flags ?? {})) kindFields.push({ ...chk(`k${k.id}.${flag}`, `editor.modes.flag.${flag}`), get: (r) => r[flag], set: (r, v) => on(r) && (r[flag] = !!v), show: on });
		if (mod.fallback) {
			kindFields.push({ ...sel(`k${k.id}.fallback`, "editor.modes.fallback", (r) => fallbackOptions(m, t, r.fallback, r)), get: (r) => r.fallback, set: (r, v) => on(r) && (r.fallback = v), show: (r) => on(r) && !r.noFallback });
		}
		const alg = KEY_ALGS.find((a) => a.token.toUpperCase() === k.token);
		for (const spec of mod.fields()) {
			if (alg && spec.key === "keyId") {
				if (mod.requiredKeyAlg) {
					const get = (r) => on(r) ? r.params?.keyId : null;
					kindFields.push(sel(`k${k.id}.keyId`, `editor.keys.alg.${alg.token}`,
						(r) => aesOptions(m, t, alg, get(r), "editor.none"), {
							show: on, get, help: t("editor.nxdn.scrambler_help"),
							set: (r, id) => on(r) && (r.params = { ...r.params, keyId: id }),
						}));
				}
				continue;
			}
			if (spec.ciphers) {
				const menu = cipherMenu(m, t, spec, features);
				kindFields.push(sel(`k${k.id}.encryption`, spec.label, menu.options, {
					show: on, help: t(spec.help), optionsKey: (r) => !!(on(r) && r.system?.fields?.playEnc),
					get: (r) => on(r) ? menu.get(r) : null,
					set: (r, v) => { if (on(r)) menu.set(r, v); },
				}));
				// N2UGS: a P25 trunked channel with no key of its own: what its system plays, or how to use several keys
				if (k.id === 3) kindFields.push({ type: "note", key: `k${k.id}.keys`, show: on, text: (value, w) => (on(w) && w.system?.fields && !keyedRxOnly(w) ?
					t(`editor.p25.channel_keys_${w.system.fields.playEnc ? "on" : "off"}`, { name: w.system.name, setting: t("editor.p25.play_enc") }) : "") });
			} else if (alg && spec.key === "aes") {
				const get = (r) => on(r) && r.params?.aes ? r.params.keyId : null;
				kindFields.push(sel(`k${k.id}.aes`, `editor.keys.alg.${alg.token}`,
					(r) => aesOptions(m, t, alg, get(r), "editor.alias.off"), {
						show: on, get, help: t(spec.help),
						set: (r, id) => on(r) && (r.params = { ...r.params, aes: id != null, keyId: id ?? 0 }),
					}));
			} else {
				kindFields.push(specField(spec, t, holder, `k${k.id}`));
			}
		}
	}
	const plainDmr = (r) => r.mode === "dmr" && !r.kind;
	return [
		{ group: t("editor.form.basic") },
		txt("name", "editor.col.name", name(LIMITS.name)(t)),
		sel("mode", "editor.col.mode", mode.options, {
			get: mode.get, set: mode.set, show: (r, value) => !typingLowFm(r, value),
		}),
		{ type: "note", key: "kindNote", text: (value, w) => (!w?.kind ? "" : !ownFreqs(w) ? t("editor.modes.freqs_system") :
			w.kind === 11 ? t("editor.modes.note_auto") : w.kind === 12 || w.kind === 13 ? t("editor.modes.note_tetra") : "") },
		sel("power", "editor.col.power", () => powerOptions(t)),
		// in a receive-only band TX follows RX, locked (rxFreq)
		{ type: "pair", key: "freqs", show: ownFreqs, disabled: (w, value) => listening(value),
			fields: [txt("rxHz", "editor.col.rx", rxFreq(m, t), mhz), { ...txt("txHz", "editor.col.tx", freq(t, CHANNEL_MAX_HZ), mhz), disabled: (w, value) => receiveOnly(w) || listening(value), follows: "rxHz" }], buttons: [
			["→", t("editor.freq.rx_to_tx"), ([rx]) => [rx, rx]],
			["⇄", t("editor.freq.swap"), ([rx, tx]) => [tx, rx]],
			["←", t("editor.freq.tx_to_rx"), ([, tx]) => [tx, tx]],
		] },
		{ type: "note", key: "band", text: (value) => {
			const band = listenBand(parseFreq(value("rxHz"), CHANNEL_MAX_HZ));
			return band ? t(`editor.band.${band}`) : "";
		} },
		txt("tot", "editor.col.tot", tot(t), (v) => (v ? String(v) : t("editor.tot.default"))),
		// a receive-only band makes the channel RX only on save (rxFreq): the box shows it as the RX frequency is typed
		// so does a trunked channel's own key, as it is picked
		{ ...chk("rxOnly", "editor.col.rx_only"), implied: (value, w) => receiveOnly(w) || listening(value) || (w.kind === 3 && Number(value("k3.encryption")) > 0), get: rxOnlyGet, set: rxOnlySet },
		{ group: t("editor.form.mode_params"), show: (r, value) => !!r.kind && !typingLowFm(r, value) },
		...kindFields.map((f) => ({ ...f, show: (r, value) => !typingLowFm(r, value) && f.show(r) })),
		fm({ group: t("editor.form.analog") }),
		fm(sel("bw", "editor.col.bw", () => [[12.5, "12.5 kHz"], [25, "25 kHz"]])),
		fm(txt("rxTone", "editor.col.rx_tone", tone(t), (v) => v)),
		fm(txt("txTone", "editor.col.tx_tone", tone(t), (v) => v)),
		// N2UGS: how a transmission with a CTCSS tone ends; a DCS channel sends its turn-off code by itself
		{ ...sel("ctcssTail", "editor.col.ctcss_tail", () => [[0, t("editor.general.off")], [1, t("editor.ctcss_tail.180")],
			[2, t("editor.ctcss_tail.120")], [3, t("editor.ctcss_tail.55")]]), get: (r) => r.ctcssTail || 0,
			show: (r, value) => r.mode === "fm" && !r.kind && !r.rxOnly && /^\d/.test(value ? value("txTone") ?? "" : r.txTone || ""),
			help: t("editor.ctcss_tail.help") },
		fm(sel("squelch", "editor.col.squelch", () => [[null, t("editor.squelch.default")],
			...[...Array(10).keys()].map((level) => [level, String(level)])], {
			get: fmSquelchLevel,
			set: (r, level) => {
				// Preserve an older record if the displayed level was left alone.
				if (level !== fmSquelchLevel(r))
					r.squelch = level === null ? 0 : level === 0 ? FM_SQUELCH_OPEN : level * 2;
			},
		})),
		fm(chk("vox", "editor.col.vox")),
		fm(chk("toneBurst", "editor.col.tone_burst")),
		// N2UGS: MDC-1200 PTT ID, sent with this channel's ID or the radio's (Radio settings)
		fm({ group: t("editor.form.mdc") }),
		fm({ ...sel("mdcTx", "editor.col.mdc_tx", () => [[0, t("editor.general.off")], [1, t("editor.mdc.tx1")],
			[2, t("editor.mdc.tx2")], [3, t("editor.mdc.tx3")]]), get: (r) => r.mdcTx ?? 0, help: t("editor.mdc.tx_help") }),
		{ ...txt("mdcId", "editor.col.mdc_id", (r, k, v) => {
			const id = parseMdcId(v);
			if (id === null) return t("editor.err.mdc_unit");
			r[k] = id;
		}, (v) => mdcHex(v)), show: (r, value) => r.mode === "fm" && !r.kind && !!r.mdcTx,
			help: m.general?.mdcId ? t("editor.mdc.id_help", { id: mdcHex(m.general.mdcId) }) : t("editor.mdc.id_help_none") },
		fm({ ...chk("mdcDecode", "editor.col.mdc_decode"), help: t("editor.mdc.decode_help") }),
		// N2UGS: DTMF signaling, the radio's ANI (Radio tab) as PTT ID; decode and selective call
		fm({ group: t("editor.form.dtmf") }),
		fm({ ...sel("dtmfTx", "editor.col.dtmf_tx", () => [[0, t("editor.general.off")], [1, t("editor.mdc.tx1")],
			[2, t("editor.mdc.tx2")], [3, t("editor.mdc.tx3")]]), get: (r) => r.dtmfTx ?? 0,
			help: m.dtmf?.ani ? t("editor.dtmf.tx_help", { ani: m.dtmf.ani }) : t("editor.dtmf.tx_help_none") }),
		fm({ ...chk("dtmfDecode", "editor.col.dtmf_decode"), help: t("editor.dtmf.decode_help") }),
		fm({ ...chk("dtmfSelcall", "editor.col.dtmf_selcall"), help: t("editor.dtmf.selcall_help") }),
		// N2UGS: five-tone SelCall (CCIR); the radio's own ID is on the Radio tab
		fm({ group: t("editor.form.selcall") }),
		fm({ ...sel("sel5", "editor.col.sel5", () => [0, 1, 2].map((n) => [n, t(`editor.selcall.mode${n}`)])), get: (r) => r.sel5 ?? 0,
			help: m.selcall?.id ? t("editor.selcall.help", { id: m.selcall.id }) : t("editor.selcall.help_none") }),
		{ ...chk("sel5Show", "editor.col.sel5_show"), show: (r) => r.mode === "fm" && !r.kind && !!r.sel5, help: t("editor.selcall.show_help") },
		// N2UGS: the fire tone departments this channel listens for, picked by dispatch (up to 32)
		// and its speaker's mode, which stays while it is set and no department is left, to turn it off
		...((m.fireTones || []).length || record?.fireMute ? [
			fm({ group: t("editor.form.fire") }),
			fm({ ...sel("fireMute", "editor.col.fire_mute", () => [0, 1, 2].map((n) => [n, t(`editor.fire.mute${n}`)])),
				get: (r) => r.fireMute ?? 0, help: t("editor.fire.mute_help") }),
			...((m.fireTones || []).length ? [fm(firePicker(m, t, record))] : []),
		] : []),
		dmr({ group: t("editor.form.digital") }),
		dmr(sel("colorCode", "editor.col.cc", () => [...Array(16).keys()].map((n) => [n, String(n)]))),
		dmr(sel("timeslot", "editor.col.ts", () => [[1, "1"], [2, "2"]])),
		dmr(sel("contact", "editor.col.contact", () => refOptions(m.contacts, t))),
		dmr(sel("rxList", "editor.col.rx_list", () => refOptions(m.rxLists, t))),
		{ ...chk("acceptBadCrc", "editor.col.accept_bad_crc"), show: (r) => r.kind === 1, help: t("editor.col.accept_bad_crc_help") },
		dmr(txt("dmrId", "editor.col.channel_id", dmrId(t), (v) => (v ? String(v) : ""))),
		dmr(chk("dmo", "editor.col.dmo")),
		sel("dmrPrivacy", "editor.col.dmr_privacy", () => dmrPrivacyChoices(t), {
			show: plainDmr, get: dmrPrivacy, help: t("editor.dmr.privacy_help"),
			set: (r, kind) => {
				if (!plainDmr(r) || dmrPrivacy(r) === kind) return;
				r.dmrPrivacy = kind;
				r.dmrPrivacyKey = 0;
				delete r.dmrAesKid;
			},
		}),
		sel("dmrPrivacyKey", "editor.keys.id", (r) => dmrKeyOptions(m, t, dmrPrivacy(r), dmrKeyId(r)), {
			show: (r) => plainDmr(r) && dmrPrivacy(r) !== DMR_PRIV.default && dmrPrivacy(r) !== DMR_PRIV.off,
			optionsKey: dmrPrivacy,
			get: dmrKeyId,
			set: (r, id) => { if (plainDmr(r)) r.dmrPrivacyKey = id ?? 0; },
		}),
		// (the dialog writes its hidden lists too: this one leaves a P25 channel's bits to the box below)
		dmr(sel("aliasTs1", "editor.col.alias_ts1", () => aliasOptions(t), { set: (r, v) => { if (r.kind !== 2) r.aliasTs1 = v; } })),
		p25AliasField(t),
		dmr(sel("aliasTs2", "editor.col.alias_ts2", () => aliasOptions(t))),
		dmr(chk("noBeep", "editor.col.no_beep")),
		{ group: t("editor.form.scan") },
		chk("zoneSkip", "editor.col.zone_skip"),
		chk("allSkip", "editor.col.all_skip"),
		chk("noEco", "editor.col.no_eco"),
		// roaming hunts DMR repeaters by their own frequencies: a channel of a kind follows its system instead
		{ ...chk("roam", "editor.col.roam"), show: (r) => !r.kind },
		{ group: t("editor.form.location") },
		sel("aprs", "editor.col.aprs", () => refOptions(m.aprs, t)),
		chk("useLocation", "editor.col.use_location"),
		{ ...txt("lat", "editor.col.lat", coord(t, 90), (v) => v.toFixed(4)), show: (r) => r.useLocation },
		{ ...txt("lon", "editor.col.lon", coord(t, 180), (v) => v.toFixed(4)), show: (r) => r.useLocation },
		dmr({ group: t("editor.form.sfr") }),
		dmr(chk("sfr", "editor.col.sfr")),
		sfr(["role", 0, 7], "editor.sfr.role", () => [0, 1, 2, 3, 4].map((n) => [n, t(`editor.sfr.role${n}`)])),
		sfr(["framing", 3, 3], "editor.sfr.framing", () => [0, 1, 2, 3].map((n) => [n, t(`editor.sfr.framing${n}`)])),
		sfr(["inbound", 5, 1], "editor.sfr.inbound", () => [[0, "TS1"], [1, "TS2"]]),
		sfr(["hang", 6, 3], "editor.sfr.hang", () => [[0, "1 s"], [1, "2 s"], [2, "4 s"], [3, t("editor.none")]]),
		sfr(["ccSet", 7, 1, "sfrB"], "editor.sfr.cc_set", () => [[0, t("editor.sfr.cc_channel")], [1, t("editor.sfr.cc_own")]]),
		sfr(["cc", 0, 15, "sfrB"], "editor.sfr.cc", () => [...Array(16).keys()].map((n) => [n, String(n)])),
	];
}

// A conventional P25 channel sends the radio's name with its calls: the text bit of the same field (the APRS one is
// kept). The channel's form and Bulk Edit
const p25AliasField = (t) => ({
	key: "p25Alias", label: t("editor.p25.talker_alias"), type: "bool", help: t("editor.p25.talker_alias_help"),
	show: (r) => r.kind === 2,
	get: (r) => r.kind === 2 && (r.aliasTs1 & 2) !== 0,
	set: (r, v) => { if (r.kind === 2) r.aliasTs1 = v ? r.aliasTs1 | 2 : r.aliasTs1 & ~2; },
});
const aliasOptions = (t) => [[0, t("editor.alias.off")], [1, "APRS"], [2, t("editor.alias.text")], [3, t("editor.alias.both")]];

const coord = (t, max) => (r, k, v) => {
	const n = Number(String(v).trim());
	if (!Number.isFinite(n) || Math.abs(n) > max) return t("editor.err.range", { min: -max, max });
	r[k] = n;
};

// N2UGS: the channel's fire tone departments, grouped by dispatch, searchable, at most FIRE_PER_CHANNEL
function firePicker(m, t, record) {
	const chosen = new Set((record?.fire || []).filter((d) => m.fireTones.includes(d)));
	const count = h("span", { class: "fire-count" });
	const boxes = [];
	const groups = new Map();
	for (const d of m.fireTones) {
		const g = d.group || t("editor.fire.no_group");
		if (!groups.has(g)) groups.set(g, []);
		groups.get(g).push(d);
	}
	const sync = () => {
		const full = chosen.size >= FIRE_PER_CHANNEL;
		count.textContent = t("editor.fire.picked", { n: chosen.size, max: FIRE_PER_CHANNEL });
		count.classList.toggle("is-full", full);
		for (const [box, d] of boxes) {
			box.checked = chosen.has(d);
			box.disabled = full && !chosen.has(d);
		}
		for (const s of sections) s.sync();
	};
	// a DTMF page: its code (its tones go unused, and may still hold a new department's defaults)
	const tones = (d) => d.dtmf ? `DTMF ${d.dtmf}` : `${d.a ? d.a.toFixed(1) : "–"}${d.b ? ` / ${d.b.toFixed(1)}` : ""}`;
	const sections = [...groups].map(([g, list]) => {
		const mark = h("span", { class: "fire-grp-n" });
		const all = h("button", { type: "button", class: "btn btn-quiet fire-grp-all", onclick: (e) => {
			e.preventDefault();
			const on = list.every((d) => chosen.has(d));
			for (const d of list) {
				if (on) chosen.delete(d);
				else if (chosen.size < FIRE_PER_CHANNEL) chosen.add(d);
			}
			sync();
		} }, t("editor.fire.all"));
		const rows = list.map((d) => {
			const box = h("input", { type: "checkbox", onchange: () => {
				if (box.checked) chosen.add(d); else chosen.delete(d);
				sync();
			} });
			boxes.push([box, d]);
			const row = h("label", { class: "fire-pick" }, box, h("span", { class: "fire-pick-name" }, d.name), h("span", { class: "fire-pick-hz" }, tones(d)));
			row._text = `${g} ${d.name} ${d.dtmf || ""}`.toLowerCase();
			return row;
		});
		const sec = h("details", { class: "fire-grp" }, h("summary", {}, h("span", { class: "fire-grp-name" }, g), mark, all), h("div", { class: "fire-picks" }, ...rows));
		if (list.some((d) => chosen.has(d))) sec.open = true;
		sec.sync = () => {
			const n = list.filter((d) => chosen.has(d)).length;
			mark.textContent = n ? `${n}/${list.length}` : String(list.length);
			mark.classList.toggle("is-on", n > 0);
			all.textContent = list.every((d) => chosen.has(d)) ? t("editor.fire.none") : t("editor.fire.all");
		};
		sec.rows = rows;
		return sec;
	});
	const search = h("input", { type: "search", class: "fire-search", placeholder: t("editor.fire.search"), "aria-label": t("editor.fire.search"), oninput: () => {
		const q = search.value.trim().toLowerCase();
		for (const s of sections) {
			let any = false;
			for (const r of s.rows) {
				r.hidden = q !== "" && !r._text.includes(q);
				any ||= !r.hidden;
			}
			s.hidden = !any;
			if (q) s.open = any;
		}
	} });
	const el = h("div", { class: "fire-picker" },
		h("div", { class: "fire-picker-head" }, search, count),
		h("p", { class: "small muted" }, t("editor.form.fire_help")),
		h("div", { class: "fire-grps" }, ...sections));
	sync();
	return { type: "custom", key: "fire", render: () => el, parse: (work) => {
		work.fire = m.fireTones.filter((d) => chosen.has(d));
		return [];
	} };
}

// A form in a dialog over a working copy of the record; Save hands the copy back
// opts.list: one field per line, for forms whose fields carry help text
export function formDialog(title, fields, record, t, onSave, opts = {}) {
	const work = { ...record };
	const errs = h("p", { class: "notice bad", hidden: true });
	const rows = [];
	const body = h("div", { class: opts.list ? "form-grid form-list" : "form-grid" });
	// One field: its label and input, kept in rows for sync() and save()
	const field = (f) => {
		const id = "f-" + f.key;
		const get = f.get || ((r) => r[f.key]);
		let input;
		if (f.type === "bool") {
			input = h("input", { type: "checkbox", id });
			input.checked = !!get(work);
		} else if (f.type === "select") {
			const opts = f.options(work);
			input = h("select", { id }, ...opts.map(([, label], i) => h("option", { value: String(i) }, label)));
			input.selectedIndex = Math.max(0, opts.findIndex(([v]) => v === get(work)));
			input._opts = opts;
			if (f.optionsKey) input._optionsKey = f.optionsKey(work);
		} else {
			const v = get(work);
			input = h("input", { type: "text", id, value: f.format ? f.format(v ?? "") : v ?? "", spellcheck: "false" });
		}
		const label = h("label", { for: id }, typeof f.label === "function" ? f.label(work) : f.label);
		const row = h("div", { class: "form-row" + (f.type === "bool" ? " form-check" : "") }, label, input, f.help ? h("span", { class: "small muted" }, f.help) : null);
		rows.push({ f, input, row, label });
		return row;
	};
	// a group with collapsed set is a section the user opens: its rows stay hidden until then
	let section = null;
	for (const f of fields) {
		const n0 = rows.length;
		if (f.group) {
			let row;
			if (f.collapsed != null) {
				const sec = { open: !f.collapsed };
				const btn = h("button", { type: "button", class: "form-toggle", "aria-expanded": String(sec.open) }, f.group);
				btn.addEventListener("click", () => {
					sec.open = !sec.open;
					btn.setAttribute("aria-expanded", String(sec.open));
					sync();
				});
				row = h("h3", { class: "form-group" }, btn);
				section = sec;
			} else {
				row = h("h3", { class: "form-group" }, f.group);
				section = null;
			}
			rows.push({ f: { key: null, type: "group", show: f.show }, input: null, row });
			body.append(row);
			continue;
		} else if (f.type === "custom") {
			// a part the caller draws (a table of rows): f.render() gives its element, f.parse(work) its errors on save
			const row = f.render();
			rows.push({ f, input: null, row });
			body.append(row);
		} else if (f.type === "note") {
			// a line of text from the inputs as they are typed
			const row = h("p", { class: "form-note small muted", hidden: true });
			rows.push({ f, input: null, row });
			body.append(row);
		} else if (f.type === "pair") {
			// two fields side by side with small buttons between them that act on both inputs
			const a = field(f.fields[0]), b = field(f.fields[1]);
			const [ia, ib] = rows.slice(-2).map((r) => r.input);
			const tools = f.buttons.map(([icon, name, fn]) => {
				const btn = h("button", { type: "button", class: "btn pair-btn", title: name, "aria-label": name, onclick: () => {
					const v = fn([ia.value, ib.value]);
					[ia.value, ib.value] = v;
					sync();
				} }, icon);
				return btn;
			});
			const mid = h("div", { class: "pair-tools" }, ...tools);
			const pair = h("div", { class: "form-pair" }, a, mid, b);
			rows.push({ f: { key: f.key, type: "pair", disabled: f.disabled, show: f.show }, input: null, row: pair, tools });
			body.append(pair);
		} else body.append(field(f));
		for (const r of rows.slice(n0)) r.section = section;
	}
	const byKey = (k) => rows.find((r) => r.f.key === k);
	// a row inside a closed section is hidden whatever its own show says
	const shut = (r) => r.section && !r.section.open;
	const value = (k) => byKey(k).input.value;
	const sync = () => {
		for (const r of rows) if (r.section) r.row.hidden = false;
		for (const { f, input, row, label, tools } of rows) {
			if (f.type === "pair") {
				for (const b of tools) b.disabled = !!f.disabled?.(work, value);
				if (f.show && row) row.hidden = !f.show(work);
				continue;
			}
			if (f.type === "group" || f.type === "custom") {
				if (f.show) row.hidden = !f.show(work, value);
				continue;
			}
			if (f.type === "note") {
				row.textContent = f.text(value, work);
				row.hidden = !row.textContent;
				continue;
			}
			if (f.type === "select") {
				if (f.optionsKey && input._optionsKey !== f.optionsKey(work)) {
					input._optionsKey = f.optionsKey(work);
					input._opts = f.options(work);
					input.replaceChildren(...input._opts.map(([, text], i) => h("option", { value: String(i) }, text)));
					input.selectedIndex = Math.max(0, input._opts.findIndex(([v]) => v === f.get(work)));
				}
				const v = input._opts[input.selectedIndex]?.[0];
				f.set ? f.set(work, v) : (work[f.key] = v);
			}
			if (f.implied) {
				// held only while implied: a frequency typed digit by digit passes through other bands (444.1 is 44 on the way),
				// so what the user had comes back after it
				const on = f.implied(value, work);
				if (on && !input.disabled) input._own = input.checked;
				if (on) input.checked = true;
				else if (input.disabled) input.checked = input._own;
				input.disabled = on;
			}
			if (f.type === "bool") (f.set ? f.set(work, input.checked) : (work[f.key] = input.checked));
			if (f.show) row.hidden = !f.show(work, value);
			if (typeof f.label === "function") label.textContent = f.label(work);
			if (f.disabled) {
				const off = f.disabled(work, value);
				if (f.follows) {
					if (off && !input.disabled) input._own = input.value;
					if (off) input.value = byKey(f.follows).input.value;
					else if (input.disabled) input.value = input._own;
				}
				input.disabled = off;
			}
		}
		for (const r of rows) if (shut(r)) r.row.hidden = true;
	};
	body.addEventListener("change", sync);
	body.addEventListener("input", sync);
	sync();
	const dlg = h("dialog", { class: "confirm editor-dialog" });
	const save = () => {
		const bad = [];
		for (const { f, input } of rows) {
			if (f.type === "custom") {
				if (!f.show || f.show(work)) bad.push(...(f.parse(work) ?? []));
				continue;
			}
			if (f.type === "bool" || f.type === "pair" || f.type === "group" || f.type === "note") continue;
			if (f.type === "select") {
				const v = input._opts[input.selectedIndex]?.[0];
				f.set ? f.set(work, v) : (work[f.key] = v);
				continue;
			}
			const err = f.parse ? f.parse(work, f.key, input.value) : ((work[f.key] = input.value), null);
			if (err) bad.push(`${typeof f.label === "function" ? f.label(work) : f.label}: ${err}`);
		}
		if (bad.length) {
			errs.hidden = false;
			errs.textContent = bad.join(" · ");
			return;
		}
		onSave(work);
		dlg.close();
	};
	dlg.append(h("h2", {}, title), body, errs, h("div", { class: "confirm-actions" },
		button(t("editor.cancel"), () => dlg.close()), button(t("editor.save_record"), save, { primary: true })));
	dlg.addEventListener("close", () => dlg.remove());
	document.body.append(dlg);
	dlg.showModal();
}

// --- Members of a zone or an RX group list ---

export function membersDialog(title, members, pool, max, t, label, onSave) {
	let list = members.slice();
	const filter = h("input", { type: "search", placeholder: t("editor.filter"), "aria-label": t("editor.filter") });
	const avail = h("select", { multiple: true, size: 14, class: "members-list", "aria-label": t("editor.members.available") });
	const chosen = h("select", { multiple: true, size: 14, class: "members-list", "aria-label": t("editor.members.chosen") });
	const count = h("p", { class: "small muted" });
	const fill = () => {
		const f = filter.value.toLowerCase();
		const inList = new Set(list);
		avail.replaceChildren(...pool.filter((x) => !inList.has(x) && label(x).toLowerCase().includes(f))
			.map((x) => Object.assign(h("option", {}, label(x)), { _v: x })));
		chosen.replaceChildren(...list.map((x) => Object.assign(h("option", {}, typeof x === "number" ? t("editor.missing", { n: x }) : label(x)), { _v: x })));
		count.textContent = t("editor.members.count", { n: list.length, max });
	};
	const picked = (sel) => [...sel.selectedOptions].map((o) => o._v);
	const add = () => {
		list = [...list, ...picked(avail)].slice(0, max);
		fill();
	};
	const del = () => {
		const p = new Set(picked(chosen));
		list = list.filter((x) => !p.has(x));
		fill();
	};
	const move = (d) => {
		const p = new Set(picked(chosen));
		const idx = list.map((x, i) => (p.has(x) ? i : -1)).filter((i) => i >= 0);
		if (!idx.length || (d < 0 && idx[0] === 0) || (d > 0 && idx[idx.length - 1] === list.length - 1)) return;
		for (const i of d < 0 ? idx : idx.reverse()) [list[i], list[i + d]] = [list[i + d], list[i]];
		fill();
		for (const o of chosen.options) o.selected = p.has(o._v);
	};
	filter.addEventListener("input", fill);
	avail.addEventListener("dblclick", add);
	chosen.addEventListener("dblclick", del);
	fill();
	const dlg = h("dialog", { class: "confirm editor-dialog" });
	dlg.append(h("h2", {}, title),
		h("div", { class: "members" },
			h("div", {}, h("h3", {}, t("editor.members.available")), filter, avail),
			h("div", { class: "members-actions" }, button(t("editor.members.add"), add), button(t("editor.members.remove"), del),
				button(t("editor.move_up"), () => move(-1)), button(t("editor.move_down"), () => move(1))),
			h("div", {}, h("h3", {}, t("editor.members.chosen")), chosen, count)),
		h("div", { class: "confirm-actions" }, button(t("editor.cancel"), () => dlg.close()),
			button(t("editor.save_record"), () => {
				onSave(list);
				dlg.close();
			}, { primary: true })));
	dlg.addEventListener("close", () => dlg.remove());
	document.body.append(dlg);
	dlg.showModal();
}

export { refNumber, refLabel };
