// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RadioReference's tone text and modes (static/js/codeplug/rr.js), and the names systems get. Made-up values; the import
// itself is check_rrsystem.mjs's. Run from the repository root:
//
//     node tools/check_rr.mjs
import { parseRrTone, rrMode, systemName } from "../static/js/codeplug/rr.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};
const is = (s, want) => check(`tone "${s}"`, JSON.stringify(parseRrTone(s)) === JSON.stringify(want));
is("CC 1|TG 100|SL 2", { cc: 1, tg: 100, slot: 2 });
is("CC 7 TG 31 SL 1", { cc: 7, tg: 31, slot: 1 });
is("CC 4|TG *|SL *", { cc: 4 });
is("CC 16", {});
is("CC 1", { cc: 1 });
is("SL 3", {});
is("114.8 PL", { tone: parseRrTone("114.8").tone });
is("023 DPL", { tone: "D023N" });
is("293 NAC", { nac: 0x293 });
is("RAN 5", { ran: 5 });
is("5 RAN", { ran: 5 });
is("64 RAN", {});
is("CSQ", {});
is("", {});
check("modes", rrMode("FMN").bw === 12.5 && rrMode("P25").kind === 2 && rrMode("NXDN96").rate9600 && !rrMode("NXDN48").rate9600 && rrMode("AM") === null && rrMode("?") === null);
check("a system's name in 16 characters", systemName("Lake County Public Safety System") === "Lake County" && systemName("Ohio Sample: Multi-Agency") === "Ohio Sample" && systemName("") === "RadioReference");
console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
