// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Back from RepeaterBook. The address is cleared before anything else; the token goes to the editor's frame, or nowhere
const query = location.search;
history.replaceState(null, "", location.pathname);

const { finish } = await import("./connect.js");
const config = await import("./config.js");
const say = (text) => {
	document.getElementById("say").textContent = text;
};
const done = config.CLIENT_ID ? await finish({ config, redirect: `${location.origin}/callback`, query, session: sessionStorage, send: (...a) => fetch(...a) }) : { error: "state" };
if (!done.attempt) say("This sign-in has ended. Close this window and start again in the codeplug editor.");
else {
	const channel = new BroadcastChannel("rb-connect");
	const taken = await new Promise((r) => {
		channel.onmessage = ({ data }) => data?.taken === done.attempt && r(true);
		setTimeout(() => r(false), 3000);
		channel.postMessage({ done });
	});
	channel.close();
	delete done.token;
	say(!taken ? "The codeplug editor isn't open any more. Close this window and start again there."
		: done.error === "denied" ? "Not connected. You can close this window." : done.error ? "That didn't work. Close this window; the editor says why."
			: "Connected. You can close this window and go back to the editor.");
	if (taken) window.close();
}
