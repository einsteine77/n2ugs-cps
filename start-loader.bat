@echo off
rem N2UGS DM-32UV Connect Plus loader: serves this folder on http://localhost:8320 and opens the flasher.
rem Web Serial needs Chrome or Edge, and a secure origin: localhost counts as one.
cd /d "%~dp0"
where py >nul 2>nul && (set PY=py -3) || (set PY=python)
start "" "http://localhost:8320/en/flash/"
%PY% -m http.server 8320 --bind 127.0.0.1
