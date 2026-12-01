#!/bin/sh
# N2UGS DM-32UV Connect Plus loader: serves this folder on http://localhost:8320 (Chrome/Edge for Web Serial)
cd "$(dirname "$0")"
( sleep 1; xdg-open http://localhost:8320/en/flash/ 2>/dev/null || open http://localhost:8320/en/flash/ ) &
exec python3 -m http.server 8320 --bind 127.0.0.1
