#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""N2UGS flash statistics: the server the web flasher (and n2ugs-flash) report to, and the page that shows the totals.

Python 3.9+ standard library only: an HTTP server and SQLite. Run behind a Cloudflare Tunnel (README.md):

    python3 n2ugs_stats.py serve                 the server (settings from the environment, below)
    python3 n2ugs_stats.py hash-password         make STATS_PASSWORD_HASH for the stats page's login
    python3 n2ugs_stats.py test-alert            send a sample alert now to Pushover and Discord (checks the settings)
    python3 n2ugs_stats.py purge                 delete step logs older than STATS_TRAIL_DAYS now

The reporting API (what the flasher already sends; anyone may call it, CORS limited to STATS_ORIGINS):

    POST  /v1/flashes                 a flash starts: {id, tool, task, radio, firmware, ...}
    POST  /v1/flashes/<id>/events     a milestone: {event: first_byte|last_byte|verify, result?, reason?}
    PATCH /v1/flashes/<id>            the end: {result: success|fail, reason?, trail?, ...}

Behind the login (HTTP Basic, STATS_USER and STATS_PASSWORD_HASH):

    GET   /                           the stats page
    GET   /v1/stats?days=30           the totals the page draws (days: 7, 30, 90, 365 or 0 for all)
    GET   /v1/flashes?days=30&result=fail&limit=100     the latest flashes
    GET   /v1/flashes/<id>            one flash with its milestones and step log

No IP address is stored. The country comes from Cloudflare's CF-IPCountry header; the address is used only for the
rate limit, in memory.

