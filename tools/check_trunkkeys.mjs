// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Encryption keys on P25 trunked systems: a channel's own key and the system's switch (static/js/codeplug/mode_p25.js) written and read back, its
// problems, what the channel and system forms say, and the words in every language. Made-up keys and names. Run from the
// repository root:
//
//     node tools/check_trunkkeys.mjs
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { p25System, p25TrunkKind } from "../static/js/codeplug/mode_p25.js";
import { newKey, newSystem, p25Keys, setKind, validateModes, P25_TRUNK_KEYS } from "../static/js/codeplug/channelmodes.js";
import { decode, empty, encode } from "../static/js/codeplug/model.js";
import { bulkColumns, channelForm, columns, p25KeysNote } from "../static/js/editor/views.js";
import { applyArc4Keys } from "../static/js/editor/modesview.js";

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
	const add = (table, rec, field, code) => /^p25_(keys|channel_key)/.test(code) && out.push(code);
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
// The channel's own key: the stored bytes, lyra XE1POC's editor's layout
const hex = (p, prev) => [...p25TrunkKind.encode(p, prev)].map((x) => x.toString(16).padStart(2, "0")).join("");
const none = p25TrunkKind.newParams();
check("no key: one octet, as before", hex(none) === "00" && hex({ ...none, followAll: true }) === "01");
check("AES, DES-OFB, ARC4 with an ID", hex({ ...none, aes: true, keyId: 0x1234 }) === "023412" && hex({ ...none, des: true, keyId: 0x1234 }) === "063412" && hex({ ...none, followAll: true, adp: true, keyId: 0x1234 }) === "0b3412");
for (const f of ["aes", "des", "adp"]) {
	const p = p25TrunkKind.decode(Uint8Array.from(p25TrunkKind.encode({ ...none, [f]: true, keyId: 0xFFFF })));
	check(`${f} read back`, p[f] && p.keyId === 0xFFFF && ["aes", "des", "adp"].filter((x) => p[x]).length === 1);
}
check("taken off: its ID cleared, other bits and octets kept", hex(none, Uint8Array.of(0x4B, 0x34, 0x12, 0x99)) === "40000099");
check("an older channel has none", ["aes", "des", "adp"].every((x) => !p25TrunkKind.decode(new Uint8Array(1))[x]));

// The channel form's menu
m.keyring = [adp(1), key(0x84, 0x12, "AB".repeat(32)), key(0x21, 1, "1122334455")];
const enc = channelForm(m, t, { record: c }).find((x) => x.key === "k3.encryption");
check("menu: Off, then each P25 key by ID and type", enc.options(c).map((x) => x.join("=")).join(", ") === "=editor.alias.off, aes:18=18 (0x0012) · editor.keys.alg.p25, adp:1=1 (0x0001) · editor.keys.alg.p25adp", enc.options(c).map((x) => x.join("=")).join(", "));
c.tagTx = true;
enc.set(c, "adp:1");
check("picked: stored, receive only", c.params.adp && c.params.keyId === 1 && !c.tagTx && enc.get(c) === "adp:1");
const rx = columns("channels", m, t).find((x) => x.key === "rxOnly");
rx.set(c, false);
check("RX Only can't be taken off in the table", !c.tagTx && rx.get(c) === true && rx.readOnly(c) === true);
check("no note beside a key", note.text(value, c) === "");
check("its key is there: fine", (() => { m.channels = [c]; return codes() === ""; })(), codes());
m.keyring = [adp(2), key(0x84, 1, "AB".repeat(32))];
check("its key is missing: a warning", codes() === "p25_channel_key_missing", codes());
const lost = channelForm(m, t, { record: c }).find((x) => x.key === "k3.encryption");
check("a missing key stays picked", lost.get(c) === "adp:1" && lost.options(c).some(([x]) => x === "adp:1"));
enc.set(c, null);
check("off again: no key", !c.params.adp && c.params.keyId === 0 && codes() === "");
s.fields.playEnc = true;
check("with the system's switch, no key means all of them", enc.options(c)[0][1] === "editor.p25.trunk_key_system" && enc.optionsKey(c) === true);
s.fields.playEnc = false;
const c2 = { ...c, params: { ...c.params }, name: "EMS" };
const many = bulkColumns("channels", m, t, { rows: [c, c2] }).find((x) => x.key === "bulkEncryption");
[c, c2].forEach((r) => many.set(r, "adp:2"));
check("Bulk Edit: many trunked channels at once", [c, c2].every((r) => r.params.adp && r.params.keyId === 2) && many.currentBulk(c) === "adp:2");
check("not across kinds", !bulkColumns("channels", m, t, { rows: [c, { ...c, kind: 2 }] }).some((x) => x.key === "bulkEncryption"));
c.number = 1;
const whole = decode(encode(m)).channels[0];
check("a whole codeplug keeps it", whole?.params.adp === true && whole.params.keyId === 2 && !whole.tagTx, JSON.stringify(whole?.params));
m.channels = [];

