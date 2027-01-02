// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// What the editor page may ask the app for: RepeaterBook searches (repeaterbook.js). A token goes in; none comes out.
"use strict";
const { contextBridge, ipcRenderer } = require("electron");

contextBridge.exposeInMainWorld("n2ugsRepeaterBook", {
	status: () => ipcRenderer.invoke("rb:status"),
	setToken: (token) => ipcRenderer.invoke("rb:token", String(token)),
	forget: () => ipcRenderer.invoke("rb:forget"),
	search: (state, county) => ipcRenderer.invoke("rb:search", { state: String(state), county: String(county) }),
});
