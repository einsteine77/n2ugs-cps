// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// Starts the packed app with settings of its own, makes a codeplug and opens the RepeaterBook window; nothing is sent
// anywhere. Run: node smoke.mjs <the app's program> [its options]
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const [exe, ...options] = process.argv.slice(2), sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "n2ugs-smoke-"));
const app = spawn(exe, [...options, "--remote-debugging-port=9391", `--user-data-dir=${dir}`], { stdio: "ignore" });
app.on("error", (e) => console.log(`FAIL the app starts: ${e.message}`));
let failed = 0;
const check = (name, ok, got) => {
	console.log(`${ok ? "ok  " : "FAIL"} ${name}${ok ? "" : `: ${got}`}`);
	if (!ok) failed++;
};
try {
	let page;
	for (let i = 0; i < 80 && !page; i++) {
		await sleep(500);
		try {
			page = (await (await fetch("http://127.0.0.1:9391/json")).json()).find((x) => x.type === "page" && /codeplug-editor/.test(x.url));
		} catch { /* not up yet */ }
	}
	check("the app opens the editor", !!page, "no window in 40 seconds");
	const ws = new WebSocket(page.webSocketDebuggerUrl), waiting = new Map();
	let n = 0;
	await new Promise((r) => { ws.onopen = r; });
	ws.onmessage = (e) => {
		const m = JSON.parse(e.data);
		waiting.get(m.id)?.(m.result?.result?.value);
	};
	const ev = (expression) => new Promise((r) => {
		waiting.set(++n, r);
		ws.send(JSON.stringify({ id: n, method: "Runtime.evaluate", params: { expression, returnByValue: true, awaitPromise: true } }));
		setTimeout(r, 8000);
	});
	const press = (text) => ev(`(() => { const b = [...document.querySelectorAll("button")].find((b) => b.offsetParent && b.textContent.trim() === ${JSON.stringify(text)}); b?.click(); return !!b; })()`);
	await sleep(3000);
	await ev('document.querySelectorAll("dialog[open]").forEach((d) => d.close())');
	check("New makes a codeplug", await press("New"));
	await sleep(600);
	await ev('document.querySelector("[data-tab=channels]").click()');
	await sleep(400);
	check("there is a RepeaterBook button", await press("RepeaterBook"));
	await sleep(800);
	const text = await ev('document.querySelector(".rr-dialog")?.innerText ?? ""');
	check("its window asks for the user's own token", /token/i.test(text ?? ""), text);
	const s = await ev("n2ugsRepeaterBook.status()");
	check("no token, a whole day's searches", s?.token === false && s?.left === 60, JSON.stringify(s));
} catch (e) {
	check("the run", false, e.message);
} finally {
	app.kill();
}
await sleep(1000);
try {
	fs.rmSync(dir, { recursive: true, force: true });
} catch { /* still closing */ }
process.exit(failed ? 1 : 0);
