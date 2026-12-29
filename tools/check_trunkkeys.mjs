// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Encryption keys on P25 trunked systems: the system's switch (static/js/codeplug/mode_p25.js) written and read back, its
// problems, what the channel and system forms say, and the words in every language. Made-up keys and names. Run from the
// repository root:
//
//     node tools/check_trunkkeys.mjs
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { p25System } from "../static/js/codeplug/mode_p25.js";
import { newKey, newSystem, p25Keys, setKind, validateModes, P25_TRUNK_KEYS } from "../static/js/codeplug/channelmodes.js";
import { decode, empty, encode } from "../static/js/codeplug/model.js";
import { channelForm, p25KeysNote } from "../static/js/editor/views.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const t = (k, p = {}) => `${k}${Object.values(p).length ? `(${Object.values(p).join("|")})` : ""}`;

// Options octet 7: bit 3, the others as they were
const f = p25System.newFields();
check("a new system has it off", f.playEnc === false && p25System.encode(f)[7] === 0);
const v = p25System.encode({ ...f, playEnc: true, skipEnc: true });
check("bit 0x08", v[7] === 0x09, v[7]);
check("read back", p25System.decode(v).playEnc && p25System.decode(v).skipEnc && !p25System.decode(v).noReg);
v[7] |= 0x80;
check("turned off, an unknown bit kept", p25System.encode({ ...f }, v)[7] === 0x80);
check("an older record has it off", p25System.decode(new Uint8Array(10)).playEnc === false);

const key = (alg, id, hex) => ({ ...newKey(alg), id, key: hex });
const adp = (id) => key(0xAA, id, "1122334455");
const m = empty();
const s = newSystem(m, 3, "Made-up TRS");
s.entries = [{ cls: 0, group: 0, flags: 0, control: true, iden: 0, chanNo: 0, rxHz: 851012500, txHz: 0 }];
m.systems = [s];
s.number = 1;
const codes = () => {
	const out = [];
	const add = (table, rec, field, code) => /^p25_keys/.test(code) && out.push(code);
	validateModes(m, add, add);
	return out.join();
};
check("off and no keys: nothing to say", codes() === "", codes());
s.fields.playEnc = true;
check("on without a key: a warning", codes() === "p25_keys_missing", codes());
m.keyring = [key(0x21, 1, "1122334455"), key(0xAA, 2, "11")];
check("a DMR key and an unfinished one don't count", codes() === "p25_keys_missing" && p25KeysNote(m, t) === "editor.p25.keys_none", codes());
m.keyring = [adp(1), key(0x84, 0x12, "AB".repeat(32)), key(0x21, 1, "1122334455")];
check("P25 keys: fine", codes() === "" && p25Keys(m).length === 2, codes());
check("the system form lists them by type and ID, never the key", p25KeysNote(m, t) === "editor.p25.keys_list(editor.keys.alg.p25adp · 0001, editor.keys.alg.p25 · 0012)", p25KeysNote(m, t));
m.keyring = Array.from({ length: P25_TRUNK_KEYS + 1 }, (_, i) => adp(i + 1));
check("more than the radio uses", codes() === "p25_keys_many", codes());

// The channel says where the setting is
const c = { name: "Fire", mode: "dmr", rxHz: 851012500, txHz: 851012500 };
m.channels = [];
setKind(m, c, 3);
c.system = s;
const note = channelForm(m, t, { record: c }).find((x) => x.key === "k3.keys");
const value = () => "";
check("channel: on", note?.text(value, c) === "editor.p25.channel_keys_on(Made-up TRS|editor.p25.play_enc)", note?.text(value, c));
s.fields.playEnc = false;
check("channel: off", note?.text(value, c) === "editor.p25.channel_keys_off(Made-up TRS|editor.p25.play_enc)", note?.text(value, c));
check("channel: nothing without a system or on another kind", note?.text(value, { ...c, system: null }) === "" && note?.text(value, { ...c, kind: 2 }) === "");

// Through a whole codeplug
s.fields.playEnc = true;
m.keyring = [adp(0x1234)];
const back = decode(encode(m));
check("saved and read again", back.systems[0]?.fields.playEnc === true && back.keyring[0]?.id === 0x1234);

const KEYS = ["editor.p25.play_enc", "editor.p25.play_enc_help", "editor.p25.keys_list", "editor.p25.keys_none", "editor.p25.channel_keys_on", "editor.p25.channel_keys_off", "editor.problem.p25_keys_missing", "editor.problem.p25_keys_many"];
const HOLES = { "editor.p25.keys_list": ["{keys}"], "editor.p25.channel_keys_on": ["{name}"], "editor.p25.channel_keys_off": ["{name}", "{setting}"], "editor.problem.p25_keys_many": ["{max}"] };
const pages = ["", ...readdirSync(".").map((d) => `${d}/`)].filter((p) => existsSync(`${p}codeplug/index.html`) && readFileSync(`${p}codeplug/index.html`, "utf8").includes('id="i18n">'));
for (const p of pages) {
	const words = JSON.parse(/id="i18n">([\s\S]*?)<\/script>/.exec(readFileSync(`${p}codeplug/index.html`, "utf8"))[1]);
	const bad = KEYS.filter((k) => !words[k] || (words[k].match(/\{\w+\}/g) ?? []).sort().join() !== (HOLES[k] ?? []).join());
	check(`words on /${p}codeplug/`, !bad.length, bad.join());
}
check("12 languages", pages.length === 12, pages.length);

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
