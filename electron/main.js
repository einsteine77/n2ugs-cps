// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 N2UGS (changes)
// The desktop codeplug editor: the site's offline one-file editor (tools/offline_zip.py builds it) in an Electron
// window, with Web Serial enabled so a radio on the programming cable can be read and written with no browser.
const { app, BrowserWindow, ipcMain, Menu, safeStorage, session, shell } = require("electron");
const path = require("path");
const { pathToFileURL } = require("url");
const { createClient } = require("./repeaterbook.js");

const page = () => path.join(__dirname, app.getLocale().startsWith("es") ? "codeplug-editor-es.html" : "codeplug-editor-en.html");

// N2UGS: RepeaterBook for the editor page, and for no other
function repeaterBook(win) {
	const rb = createClient({
		version: app.getVersion(),
		file: path.join(app.getPath("userData"), "repeaterbook.json"),
		secrets: {
			// Linux without a keyring "encrypts" with a fixed password: that isn't kept
			available: () => safeStorage.isEncryptionAvailable() && safeStorage.getSelectedStorageBackend?.() !== "basic_text",
			encrypt: (text) => safeStorage.encryptString(text).toString("base64"),
			decrypt: (b64) => safeStorage.decryptString(Buffer.from(b64, "base64")),
		},
	});
	const own = pathToFileURL(page()).href;
	const handle = (name, fn) => ipcMain.handle(name, (e, arg) => {
		if (e.senderFrame !== win.webContents.mainFrame || e.senderFrame.url.split(/[?#]/)[0] !== own) throw new Error("not the editor");
		return fn(arg);
	});
	handle("rb:status", () => rb.status());
	handle("rb:token", (text) => rb.setToken(text));
	handle("rb:forget", () => rb.forget());
	handle("rb:search", (q) => rb.search(q));
}

// One window, so the limits RepeaterBook sets are counted in one place
if (!app.requestSingleInstanceLock()) app.quit();
else app.whenReady().then(() => {
	// Web Serial: grant the editor's port requests. ponytail: single-radio setups — the first port wins; a picker
	// window is the upgrade if someone programs several radios at once
	session.defaultSession.setDevicePermissionHandler(() => true);
	session.defaultSession.on("select-serial-port", (event, portList, webContents, callback) => {
		event.preventDefault();
		callback(portList[0]?.portId ?? "");
	});
	Menu.setApplicationMenu(null);
	const win = new BrowserWindow({
		width: 1280, height: 840, show: false,
		icon: path.join(__dirname, "icon.png"),
		title: "N2UGS CPS Editor",
		webPreferences: { preload: path.join(__dirname, "preload.js"), contextIsolation: true, nodeIntegration: false, sandbox: true },
	});
	// Web pages open in the user's own browser, never in this window
	const outside = (url) => /^https:\/\//.test(url) && shell.openExternal(url);
	win.webContents.setWindowOpenHandler(({ url }) => {
		outside(url);
		return { action: "deny" };
	});
	win.webContents.on("will-navigate", (e, url) => {
		if (url.split(/[?#]/)[0] === pathToFileURL(page()).href) return;
		e.preventDefault();
		outside(url);
	});
	app.on("second-instance", () => {
		if (win.isMinimized()) win.restore();
		win.focus();
	});
	repeaterBook(win);
	win.once("ready-to-show", () => win.show());
	win.loadFile(page()).then(() =>
		// this build has Web Serial: take the offline copy's "use the app or the site for USB" note out
		win.webContents.executeJavaScript('document.querySelector(".ed-offline-note")?.remove()').catch(() => {}));
	app.on("activate", () => BrowserWindow.getAllWindows().length || app.whenReady().then(() => win.loadFile(page())));
});
app.on("window-all-closed", () => app.quit());
