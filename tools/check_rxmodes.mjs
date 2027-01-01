// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The receive-only modes (dPMR, AUTO, TETRA TMO, TETRA DMO): picked in the form and the table, written and read back,
// CSV, the 5 Hz of a dPMR446 center, and the flasher's TETRA speech tables (a made-up archive). Run from the
// repository root:
//
//     node tools/check_rxmodes.mjs
import { readFileSync } from "node:fs";
import { decode, empty, encode, newChannel } from "../static/js/codeplug/model.js";
import { decodeTag, setKind, validateModes } from "../static/js/codeplug/channelmodes.js";
import { getFreq, mhz, parseFreq } from "../static/js/codeplug/fields.js";
import { channelAddr } from "../static/js/codeplug/records.js";
import { KINDS, kindName, offeredKinds, radioRuns } from "../static/js/codeplug/modes.js";
import { TABLES } from "../static/js/codeplug/csv.js";
import { bulkColumns, channelForm, columns } from "../static/js/editor/views.js";
import { BODY, parseTable, tablesFrom, tablesRoom, withTables } from "../static/js/flasher/tetratables.js";
import { zip } from "../static/js/flasher/zip.js";
import { concat, le32, sha256 } from "../static/js/flasher/bytes.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const t = (k) => k;
const MODES = [[10, "dPMR", "DPMR"], [11, "AUTO", "AUTO_DIGITAL"], [12, "TETRA TMO", "TETRA"], [13, "TETRA DMO", "TETRA"]];

const csvMode = TABLES.channels.columns.find((c) => c.key === "mode"), csvRxOnly = TABLES.channels.columns.find((c) => c.key === "rxOnly");
for (const [id, name, feature] of MODES) {
	const m = empty(), ch = newChannel({ name: "A", rxHz: 433500000, txHz: 438500000 });
	m.channels.push(ch);
	const mode = channelForm(m, t).find((f) => f.key === "mode");
	check(`${name}: offered, by its name`, kindName(id) === name && mode.options(ch).some(([v]) => v === `k${id}`));
	check(`${name}: with a radio, only when it reports it`, !offeredKinds(m, "FM,DMR").some((k) => k.id === id) &&
		offeredKinds(m, `FM,${feature}`).some((k) => k.id === id) && radioRuns(feature, id) && !radioRuns("FM", id));
	mode.set(ch, `k${id}`);
	ch.tagTx = true;	// nothing makes it transmit
	const img = encode(m), back = decode(img).channels[0], tag = decodeTag(back.tagRaw);
	check(`${name}: saved, receive only, TX on RX`, back.kind === id && !back.tagTx && back.rxOnly && back.txHz === 433500000 && back.mode === "dmr", JSON.stringify(back));
	check(`${name}: its tag has no transmit flag and no parameters`, (tag.flags & 0x0F) === 0 && tag.params.length === 0, tag.flags);
	const form = channelForm(m, t), rxOnly = form.find((f) => f.key === "rxOnly");
	check(`${name}: RX only shown on and locked`, rxOnly.get(back) === true && rxOnly.implied(() => "433.5", back) === true);
	rxOnly.set(back, false);
	check(`${name}: RX only can't be turned off`, !back.tagTx && rxOnly.get(back) === true);
	const cols = columns("channels", m, t);
	cols.find((c) => c.key === "txHz").set(back, "txHz", "440");
	check(`${name}: TX can't be typed in the table`, back.txHz === 433500000 && cols.find((c) => c.key === "txHz").readOnly(back));
	const c2 = newChannel({ name: "B", rxHz: 433500000, txHz: 433500000 });
	csvMode.set(c2, csvMode.get(back), m);
	csvRxOnly.set(c2, "No");
	check(`${name}: CSV round trip`, csvMode.get(back) === name && c2.kind === id && c2.rxOnly && csvRxOnly.get(c2) === "Yes", csvMode.get(back));
	setKind(m, back, 0, "fm");
	check(`${name}: back to FM stays receive only until changed`, back.kind === 0 && back.rxOnly);
	check(`${name}: a radio without it is told`, JSON.stringify(validateModes ? decode(img).channels.map((c) => radioRuns("FM,DMR", c.kind)) : []) === "[false]");
}
check("bulk edit offers them", bulkColumns("channels", empty(), t).some((c) => c.key === "mode" && MODES.every(([id]) => c.options({}).some(([v]) => v === `k${id}`))));
check("ids stay unique", new Set(KINDS.map((k) => k.id)).size === KINDS.length);