Settings (environment, /etc/n2ugs-stats.env under systemd):
    STATS_DB             database file (default ./stats.db)
    STATS_BIND           address to listen on (default 127.0.0.1: cloudflared runs beside it)
    STATS_PORT           port (default 8787)
    STATS_ORIGINS        pages allowed to report, comma separated (default https://www.flashmydm32.com,https://einsteine77.github.io)
    STATS_USER           login name for the stats page (default n2ugs)
    STATS_PASSWORD_HASH  pbkdf2_sha256:<iterations>:<salt hex>:<hash hex>, from hash-password; unset: page locked
    STATS_TRAIL_DAYS     days a flash's step log is kept (default 90)
    STATS_PUSHOVER_TOKEN Pushover application token: with STATS_PUSHOVER_USER, an alert for every flash (unset: none)
    STATS_PUSHOVER_USER  Pushover user or group key the alerts go to
    STATS_DISCORD_WEBHOOK  a Discord channel's webhook URL: the same alerts posted there too (unset: none)
    STATS_PUBLIC_URL     the stats page's address, linked from each alert (default https://n2ugs-stats.flashmydm32.com/)
    STATS_ALERT_AFTER    minutes before a flash that sent no end is alerted as unfinished (default 15)
    STATS_TZ             time zone for the stats page and its per-day chart (default America/New_York)
    STATS_RATE           reports per minute from one address (default 60)
"""
import base64
import datetime
import getpass
import hashlib
import hmac
import json
import os
import re
import secrets
import sqlite3
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import urllib.error
import urllib.request
from urllib.parse import parse_qs, urlencode, urlsplit

HERE = Path(__file__).resolve().parent
VERSION = "1.4.0"

DB_PATH = os.environ.get("STATS_DB", str(HERE / "stats.db"))
BIND = os.environ.get("STATS_BIND", "127.0.0.1")
PORT = int(os.environ.get("STATS_PORT", "8787"))
ORIGINS = {o.strip().rstrip("/") for o in os.environ.get("STATS_ORIGINS", "https://www.flashmydm32.com,https://einsteine77.github.io").split(",") if o.strip()}
USER = os.environ.get("STATS_USER", "n2ugs")
PASSWORD_HASH = os.environ.get("STATS_PASSWORD_HASH", "")
TRAIL_DAYS = int(os.environ.get("STATS_TRAIL_DAYS", "90"))
RATE = int(os.environ.get("STATS_RATE", "60"))
TZ_NAME = os.environ.get("STATS_TZ", "America/New_York")
PUSHOVER_TOKEN = os.environ.get("STATS_PUSHOVER_TOKEN", "").strip()
PUSHOVER_USER = os.environ.get("STATS_PUSHOVER_USER", "").strip()
DISCORD_WEBHOOK = os.environ.get("STATS_DISCORD_WEBHOOK", "").strip()
PUBLIC_URL = os.environ.get("STATS_PUBLIC_URL", "https://n2ugs-stats.flashmydm32.com/").strip()
ALERT_AFTER = int(os.environ.get("STATS_ALERT_AFTER", "15"))	# minutes before a flash without an end is alerted as unfinished
try:
	from zoneinfo import ZoneInfo
	TZ = ZoneInfo(TZ_NAME)
except Exception:  # no zoneinfo or tzdata: fall back to UTC
	TZ_NAME, TZ = "UTC", datetime.timezone.utc

MAX_BODY = 64 * 1024
ID_RE = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")
EVENTS = {"first_byte", "last_byte", "verify"}
RESULTS = {"success", "fail"}

SCHEMA = """
CREATE TABLE IF NOT EXISTS flashes (
	id TEXT PRIMARY KEY,
	created INTEGER NOT NULL,
	updated INTEGER NOT NULL,
	finished INTEGER,
	tool TEXT, tool_version TEXT, task TEXT, source TEXT, radio TEXT, firmware TEXT, variant TEXT, features TEXT,
	build TEXT, adapter TEXT, adapter_chip TEXT, languages TEXT, language TEXT, country TEXT,
	stock_len INTEGER, stock_sha256 TEXT, stock_id TEXT, readout_len INTEGER, readout_sha256 TEXT, readout_id TEXT,
	first_byte INTEGER, last_byte INTEGER, verify_result TEXT, verify_reason TEXT,
	result TEXT, reason TEXT, trail TEXT
);
CREATE INDEX IF NOT EXISTS flashes_created ON flashes(created);
CREATE TABLE IF NOT EXISTS events (
	flash_id TEXT NOT NULL REFERENCES flashes(id) ON DELETE CASCADE,
	at INTEGER NOT NULL, event TEXT NOT NULL, result TEXT, reason TEXT
);
CREATE INDEX IF NOT EXISTS events_flash ON events(flash_id);
CREATE TABLE IF NOT EXISTS codeplugs (
	id TEXT PRIMARY KEY,
	created INTEGER NOT NULL,
	tool_version TEXT, radio TEXT, firmware TEXT, cable TEXT, country TEXT, language TEXT, browser TEXT, os TEXT, install TEXT,
	result TEXT, reason TEXT, bytes INTEGER, write_ms INTEGER, counts TEXT, modes TEXT, alerted INTEGER
);
CREATE INDEX IF NOT EXISTS codeplugs_created ON codeplugs(created);
"""
# What a codeplug write may count (editor/usage.js codeplugCounts): each a whole number, nothing else
COUNT_KEYS = ("channels", "zones", "contacts", "rx_lists", "dtmf_contacts", "aprs", "systems", "scan_lists", "fire_tones",
	      "mdc_units", "wx_rooms", "iddb")

_local = threading.local()
_write_lock = threading.Lock()


def db():
	con = getattr(_local, "con", None)
	if con is None:
		con = sqlite3.connect(DB_PATH, timeout=10, isolation_level=None)	# autocommit; writes go through tx()
		con.row_factory = sqlite3.Row
		con.execute("PRAGMA journal_mode=WAL")
		con.execute("PRAGMA foreign_keys=ON")
		_local.con = con
	return con


class tx:
	"""One write transaction: serialized in this process, committed on success, rolled back on any error."""
	def __enter__(self):
		_write_lock.acquire()
		try:
			self.con = db()
			self.con.execute("BEGIN IMMEDIATE")
		except BaseException:
			_write_lock.release()
			raise
		return self.con

	def __exit__(self, kind, value, tb):
		try:
			self.con.execute("COMMIT" if kind is None else "ROLLBACK")
		finally:
			_write_lock.release()
		return False


# Columns added after 1.0 (a database made by 1.0 gets them on start): the browser and system families, installed app or
# tab, the firmware before, the try number, and at the end how it ended, the link, waits that ran out, bytes and timings
ADDED = {"browser": "TEXT", "os": "TEXT", "install": "TEXT", "from_firmware": "TEXT", "attempt": "INTEGER",
	 "end_kind": "TEXT", "error_type": "TEXT", "link": "TEXT", "timeouts": "INTEGER", "bytes": "INTEGER",
	 "write_ms": "INTEGER", "total_ms": "INTEGER", "alerted": "INTEGER"}


def init_db():
	Path(DB_PATH).parent.mkdir(parents=True, exist_ok=True)
	with _write_lock:
		con = db()
		con.executescript(SCHEMA)
		have = {r[1] for r in con.execute("PRAGMA table_info(flashes)")}
		for col, kind in ADDED.items():
			if col not in have:
				con.execute(f"ALTER TABLE flashes ADD COLUMN {col} {kind}")
				if col == "alerted":	# flashes from before alerts existed are never alerted
					con.execute("UPDATE flashes SET alerted = 0")


# --- cleaning what comes in: everything is optional, capped, and of the expected type -------------------------------

def s(v, n=80):
	if v is None:
		return None
	if isinstance(v, (int, float)) and not isinstance(v, bool):
		v = str(v)
	if not isinstance(v, str):
		return None
	v = "".join(ch for ch in v if ch.isprintable()).strip()
	return v[:n] or None


def i(v):
	return v if isinstance(v, int) and not isinstance(v, bool) and 0 <= v < 2 ** 40 else None


def hexs(v, n=64):
	v = s(v, n)
	return v.lower() if v and re.fullmatch(r"[0-9a-fA-F]+", v) else None


def adapter_of(v):
	if not isinstance(v, dict):
		return None, None
	vid, pid = i(v.get("vid")), i(v.get("pid"))
	chip = s(v.get("chip"), 24)
	product = s(v.get("product"), 64)
	if vid is None and not chip:
		return None, None
	text = "%s:%s %s%s" % ("%04x" % vid if vid is not None else "????", "%04x" % pid if pid is not None else "????",
			       chip or "", (" '%s'" % product) if product else "")
	return text.strip(), chip


def languages_of(v):
	if not isinstance(v, list):
		return None, None
	tags = [t for t in (s(x, 35) for x in v[:10]) if t and re.fullmatch(r"[A-Za-z0-9-]+", t)]
	return (json.dumps(tags) if tags else None), (tags[0].split("-")[0].lower() if tags else None)


def common_fields(b):
	"""The fields a start or an end may carry (the vendor firmware and the adapter can become known late)."""
	out = {}
	for k in ("stock_len", "readout_len"):
		if i(b.get(k)) is not None:
			out[k] = i(b[k])
	for k in ("stock_sha256", "readout_sha256"):
		if hexs(b.get(k)):
			out[k] = hexs(b[k])
	for k in ("stock_id", "readout_id"):
		if s(b.get(k), 64):
			out[k] = s(b[k], 64)
	if "adapter" in b:
		a, chip = adapter_of(b.get("adapter"))
		if a:
			out["adapter"], out["adapter_chip"] = a, chip
	return out


def reason_of(v):
	return s(v, 300)


def trail_of(v):
	if not isinstance(v, list):
		return None
	lines = [s(x, 300) for x in v[-200:]]
	return json.dumps([x for x in lines if x]) or None


# --- the rate limit (per address, in memory only) --------------------------------------------------------------------

_buckets = {}
_buckets_lock = threading.Lock()


def allowed(addr):
	now = time.monotonic()
	with _buckets_lock:
		if len(_buckets) > 10000:
			for k in [k for k, (t, _) in _buckets.items() if now - t > 120]:
				del _buckets[k]
		t, tokens = _buckets.get(addr, (now, float(RATE)))
		tokens = min(float(RATE), tokens + (now - t) * RATE / 60.0)
		if tokens < 1:
			_buckets[addr] = (now, tokens)
			return False
		_buckets[addr] = (now, tokens - 1)
		return True


# --- the login ------------------------------------------------------------------------------------------------------

def hash_password(pw, iterations=310000):
	salt = secrets.token_bytes(16)
	h = hashlib.pbkdf2_hmac("sha256", pw.encode(), salt, iterations)
	return "pbkdf2_sha256:%d:%s:%s" % (iterations, salt.hex(), h.hex())	# no "$": shells and env files keep it as is


_auth_cache = {}


def check_password(pw):
	if not PASSWORD_HASH:
		return False
	key = hashlib.sha256(pw.encode()).hexdigest()
	if key in _auth_cache:
		return _auth_cache[key]
	try:
		algo, it, salt, want = PASSWORD_HASH.replace("$", ":").split(":")
		ok = algo == "pbkdf2_sha256" and hmac.compare_digest(
			hashlib.pbkdf2_hmac("sha256", pw.encode(), bytes.fromhex(salt), int(it)).hex(), want)
	except ValueError:
		ok = False
	if len(_auth_cache) > 64:
		_auth_cache.clear()
	_auth_cache[key] = ok
	return ok


# --- the totals -----------------------------------------------------------------------------------------------------

def since(days):
	return 0 if days <= 0 else int(time.time()) - days * 86400


def outcome_sql():
	# a flash that never sent its end (tab closed, browser gone) counts as unfinished, not as a failure
	return "COALESCE(result, 'unfinished')"


def group(con, col, t0, limit=25, where=""):
	rows = con.execute(
		f"SELECT COALESCE({col}, '(none)') AS k, COUNT(*) AS n, SUM(result='success') AS ok, SUM(result='fail') AS fail "
		f"FROM flashes WHERE created >= ? {where} GROUP BY k ORDER BY n DESC LIMIT ?", (t0, limit)).fetchall()
	return [{"key": r["k"], "n": r["n"], "ok": r["ok"] or 0, "fail": r["fail"] or 0} for r in rows]


def speed(con, t0):
	"""Writing speed by cable chip and by link: the median bytes a second over finished writes long enough to time."""
	out = {}
	for col in ("adapter_chip", "link"):
		per = {}
		for r in con.execute(f"SELECT COALESCE({col}, '(none)') k, bytes, write_ms FROM flashes WHERE created >= ? AND bytes > 4096 AND write_ms > 500", (t0,)):
			per.setdefault(r["k"], []).append(r["bytes"] * 1000 / r["write_ms"])
		rows = []
		for k, v in per.items():
			v.sort()
			rows.append({"key": k, "n": len(v), "bps": round(v[len(v) // 2])})
		out[col] = sorted(rows, key=lambda x: -x["n"])[:15]
	return out


def codeplug_stats(con, t0):
	"""Codeplug Editor writes: totals, by radio and firmware, the typical size of each part, how many codeplugs use each
	part and each channel mode."""
	rows = con.execute("SELECT radio, firmware, result, counts, modes FROM codeplugs WHERE created >= ?", (t0,)).fetchall()
	n = len(rows)
	ok = sum(r["result"] == "success" for r in rows)
	parts, modes, by_radio, by_fw = {}, {}, {}, {}
	for r in rows:
		try:
			c, m = json.loads(r["counts"] or "{}"), json.loads(r["modes"] or "{}")
		except ValueError:
			c, m = {}, {}
		for k, v in c.items():
			parts.setdefault(k, []).append(v)
		for k, v in m.items():
			e = modes.setdefault(k, {"key": k, "codeplugs": 0, "channels": 0})
			e["codeplugs"] += v > 0
			e["channels"] += v
		for d, k in ((by_radio, r["radio"] or "(none)"), (by_fw, r["firmware"] or "(none)")):
			e = d.setdefault(k, {"key": k, "n": 0, "ok": 0, "fail": 0})
			e["n"] += 1
			e["ok"] += r["result"] == "success"
			e["fail"] += r["result"] == "fail"
	size = []
	for k in COUNT_KEYS:
		v = sorted(parts.get(k, []))
		if v:
			size.append({"key": k, "used": sum(x > 0 for x in v), "median": v[len(v) // 2], "max": v[-1]})
	top = lambda d: sorted(d.values(), key=lambda x: -x["n"])[:15]
	return {"n": n, "ok": ok, "fail": n - ok, "parts": size, "modes": sorted(modes.values(), key=lambda x: -x["channels"]),
		"radio": top(by_radio), "firmware": top(by_fw)}


def country_detail(con, t0):
	"""Per country: its radios, firmware, cable chips, browsers and failure kinds, top 5 each, for the map's panel."""
	out = {}
	for key, col, where in (("radio", "radio", ""), ("firmware", "firmware", "AND task IN ('install', 'update')"), ("adapter", "adapter_chip", ""),
				("browser", "browser", ""), ("end_kind", "end_kind", "AND result = 'fail'")):
		for r in con.execute(f"SELECT country c, COALESCE({col}, '(none)') k, COUNT(*) n, SUM(result='success') ok, SUM(result='fail') fail "
				     f"FROM flashes WHERE created >= ? AND country IS NOT NULL {where} GROUP BY c, k ORDER BY n DESC", (t0,)):
			lst = out.setdefault(r["c"], {}).setdefault(key, [])
			if len(lst) < 5:
				lst.append({"key": r["k"], "n": r["n"], "ok": r["ok"] or 0, "fail": r["fail"] or 0})
	return out


def normalize_reason(r):
	# group failures that differ only in numbers, addresses or quoted names
	r = re.sub(r"0x[0-9a-fA-F]+", "0x…", r or "")
	r = re.sub(r"\d+", "#", r)
	r = re.sub(r"'[^']*'|\"[^\"]*\"", "'…'", r)
	return r[:160]


def stats(days):
	con = db()
	t0 = since(days)
	tot = con.execute("SELECT COUNT(*) n, SUM(result='success') ok, SUM(result='fail') fail, SUM(result IS NULL) open, "
			  "SUM(verify_result='fail') vfail, MIN(created) first, MAX(created) last FROM flashes WHERE created >= ?",
			  (t0,)).fetchone()
	all_time = con.execute("SELECT COUNT(*) n FROM flashes").fetchone()["n"]
	# per day, in the page's time zone (STATS_TZ), the whole window (days without flashes included, so the chart has no gaps)
	by_day = {}
	for r in con.execute("SELECT created, result FROM flashes WHERE created >= ?", (t0,)):
		d = datetime.datetime.fromtimestamp(r["created"], TZ).date().isoformat()
		b = by_day.setdefault(d, {"n": 0, "ok": 0, "fail": 0})
		b["n"] += 1
		b["ok"] += r["result"] == "success"
		b["fail"] += r["result"] == "fail"
	today = datetime.datetime.now(TZ).date()
	first = datetime.datetime.fromtimestamp(tot["first"] or time.time(), TZ).date()
	span = days if days > 0 else max(1, (today - first).days + 1)
	daily = []
	for k in range(min(span, 3660) - 1, -1, -1):
		d = (today - datetime.timedelta(days=k)).isoformat()
		daily.append({"day": d, **by_day.get(d, {"n": 0, "ok": 0, "fail": 0})})
	reasons = {}
	for r in con.execute("SELECT reason FROM flashes WHERE created >= ? AND result='fail'", (t0,)):
		k = normalize_reason(r["reason"] or "(no reason given)")
		reasons[k] = reasons.get(k, 0) + 1
	return {
		"version": VERSION, "days": days, "generated": int(time.time()), "tz": TZ_NAME,
		"total": {"n": tot["n"], "ok": tot["ok"] or 0, "fail": tot["fail"] or 0, "open": tot["open"] or 0,
			  "verify_fail": tot["vfail"] or 0, "first": tot["first"], "last": tot["last"], "all_time": all_time},
		"daily": daily,
		"task": group(con, "task", t0),
		"firmware": group(con, "firmware", t0, 30, "AND task IN ('install', 'update')"),
		"radio": group(con, "radio", t0),
		"tool": group(con, "tool", t0),
		"source": group(con, "source", t0),
		"adapter": group(con, "adapter_chip", t0),
		"stock": group(con, "stock_id", t0, 20, "AND stock_id IS NOT NULL"),
		"country": group(con, "country", t0, 300),
		"country_detail": country_detail(con, t0),
		"browser": group(con, "browser", t0),
		"os": group(con, "os", t0),
		"install": group(con, "install", t0),
		"link": group(con, "link", t0),
		"end_kind": group(con, "end_kind", t0, 10, "AND result = 'fail'"),
		"error_type": group(con, "error_type", t0, 20, "AND result = 'fail'"),
		"upgrade": group(con, "COALESCE(from_firmware, '?') || ' → ' || COALESCE(firmware, '?')", t0, 25, "AND task IN ('install', 'update')"),
		"attempt": group(con, "CASE WHEN attempt IS NULL THEN NULL WHEN attempt >= 4 THEN '4th or later' WHEN attempt = 1 THEN '1st try' WHEN attempt = 2 THEN '2nd try' ELSE '3rd try' END", t0, 10),
		"speed": speed(con, t0),
		"codeplugs": codeplug_stats(con, t0),
		"language": group(con, "language", t0, 20),
		"reasons": [{"key": k, "n": n} for k, n in sorted(reasons.items(), key=lambda x: -x[1])[:25]],
	}


LIST_COLS = ("id, created, finished, tool, tool_version, task, source, radio, firmware, variant, adapter, country, language, "
	     "browser, os, from_firmware, attempt, end_kind, "
	     "stock_id, readout_id, first_byte, last_byte, verify_result, verify_reason, result, reason")


def flash_list(days, result, limit):
	where, args = ["created >= ?"], [since(days)]
	if result in RESULTS:
		where.append("result = ?")
		args.append(result)
	elif result == "unfinished":
		where.append("result IS NULL")
	rows = db().execute(f"SELECT {LIST_COLS} FROM flashes WHERE {' AND '.join(where)} ORDER BY created DESC LIMIT ?",
			    (*args, max(1, min(limit, 500)))).fetchall()
	return [dict(r) for r in rows]


def flash_detail(fid):
	con = db()
	r = con.execute("SELECT * FROM flashes WHERE id = ?", (fid,)).fetchone()
	if not r:
		return None
	d = dict(r)
	for k in ("trail", "languages", "build"):
		if d.get(k):
			try:
				d[k] = json.loads(d[k])
			except ValueError:
				pass
	d["events"] = [dict(e) for e in con.execute("SELECT at, event, result, reason FROM events WHERE flash_id = ? ORDER BY at", (fid,))]
	return d


def purge():
	with tx() as con:
		cur = con.execute("UPDATE flashes SET trail = NULL WHERE trail IS NOT NULL AND created < ?", (since(TRAIL_DAYS),))
	return cur.rowcount


def purge_daily():
	while True:
		try:
			purge()
		except Exception as e:	# noqa: BLE001: a failed purge is retried tomorrow, the server goes on
			sys.stderr.write("purge failed: %s\n" % e)
		time.sleep(86400)


# --- HTTP -----------------------------------------------------------------------------------------------------------

class Handler(BaseHTTPRequestHandler):
	server_version = "n2ugs-stats/" + VERSION
	protocol_version = "HTTP/1.1"

	def log_message(self, fmt, *args):	# no addresses in the log
		sys.stderr.write("%s %s\n" % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), fmt % args))

	def client(self):
		return self.headers.get("CF-Connecting-IP") or self.client_address[0]

	def cors(self):
		origin = (self.headers.get("Origin") or "").rstrip("/")
		if origin in ORIGINS:
			self.send_header("Access-Control-Allow-Origin", origin)
			self.send_header("Vary", "Origin")

	def send(self, code, body=b"", ctype="application/json", extra=None, cors=False):
		if isinstance(body, (dict, list)):
			body = json.dumps(body, separators=(",", ":")).encode()
		elif isinstance(body, str):
			body = body.encode()
		self.send_response(code)
		self.send_header("Content-Type", ctype + ("; charset=utf-8" if ctype.startswith(("text/", "application/json")) else ""))
		self.send_header("Content-Length", str(len(body)))
		self.send_header("Cache-Control", "no-store")
		self.send_header("X-Content-Type-Options", "nosniff")
		self.send_header("Referrer-Policy", "no-referrer")
		if cors:
			self.cors()
		for k, v in (extra or {}).items():
			self.send_header(k, v)
		self.end_headers()
		if self.command != "HEAD":
			self.wfile.write(body)

	def body(self):
		n = int(self.headers.get("Content-Length") or 0)
		if n <= 0 or n > MAX_BODY:
			return None
		try:
			b = json.loads(self.rfile.read(n).decode("utf-8"))
		except (ValueError, UnicodeDecodeError):
			return None
		return b if isinstance(b, dict) else None

	def authed(self):
		h = self.headers.get("Authorization") or ""
		if h.startswith("Basic "):
			try:
				user, _, pw = base64.b64decode(h[6:]).decode("utf-8").partition(":")
			except (ValueError, UnicodeDecodeError):
				return False
			return hmac.compare_digest(user, USER) and check_password(pw)
		return False

	def need_login(self):
		self.send(401, {"error": "login required"}, extra={"WWW-Authenticate": 'Basic realm="N2UGS flash statistics", charset="UTF-8"'})

	# CORS preflight: the flasher's JSON POST and PATCH ask first
	def do_OPTIONS(self):
		if urlsplit(self.path).path.startswith(("/v1/flashes", "/v1/codeplugs")):
			self.send_response(204)
			self.cors()
			self.send_header("Access-Control-Allow-Methods", "POST, PATCH, OPTIONS")
			self.send_header("Access-Control-Allow-Headers", "Content-Type")
			self.send_header("Access-Control-Max-Age", "86400")
			self.send_header("Content-Length", "0")
			self.end_headers()
		else:
			self.send(404, {"error": "not found"})

	def do_POST(self):
		path = urlsplit(self.path).path.rstrip("/")
		parts = path.split("/")
		if path == "/v1/flashes":
			return self.report(self.start_flash)
		if path == "/v1/codeplugs":
			return self.report(self.add_codeplug)
		if len(parts) == 5 and parts[1:3] == ["v1", "flashes"] and parts[4] == "events":
			return self.report(lambda b: self.add_event(parts[3], b))
		self.send(404, {"error": "not found"}, cors=True)

	def do_PATCH(self):
		parts = urlsplit(self.path).path.rstrip("/").split("/")
		if len(parts) == 4 and parts[1:3] == ["v1", "flashes"]:
			return self.report(lambda b: self.end_flash(parts[3], b))
		self.send(404, {"error": "not found"}, cors=True)

	def report(self, fn):
		if not allowed(self.client()):
			return self.send(429, {"error": "too many reports"}, cors=True, extra={"Retry-After": "60"})
		b = self.body()
		if b is None:
			return self.send(400, {"error": "a JSON object of at most 64 KB"}, cors=True)
		try:
			code, out = fn(b)
		except sqlite3.Error as e:
			sys.stderr.write("database error: %s\n" % e)
			code, out = 503, {"error": "try again later"}
		self.send(code, out, cors=True)

	def start_flash(self, b):
		fid = s(b.get("id"), 36)
		if not fid or not ID_RE.match(fid):
			return 400, {"error": "id: a random UUID"}
		now = int(time.time())
		langs, lang = languages_of(b.get("languages"))
		build = b.get("build")
		row = {
			"id": fid, "created": now, "updated": now,
			"tool": s(b.get("tool"), 24), "tool_version": s(b.get("tool_version"), 40), "task": s(b.get("task"), 24),
			"source": s(b.get("source"), 64), "radio": s(b.get("radio"), 32), "firmware": s(b.get("firmware"), 64),
			"variant": s(b.get("variant"), 32), "features": s(b.get("features"), 2000),
			"build": json.dumps(build)[:2000] if isinstance(build, (dict, list)) else None,
			"languages": langs, "language": lang,
			"country": s(self.headers.get("CF-IPCountry"), 2),
			"browser": s(b.get("browser"), 32), "os": s(b.get("os"), 16), "install": s(b.get("install"), 8),
			"from_firmware": s(b.get("from_firmware"), 64), "attempt": i(b.get("attempt")) if (i(b.get("attempt")) or 0) < 1000 else None,
			**common_fields(b),
		}
		cols = ", ".join(row)
		try:
			with tx() as con:
				con.execute(f"INSERT INTO flashes ({cols}) VALUES ({', '.join('?' * len(row))})", tuple(row.values()))
		except sqlite3.IntegrityError:
			return 409, {"error": "this id was already reported"}
		return 201, {"id": fid, "status": "recorded"}

	def add_codeplug(self, b):
		"""One Write to Radio from the Codeplug Editor: counts only (no value from the codeplug is accepted)."""
		cid = s(b.get("id"), 36)
		if not cid or not ID_RE.match(cid):
			return 400, {"error": "id: a random UUID"}
		result = s(b.get("result"), 8)
		if result not in RESULTS:
			return 400, {"error": "result: success or fail"}
		counts = b.get("counts") if isinstance(b.get("counts"), dict) else {}
		counts = {k: i(counts.get(k)) for k in COUNT_KEYS if i(counts.get(k)) is not None and i(counts.get(k)) < 10 ** 7}
		modes = b.get("modes") if isinstance(b.get("modes"), dict) else {}
		modes = {k: i(v) for k, v in list(modes.items())[:20] if isinstance(k, str) and re.fullmatch(r"[A-Za-z0-9?-]{1,12}", k) and i(v) is not None and i(v) < 10 ** 6}
		now = int(time.time())
		row = {
			"id": cid, "created": now, "tool_version": s(b.get("tool_version"), 40), "radio": s(b.get("radio"), 32),
			"firmware": s(b.get("firmware"), 64), "cable": s(b.get("cable"), 24), "country": s(self.headers.get("CF-IPCountry"), 2),
			"language": (s(b.get("language"), 8) or "").lower() or None, "browser": s(b.get("browser"), 32), "os": s(b.get("os"), 16),
			"install": s(b.get("install"), 8), "result": result, "reason": reason_of(b.get("reason")) if result == "fail" else None,
			"bytes": i(b.get("bytes")), "write_ms": i(b.get("write_ms")), "counts": json.dumps(counts), "modes": json.dumps(modes),
		}
		try:
			with tx() as con:
				con.execute(f"INSERT INTO codeplugs ({', '.join(row)}) VALUES ({', '.join('?' * len(row))})", tuple(row.values()))
		except sqlite3.IntegrityError:
			return 409, {"error": "this id was already reported"}
		threading.Thread(target=alert_codeplug, args=(cid,), daemon=True).start()
		return 201, {"id": cid, "status": "recorded"}

	def add_event(self, fid, b):
		if not ID_RE.match(fid or ""):
			return 400, {"error": "id"}
		ev = s(b.get("event"), 16)
		if ev not in EVENTS:
			return 400, {"error": "event: first_byte, last_byte or verify"}
		result = s(b.get("result"), 8)
		result = result if result in RESULTS else None
		reason = reason_of(b.get("reason"))
		now = int(time.time())
		with tx() as con:
			if not con.execute("SELECT 1 FROM flashes WHERE id = ?", (fid,)).fetchone():
				return 404, {"error": "unknown id"}
			if con.execute("SELECT COUNT(*) FROM events WHERE flash_id = ?", (fid,)).fetchone()[0] >= 20:
				return 409, {"error": "enough events for this flash"}
			con.execute("INSERT INTO events (flash_id, at, event, result, reason) VALUES (?, ?, ?, ?, ?)", (fid, now, ev, result, reason))
			if ev in ("first_byte", "last_byte"):
				con.execute(f"UPDATE flashes SET {ev} = COALESCE({ev}, ?), updated = ? WHERE id = ?", (now, now, fid))
			else:
				con.execute("UPDATE flashes SET verify_result = ?, verify_reason = ?, updated = ? WHERE id = ?", (result, reason, now, fid))
		return 201, {"status": "recorded"}

	def end_flash(self, fid, b):
		if not ID_RE.match(fid or ""):
			return 400, {"error": "id"}
		result = s(b.get("result"), 8)
		if result not in RESULTS:
			return 400, {"error": "result: success or fail"}
		now = int(time.time())
		row = {"result": result, "reason": reason_of(b.get("reason")) if result == "fail" else None,
		       "trail": trail_of(b.get("trail")), "finished": now, "updated": now, **common_fields(b)}
		end_kind = s(b.get("end_kind"), 12)
		row.update({k: v for k, v in {
			"end_kind": end_kind if result == "fail" and end_kind in ("cancelled", "unplugged", "error") else None,
			"error_type": s(b.get("error_type"), 40) if result == "fail" else None,
			"link": s(b.get("link"), 24), "timeouts": i(b.get("timeouts")), "bytes": i(b.get("bytes")),
			"write_ms": i(b.get("write_ms")), "total_ms": i(b.get("total_ms"))}.items() if v is not None})
		with tx() as con:
			cur = con.execute("SELECT finished FROM flashes WHERE id = ?", (fid,)).fetchone()
			if not cur:
				return 404, {"error": "unknown id"}
			if cur["finished"]:
				return 409, {"error": "already finished"}
			con.execute(f"UPDATE flashes SET {', '.join(k + ' = ?' for k in row)} WHERE id = ?", (*row.values(), fid))
		alert_later(fid)
		return 200, {"status": "recorded"}

	def do_HEAD(self):
		self.do_GET()

	def do_GET(self):
		u = urlsplit(self.path)
		path, q = u.path.rstrip("/") or "/", parse_qs(u.query)
		if path == "/health":
			return self.send(200, {"ok": True, "version": VERSION})
		if path == "/robots.txt":
			return self.send(200, "User-agent: *\nDisallow: /\n", "text/plain")
		if path in ("/", "/world.json", "/v1/stats", "/v1/flashes") or path.startswith("/v1/flashes/"):
			if not PASSWORD_HASH:
				return self.send(503, {"error": "no STATS_PASSWORD_HASH set: the stats page is locked"})
			if not self.authed():
				return self.need_login()

			def num(k, d):
				try:
					return int(q.get(k, [d])[0])
				except ValueError:
					return d
			if path == "/":
				page = (HERE / "stats.html").read_bytes()
				return self.send(200, page, "text/html", extra={
					"Content-Security-Policy": "default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'"})
			if path == "/world.json":	# the map's country shapes (Natural Earth, through world-atlas)
				return self.send(200, (HERE / "world.json").read_bytes(), "application/json")
			if path == "/v1/stats":
				return self.send(200, stats(num("days", 30)))
			if path == "/v1/flashes":
				return self.send(200, flash_list(num("days", 30), q.get("result", [""])[0], num("limit", 100)))
			d = flash_detail(path.split("/")[3])
			return self.send(200, d) if d else self.send(404, {"error": "unknown id"})
		self.send(404, {"error": "not found"})


