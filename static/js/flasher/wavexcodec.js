// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 the WaveX authors (uv32-wavex/wavex-dm32, tools/flasher-template.html); adapted for N2UGS CPS
// by N2UGS. This file is GPL-3.0-or-later, as the WaveX code it follows (https://github.com/uv32-wavex/wavex-dm32).
//
// WaveX's voice codec slot (written at 0x030E8000, where N2UGS Firmware keeps its own slot in another format): the
// "WXCODEC1" header, then Baofeng's AMBE code, then its tables. The code is the one every Baofeng DM-32 build carries,
// with its five groups of address words put where the 01.049 NRF build has them, and it is used only if its SHA-256
// is then exactly the codec WaveX knows (the tables likewise). The code and tables come from what the flasher already
// found: the codec in the radio's stock firmware or a stock file, or an N2UGS Firmware slot (which stores the code as
// the stock firmware has it). Anything else gives null, and nothing is written in its place.

import { sha256 } from "./bytes.js?v=b13dcbcbc9";

const CODEC = { codeSha: "cd0820a18df0b53bf011907a02d5b649bfbccf030c3d0432f4e363077d67a2c0", tableRam: 0x18000EB0,
	tablesSha: "10684c33e3cc8238376e455fd96b1c15a863a864420dbbaa4589803c4eb0b0e1",
	groups: [	// [the 01.049 NRF value of the group's first word, the words' offsets in the code]
		[0x180010B0, [0x25C, 0xDFC, 0xE00, 0xE04, 0xE08, 0xE0C, 0xE10, 0xE14, 0xE18, 0xE1C, 0x1244, 0x15D8, 0x15DC, 0x18CC, 0x1BC4, 0x1D10, 0x1D14, 0x1D4C, 0x235C, 0x23E0, 0x24E0, 0x25A0, 0x2684, 0x2700, 0x279C, 0x37E8, 0x38DC, 0x3B1C, 0x3B20, 0x46E0, 0x4A90, 0x6394, 0x6A20, 0x9500, 0x97E8, 0x9E58, 0x9E5C, 0x9E60, 0xA180, 0xA184, 0xAFE8, 0xAFEC, 0xB7A0, 0xB7A4, 0xB7A8, 0xB7AC, 0xB7B0, 0xB7B4, 0xB7B8, 0xBD00, 0xBE94, 0xBE98, 0xC114, 0xC17C, 0xC190, 0xC9BC, 0xD3CC, 0xDC44, 0xE07C, 0xE3A8, 0xE3AC, 0xE480, 0xE544, 0xE6FC, 0xE7A4, 0xE840, 0xEB44, 0xFC48, 0xFC4C, 0x105C4, 0x105C8, 0x10CBC, 0x11750, 0x11754, 0x1197C, 0x12780, 0x131B8, 0x131BC, 0x1367C, 0x142CC, 0x145F8, 0x145FC]],
		[0x18000BDC, [0x85EC, 0x85F0]],
		[0x00033C9C, [0x5EC, 0x6398, 0x639C, 0x66F4, 0x66F8, 0x66FC, 0x6700, 0x8D74, 0x9184]],
		[0x0004A798, [0x7E18, 0x7E1C, 0x85F4, 0x85F8, 0x85FC, 0x8B10, 0x8B14, 0x8B18, 0x8B1C, 0x8D68, 0x8D6C, 0x8D70, 0x9018, 0x901C, 0x9020]],
		[0x90D6E000, [0x6200, 0x620C, 0x6218]]],
	builds: { cd0820a1: "DM32 NRF 049", "8d7f57eb": "DM32 NRFB 050", cf275cd0: "DM32 L01 048", "355ca906": "DM32 047/049", cd44ff0a: "DM32 047",
		"9720ec0c": "DM32 046", "6b1c46cb": "DM32 037-040", cc17ee0b: "DM32 032" } };
const CODE_LEN = 0x14600, TABLE_LEN = 0x2F78, RUN = 0x16CDC, RELOCS = [0x1AD4, 0x1AD8, 0x2E8C];

// The slot's offset from the application start (0x0300C000 + 0xDC000 = 0x030E8000) and its size
export const WAVEX_SLOT_AT = 0xDC000;
export const WAVEX_SLOT_LEN = 0x80 + CODE_LEN + TABLE_LEN;

// {slot, name} from the codec's code and tables as the flasher found them, or null when they aren't the codec WaveX knows
export async function wavexSlot(code, tables) {
	if (!code || !tables || code.length !== CODE_LEN || tables.length !== TABLE_LEN) return null;
	if (await sha256(tables) !== CODEC.tablesSha) return null;
	const c = code.slice(), dv = new DataView(c.buffer);
	const was = (await sha256(c)).slice(0, 8);
	for (const [v, at] of CODEC.groups) {
		const d = (v - dv.getUint32(at[0], true)) >>> 0;
		for (const o of at) dv.setUint32(o, (dv.getUint32(o, true) + d) >>> 0, true);
	}
	if (await sha256(c) !== CODEC.codeSha) return null;
	const name = CODEC.builds[was] || "DM32 " + was;
	const slot = new Uint8Array(WAVEX_SLOT_LEN).fill(0xFF), sv = new DataView(slot.buffer);
	"WXCODEC1".split("").forEach((ch, k) => { slot[k] = ch.charCodeAt(0); });
	const words = [CODE_LEN, TABLE_LEN, RUN, CODEC.tableRam, RELOCS.length, ...RELOCS, 0, 0, 0, 0, 0,
		0x0000, 0x0260, 0x00B4, 0x0084, 0x0314, 0x02E4, 0x1BF8];	// decode, encode, dec init/set, enc init/set, FEC init
	words.forEach((w, k) => sv.setUint32(8 + 4 * k, w, true));
	name.slice(0, 15).split("").forEach((ch, k) => { slot[8 + 4 * words.length + k] = ch.charCodeAt(0); });	// the 16-byte build tag
	slot.set(c, 0x80);
	slot.set(tables, 0x80 + CODE_LEN);
	return { slot, name: name.replace(/^DM32 /, "Baofeng ") };
}
