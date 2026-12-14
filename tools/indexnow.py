#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""Tell IndexNow (Bing, Yandex, Seznam, Naver and the other engines that share it) which pages changed, so they
recrawl them within minutes instead of on their own schedule. The key is the <32 hex>.txt file at the site root.

    python tools/indexnow.py                 # every page in sitemap.txt
    python tools/indexnow.py index.html es/  # these files or folders (as paths in the repository)

.github/workflows/indexnow.yml runs it on each push to main with the pages that push changed.
"""
import glob
import json
import os
import re
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = "www.flashmydm32.com"
BASE = f"https://{HOST}/"


def key():
	for p in glob.glob(os.path.join(ROOT, "*.txt")):
		name = os.path.basename(p)[:-4]
		if re.fullmatch(r"[0-9a-f]{32}", name):
			return name
	sys.exit("indexnow: no key file")


def page_url(path):
	"""A repository path as the page URL the sitemap uses, or None for what isn't a listed page"""
	path = path.replace(os.sep, "/").lstrip("./")
	if not path.endswith(".html") or path.endswith("404.html") or path.startswith(("electron/", "server/", "downloads/")):
		return None
	if path.endswith("index.html"):
		path = path[: -len("index.html")]
	return BASE + path


def main(args):
	with open(os.path.join(ROOT, "sitemap.txt"), encoding="utf-8") as f:
		listed = [u.strip() for u in f if u.strip()]
	if args:
		urls = []
		for a in args:
			u = page_url(a) if a.endswith(".html") else BASE + a.strip("/") + "/"
			urls += [x for x in listed if u and (x == u or (not a.endswith(".html") and x.startswith(u)))]
		urls = sorted(set(urls))
	else:
		urls = listed
	if not urls:
		print("indexnow: no listed page changed")
		return
	k = key()
	body = json.dumps({"host": HOST, "key": k, "keyLocation": f"{BASE}{k}.txt", "urlList": urls}).encode()
	req = urllib.request.Request("https://api.indexnow.org/indexnow", data=body,
		headers={"Content-Type": "application/json; charset=utf-8"}, method="POST")
	with urllib.request.urlopen(req, timeout=30) as r:
		print(f"indexnow: {len(urls)} URLs, HTTP {r.status}")


if __name__ == "__main__":
	main(sys.argv[1:])