// dPMR446: 32 centers at 6.25 kHz from 446.003125 MHz
const m = empty();
for (let i = 0; i < 32; i++) {
	const hz = 446003125 + i * 6250, ch = newChannel({ name: `D${i}`, rxHz: parseFreq(mhz(hz)), txHz: hz });
	m.channels.push(ch);
	setKind(m, ch, i % 2 ? 11 : 10);
}
const img = encode(m), saved = decode(img);
check("dPMR446 centers", saved.channels.every((c, i) => c.rxHz === 446003125 + i * 6250 && c.txHz === c.rxHz && (decodeTag(c.tagRaw).flags & 0x10)
	&& getFreq(img.bytes, channelAddr(c.number) + 0x10) === c.rxHz - 5));
saved.channels[0].rxHz = 446003120;
check("the flag goes with the frequency", (decodeTag(decode(encode(saved)).channels[0].tagRaw).flags & 0x10) === 0);
const fm = empty();
fm.channels.push(newChannel({ name: "F", rxHz: 446003125, txHz: 446003125 }));
check("an FM channel stays on 10 Hz steps", decode(encode(fm)).channels[0].rxHz === 446003130, decode(encode(fm)).channels[0].rxHz);
check("other frequencies as before", mhz(446006250) === "446.00625" && mhz(146520000) === "146.520" && parseFreq("146.52") === 146520000 && mhz(null) === "");

// ETSI's tables: a made-up archive with the same names and counts
const list = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join(", ");
const src = `static Word16 dico1_clsp[768] = { ${list(768, (i) => i)} };\nstatic Word16 dico2_clsp[1536] = { /* 9, */ ${list(1536, (i) => -i)} };\n` +
	`static Word16 dico3_clsp[2048] = { ${list(2048, (i) => `${i % 100} * 2`)} };`;
const zipped = await zip([{ name: "C-CODE/CLSP_334.TAB", data: src }, { name: "C-CODE/ENER_QUA.TAB", data: `static Word16 t_qua_ener[64*2] = { ${list(128, (i) => i * 100)} };` }]);
const block = await tablesFrom(zipped, [await sha256(zipped)]), v = new DataView(block.buffer, block.byteOffset);
check("tables read", block.length === 16 + BODY && BODY === 8960 && v.getInt16(16 + 2 * 5, true) === 5 && v.getInt16(16 + 2 * (768 + 3), true) === -3 &&
	v.getInt16(16 + 2 * (768 + 1536 + 7), true) === 14 && v.getInt16(16 + 2 * (768 + 1536 + 2048 + 2), true) === 200);
const refused = async (f) => { try { await f(); return false; } catch { return true; } };
check("another file refused", await refused(() => tablesFrom(zipped)) && await refused(() => tablesFrom(new Uint8Array(100))));
check("a table that is not one refused", await refused(() => parseTable("static Word16 a[1] = { x };", "a", 1)));
const empties = concat(le32(0x54545443), le32(1), le32(BODY), le32(0xFFFFFFFF), new Uint8Array(BODY).fill(0xFF));
const image = concat(new Uint8Array(400).fill(17), empties, new Uint8Array(100).fill(34));
const fw = { image, manifest: { version: "x", image: { size: image.length, sha256: await sha256(image) } }, source: "s" };
const out = await withTables(fw, block);
check("room found, tables in, everything else kept", tablesRoom(image)?.at === 400 && !tablesRoom(image).filled && tablesRoom(out.image).filled &&
	out.image.length === image.length && out.image[399] === 17 && out.image[400 + 16 + BODY] === 34);
check("the manifest follows, the first image is untouched", out.manifest.image.sha256 === await sha256(out.image) && fw.manifest.image.sha256 === await sha256(image) && out.manifest.version === "x");
check("an image without TETRA has no room", tablesRoom(new Uint8Array(4000)) === null && tablesRoom(concat(image, empties)) === null);
if (process.argv[2]) {	// the built firmware, when named
	const real = new Uint8Array(readFileSync(process.argv[2])), r = tablesRoom(real);
	check("the built image has room, empty", r && !r.filled, JSON.stringify(r));
	check("and takes tables", r && tablesRoom((await withTables({ image: real, manifest: { image: {} } }, block)).image).filled);
}

// the words, in every language
const keys = { codeplug: ["editor.modes.note_auto", "editor.modes.note_tetra"], flash: ["title", "text", "link", "pick", "ok", "bad"].map((k) => `flash.tetra.${k}`) };
for (const lang of ["", "de/", "el/", "es/", "fil/", "fr/", "it/", "ms/", "pl/", "pt/", "ru/", "sr/"]) for (const page of Object.keys(keys)) {
	const s = JSON.parse(/id="i18n">([\s\S]*?)<\/script>/.exec(readFileSync(`${lang}${page}/index.html`, "utf8"))[1]);
	if (!keys[page].every((k) => (s[k] ?? s.catalog?.[k])?.length)) check(`words in ${lang || "en/"}${page}`, false);
}
console.log(failed ? `${failed} failed` : "all ok");
process.exit(failed ? 1 : 0);
