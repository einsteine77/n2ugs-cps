// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The unseen frame in the editor's page. The editor asks for a lookup and gets the listings; the token stays here
import * as config from "./config.js";
import { createClient } from "./connect.js";

const lock = (f) => navigator.locks.request("rb-lookup", { ifAvailable: true }, (l) => (l ? f() : null));
const rb = createClient({ config, store: localStorage, send: (...a) => fetch(...a), lock });
const tell = (m) => parent.postMessage({ rb: 1, ...m }, config.EDITOR);

const channel = new BroadcastChannel("rb-connect");
channel.onmessage = ({ data }) => {
	if (!data?.done || !rb.take(data.done)) return;
	channel.postMessage({ taken: data.done.attempt });
	tell({ event: "auth", result: { ...rb.status(), ...(data.done.error ? { error: data.done.error } : {}) } });
};

addEventListener("message", async (e) => {
	if (e.origin !== config.EDITOR || e.source !== parent || e.data?.rb !== 1) return;
	const { id, op, state, callsign } = e.data;
	const ops = { status: rb.status, forget: rb.forget, search: () => rb.search(state, callsign) };
	if (Object.hasOwn(ops, op)) tell({ id, result: await ops[op]() });
});
tell({ event: "ready", result: rb.status() });