// DMR in Bulk Edit: privacy and its key together
{
	const d = empty();
	d.keyring = [key(0x21, 5, "1122334455"), key(0x25, 7, "AB".repeat(32))];
	const a = { mode: "dmr", dmrPrivacy: 0, dmrPrivacyKey: 0 }, b = { mode: "dmr", dmrAesKid: 9 };
	const f = bulkColumns("channels", d, t, { rows: [a, b] }).find((x) => x.key === "bulkDmrPrivacy");
	const pickOne = f.options().find(([, label]) => label === "editor.keys.alg.arc4 · 5")?.[0];
	[a, b].forEach((r) => f.set(r, pickOne));
	check("DMR privacy and key in one choice", pickOne && a.dmrPrivacyKey === 5 && b.dmrPrivacyKey === 5 && a.dmrPrivacy === b.dmrPrivacy && !("dmrAesKid" in b), pickOne);
	// Several ARC4 keys together: two that trade IDs, one new, one left as it is
	d.keyring = [key(0x21, 1, "1111111111"), key(0x21, 2, "2222222222"), key(0x25, 1, "AB".repeat(32))];
	d.channels = [{ ...a, dmrPrivacyKey: 1 }, { ...a, dmrPrivacyKey: 2 }];
	const [k1, k2] = d.keyring, was = JSON.stringify(d.keyring);
	const row = (original, id, hexKey = "") => ({ original, id, key: hexKey });
	const refused = [[row(k1, "2"), row(k2, "2")], [row(k1, "0")], [row(k1, "256")], [row(null, "3", "11")], [row(null, "3")]].map((r) => applyArc4Keys(d, r, t));
	check("ARC4 together: bad rows change nothing", refused.every((x) => /^editor\./.test(x ?? "")) && JSON.stringify(d.keyring) === was, refused.join());
	const err = applyArc4Keys(d, [row(k1, "2"), row(k2, "1", "33 33 33 33 33"), row(null, "9", "4444444444"), row(null, "")], t);
	check("ARC4 together: applied, the channels follow", !err && d.keyring.map((k) => `${k.alg}:${k.id}:${k.key.slice(0, 4)}`).join() === "33:2:1111,33:1:3333,37:1:ABAB,33:9:4444" && d.channels.map((x) => x.dmrPrivacyKey).join() === "2,1", err ?? JSON.stringify(d.keyring));
}
check("channel: nothing without a system or on another kind", note?.text(value, { ...c, system: null }) === "" && note?.text(value, { ...c, kind: 2 }) === "");

// Through a whole codeplug
s.fields.playEnc = true;
m.keyring = [adp(0x1234)];
const back = decode(encode(m));
check("saved and read again", back.systems[0]?.fields.playEnc === true && back.keyring[0]?.id === 0x1234);

const KEYS = ["editor.p25.play_enc", "editor.p25.play_enc_help", "editor.p25.keys_list", "editor.p25.keys_none", "editor.p25.channel_keys_on", "editor.p25.channel_keys_off", "editor.problem.p25_keys_missing", "editor.problem.p25_keys_many", "editor.p25.trunk_key_help", "editor.p25.trunk_key_system", "editor.keys.p25_id_format", "editor.keys.id_hex", "editor.keys.id_decimal", "editor.keys.bulk_arc4", "editor.keys.bulk_arc4_help", "editor.keys.bulk_arc4_duplicate", "editor.bulk_choose_privacy", "editor.bulk_mixed_privacy", "editor.problem.p25_channel_key_missing"];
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
