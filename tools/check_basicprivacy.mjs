// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Motorola Basic Privacy on a DMR channel: the dialog offers it with key numbers 1-255 and its help, no traffic key is
// needed, and the record keeps the choice. Its texts are in every language's page. Run from the repository root:
//
//     node tools/check_basicprivacy.mjs
import { readFileSync } from "node:fs";
globalThis.window ??= globalThis;
globalThis.document ??= { body: { dataset: {} }, documentElement: { lang: "en" }, getElementById: () => null, querySelector: () => null, addEventListener() {} };
const { channelForm } = await import("../static/js/editor/views.js");
const { decode, empty, encode, newChannel } = await import("../static/js/codeplug/model.js");
const { DMR_PRIV } = await import("../static/js/codeplug/records.js");

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${JSON.stringify(got)}`));
	if (!ok) failed++;
};
const t = (k) => k;
const m = empty();
const c = { ...newChannel(m), name: "BP", mode: "dmr", rxFreq: 446000000, txFreq: 446000000 };
m.channels.push(c);
const fields = channelForm(m, t, c);
const priv = fields.find((f) => f.key === "dmrPrivacy"), key = fields.find((f) => f.key === "dmrPrivacyKey");
check("the privacy field has its help", priv.help === "editor.dmr.privacy_help", priv.help);
check("it offers Motorola Basic Privacy", priv.options(c).some(([v, l]) => v === DMR_PRIV.basic && l === "Motorola Basic Privacy"));
priv.set(c, DMR_PRIV.basic);
const ids = key.options(c).map(([v]) => v);
check("key numbers 1 to 255 with no traffic key", key.show(c) && !(m.keyring ?? []).length && ids.length === 256 && ids[1] === 1 && ids[255] === 255, ids.length);
key.set(c, 179);
const back = decode(encode(m)).channels.find((x) => x.name === "BP");
check("the codeplug keeps it", back?.dmrPrivacy === DMR_PRIV.basic && back.dmrPrivacyKey === 179, [back?.dmrPrivacy, back?.dmrPrivacyKey]);
for (const l of ["", "de/", "el/", "es/", "fil/", "fr/", "it/", "ms/", "pl/", "pt/", "ru/", "sr/"]) {
	const s = JSON.parse(readFileSync(new URL(`../${l}codeplug/index.html`, import.meta.url), "utf8").match(/<script type="application\/json" id="i18n">([\s\S]*?)<\/script>/)[1]);
	check(`${l || "root "}has both texts`, ["editor.dmr.privacy_help", "editor.keys.basic_note"].every((k) => s[k]?.includes("Motorola Basic Privacy")));
}
process.exit(failed ? 1 : 0);
