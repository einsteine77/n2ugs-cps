// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// The APRS Map converter (static/js/codeplug/aprsmap.js): a synthetic town built, checked whole, read back within
// each level's tolerance, its classes on the right levels, and Overpass's JSON parsed. Run from the repository root:
//
//     node tools/check_aprsmap.mjs [out.n2map]
import { writeFileSync } from "node:fs";
import * as M from "../static/js/codeplug/aprsmap.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};

// A town about (42.96, -78.70): a street grid every 200 m, two primary roads, a motorway, a river and a rail line
const lat = 42.96, lon = -78.70, km = 6;
const dLat = 1 / 111000, dLon = 1 / (111320 * Math.cos((lat * Math.PI) / 180));
const pt = (e, n) => [lat + n * dLat, lon + e * dLon];
const lines = [];
for (let k = -20; k <= 20; k++) {
	lines.push({ cls: M.CLS.STREET, pts: [pt(k * 200, -4000), pt(k * 200, 0), pt(k * 200, 4000)] });
	lines.push({ cls: M.CLS.STREET, pts: [pt(-4000, k * 200), pt(0, k * 200), pt(4000, k * 200)] });
}
lines.push({ cls: M.CLS.PRIMARY, pts: [pt(-5500, -1000), pt(5500, 1000)] });
lines.push({ cls: M.CLS.PRIMARY, pts: [pt(1000, -5500), pt(-1000, 5500)] });
lines.push({ cls: M.CLS.MOTORWAY, pts: [pt(-5800, 3000), pt(-2000, 2600), pt(2000, 2900), pt(5800, 2500)] });
const river = [];
for (let e = -5800; e <= 5800; e += 100) river.push(pt(e, -3000 + 400 * Math.sin(e / 900)));
lines.push({ cls: M.CLS.RIVER, pts: river });
lines.push({ cls: M.CLS.RAIL, pts: [pt(-5800, -5000), pt(5800, 5000)] });

const { bytes, stats } = M.build(lines, { name: "Test Town", lat, lon, radiusKm: km });
check("built under the 2 MiB area", bytes.length > M.HEADER && bytes.length <= M.MAX_BYTES);
check("whole by its checksum", M.valid(bytes));
const h = M.readHeader(bytes);
check("header: name, levels, size", h.name === "Test Town" && h.levels.length === 3 && h.size === bytes.length);
check("covers the area", Math.abs(h.width - 2 * km * 1000) < 20 && Math.abs(h.height - 2 * km * 1000) < 20);

// Read back: classes per level, and every point near where it was put
const seen = [new Set(), new Set(), new Set()];
let worst = [0, 0, 0], points = 0;
const near = (x, y) => {	// distance to the closest input segment, meters
	let best = Infinity;
	for (const { pts } of lines) {
		const m = pts.map(([la, lo]) => [(Math.round(lo * 1e7) - h.lon0) * h.kx, (Math.round(la * 1e7) - h.lat0) * h.ky]);
		for (let i = 1; i < m.length; i++) {
			const [ax, ay] = m[i - 1], [bx, by] = m[i], dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
			const t = l2 ? Math.max(0, Math.min(1, ((x - ax) * dx + (y - ay) * dy) / l2)) : 0;
			best = Math.min(best, Math.hypot(x - ax - t * dx, y - ay - t * dy));
		}
	}
	return best;
};
for (let k = 0; k < 3; k++) {
	let n = 0;
	M.forEachLine(bytes, k, (cls, pts) => {
		seen[k].add(cls);
		for (const [x, y] of pts) {
			if (n++ % 7) continue;	// a sample: the check is quadratic
			worst[k] = Math.max(worst[k], near(x, y));
			points++;
		}
	});
}
check("level 0: major roads and the river only", [...seen[0]].every((c) => [0, 1, 2, 8, 10].includes(c)) && seen[0].has(0));
check("level 1: no streets", !seen[1].has(M.CLS.STREET) && seen[1].has(M.CLS.RAIL));
check("level 2: streets", seen[2].has(M.CLS.STREET));
check(`points within each level's tolerance (${worst.map((w) => w.toFixed(1)).join(", ")} m)`,
	worst[0] <= M.LEVELS[0].tol + 16 && worst[1] <= M.LEVELS[1].tol + 4 && worst[2] <= M.LEVELS[2].tol + 1 && points > 100);

// A changed byte fails the check
const bad = bytes.slice();
bad[bad.length - 1] ^= 1;
check("a changed byte fails the checksum", !M.valid(bad));
check("not a map: no header", M.readHeader(new Uint8Array(300)) === null);

// Overpass
const json = { elements: [
	{ type: "way", tags: { highway: "residential" }, geometry: [{ lat: 1, lon: 2 }, { lat: 1.1, lon: 2.1 }] },
	{ type: "way", tags: { highway: "footway" }, geometry: [{ lat: 1, lon: 2 }, { lat: 1.1, lon: 2.1 }] },
	{ type: "way", tags: { waterway: "river" }, geometry: [{ lat: 1, lon: 2 }, { lat: 1.1, lon: 2.1 }] },
	{ type: "node", lat: 1, lon: 2 },
] };
const parsed = M.parseOverpass(json);
check("Overpass: drawn ways kept, others left", parsed.length === 2 && parsed[0].cls === M.CLS.STREET && parsed[1].cls === M.CLS.RIVER);
check("Overpass query names the box", M.overpassQuery(M.bbox(lat, lon, 5)).includes("42.91") && M.overpassQuery(M.bbox(lat, lon, 5)).includes("out geom"));

console.log(`map ${stats.bytes} bytes, levels ${stats.levels.map((l) => l.bytes).join(" / ")}`);
if (process.argv[2]) writeFileSync(process.argv[2], bytes);
if (failed) {
	console.log(`${failed} failed`);
	process.exit(1);
}
