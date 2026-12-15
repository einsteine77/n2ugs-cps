#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
# Installs (or updates) the N2UGS flash statistics server in a Debian 12 or Ubuntu LXC container. Run as root inside
# the container:
#
#     curl -fsSL https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats/install.sh | sh
#
# or, with the Cloudflare Tunnel token from the Cloudflare dashboard (README.md), to set up the tunnel as well:
#
#     curl -fsSL https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats/install.sh | sh -s -- TOKEN
#
# When cloudflared runs in another container, let the server listen on the network:
#
#     curl -fsSL https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats/install.sh | STATS_BIND=0.0.0.0 sh
#
# Running it again updates the server and keeps the settings (/etc/n2ugs-stats.env) and the data
# (/var/lib/n2ugs-stats/stats.db); STATS_BIND given again changes that one setting.
set -eu

RAW="https://raw.githubusercontent.com/einsteine77/n2ugs-cps/main/server/stats"
APP=/opt/n2ugs-stats
DATA=/var/lib/n2ugs-stats
ENV=/etc/n2ugs-stats.env
TOKEN="${1:-}"
BIND="${STATS_BIND:-}"
PO_USER="${STATS_PUSHOVER_USER:-}"
PO_TOKEN="${STATS_PUSHOVER_TOKEN:-}"
DC_HOOK="${STATS_DISCORD_WEBHOOK:-}"

[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }

echo "== packages"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq python3 curl ca-certificates tzdata >/dev/null

echo "== user and folders"
id n2ugs-stats >/dev/null 2>&1 || useradd --system --home "$DATA" --shell /usr/sbin/nologin n2ugs-stats
mkdir -p "$APP" "$DATA"
chown n2ugs-stats:n2ugs-stats "$DATA"
chmod 750 "$DATA"

echo "== server files"
HERE=$(cd "$(dirname "$0")" 2>/dev/null && pwd || echo /nonexistent)
for f in n2ugs_stats.py stats.html world.json; do
	if [ -f "$HERE/$f" ]; then
		cp "$HERE/$f" "$APP/$f"
	else
		curl -fsSL "$RAW/$f" -o "$APP/$f.new" && mv "$APP/$f.new" "$APP/$f"
	fi
