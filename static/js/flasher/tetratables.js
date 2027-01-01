// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Copyright (c) 2026 N2UGS (the browser version of tools/tetra_tables.py)
// TETRA voice: ETSI's speech codebooks, from the archive the user downloaded from ETSI, into the image on this computer.
// They are ETSI's: this site never holds, sends or offers them. Only the tables' numbers are read, no ETSI code. The
// layout is tetra_tables_t's (the firmware's core/tetra/tetra_acelp.h): magic, version, body length, CRC, 16-bit numbers.

import { concat, crc32, le32, sha256, u32le } from "./bytes.js?v=0";
import { unzip } from "./zip.js?v=0";

export const ETSI_URL = "https://www.etsi.org/deliver/etsi_en/300300_300399/30039502/01.03.03_60/en_30039502v010303p0.zip";
// The archives whose tables are known to be the right ones (V1.3.1 and V1.3.3 hold the same)
const KNOWN = ["1fe18c4773c8ccb52ef23ca5b4a0b0841b38d54ddd5d9c7d86eb8b060f132f39",
	"06fa7611fc92d46a2c0fb173aa3e007dc80a0c3f03b94eb8ed181c9b7e5f3034"];
const MAGIC = 0x54545443, VERSION = 1;
const TABLES = [["C-CODE/CLSP_334.TAB", "dico1_clsp", 256 * 3], ["C-CODE/CLSP_334.TAB", "dico2_clsp", 512 * 3],
	["C-CODE/CLSP_334.TAB", "dico3_clsp", 512 * 4], ["C-CODE/ENER_QUA.TAB", "t_qua_ener", 64 * 2]];
export const BODY = 2 * TABLES.reduce((n, x) => n + x[2], 0);

export class TablesError extends Error {}

// The numbers of `static Word16 name[...] = { ... };`, each a literal or a product of two ("16231 * 2")
export function parseTable(text, name, count) {
	const m = new RegExp(`\\b${name}\\s*\\[[^\\]]*\\]\\s*=\\s*\\{([\\s\\S]*?)\\}\\s*;`).exec(text.replace(/\/\*[\s\S]*?\*\//g, " "));
	if (!m) throw new TablesError(`${name} is not in the archive`);
	const out = m[1].split(",").map((e) => e.trim()).filter(Boolean).map((e) => {
		const p = /^(-?\d+)(?:\s*\*\s*(\d+))?$/.exec(e);
		if (!p) throw new TablesError(`${name}: not a number`);
		return Number(p[1]) * Number(p[2] ?? 1);
	});
	if (out.length !== count || out.some((x) => x < -32768 || x > 32767)) throw new TablesError(`${name}: not ${count} 16-bit numbers`);
	return out;
}

const block = (body) => concat(le32(MAGIC), le32(VERSION), le32(body.length), le32(crc32(body)), body);

// The block for the image, from ETSI's .zip
export async function tablesFrom(zipBytes, known = KNOWN) {
	if (!known.includes(await sha256(zipBytes))) throw new TablesError("not one of ETSI's EN 300 395-2 archives");
	const files = await unzip(zipBytes), body = new Uint8Array(BODY), v = new DataView(body.buffer);
	let at = 0;
	for (const [file, name, count] of TABLES) {
		if (!files.has(file)) throw new TablesError(`${file} is not in the archive`);
		for (const x of parseTable(new TextDecoder("latin1").decode(files.get(file)), name, count)) { v.setInt16(at, x, true); at += 2; }
	}
	return block(body);
}

// Where an image keeps room for the tables, and whether they are there: {at, filled}, or null for an image without
// exactly one such place (a firmware without TETRA)
export function tablesRoom(image) {
	const found = [];
	for (let at = 0; at + 16 + BODY <= image.length; at += 4) {
		if (u32le(image, at) !== MAGIC || u32le(image, at + 4) !== VERSION || u32le(image, at + 8) !== BODY) continue;
		const body = image.subarray(at + 16, at + 16 + BODY);
		const filled = u32le(image, at + 12) === crc32(body);
		if (filled || body.every((x) => x === 0xFF)) found.push({ at, filled });
	}
	return found.length === 1 ? found[0] : null;
}

// A firmware ({manifest, image, ...}) with the tables in its image, and a manifest that says so; the one given is kept
export async function withTables(fw, tables) {
	const room = tablesRoom(fw.image);
	if (!room || tables.length !== 16 + BODY) throw new TablesError("the image has no room for TETRA tables");
	const image = fw.image.slice();
	image.set(tables, room.at);
	return { ...fw, image, manifest: { ...fw.manifest, image: { ...fw.manifest.image, sha256: await sha256(image) } } };
}
