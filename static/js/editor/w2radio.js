// SPDX-License-Identifier: MIT
// Copyright (c) 2026 W2WFP (RadioWorks), adapted for the N2UGS build
// The Radio tab's RadioWorks section: the side keys (press and hold), home screen, display styles, night mode, the NXDN
// alias and talk confirmation, and the radio's audio settings. All of it lives in the settings area (kv.js KEYS) or the
// key slots of the general record, so a radio on firmware without these features ignores it

import { decodeKeys, KEY_FNS, KEY_FN_RETIRED, KEY_FN_PRESS_ONLY, KEY_FN_HOLD_ONLY } from "../codeplug/records.js?v=33a41e9d75";
import { SIG_STEPS } from "../codeplug/kv.js?v=4217a3fb1e";
import { NXDN_ALIAS_MAX, aliasOk } from "../codeplug/nxdnalias.js?v=680e409728";

const EQ_STYLES = ["flat", "clear", "bright", "bass", "warm", "lowcut"];
const KEY_ROLE_NAMES = {
	dm32: Object.assign(["SK1 (just below PTT)", "SK2 (lower side key)", "P1", "P2"], { homeFirst: 2 }),
};

export function w2RadioPart({ g, S, t, h, change, field }) {
		const names = KEY_ROLE_NAMES.dm32;
		const roles = g.keys || decodeKeys(new Uint8Array(0x10000));
		const put = (k, which, v) => change(t("editor.undo.edit"), () => {
			const next = roles.map((r) => ({ ...r }));
			next[k][which] = v;
			S.model.general = { ...S.model.general, keys: next };
		});
		const fnSelect = (k, which, home) => {
			const sel = h("select", { "aria-label": `${names[k]} ${t("editor.w2.keys_" + which)}` });
			KEY_FNS.forEach((name, i) => {
				if (KEY_FN_RETIRED.includes(i)) return;
				if (which === "hold" && KEY_FN_PRESS_ONLY.includes(i)) return;
				if (which === "press" && KEY_FN_HOLD_ONLY.includes(i)) return;
				if (home && KEY_FN_PRESS_ONLY.includes(i)) return;
				sel.append(h("option", { value: String(i) }, t("editor.w2.fn." + name)));
			});
			sel.value = String(roles[k][which]);
			if (sel.value !== String(roles[k][which])) sel.value = "0";
			sel.addEventListener("change", () => put(k, which, Number(sel.value)));
			return sel;
		};
		const enumSel = (key, opts) => {
			const sel = h("select", { id: "g-" + key }, h("option", { value: "" }, t("editor.general.not_set")),
				...opts.map(([v, label]) => h("option", { value: String(v) }, label)));
			sel.value = g[key] == null ? "" : String(g[key]);
			if (key === "talkConfirm" && g[key] === 2)
				sel.value = "1";	// W2WFP (w2wfp.md 31): the retired "screen and tone" is on
			sel.addEventListener("change", () => change(t("editor.undo.edit"),
				() => (S.model.general = { ...S.model.general, [key]: sel.value === "" ? null : Number(sel.value) })));
			return sel;
		};
		// The PTT tones, the plain way: the start or end signaling tone (RECORD_KEYS) on the speaker in every mode, the
		// standard sound; Off silences it; Not set leaves the radio's own. Anything else set on the Signaling tones
		// cards (on air, a chain of steps) reads as Custom and is left as it is
		const pttTone = (name, label) => {
			const rec = g[name];
			const plain = (out) => rec && rec.dmr === out && rec.fm === out && rec.ms.every((x) => x === 0);
			const now = rec == null ? "" : plain(2) ? "beep" : plain(1) ? "off" : "custom";
			const sel = h("select", { id: "g-" + name + "Ptt" },
				h("option", { value: "" }, t("editor.general.not_set")),
				h("option", { value: "beep" }, t("editor.w2.ptt_beep")),
				h("option", { value: "off" }, t("editor.general.off")),
				now === "custom" ? h("option", { value: "custom" }, t("editor.w2.ptt_custom")) : null);
			sel.value = now;
			sel.addEventListener("change", () => {
				if (sel.value === "custom") return;
				const out = sel.value === "beep" ? 2 : 1;
				const next = sel.value === "" ? null : { dmr: out, fm: out, hz: Array(SIG_STEPS).fill(0), ms: Array(SIG_STEPS).fill(0) };
				change(t("editor.undo.edit"), () => (S.model.general = { ...S.model.general, [name]: next }));
			});
			return h("div", { class: "form-row" }, h("label", { for: "g-" + name + "Ptt" }, label), sel,
				h("span", { class: "small muted" }, t("editor.w2.ptt_tone_help")));
		};
		const homeFirst = names.homeFirst ?? names.length;
		return [
			h("h3", {}, t("editor.w2.keys_title")),
			h("p", { class: "small muted" }, t("editor.w2.keys_help")),
			h("table", { class: "w2-keys" },
				h("thead", {}, h("tr", {}, h("th", {}, t("editor.w2.keys_key")), h("th", {}, t("editor.w2.keys_press")), h("th", {}, t("editor.w2.keys_hold")))),
				h("tbody", {}, ...names.map((name, k) => h("tr", {}, h("th", { scope: "row" }, name),
					h("td", {}, fnSelect(k, "press", k >= homeFirst)), h("td", {}, fnSelect(k, "hold", k >= homeFirst)))))),
			h("div", { class: "form-grid ed-radio-form" },
				h("div", { class: "form-row" }, h("label", { for: "g-updownHome" }, t("editor.w2.updown")),
					enumSel("updownHome", [[0, t("editor.w2.updown0")], [1, t("editor.w2.updown1")], [2, t("editor.w2.updown2")]]),
					h("span", { class: "small muted" }, t("editor.w2.updown_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-homeLayout" }, t("editor.w2.home")),
					enumSel("homeLayout", [[0, t("editor.w2.home0")], [1, t("editor.w2.home1")]]),
					h("span", { class: "small muted" }, t("editor.w2.home_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-tgShow" }, t("editor.w2.tg")),
					enumSel("tgShow", [[0, t("editor.w2.tg0")], [1, t("editor.w2.tg1")], [2, t("editor.w2.tg2")]]),
					h("span", { class: "small muted" }, t("editor.w2.tg_help"))),
				pttTone("sigBegin", t("editor.w2.ptt_press")),
				pttTone("sigEnd", t("editor.w2.ptt_release")),
				h("div", { class: "form-row" }, h("label", { for: "g-splash" }, t("editor.w2.splash")),
					enumSel("splash", [[0, t("editor.w2.splash0")], [1, t("editor.w2.splash1")], [2, t("editor.w2.splash2")]]),
					h("span", { class: "small muted" }, t("editor.w2.splash_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-autoLock" }, t("editor.w2.autolock")),
					enumSel("autoLock", [[0, t("editor.w2.autolock0")], [30, "30 s"], [60, "1 min"], [300, "5 min"]]),
					h("span", { class: "small muted" }, t("editor.w2.autolock_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-pttLocked" }, t("editor.w2.ptt_locked")),
					enumSel("pttLocked", [[1, t("editor.general.on")], [0, t("editor.general.off")]]),
					h("span", { class: "small muted" }, t("editor.w2.ptt_locked_help"))),
				// W2WFP night mode (w2wfp.md 15): picking a hue puts Night mode on SK2's hold when that is free
				(() => {
					const sel = h("select", { id: "g-nightColor" }, h("option", { value: "" }, t("editor.general.not_set")),
						h("option", { value: "0" }, t("editor.w2.night_red")), h("option", { value: "1" }, t("editor.w2.night_green")));
					sel.value = g.nightColor == null ? "" : String(g.nightColor);
					sel.addEventListener("change", () => change(t("editor.undo.edit"), () => {
						const next = { ...S.model.general, nightColor: sel.value === "" ? null : Number(sel.value) };
						const night = KEY_FNS.indexOf("nightMode");
						if (sel.value !== "" && !roles.some((r) => r.press === night || r.hold === night) && roles[1] && roles[1].hold <= 1) {
							next.keys = roles.map((r, i) => (i === 1 ? { ...r, hold: night } : { ...r }));
						}
						S.model.general = next;
					}));
					return h("div", { class: "form-row" }, h("label", { for: "g-nightColor" }, t("editor.w2.night")), sel,
						h("span", { class: "small muted" }, t("editor.w2.night_help")));
				})(),
				// W2WFP display styles (w2wfp.md 29): picking a style or a mode puts Bright / Dark mode on SK2's press
				// when that is free (Default or Nothing) and no key has it yet
				...(() => {
					const bd = KEY_FNS.indexOf("brightDark");
					const pick = (key, opts) => {
						const sel = h("select", { id: "g-" + key }, h("option", { value: "" }, t("editor.general.not_set")),
							...opts.map(([v, label]) => h("option", { value: String(v) }, label)));
						sel.value = g[key] == null ? "" : String(g[key]);
						sel.addEventListener("change", () => change(t("editor.undo.edit"), () => {
							const next = { ...S.model.general, [key]: sel.value === "" ? null : Number(sel.value) };
							if (sel.value !== "" && !roles.some((r) => r.press === bd || r.hold === bd) && roles[1] && roles[1].press <= 1) {
								next.keys = roles.map((r, i) => (i === 1 ? { ...r, press: bd } : { ...r }));
							}
							S.model.general = next;
						}));
						return sel;
					};
					return [
						h("div", { class: "form-row" }, h("label", { for: "g-displayStyle" }, t("editor.w2.style")),
							pick("displayStyle", [[0, t("editor.w2.style0")], [1, t("editor.w2.style1")], [2, t("editor.w2.style2")], [3, t("editor.w2.style3")]]),
							h("span", { class: "small muted" }, t("editor.w2.style_help"))),
						h("div", { class: "form-row" }, h("label", { for: "g-displayMode" }, t("editor.w2.mode")),
							pick("displayMode", [[0, t("editor.w2.mode0")], [1, t("editor.w2.mode1")]]),
							h("span", { class: "small muted" }, t("editor.w2.mode_help"))),
						h("div", { class: "form-row" }, h("label", { for: "g-utcOffset" }, t("editor.w2.utc")),
							enumSel("utcOffset", Array.from({ length: 27 }, (_, i) => [i - 12, "UTC" + (i - 12 >= 0 ? "+" : "") + (i - 12)])),
							h("span", { class: "small muted" }, t("editor.w2.utc_help"))),
						h("div", { class: "form-row" }, h("label", { for: "g-styleExtras" }, t("editor.w2.extras")),
							enumSel("styleExtras", [[0, t("editor.w2.extras0")], [1, t("editor.w2.extras1")], [2, t("editor.w2.extras2")],
								[3, t("editor.w2.extras3")], [4, t("editor.w2.extras4")], [7, t("editor.w2.extras7")]]),
							h("span", { class: "small muted" }, t("editor.w2.extras_help"))),
					];
				})(),
				h("div", { class: "form-row" }, h("label", { for: "g-nightLevel" }, t("editor.w2.night_level")),
					enumSel("nightLevel", [[5, "5%"], [10, "10%"], [20, "20%"], [30, "30%"], [50, "50%"]]),
					h("span", { class: "small muted" }, t("editor.w2.night_level_help"))),
				// W2WFP NXDN (w2wfp.md 23, 24): the alias Kenwoods show, and the repeater's talk confirmation
				field("nxdnAlias", t("editor.w2.nxdn_alias"), NXDN_ALIAS_MAX, t("editor.w2.nxdn_alias_help"),
					(v) => (aliasOk(v) ? { value: v === "" ? null : v } : { error: t("editor.w2.nxdn_alias_err") })),
				h("div", { class: "form-row" }, h("label", { for: "g-talkConfirm" }, t("editor.w2.talk_confirm")),
					// (2, once "screen and tone", is on: the radio plays no tone; w2wfp.md 31)
					enumSel("talkConfirm", [[1, t("editor.general.on")], [0, t("editor.general.off")]]),
					h("span", { class: "small muted" }, t("editor.w2.talk_confirm_help")))),
			// W2WFP audio (w2wfp.md 36): the radio's Settings > Audio. Each is taken by the radio when it changes from
			// what the codeplug said before; Not set leaves the radio's own
			h("h3", {}, t("editor.w2.audio_title")),
			h("p", { class: "small muted" }, t("editor.w2.audio_help")),
			h("div", { class: "form-grid ed-radio-form" },
				h("div", { class: "form-row" }, h("label", { for: "g-micSens" }, t("editor.w2.mic_sens")),
					enumSel("micSens", [[1, t("editor.w2.low")], [0, t("editor.w2.medium")], [2, t("editor.w2.high")]]),
					h("span", { class: "small muted" }, t("editor.w2.mic_sens_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-micGain" }, t("editor.w2.mic_gain")),
					enumSel("micGain", Array.from({ length: 11 }, (_, i) => [i, i === 5 ? "5 (" + t("editor.w2.mic_gain_unity") + ")" : String(i)])),
					h("span", { class: "small muted" }, t("editor.w2.mic_gain_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-eqTx" }, t("editor.w2.eq_tx")),
					enumSel("eqTx", EQ_STYLES.map((k, i) => [i, t("editor.w2.eq_" + k)])),
					h("span", { class: "small muted" }, t("editor.w2.eq_tx_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-eqRx" }, t("editor.w2.eq_rx")),
					enumSel("eqRx", EQ_STYLES.map((k, i) => [i, t("editor.w2.eq_" + k)])),
					h("span", { class: "small muted" }, t("editor.w2.eq_rx_help"))),
				h("div", { class: "form-row" }, h("label", { for: "g-rxSens" }, t("editor.w2.rx_sens")),
					enumSel("rxSens", [[0, t("editor.w2.normal")], [1, t("editor.w2.medium")], [2, t("editor.w2.low")], [3, t("editor.w2.local")]]),
					h("span", { class: "small muted" }, t("editor.w2.rx_sens_help")))),
		];
	}
