// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// CHIRP's channel file (WaveX's editor saves one too) in the words of the editor's own channel table (csv.js). CHIRP names
// one frequency and how far the transmit one is from it, and its tone columns count only as its Tone column says.

import { parseFreq, mhz, CHANNEL_MAX_HZ } from "./fields.js?v=bf17be22b4";

const norm = (s) => String(s).toLowerCase().replace(/[^a-z0-9]/g, "");
const OWN = ["duplex", "offset", "rtonefreq", "ctonefreq", "dtcscode", "dtcspolarity", "tstep"];	// no other table has these
// A cut-down file (Squawker's, say) may have none of those but Location, the channel number, which no table of the editor has
const QUIET = new Set(["location", "tstep", "comment", "dvcode", "dtcspolarity", "rxdtcscode", "crossmode", "urcall", "rpt1call", "rpt2call"]);
const MODES = { nfm: "FM", wfm: "FM", nam: "AM", dv: "D-STAR", dn: "YSF" };
const HEAD = ["Name", "Mode", "RX Frequency (MHz)", "TX Frequency (MHz)", "Bandwidth (kHz)", "RX Tone", "TX Tone", "RX Only", "All Skip", "Color Code",
	"Timeslot", "D-STAR URCALL", "D-STAR RPT1", "D-STAR RPT2"];

export function isChirp(head) {
	const h = new Set(head.map(norm));
	return h.has("name") && h.has("frequency") && (h.has("location") || OWN.filter((k) => h.has(k)).length >= 2);
}

// {rows, unknown}: rows as the editor's channel file has them, in the same places so a problem's row number holds
export function fromChirp(rows) {
	const at = new Map(), unknown = [];
	rows[0].forEach((name, i) => at.has(norm(name)) || at.set(norm(name), i));
	const used = new Set(["name", "mode", "frequency", "duplex", "offset", "tone", "rtonefreq", "ctonefreq", "dtcscode", "skip", "colorcode", "cc", "timeslot", "slot"]);
	for (const [k, i] of at) if (k && !used.has(k) && !QUIET.has(k) && rows.slice(1).some((r) => (r[i] ?? "").trim())) unknown.push(rows[0][i].trim());
	const out = rows.slice(1).map((r) => {
		const get = (...ks) => ks.map((k) => (at.has(k) ? r[at.get(k)] ?? "" : "").trim()).find(Boolean) ?? "";
		const mode = get("mode"), word = mode.toLowerCase(), plainFm = ["", "fm", "nfm", "wfm", "auto"].includes(word);
		const rxText = get("frequency"), hz = parseFreq(rxText.replace(",", "."), CHANNEL_MAX_HZ), dup = get("duplex").toLowerCase();
		const off = Number(get("offset").replace(",", ".")) || 0;
		const txHz = hz === null ? null : dup === "split" ? parseFreq(get("offset").replace(",", "."), CHANNEL_MAX_HZ) : dup === "+" || dup === "-" ? hz + (dup === "+" ? 1 : -1) * Math.round(off * 1e6) : hz;
		const [rx, tx] = plainFm || word === "am" || word === "nam" ? tones(get) : ["", ""];
		return [get("name") || rxText, word === "auto" ? "FM" : MODES[word] ?? mode, rxText, txHz ? mhz(txHz) : rxText, plainFm ? (word === "nfm" ? "12.5" : "25") : "", rx, tx,
			dup === "off" || !txHz ? "Yes" : "", get("skip").toUpperCase() === "S" ? "Yes" : "", get("colorcode", "cc"), get("timeslot", "slot"),
			...(word === "dv" ? [get("urcall"), get("rpt1call"), get("rpt2call")] : ["", "", ""])];
	});
	return { rows: [HEAD, ...out.map((r, i) => (rows[i + 1].every((v) => !v.trim()) ? HEAD.map(() => "") : r))], unknown };
}

// [receive, transmit]. TSQL-R and DTCS-R (quiet while the tone is there) have no like here: none is set
function tones(get) {
	const how = get("tone").toUpperCase(), pol = get("dtcspolarity").toUpperCase().padEnd(2, "N");
	const dcs = (code, p) => (code ? `D${code.padStart(3, "0")}${p === "R" ? "I" : "N"}` : "");
	const txDcs = dcs(get("dtcscode"), pol[0]), rxDcs = (code) => dcs(code, pol[1]);
	if (how === "TONE") return ["", get("rtonefreq")];
	if (how === "TSQL") return [get("ctonefreq"), get("ctonefreq")];
	if (how === "DTCS") return [rxDcs(get("dtcscode")), txDcs];
	if (how !== "CROSS") return ["", ""];
	const [t, r] = get("crossmode").toUpperCase().split("->");
	return [r === "TONE" ? get("ctonefreq") : r === "DTCS" ? rxDcs(get("rxdtcscode", "dtcscode")) : "", t === "TONE" ? get("rtonefreq") : t === "DTCS" ? txDcs : ""];
}
