#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""N2UGS flash statistics: the server the web flasher (and n2ugs-flash) report to, and the page that shows the totals.

Python 3.9+ standard library only: an HTTP server and SQLite. Run behind a Cloudflare Tunnel (README.md):

    python3 n2ugs_stats.py serve                 the server (settings from the environment, below)
    python3 n2ugs_stats.py hash-password         make STATS_PASSWORD_HASH for the stats page's login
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
from urllib.parse import parse_qs, urlsplit

HERE = Path(__file__).resolve().parent
VERSION = "1.1.0"

DB_PATH = os.environ.get("STATS_DB", str(HERE / "stats.db"))
BIND = os.environ.get("STATS_BIND", "127.0.0.1")
PORT = int(os.environ.get("STATS_PORT", "8787"))
ORIGINS = {o.strip().rstrip("/") for o in os.environ.get("STATS_ORIGINS", "https://www.flashmydm32.com,https://einsteine77.github.io").split(",") if o.strip()}
USER = os.environ.get("STATS_USER", "n2ugs")
PASSWORD_HASH = os.environ.get("STATS_PASSWORD_HASH", "")
TRAIL_DAYS = int(os.environ.get("STATS_TRAIL_DAYS", "90"))
RATE = int(os.environ.get("STATS_RATE", "60"))
TZ_NAME = os.environ.get("STATS_TZ", "America/New_York")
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
"""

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


def init_db():
	Path(DB_PATH).parent.mkdir(parents=True, exist_ok=True)
	with _write_lock:
		db().executescript(SCHEMA)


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
		"country": group(con, "country", t0, 40),
		"language": group(con, "language", t0, 20),
		"reasons": [{"key": k, "n": n} for k, n in sorted(reasons.items(), key=lambda x: -x[1])[:25]],
	}


LIST_COLS = ("id, created, finished, tool, tool_version, task, source, radio, firmware, variant, adapter, country, language, "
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
		if urlsplit(self.path).path.startswith("/v1/flashes"):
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
			**common_fields(b),
		}
		cols = ", ".join(row)
		try:
			with tx() as con:
				con.execute(f"INSERT INTO flashes ({cols}) VALUES ({', '.join('?' * len(row))})", tuple(row.values()))
		except sqlite3.IntegrityError:
			return 409, {"error": "this id was already reported"}
		return 201, {"id": fid, "status": "recorded"}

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
		with tx() as con:
			cur = con.execute("SELECT finished FROM flashes WHERE id = ?", (fid,)).fetchone()
			if not cur:
				return 404, {"error": "unknown id"}
			if cur["finished"]:
				return 409, {"error": "already finished"}
			con.execute(f"UPDATE flashes SET {', '.join(k + ' = ?' for k in row)} WHERE id = ?", (*row.values(), fid))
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
		if path in ("/", "/v1/stats", "/v1/flashes") or path.startswith("/v1/flashes/"):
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
			if path == "/v1/stats":
				return self.send(200, stats(num("days", 30)))
			if path == "/v1/flashes":
				return self.send(200, flash_list(num("days", 30), q.get("result", [""])[0], num("limit", 100)))
			d = flash_detail(path.split("/")[3])
			return self.send(200, d) if d else self.send(404, {"error": "unknown id"})
		self.send(404, {"error": "not found"})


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
	if cmd != "serve":
		sys.exit(__doc__)
	threading.Thread(target=purge_daily, daemon=True).start()
	srv = ThreadingHTTPServer((BIND, PORT), Handler)
	srv.daemon_threads = True
	sys.stderr.write("n2ugs-stats %s on http://%s:%d (db %s, origins %s, login %s)\n" % (
		VERSION, BIND, PORT, DB_PATH, ", ".join(sorted(ORIGINS)) or "none", "set" if PASSWORD_HASH else "NOT SET: page locked"))
	try:
		srv.serve_forever()
	except KeyboardInterrupt:
		pass
	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
