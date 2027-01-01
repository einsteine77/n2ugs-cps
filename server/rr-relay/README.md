<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 N2UGS -->

# RadioReference relay

A Cloudflare Worker between the codeplug editor and RadioReference's API. A web page can't call that API: it sends no
CORS headers, and it needs an application key that mustn't be public.

| File | What it is |
|---|---|
| `worker.js` | The Worker, with no dependencies |
| `wrangler.jsonc` | Its settings: the address, the limits, logging off |
| `../../tools/check_rrrelay.mjs` | Its tests. Run `node tools/check_rrrelay.mjs` from the repository root |

## What it does with a sign-in

- Each user signs in with their own RadioReference account and needs their own Premium subscription.
- The username and password pass through to RadioReference. They aren't stored or logged, and neither are the answers.
- After a sign-in the relay gives the editor a token, good for two hours with that same sign-in. Other calls need it, so
  passwords can only be tried through the sign-in call, limited to about 6 a minute per address and per username.
- All calls together are limited to about 120 a minute per address. Cloudflare counts these per location, so they are
  approximate.
- It answers the editor's own addresses, local copies and pages opened from disk. Other websites are refused.

## Setting it up

You need the `flashmydm32.com` zone in the Cloudflare account, and Node.js. In this folder:

1. `npx wrangler login`
2. `npx wrangler deploy`. This makes the Worker and the address `rr.flashmydm32.com`.
3. `npx wrangler secret put RR_APP_KEY`, then type or paste the application key when it asks. Until this is done the
   relay answers "not ready" to everything.

Never put the key in a file, a commit, a chat or a screenshot. To change it, run step 3 again: sign-ins in progress then
have to sign in again.

In the Cloudflare dashboard, keep **Workers Logs** off for this Worker, and don't leave a live log (`wrangler tail`)
running.
