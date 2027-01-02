<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 N2UGS -->

# RepeaterBook connection for the web editor

Static pages on an address of their own, `https://rb.flashmydm32.com`. They run **Authorize with RepeaterBook** (OAuth
with PKCE, scope `programming.import`) and its callsign lookup, from the user's browser straight to RepeaterBook. There
is no proxy, no shared secret, no analytics and no Worker code. The desktop app has its own import and doesn't use this.

RepeaterBook approved it for the public site. A fork needs its
own approval ([RepeaterBook's guide](https://www.repeaterbook.com/wiki/doku.php?id=api#browser_radio_programming)).

| Address | What it does |
|---|---|
| `/start` | Opens in a small window: makes `state` and the PKCE verifier, and goes on to RepeaterBook |
| `/callback` | The registered callback: clears the address, checks `state`, gets the token, gives it to the bridge, closes |
| `/bridge` | An unseen frame in the editor: holds the token in memory, 15 minutes at most, and asks for listings |

The sign-in has a window of its own so the codeplug open in the editor stays open. The editor's page never gets the
token. Kept in the browser: the count and time of lookups, and `state` and the verifier while a sign-in runs.

## Changing it

- `npx wrangler deploy` in this folder publishes the pages.
- `EDITOR` in `public/config.js` and `frame-ancestors` in `public/_headers` name the one site that may use them.
- To turn it off on the site, set `CONNECT` in `static/js/editor/rbweb.js` to `""`, rebuild and publish. Emptying `CLIENT_ID`
  in `public/config.js` and deploying stops it for everyone at once.
- Cloudflare adds its analytics script to pages opened in a browser; `no-transform` in `_headers` stops it. Check the live
  page's source in a browser after a change (curl isn't shown the script).

`node tools/check_rbweb.mjs` tests it with made-up data; nothing reaches RepeaterBook.