# --- Alerts (Pushover and Discord): one per flash, when it ends (or when it has sent no end for STATS_ALERT_AFTER minutes) ----------

def _country_names():
	try:
		return json.loads((HERE / "world.json").read_text()).get("names", {})
	except (OSError, ValueError):
		return {}


COUNTRY_NAMES = _country_names()
ORDINAL = {1: "1st", 2: "2nd", 3: "3rd"}


def took(ms):
	sec = round(ms / 1000)
	return "%d min %d s" % divmod(sec, 60) if sec >= 60 else "%d s" % sec


def alert_text(r):
	"""Title and message (Pushover caps them at 250 and 1024 characters) for one flash row."""
	state = {"success": "✅ succeeded", "fail": "❌ failed"}.get(r["result"], "⏳ unfinished")
	title = "%s %s %s" % (r["radio"] or "Radio", r["task"] or "flash", state)
	when = datetime.datetime.fromtimestamp(r["created"], TZ).strftime("%b %-d, %-I:%M %p %Z")
	lines = [when]
	fw = r["firmware"] or ""
	if r["from_firmware"] and r["task"] in ("install", "update"):
		fw = "%s → %s" % (r["from_firmware"], fw or "?")
	if fw:
		lines.append("Firmware: " + fw + (" (%s)" % r["variant"] if r["variant"] else ""))
	if r["country"]:
		lines.append("Where: %s (%s)" % (COUNTRY_NAMES.get(r["country"], r["country"]), r["country"]))
	cable = " · ".join(x for x in (r["adapter_chip"] or r["adapter"], r["link"]) if x)
	if cable:
		lines.append("Cable: " + cable)
	who = " · ".join(x for x in (r["browser"], r["os"], {"app": "installed app", "tab": "browser tab"}.get(r["install"])) if x)
	if who:
		lines.append("Browser: " + who)
	if r["attempt"] and r["attempt"] > 1:
		lines.append("Try: %s in this visit" % ORDINAL.get(r["attempt"], "%dth" % r["attempt"]))
	if r["total_ms"]:
		t = "Time: " + took(r["total_ms"])
		if r["bytes"] and r["write_ms"]:
			t += "; moved %d KB at %.1f KB/s" % (r["bytes"] // 1000, r["bytes"] / r["write_ms"])
		lines.append(t)
	if r["timeouts"]:
		lines.append("Waits that ran out: %d" % r["timeouts"])
	if r["result"] == "fail":
		if r["end_kind"]:
			lines.append("Ended: %s%s" % (r["end_kind"], " (%s)" % r["error_type"] if r["error_type"] else ""))
		if r["reason"]:
			lines.append("Reason: " + r["reason"])
	if r["verify_result"] == "fail":
		lines.append("Check after: failed" + (": " + r["verify_reason"] if r["verify_reason"] else ""))
	if not r["result"]:
		lines.append("No end report after %d min (tab closed, or still running)" % ALERT_AFTER)
	tool = " ".join(x for x in (r["tool"], r["tool_version"]) if x)
	if tool:
		lines.append("Tool: " + tool)
	return title[:250], "\n".join(lines)[:1024]


def pushover(title, message, url=None, failed=False, at=None):
	"""Send one Pushover message; True when Pushover took it. Never raises."""
	if not (PUSHOVER_TOKEN and PUSHOVER_USER):
		return False
	form = {"token": PUSHOVER_TOKEN, "user": PUSHOVER_USER, "title": title, "message": message}
	if url:
		form.update(url=url, url_title="Open the flash statistics")
	if failed:
		form["sound"] = "falling"
	if at:
		form["timestamp"] = str(int(at))
	try:
		req = urllib.request.Request("https://api.pushover.net/1/messages.json", data=urlencode(form).encode(), method="POST")
		with urllib.request.urlopen(req, timeout=15) as resp:
			return resp.status == 200
	except Exception as e:	# a dead network or a bad key never stops a report
		sys.stderr.write("pushover: %s\n" % e)
		return False


DISCORD_COLORS = {"ok": 0x2ECC71, "fail": 0xE74C3C, "pending": 0xF1C40F}


def discord(title, message, url=None, state="ok", at=None):
	"""Post one alert to the Discord channel's webhook as an embed; True when Discord took it. Never raises."""
	if not DISCORD_WEBHOOK:
		return False
	embed = {"title": title[:256], "description": message[:4096], "color": DISCORD_COLORS.get(state, DISCORD_COLORS["ok"]),
		 "footer": {"text": "N2UGS flash stats " + VERSION}}
	if url:
		embed["url"] = url
	if at:
		embed["timestamp"] = datetime.datetime.fromtimestamp(int(at), datetime.timezone.utc).isoformat()
	body = json.dumps({"username": "Flash Alerts", "embeds": [embed], "allowed_mentions": {"parse": []}}).encode()
	for _ in range(2):	# one retry when Discord asks us to slow down
		try:
			req = urllib.request.Request(DISCORD_WEBHOOK, data=body, method="POST", headers={
				"Content-Type": "application/json", "User-Agent": "n2ugs-stats/%s (+https://www.flashmydm32.com)" % VERSION})
			with urllib.request.urlopen(req, timeout=15) as resp:
				return 200 <= resp.status < 300
		except urllib.error.HTTPError as e:
			if e.code == 429:
				try:
					wait = float(json.loads(e.read() or b"{}").get("retry_after", 2))
				except ValueError:
					wait = 2
				time.sleep(min(wait, 10))
				continue
			sys.stderr.write("discord: HTTP %s\n" % e.code)	# never log the webhook URL: it is a secret
			return False
		except Exception as e:
			sys.stderr.write("discord: %s\n" % type(e).__name__)
			return False
	return False


def alerts_on():
	return bool((PUSHOVER_TOKEN and PUSHOVER_USER) or DISCORD_WEBHOOK)


def notify(title, message, url=None, state="ok", at=None):
	"""Send one alert everywhere that is set up: Pushover and the Discord channel."""
	return {"pushover": pushover(title, message, url=url, failed=state == "fail", at=at),
		"discord": discord(title, message, url=url, state=state, at=at)}


def alert_flash(fid):
	"""Alert one flash once: the row is marked first, so two ends or the unfinished sweep can't alert it twice."""
	if not alerts_on():
		return
	try:
		with tx() as con:
			if con.execute("UPDATE flashes SET alerted = ? WHERE id = ? AND alerted IS NULL", (int(time.time()), fid)).rowcount != 1:
				return
		r = db().execute("SELECT * FROM flashes WHERE id = ?", (fid,)).fetchone()
		if r:
			title, msg = alert_text(r)
			notify(title, msg, url=PUBLIC_URL.rstrip("/") + "/#flash=" + fid if PUBLIC_URL else None,
			       state={"success": "ok", "fail": "fail"}.get(r["result"], "pending"), at=r["created"])
	except Exception as e:
		sys.stderr.write("alert: %s\n" % e)


def alert_codeplug(cid):
	if not alerts_on():
		return
	try:
		with tx() as con:
			if con.execute("UPDATE codeplugs SET alerted = ? WHERE id = ? AND alerted IS NULL", (int(time.time()), cid)).rowcount != 1:
				return
		r = db().execute("SELECT * FROM codeplugs WHERE id = ?", (cid,)).fetchone()
		if not r:
			return
		ok = r["result"] == "success"
		title = "%s codeplug write %s" % ((r["radio"] or "Radio").upper(), "✅ succeeded" if ok else "❌ failed")
		c = json.loads(r["counts"] or "{}")
		m = json.loads(r["modes"] or "{}")
		lines = [datetime.datetime.fromtimestamp(r["created"], TZ).strftime("%b %-d, %-I:%M %p %Z")]
		if r["firmware"]:
			lines.append("Firmware: " + r["firmware"])
		if r["country"]:
			lines.append("Where: %s (%s)" % (COUNTRY_NAMES.get(r["country"], r["country"]), r["country"]))
		size = ", ".join("%d %s" % (c[k], k.replace("_", " ")) for k in ("channels", "zones", "contacts", "rx_lists", "scan_lists", "aprs", "systems", "iddb") if c.get(k))
		if size:
			lines.append("Codeplug: " + size.replace("iddb", "IDs in the database").replace("aprs", "APRS configs").replace("rx lists", "RX lists"))
		if m:
			lines.append("Modes: " + ", ".join("%s %d" % (k, v) for k, v in sorted(m.items(), key=lambda x: -x[1])))
		via = " · ".join(x for x in (r["cable"], r["browser"], r["os"], {"app": "installed app", "tab": "browser tab"}.get(r["install"])) if x)
		if via:
			lines.append("Via: " + via)
		if r["write_ms"]:
			lines.append("Time: " + took(r["write_ms"]) + ("; %d KB" % (r["bytes"] // 1000) if r["bytes"] else ""))
		if not ok and r["reason"]:
			lines.append("Reason: " + r["reason"])
		if r["tool_version"]:
			lines.append("Tool: editor " + r["tool_version"])
		notify(title[:250], "\n".join(lines)[:1024], url=PUBLIC_URL or None, state="ok" if ok else "fail", at=r["created"])
	except Exception as e:
		sys.stderr.write("alert: %s\n" % e)


def alert_later(fid):
	threading.Thread(target=alert_flash, args=(fid,), daemon=True).start()


def alert_unfinished_loop():
	while True:
		time.sleep(60)
		try:
			cut = int(time.time()) - ALERT_AFTER * 60
			for r in db().execute("SELECT id FROM flashes WHERE finished IS NULL AND alerted IS NULL AND created < ? "
					      "AND created > ? LIMIT 20", (cut, cut - 86400)).fetchall():
				alert_flash(r["id"])
		except Exception as e:
			sys.stderr.write("alert sweep: %s\n" % e)


def main(argv):
	cmd = argv[1] if len(argv) > 1 else "serve"
	if cmd == "hash-password":
		pw = getpass.getpass("Password for the stats page: ")
		if len(pw) < 10:
			sys.exit("use at least 10 characters")
		if getpass.getpass("Again: ") != pw:
			sys.exit("the two don't match")
		print("STATS_PASSWORD_HASH=" + hash_password(pw))
		return 0
	init_db()
	if cmd == "purge":
		print("step logs removed from %d flashes" % purge())
		return 0
	if cmd == "test-alert":
		if not alerts_on():
			sys.exit("set STATS_PUSHOVER_TOKEN and STATS_PUSHOVER_USER, or STATS_DISCORD_WEBHOOK, first (in /etc/n2ugs-stats.env)")
		now = int(time.time())
		sample = {k: None for k in ("id", "radio", "task", "result", "created", "firmware", "variant", "from_firmware", "country", "adapter",
					    "adapter_chip", "link", "browser", "os", "install", "attempt", "total_ms", "bytes", "write_ms", "timeouts",
					    "end_kind", "error_type", "reason", "verify_result", "verify_reason", "tool", "tool_version")}
		sample.update(radio="DM32", task="install", result="success", created=now, firmware="cp29", from_firmware="stock 1.03", country="US",
			      adapter_chip="CH340", link="webserial 115200", browser="Chrome 131", os="Windows", install="tab", attempt=1,
			      total_ms=84000, bytes=412000, write_ms=46000, tool="web", tool_version="test")
		title, msg = alert_text(sample)
		sent = notify("Test: " + title, msg, url=PUBLIC_URL or None, at=now)
		ok = True
		for name, on in (("Pushover", PUSHOVER_TOKEN and PUSHOVER_USER), ("Discord", DISCORD_WEBHOOK)):
			if on:
				print("%s: %s" % (name, "sent" if sent[name.lower()] else "not taken: check its setting (the message above says why)"))
				ok = ok and sent[name.lower()]
		return 0 if ok else 1
	if cmd != "serve":
		sys.exit(__doc__)
	threading.Thread(target=purge_daily, daemon=True).start()
	threading.Thread(target=alert_unfinished_loop, daemon=True).start()
	srv = ThreadingHTTPServer((BIND, PORT), Handler)
	srv.daemon_threads = True
	sys.stderr.write("n2ugs-stats %s on http://%s:%d (db %s, origins %s, login %s, alerts %s)\n" % (
		VERSION, BIND, PORT, DB_PATH, ", ".join(sorted(ORIGINS)) or "none", "set" if PASSWORD_HASH else "NOT SET: page locked",
		" and ".join(n for n, on in (("Pushover", PUSHOVER_TOKEN and PUSHOVER_USER), ("Discord", DISCORD_WEBHOOK)) if on) or "off"))
	try:
		srv.serve_forever()
	except KeyboardInterrupt:
		pass
	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
