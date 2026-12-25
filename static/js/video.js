// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// Featured video: the poster is a plain link to YouTube; a click swaps in the player, so YouTube loads only on request

for (const a of document.querySelectorAll("a[data-embed]")) {
	a.addEventListener("click", (ev) => {
		if (ev.ctrlKey || ev.metaKey || ev.shiftKey || ev.button) return;
		ev.preventDefault();
		const f = document.createElement("iframe");
		f.src = `https://www.youtube-nocookie.com/embed/${a.dataset.embed}?autoplay=1&rel=0`;
		f.title = a.dataset.title;
		f.allow = "accelerometer; autoplay; clipboard-write; encrypted-media; gyroscope; picture-in-picture; web-share";
		f.referrerPolicy = "strict-origin-when-cross-origin";
		f.allowFullscreen = true;
		a.replaceWith(f);
		f.focus();
	});
}
