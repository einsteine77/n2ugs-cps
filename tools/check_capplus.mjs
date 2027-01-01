// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The Motorola Capacity Plus and Hytera XPT switches of a DMR trunked system (static/js/codeplug/mode_t3.js): written and read back, its
// problems shown, and its words in every language. Made-up frequencies. Run from the repository root:
//
//     node tools/check_capplus.mjs
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { newT3System, t3System } from "../static/js/codeplug/mode_t3.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};

// The options word is at 5; the other bits of a stored record stay
const f = { ...newT3System(), capacityPlus: true };
const v = t3System.encode(f, null);
check("a new system has it off", newT3System().capacityPlus === false);
check("bit 0x2000", ((v[5] | (v[6] << 8)) & 0x6000) === 0x2000, v[6]);
check("read back", t3System.decode(v).capacityPlus === true && t3System.decode(v).connectPlus === false);
const xv = t3System.encode({ ...newT3System(), xpt: true }, null);
check("Hytera XPT is bit 0x8000", ((xv[5] | (xv[6] << 8)) & 0xE000) === 0x8000 && t3System.decode(xv).xpt === true && !t3System.decode(v).xpt, xv[6]);
const prev = v.slice();
prev[6] |= 0x08;
const off = t3System.encode({ ...f, capacityPlus: false }, prev);
check("turned off, an unknown bit kept", (off[6] & 0xE8) === 0x08, off[6]);
check("in the system form with its help", t3System.fields().some((x) => x.key === "capacityPlus" && x.help === "editor.t3.opt.capacityPlus_help"));

const problems = (fields, chans) => {
	const out = [];
	const add = (key, code) => out.push(code);
	t3System.validate({ ownId: 0 }, { ...newT3System(), ...fields }, chans, { err: add, warn: add });
	return out.join();
};
const rep = (chan, rxHz = 461000000 + chan * 12500, control = true) => ({ chan, rxHz, txHz: rxHz + 5000000, control, cc: null });
const eight = [1, 2, 3, 4, 5, 6, 7, 8].map((n) => rep(n));
const cap = { capacityPlus: true };
check("eight repeaters are fine", problems(cap, eight) === "", problems(cap, eight));
check("... and too many control channels for Tier III", problems({}, eight) === "t3_ctrl_extra");
check("a number over 8", problems(cap, [rep(1), rep(9)]) === "t3_cap_lcn");
check("a number twice", problems(cap, [rep(1), rep(1, 462000000)]) === "t3_cap_lcn");
check("no receive frequency", problems(cap, [rep(1, 0)]) === "t3_cap_lcn");
check("none of it on another system", problems({}, [rep(1), rep(900)]) === "");
const xpt = { xpt: true };
check("XPT: eight repeaters are fine", problems(xpt, eight) === "", problems(xpt, eight));
check("XPT: a number over 8 or twice", problems(xpt, [rep(1), rep(9)]) === "t3_xpt_lcn" && problems(xpt, [rep(1), rep(1, 462000000)]) === "t3_xpt_lcn");
check("XPT with another switch", problems({ xpt: true, connectPlus: true }, [rep(1), rep(20)]) === "t3_xpt_both" && problems({ xpt: true, capacityPlus: true }, [rep(1), rep(20)]) === "t3_xpt_both,t3_cap_lcn", problems({ xpt: true, capacityPlus: true }, [rep(1), rep(20)]));
check("both switches", problems({ capacityPlus: true, connectPlus: true }, [rep(1), rep(2)]) === "t3_cap_both");

const KEYS = ["editor.t3.opt.xpt", "editor.t3.opt.xpt_help", "editor.problem.t3_xpt_lcn", "editor.problem.t3_xpt_both", "editor.t3.opt.capacityPlus", "editor.t3.opt.capacityPlus_help", "editor.problem.t3_cap_lcn", "editor.problem.t3_cap_both"];
const pages = ["", ...readdirSync(".").map((d) => `${d}/`)].filter((p) => existsSync(`${p}codeplug/index.html`) && readFileSync(`${p}codeplug/index.html`, "utf8").includes('id="i18n">'));
for (const p of pages) {
	const words = JSON.parse(/id="i18n">([\s\S]*?)<\/script>/.exec(readFileSync(`${p}codeplug/index.html`, "utf8"))[1]);
	check(`words on /${p}codeplug/`, KEYS.every((k) => words[k]), KEYS.filter((k) => !words[k]).join());
}
check("12 languages", pages.length === 12, pages.length);

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
