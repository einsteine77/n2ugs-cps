// SPDX-License-Identifier: MIT
// Copyright (c) 2026 OE4JHW
// Copyright (c) 2026 N2UGS (changes)
// The Screen mirror page, from EasyDV's site/mirror.js (https://github.com/AlpineRadioWaves/EasyDV)
import { page } from "../i18n.js?v=c0ea2b4cfd";
import { SerialStream, Link, browserErrorKey, knownRadioPort, serialApi, serialSupported } from "../flasher/link.js?v=133367856f";
import { Mirror } from "./link.js?v=b6c96864fe";

const { t } = page;
// The programming cables' USB-serial chips, as the flasher and the editor list them
const CABLES = [0x0403, 0x1A86, 0x10C4, 0x067B].map((usbVendorId) => ({ usbVendorId }));
const $ = (id) => document.getElementById(`mirror-${id}`);
const canvas = $("screen"), ctx = canvas.getContext("2d"), stage = $("stage");
let mirror = null, image = null, inset = [0, 0, 0, 0], queued = false;

function say(key, bad = false) {
	$("state").textContent = key ? t(key) : "";
	$("state").classList.toggle("err", bad);
}
const label = () => { $("go").textContent = t(mirror ? "mirror.stop" : "mirror.start"); };

// The visible part of the panel (the bezel hides its insets), at most once per screen refresh of the computer
function draw(m) {
	if (queued) return;
	queued = true;
	requestAnimationFrame(() => {
		queued = false;
		const [top, bottom, left, right] = inset;
		const w = m.width - left - right, h = m.height - top - bottom;
		if (!image || canvas.width !== w || canvas.height !== h) {
			canvas.width = w;
			canvas.height = h;
			image = ctx.createImageData(w, h);
			stage.classList.add("live");
			$("save").disabled = $("full").disabled = false;
			fit();
		}
		const out = new Uint32Array(image.data.buffer);
		for (let y = 0; y < h; y++) {
			const from = (y + top) * m.width + left;
			out.set(m.px.subarray(from, from + w), y * w);
		}
		ctx.putImageData(image, 0, 0);
	});
}

function fit() {
	if (!image) return;
	const full = document.fullscreenElement === stage, dpr = devicePixelRatio || 1, sharp = $("sharp").checked;
	const wide = full ? innerWidth : stage.clientWidth - 24;
	const high = full ? innerHeight : Math.max(480, innerHeight - 200);
	let k = Math.min(wide / canvas.width, high / canvas.height);
	if (sharp && k * dpr >= 1) k = Math.floor(k * dpr) / dpr;	// every dot the same size
	canvas.style.width = `${canvas.width * k}px`;
	canvas.style.height = `${canvas.height * k}px`;
	canvas.style.imageRendering = sharp ? "pixelated" : "auto";
}

async function go() {
	if (mirror) { mirror.on = false; return; }
	if (!serialSupported()) { say("flash.err.no_serial", true); return; }
	let stream = null;
	$("go").disabled = true;
	try {
		say("mirror.connecting");
		const known = await knownRadioPort(CABLES, (p) => !!p.board);
		stream = known?.stream || await SerialStream.open(await serialApi().requestPort({ filters: CABLES }));
		const link = new Link(stream, { timeout: 700 });
		const v = known?.probe.version || await link.version().catch(() => null);
		if (!v) { say("mirror.silent", true); return; }
		if (v.programming_locked === "1") { say("mirror.locked", true); return; }
		inset = (v.inset || "0,0,0,0").split(",").map(Number);
		mirror = new Mirror(link, draw);
		mirror.started = (fast) => say(fast ? "mirror.live" : "mirror.live_slow");
		$("go").disabled = false;
		label();
		await mirror.run();
		say("mirror.stopped");
	} catch (e) {
		// No port picked is no error. A fault before the first picture is the port's or the cable's
		if (e?.name === "NotFoundError" && !mirror) say("");
		else say(!mirror && browserErrorKey(e) === "flash.err.port_busy" ? "flash.err.port_busy" : mirror ? "mirror.lost" : "mirror.silent", true);
	} finally {
		mirror = null;
		try { await stream?.close(); } catch { /* gone */ }
		$("go").disabled = false;
		label();
	}
}

// The picture as a PNG at 4 times its size
function save() {
	if (!image) return;
	const big = document.createElement("canvas"), x = big.getContext("2d"), a = document.createElement("a"), d = new Date();
	const two = (n) => String(n).padStart(2, "0");
	big.width = canvas.width * 4;
	big.height = canvas.height * 4;
	x.imageSmoothingEnabled = false;
	x.drawImage(canvas, 0, 0, big.width, big.height);
	a.href = big.toDataURL("image/png");
	a.download = `dm32-screen-${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}-${two(d.getHours())}${two(d.getMinutes())}${two(d.getSeconds())}.png`;
	a.click();
}

const full = () => (document.fullscreenElement ? document.exitFullscreen() : stage.requestFullscreen?.());

$("go").addEventListener("click", go);
$("save").addEventListener("click", save);
$("full").addEventListener("click", full);
$("sharp").addEventListener("change", fit);
stage.addEventListener("dblclick", () => { if (image) full(); });
addEventListener("resize", fit);
document.addEventListener("fullscreenchange", () => setTimeout(fit, 50));
addEventListener("pagehide", () => { if (mirror) mirror.on = false; });
label();
$("go").disabled = false;
