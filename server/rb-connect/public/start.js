// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The sign-in window's first page: on to RepeaterBook
import * as config from "./config.js";
import { attemptOk, begin } from "./connect.js";

const attempt = location.hash.slice(1);
if (config.CLIENT_ID && attemptOk(attempt)) location.replace(await begin({ config, redirect: `${location.origin}/callback`, attempt, session: sessionStorage }));
else document.getElementById("say").textContent = "Open this from the codeplug editor.";