done
chmod 644 "$APP"/*
python3 -c "import ast, sys; ast.parse(open(sys.argv[1]).read())" "$APP/n2ugs_stats.py"

echo "== settings ($ENV)"
if [ ! -f "$ENV" ]; then
	cat > "$ENV" <<EOF
# N2UGS flash statistics. After a change: systemctl restart n2ugs-stats
STATS_DB=$DATA/stats.db
STATS_BIND=${BIND:-127.0.0.1}
STATS_PORT=8787
# the pages allowed to send reports (the flasher at www.flashmydm32.com, and the old GitHub Pages address)
STATS_ORIGINS=https://www.flashmydm32.com,https://einsteine77.github.io
STATS_USER=n2ugs
# make it with: python3 $APP/n2ugs_stats.py hash-password
STATS_PASSWORD_HASH=
STATS_TRAIL_DAYS=90
STATS_TZ=America/New_York
# Pushover: an alert for every flash. Both from pushover.net (Your User Key, and an application's API Token)
STATS_PUSHOVER_USER=
STATS_PUSHOVER_TOKEN=
STATS_PUBLIC_URL=https://n2ugs-stats.flashmydm32.com/
# Discord: the same alerts posted to a channel. Channel settings > Integrations > Webhooks > New Webhook > Copy Webhook URL
STATS_DISCORD_WEBHOOK=
STATS_RATE=60
EOF
	chmod 640 "$ENV"
	chgrp n2ugs-stats "$ENV"
fi
if [ -n "$BIND" ]; then
	sed -i "s|^STATS_BIND=.*|STATS_BIND=$BIND|" "$ENV"
fi
# settings added in later versions, for a settings file made by an earlier one
grep -q '^STATS_TZ=' "$ENV" || echo 'STATS_TZ=America/New_York' >> "$ENV"
if ! grep -q '^STATS_PUSHOVER_USER=' "$ENV"; then
	printf '%s\n' '# Pushover: an alert for every flash. Both from pushover.net (Your User Key, and an application'"'"'s API Token)' \
		'STATS_PUSHOVER_USER=' 'STATS_PUSHOVER_TOKEN=' 'STATS_PUBLIC_URL=https://n2ugs-stats.flashmydm32.com/' >> "$ENV"
fi
case "$PO_USER$PO_TOKEN" in *[!A-Za-z0-9]*) echo "a Pushover key has characters it can't have: not set"; PO_USER=; PO_TOKEN= ;; esac
[ -n "$PO_USER" ] && sed -i "s|^STATS_PUSHOVER_USER=.*|STATS_PUSHOVER_USER=$PO_USER|" "$ENV"
[ -n "$PO_TOKEN" ] && sed -i "s|^STATS_PUSHOVER_TOKEN=.*|STATS_PUSHOVER_TOKEN=$PO_TOKEN|" "$ENV"
if ! grep -q '^STATS_DISCORD_WEBHOOK=' "$ENV"; then
	printf '%s\n' '# Discord: the same alerts posted to a channel. Channel settings > Integrations > Webhooks > New Webhook > Copy Webhook URL' \
		'STATS_DISCORD_WEBHOOK=' >> "$ENV"
fi
if [ -n "$DC_HOOK" ]; then
	if printf '%s' "$DC_HOOK" | grep -Eq '^https://(canary\.|ptb\.)?discord(app)?\.com/api/webhooks/[0-9]+/[A-Za-z0-9_-]+$'; then
		sed -i "s|^STATS_DISCORD_WEBHOOK=.*|STATS_DISCORD_WEBHOOK=$DC_HOOK|" "$ENV"
	else
		echo "that isn't a Discord webhook URL: not set"
	fi
fi
echo "listening on $(sed -n 's/^STATS_BIND=//p' "$ENV"):$(sed -n 's/^STATS_PORT=//p' "$ENV")"
if ! grep -q '^STATS_PASSWORD_HASH=pbkdf2' "$ENV"; then
	if [ -e /dev/tty ] && (: < /dev/tty) 2>/dev/null; then
		echo "Choose the password for the stats page (user: $(sed -n 's/^STATS_USER=//p' "$ENV"))."
		LINE=$(python3 "$APP/n2ugs_stats.py" hash-password < /dev/tty | tail -n 1)
		case "$LINE" in
			STATS_PASSWORD_HASH=pbkdf2*) sed -i "s|^STATS_PASSWORD_HASH=.*|$LINE|" "$ENV" ;;
			*) echo "no password set: the stats page stays locked until STATS_PASSWORD_HASH is in $ENV" ;;
		esac
	else
		echo "no terminal: set the password later with python3 $APP/n2ugs_stats.py hash-password"
	fi
fi

echo "== service"
cat > /etc/systemd/system/n2ugs-stats.service <<EOF
[Unit]
Description=N2UGS flash statistics
After=network-online.target
Wants=network-online.target

[Service]
User=n2ugs-stats
Group=n2ugs-stats
EnvironmentFile=$ENV
ExecStart=/usr/bin/python3 $APP/n2ugs_stats.py serve
Restart=on-failure
RestartSec=3
NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
ReadWritePaths=$DATA

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload
systemctl enable n2ugs-stats >/dev/null 2>&1
systemctl restart n2ugs-stats
sleep 1
curl -fsS http://127.0.0.1:8787/health && echo " <- server answers"

if [ -n "$TOKEN" ]; then
	echo "== Cloudflare Tunnel"
	if ! command -v cloudflared >/dev/null 2>&1; then
		mkdir -p --mode=0755 /usr/share/keyrings
		curl -fsSL https://pkg.cloudflare.com/cloudflare-main.gpg -o /usr/share/keyrings/cloudflare-main.gpg
		echo "deb [signed-by=/usr/share/keyrings/cloudflare-main.gpg] https://pkg.cloudflare.com/cloudflared any main" \
			> /etc/apt/sources.list.d/cloudflared.list
		apt-get update -qq
		DEBIAN_FRONTEND=noninteractive apt-get install -y -qq cloudflared >/dev/null
	fi
	if systemctl list-unit-files cloudflared.service >/dev/null 2>&1 && systemctl is-enabled cloudflared >/dev/null 2>&1; then
		echo "cloudflared is already installed as a service: leaving it as it is"
	else
		cloudflared service install "$TOKEN"
	fi
	systemctl is-active cloudflared >/dev/null && echo "cloudflared running"
fi

echo
if grep -q '^STATS_BIND=127.0.0.1' "$ENV"; then
	echo "Done. In the Cloudflare tunnel, the public hostname's service is: http://localhost:8787"
else
	echo "Done. In the Cloudflare tunnel, the public hostname's service is: http://$(hostname -I | awk '{print $1}'):8787"
fi
echo "Settings: $ENV   Data: $DATA/stats.db   Log: journalctl -u n2ugs-stats -f"
