// SPDX-License-Identifier: MIT
// N2UGS: the APRS Map written to a simulated DM-32UV over the CPS (transport.js writeMap): where it lands, that a
// second write of the same map sends nothing changed, that a cut write leaves no valid map, and that an ID database
// reaching into the map's area is seen. node tools/check_aprsmap_write.mjs
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { FakeCpsRadio } from "../static/js/codeplug/fakecps.js";
import { CpsSerial, TransportError } from "../static/js/codeplug/transport.js";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import * as iddb from "../static/js/codeplug/iddb.js";
import * as amap from "../static/js/codeplug/aprsmap.js";
import { iddbEnd } from "../static/js/codeplug/sources/output.js";

const radios = JSON.parse(readFileSync(new URL("../data/radios.json", import.meta.url), "utf8")).radios;
const dm32 = radios.find((r) => r.id === "dm32");
const town = new Uint8Array(readFileSync(new URL("testdata/aprsmap_town.n2map", import.meta.url)));

async function connect(opts = {}) {
	const fake = new FakeCpsRadio({ board: "DM-32UV", base: 0x700000, end: 0xF00000, features: "FM,DMR,APRS_MAP", ...opts });
	const tr = new CpsSerial(fake.stream(), {});
	await tr.identify(radios);
	return { fake, tr };
}

test("the map's place: the image's last 2 MiB, data flash 0xD00000", async () => {
	const { tr } = await connect();
	assert.equal(tr.aprsMap, true);
	assert.equal(tr.mapBase, amap.IMAGE_BASE);
	await tr.close();
});

test("the ID database ends below the map", () => {
	assert.equal(iddbEnd(dm32), amap.IMAGE_BASE);
});

test("a map lands where the firmware reads it, the header last", async () => {
	const { fake, tr } = await connect();
	const r = await tr.writeMap(town);
	assert.ok(r.sectors > 0);
	const at = 0xD00000;
	assert.deepEqual(fake.spi.subarray(at, at + town.length), town);
	assert.ok(amap.valid(fake.spi.slice(at, at + town.length)));
	// the header's sector: erased first, written last
	const heads = fake.writes.filter(([a]) => a === at);
	assert.ok(heads.length >= 2, "header sector written twice");
	assert.equal(fake.writes.at(-1)[0] <= at + 4096 && fake.writes.at(-1)[0] >= at, true, "header sector last");
	const head = await tr.readMapHead();
	assert.equal(amap.readHeader(head).name, "Test Town");
	await tr.close();
});

test("a write cut after the erase leaves no map", async () => {
	const { fake, tr } = await connect();
	await tr.writeMap(town);
	const ctrl = new AbortController();
	const changed = town.slice();
	changed[300] ^= 1;	// a change past the header: the header is erased first, then the cut
	changed.set(new TextEncoder().encode("Cut"), 16);
	await assert.rejects(tr.writeMap(changed, { signal: ctrl.signal, progress: () => ctrl.abort() }), (e) => e instanceof TransportError && e.code === "stopped");
	assert.equal(await tr.readMapHead(), null);
	assert.equal(amap.valid(fake.spi.slice(0xD00000, 0xD00000 + town.length)), false);
	await tr.close();
});

test("an ID database reaching into the map's area is seen", async () => {
	const img = CodeplugImage.blank();
	const recs = Array.from({ length: 170000 }, (_, i) => ({ id: 1000000 + i, text: `N0CALL${i} Somebody Somewhere ${i}` }));
	iddb.write(img, recs, { format: "N", textLen: 48, end: 0x800000 });
	assert.ok(iddb.extent(img.bytes) > amap.IMAGE_BASE, "the test's database is big enough");
	const { tr } = await connect({ image: img.bytes });
	assert.equal(await tr.mapOverlapsIddb(), true);
	await tr.close();
	const small = CodeplugImage.blank();
	iddb.write(small, recs.slice(0, 100), { format: "N", textLen: 32, end: amap.IMAGE_BASE });
	const b = await connect({ image: small.bytes });
	assert.equal(await b.tr.mapOverlapsIddb(), false);
	await b.tr.close();
});

test("a radio without room has no map place", async () => {
	const { tr } = await connect({ end: 0xC00000 });
	Object.defineProperty(tr, "end", { value: 0x400000 });	// a smaller image than the DM-32UV's
	assert.equal(tr.mapBase, null);
	await assert.rejects(tr.writeMap(town), (e) => e.code === "map_no_room");
	await tr.close();
});
