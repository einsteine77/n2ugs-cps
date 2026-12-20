// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// Codeplug statistics: after Write to Radio, the editor reports how big the codeplug is and which parts it uses, so
// N2UGS can see what people build with each firmware release. Counts only: never a name, frequency, ID, callsign,
// key or any other value from the codeplug. Same server and the same off switch as the flasher's flash statistics
// (data/site.json reports.api; "n2ugs-reporting-off" in localStorage, or ?reporting=0 for one visit). Practice mode,
// a copy opened from disk (the offline zip) and a site without the address send nothing.

import { h, t, ROOT } from "../flasher/dom.js?v=e2c534bcab";
import { REPORTING } from "../report.js?v=f731d27c9a";
import { kindName } from "../codeplug/modes.js?v=7001f20df9";

const OFF_KEY = "n2ugs-reporting-off";
const off = () => { try { return localStorage.getItem(OFF_KEY) === "1"; } catch { return false; } };
let api = null;		// the statistics address, or null: nothing is sent
let version = "";

// The browser and system families: name and major version only
function browserFamily() {
	const d = navigator.userAgentData;
	const brand = d?.brands?.find((b) => /edge|opera|chrom|brave|vivaldi|samsung/i.test(b.brand) && !/^chromium$/i.test(b.brand))
		|| d?.brands?.find((b) => /chrom/i.test(b.brand));
	if (brand) return `${brand.brand.replace(/^Google /, "").replace(/^Microsoft /, "")} ${brand.version}`;
	const ua = navigator.userAgent;
	for (const [re, name] of [[/Edg\/(\d+)/, "Edge"], [/OPR\/(\d+)/, "Opera"], [/Firefox\/(\d+)/, "Firefox"], [/Chrome\/(\d+)/, "Chrome"], [/Version\/(\d+).*Safari/, "Safari"]]) {
		const m = ua.match(re);
		if (m) return `${name} ${m[1]}`;
	}
	return "other";
}
function osFamily() {
	const p = navigator.userAgentData?.platform || navigator.platform || "";
	const ua = navigator.userAgent;
	if (/android/i.test(p + ua)) return "Android";
	if (/cros/i.test(p + ua)) return "ChromeOS";
	if (/win/i.test(p)) return "Windows";
	if (/mac/i.test(p)) return "macOS";
	if (/iphone|ipad|ios/i.test(p + ua)) return "iOS";
	if (/linux/i.test(p)) return "Linux";
	return "other";
}

// How many of each part the codeplug has, and how many channels of each mode. Lengths and counts, nothing else
export function codeplugCounts(m) {
	const len = (x) => (Array.isArray(x) ? x.length : 0);
	const counts = {
		channels: len(m.channels), zones: len(m.zones), contacts: len(m.contacts), rx_lists: len(m.rxLists),
		dtmf_contacts: len(m.dtmfContacts), aprs: len(m.aprs), systems: len(m.systems), scan_lists: len(m.scanLists),
		fire_tones: len(m.fireTones), mdc_units: len(m.mdcUnits), wx_rooms: len(m.wxRooms), iddb: m.iddb?.count || 0,
	};
	const modes = {};
	for (const c of m.channels || []) {
		const k = c.kind ? kindName(c.kind) : c.mode === "dmr" ? "DMR" : "FM";
		modes[k] = (modes[k] || 0) + 1;
	}
	return { counts, modes };
}

// Read the address once, and show the notice's switch. Call at start; the notice is #codeplug-log on the page
export async function initUsage() {
	try {
		const site = await (await fetch(`${ROOT}data/site.json`)).json();
		version = site.version || site.git || "";
		const a = site.reports?.api || "";
		api = location.protocol.startsWith("http") && /^https:\/\/[^/]+/.test(a) ? (a.endsWith("/") ? a : `${a}/`) : null;
	} catch { api = null; }
	drawSwitch();
}

function drawSwitch() {
	const box = document.getElementById("codeplug-log");
	if (!box) return;
	box.hidden = !api;
	const slot = document.getElementById("codeplug-log-switch");
	if (!slot) return;
	const link = (text, fn) => h("a", { href: "#", onclick: (e) => { e.preventDefault(); e.stopPropagation(); fn(); } }, text);
	if (REPORTING && !off()) {
		slot.replaceChildren(link(t("flash.log.off"), () => {
			try { localStorage.setItem(OFF_KEY, "1"); } catch { /* off for this visit only */ }
			drawSwitch();
		}));
	} else {
		slot.replaceChildren(t("flash.log.is_off"), " · ", link(t("flash.log.on"), () => {
			try { localStorage.removeItem(OFF_KEY); } catch { /* nothing kept */ }
			if (!REPORTING) {
				const u = new URL(location.href);
				u.searchParams.delete("reporting");
				location.replace(u);
				return;
			}
			drawSwitch();
		}));
	}
}

// One Write to Radio, finished or failed. Fire and forget: the write never waits for it
export function reportWrite({ sim, conn, model, ok, reason = "", bytes = 0, ms = 0 }) {
	if (!api || sim || !REPORTING || off() || !model) return;
	const { counts, modes } = codeplugCounts(model);
	const body = {
		id: crypto.randomUUID(), tool: "editor", tool_version: version, result: ok ? "success" : "fail", reason: ok ? "" : String(reason).slice(0, 300),
		radio: conn?.radio?.id || "", firmware: conn?.probe?.git || "", cable: !conn ? "" : conn.cable ? "programming cable" : "radio USB",
		browser: browserFamily(), os: osFamily(), install: matchMedia("(display-mode: standalone)").matches ? "app" : "tab",
		language: (navigator.language || "").split("-")[0], counts, modes, bytes: bytes || 0, write_ms: Math.round(ms) || 0,
	};
	fetch(new URL("codeplugs", api), { method: "POST", keepalive: true, headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) }).catch(() => {});
}
