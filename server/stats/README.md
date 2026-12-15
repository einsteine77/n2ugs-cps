<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 N2UGS -->

# N2UGS flash statistics

The server the web flasher reports to, and a password-protected page with the totals: flashes per day, success rate
per firmware release, failure reasons, radios, cable chips, stock firmware, countries and languages. You can open any
flash to see its milestones and step log.

One Python file and SQLite, with no other dependencies. It runs in its own LXC container on the Proxmox server and is
reached through a Cloudflare Tunnel, so no port forward is needed on the router.

| File | What it is |
|---|---|
| `n2ugs_stats.py` | The server: reporting API, stats JSON, login, daily cleanup |
| `stats.html` | The stats page it serves |
| `install.sh` | Installs or updates it in a Debian/Ubuntu container, and optionally sets up the tunnel |

## 1. The container (Proxmox)

Create an unprivileged LXC container from the Debian 12 template: 1 core, 512 MB RAM, 4 GB disk, DHCP or a fixed
address on the LAN. Start it and open its console.

## 2. The tunnel (Cloudflare dashboard)

1. Zero Trust → Networks → Tunnels → **Create a tunnel** → Cloudflared. Name it `n2ugs-stats`.
2. Copy the token from the install command it shows (the long string after `--token` / `service install`).
3. **Public hostname:** pick the name (for example `stats.yourdomain.com`). Service: **HTTP**, URL **`localhost:8787`**.

Don't put Cloudflare Access in front of the whole hostname: browsers must be able to send reports to `/v1/flashes`
without logging in. The stats page has its own login.

## 3. Install

In the container's console, as root:

```sh
curl -fsSL https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats/install.sh | sh -s -- TOKEN
```

It asks for the stats page password (user `n2ugs`), starts the `n2ugs-stats` service and installs `cloudflared` with
your token.

**cloudflared already running in another container?** Leave out the token and let the server listen on the network,
then point the tunnel's public hostname at this container's address, port 8787:

```sh
curl -fsSL https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats/install.sh | STATS_BIND=0.0.0.0 sh
``` Check it: `https://stats.yourdomain.com/health` answers `{"ok":true,...}`. Open the hostname itself to see
the stats page.

## 4. Turn reporting on in the flasher

Put the address in `data/site.json`:

```json
"reports": { "sentry_dsn": "", "api": "https://stats.yourdomain.com/v1/" }
```

Then run `python tools/stamp.py`, `python tools/make_pwa.py`, `python tools/offline_zip.py`, `python tools/stamp.py`
and push `main`. Until `api` is set, the flasher sends nothing and shows no privacy notice. Once it's set, the flasher
shows a privacy notice under the steps with a **Turn Off Reporting** link (remembered per browser). `?reporting=0`
turns it off for one visit, and practice mode never reports.

## Updating, settings, data

- **Update:** run the same `curl ... | sh` line again (without the token). Settings and data are kept.
- **Settings:** `/etc/n2ugs-stats.env`, then `systemctl restart n2ugs-stats`. To change the password, empty
  `STATS_PASSWORD_HASH=` and run the installer again, or run `python3 /opt/n2ugs-stats/n2ugs_stats.py hash-password`
  and paste the line it prints.
- **Data:** `/var/lib/n2ugs-stats/stats.db` (SQLite). Proxmox's container backups cover it.
- **Log:** `journalctl -u n2ugs-stats -f` (no IP addresses are logged).

## Codeplug Editor writes

After Write to Radio the Codeplug Editor sends `POST /v1/codeplugs` (no login, CORS limited like the flash reports):
the radio, its firmware, the kind of cable, the browser and system families, the result, the write's size and time,
how many entries each part of the codeplug has and how many channels use each mode. The server keeps only whole
numbers for the counts; no name, frequency, ID or other value from a codeplug is accepted. The stats page shows them in
the Codeplug Editor writes card, and each write sends an alert (Pushover and Discord) like a flash.

## Pushover alerts

Every flash sends one alert when it ends: the radio, the task and the result, the firmware before and after, the country,
the cable chip and link, the browser and system, the try number, how long it took, and for a failure how it ended and
why. A flash that sends no end gets an "unfinished" alert after `STATS_ALERT_AFTER` minutes (15). Each alert links to
that flash on the stats page.

1. At [pushover.net](https://pushover.net), copy **Your User Key**, then create an application ("N2UGS Flash Stats")
   and copy its **API Token**.
2. In the container, put both in `/etc/n2ugs-stats.env` (`STATS_PUSHOVER_USER=`, `STATS_PUSHOVER_TOKEN=`), or give
   them to the installer: `curl -fsSL …/install.sh | STATS_PUSHOVER_USER=… STATS_PUSHOVER_TOKEN=… sh`.
3. `systemctl restart n2ugs-stats`, then send a test:
   `sudo -u n2ugs-stats env $(grep -v '^#' /etc/n2ugs-stats.env | xargs) python3 /opt/n2ugs-stats/n2ugs_stats.py test-alert`

Leave either setting empty to turn alerts off.

## Discord alerts

The same alerts can also go to a Discord channel, as a message with a green (succeeded), red (failed) or amber
(unfinished) bar and the title linking to that flash on the stats page. Use a private channel: the alerts show the
country, browser and failure reasons.

1. In Discord, open the channel's **Edit Channel > Integrations > Webhooks > New Webhook**, name it ("Flash Alerts"),
   and **Copy Webhook URL**. Treat the URL like a password: anyone who has it can post in the channel.
2. In the container, put it in `/etc/n2ugs-stats.env` (`STATS_DISCORD_WEBHOOK=`), or give it to the installer:
   `curl -fsSL …/install.sh | STATS_DISCORD_WEBHOOK=… sh`.
3. `systemctl restart n2ugs-stats`, then send a test with the `test-alert` line above: it reports Pushover and Discord
   separately.

Pushover and Discord work independently; either one alone is enough to turn alerts on.

## The map

`world.json` holds the stats page's country shapes, projected ahead of time (Natural Earth, public domain, through the
world-atlas package, ISC) so the page needs no map library.

## What is stored

For each install, update, backup or restore: a random ID, the tool and its version, the task, radio, firmware version,
variant and features, the stock firmware file and the firmware read from the radio (size, SHA-256 and a short model
ID, never the bytes), the cable's USB chip, the browser's first language, the country (Cloudflare's `CF-IPCountry`),
the milestones (writing started, writing ended, the check after the restart), the result, and the failure reason.
It also keeps the page's last 200 steps, with callsigns, DMR IDs and email addresses already removed by the flasher.
Those steps are deleted after `STATS_TRAIL_DAYS` (90). IP addresses are used only for the rate limit, in memory, and
never stored.

## API

| Method and path | Who | What |
|---|---|---|
| `POST /v1/flashes` | anyone (CORS: `STATS_ORIGINS`) | a flash starts |
| `POST /v1/flashes/<id>/events` | anyone | `first_byte`, `last_byte` or `verify` |
| `PATCH /v1/flashes/<id>` | anyone | the end: `success` or `fail` with a reason and the steps |
| `GET /` | login | the stats page |
| `GET /v1/stats?days=30` | login | the totals (days: 7, 30, 90, 365, 0 = all) |
| `GET /v1/flashes?days=30&result=fail&limit=100` | login | the latest flashes |
| `GET /v1/flashes/<id>` | login | one flash with its milestones and steps |
| `GET /health` | anyone | `{"ok": true}` |

Reports are limited to 64 KB each and `STATS_RATE` (60) a minute from one address.
