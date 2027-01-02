// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RepeaterBook in the web editor, through its own pages (server/rb-connect): an unseen frame there holds the access
// token and asks for listings; this page gets the listings alone. RepeaterBook approved this for
// www.flashmydm32.com alone; an empty CONNECT turns it off. A copy of the site elsewhere, or saved, never has it.

export const CONNECT = "https://rb.flashmydm32.com";
const HOME = "https://www.flashmydm32.com";

let web = null;
export function webBridge() {
	if (!CONNECT || globalThis.location?.origin !== HOME) return null;
	return web ??= make();
}

function make() {
	const waiting = new Map();
	let frame = null, ready = null, loaded = null, seq = 0, attempt = "", heard = () => {};
	addEventListener("message", (e) => {
		if (e.origin !== CONNECT || !frame || e.source !== frame.contentWindow || e.data?.rb !== 1) return;
		const { id, event, result } = e.data;
		if (result?.attempt) attempt = result.attempt;
		if (event === "ready") loaded();
		else if (event === "auth") heard(result);
		else if (waiting.has(id)) {
			waiting.get(id)(result);
			waiting.delete(id);
		}
	});
	// The frame, made at the first use and kept while the page is open: true once it answers
	const open = () => ready ??= new Promise((done) => {
		const timer = setTimeout(() => {
			frame.remove();
			frame = ready = null;
			done(false);
		}, 15e3);
		loaded = () => {
			clearTimeout(timer);
			done(true);
		};
		frame = Object.assign(document.createElement("iframe"), { src: `${CONNECT}/bridge`, hidden: true, title: "RepeaterBook" });
		frame.setAttribute("aria-hidden", "true");
		document.body.append(frame);
	});
	const ask = async (op, more = {}) => {
		if (!(await open())) return { error: "offline", token: false, left: 0, until: 0 };
		return new Promise((done) => {
			waiting.set(++seq, done);
			frame.contentWindow.postMessage({ rb: 1, id: seq, op, ...more }, CONNECT);
		});
	};
	return {
		web: true,
		status: () => ask("status"),
		forget: () => ask("forget"),
		search: (state, callsign) => ask("search", { state, callsign }),
		// Straight from a click, or the browser blocks the window: false then, or before the frame has answered
		authorize: () => !!attempt && !!window.open(`${CONNECT}/start#${attempt}`, "n2ugs-rb", "popup,width=560,height=760"),
		onAuth: (f) => {
			heard = f;
		},
	};
}
