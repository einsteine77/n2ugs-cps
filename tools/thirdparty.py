#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""The other DM-32UV firmware projects the flasher can install: data/thirdparty.json. Each image is fetched by the
page straight from its project's own GitHub repository (raw.githubusercontent.com, which browsers may read), at the
commit named here, and checked against the SHA-256 named here, so nothing is copied into this repository and a file
that changed upstream is refused until this catalog is made again. Run daily by .github/workflows/thirdparty.yml:

    python tools/thirdparty.py                       # clones the projects into a temporary folder
    python tools/thirdparty.py --nxdn DIR --wavex DIR   # or uses existing clones

Projects:
  NXDN-P25-DM32 (lyra XE1POC, GPL-3.0): its web flasher's catalog (donttellmeimcute/dm32-web-cps-flasher,
    data/releases.json), the same rfoundry-release/1 images and manifests as N2UGS Firmware, codec merged the same way.
  WaveX (uv32-wavex, GPL-3.0): the newest firmware/wavex-dm32-<version>.bin in its repository. Its voice codec slot
    has its own format (WXCODEC1), which the flasher builds (static/js/flasher/wavexcodec.js).
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAW = "https://raw.githubusercontent.com/{repo}/{commit}/{path}"
NXDN_SITE = "donttellmeimcute/dm32-web-cps-flasher"
WAVEX = "uv32-wavex/wavex-dm32"

# Words in NXDN-P25-DM32's variant names, as the flasher shows them
WORDS = {"p25": "P25", "nxdn": "NXDN", "ysf": "YSF", "m17": "M17", "dstar": "D-STAR", "cw": "CW", "monitor": "monitor",
	"scan": "scan", "satellite": "satellite", "dmr": "DMR", "fm": "FM"}
# Shown first, in this order; the rest follow by name
FIRST = ["full", "multimode", "dmr-fm", "p25-phase2"]
LABELS = {"full": "Everything (all modes)", "multimode": "Multimode", "dmr-fm": "DMR and FM only",
	"p25-phase2": "P25 Phase 2 receive (test build)"}


def git(*args, cwd=None):
	return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def clone(repo, into):
	path = os.path.join(into, repo.replace("/", "_"))
	git("clone", "-q", "--depth", "1", f"https://github.com/{repo}", path)
	return path


def sha256(path):
	h = hashlib.sha256()
	with open(path, "rb") as f:
		for block in iter(lambda: f.read(1 << 16), b""):
			h.update(block)
	return h.hexdigest()


def label(variant):
	if variant in LABELS:
		return LABELS[variant]
	words = variant.removeprefix("modes-").split("-")
	out, i = [], 0
	while i < len(words):
		if words[i] == "monitor" and i + 1 < len(words) and words[i + 1] == "scan":
			out.append("monitor scan")
			i += 2
			continue
		out.append(WORDS.get(words[i], words[i]))
		i += 1
	return " + ".join(out)


def nxdn(path):
	commit = git("rev-parse", "HEAD", cwd=path)
	cat = json.load(open(os.path.join(path, "data", "releases.json"), encoding="utf-8"))
	rels = [r for r in cat["releases"] if r.get("board") == "dm32"]
	if not rels:
		raise SystemExit("NXDN-P25-DM32: no dm32 images in its catalog")
	builds = []
	for r in rels:
		img = os.path.join(path, r["image"])
		if not os.path.isfile(img) or sha256(img) != r["sha256"]:
			print("skipped (file missing or checksum differs):", r["image"], file=sys.stderr)
			continue
		builds.append({"id": r["variant"], "label": label(r["variant"]), "version": r["version"],
			"image": RAW.format(repo=NXDN_SITE, commit=commit, path=r["image"]),
			"manifest": RAW.format(repo=NXDN_SITE, commit=commit, path=r["manifest"]),
			"size": r["size"], "sha256": r["sha256"]})
	order = {v: i for i, v in enumerate(FIRST)}
	builds.sort(key=lambda b: (order.get(b["id"], len(FIRST)), b["label"]))
	version = next((b["version"] for b in builds if b["id"] == "full"), builds[0]["version"])
	return {"id": "nxdn-p25", "name": "NXDN-P25-DM32", "author": "lyra XE1POC", "license": "GPL-3.0",
		"version": version, "codec": "rfoundry",
		"homepage": "https://donttellmeimcute.github.io/dm32-web-cps-flasher/",
		"source": "https://github.com/donttellmeimcute/DM32-nxdn-p25",
		"issues": "https://github.com/donttellmeimcute/DM32-nxdn-p25/issues",
		"from": f"https://github.com/{NXDN_SITE}/tree/{commit}", "commit": commit, "builds": builds}


def version_key(name):
	m = re.match(r"wavex-dm32-([\d.]+)\.bin$", name)
	return tuple(int(x) for x in m.group(1).split(".")) if m else None


def wavex(path):
	commit = git("rev-parse", "HEAD", cwd=path)
	files = [f for f in os.listdir(os.path.join(path, "firmware")) if version_key(f)]
	if not files:
		raise SystemExit("WaveX: no firmware/wavex-dm32-<version>.bin")
	newest = max(files, key=version_key)
	img = os.path.join(path, "firmware", newest)
	version = ".".join(map(str, version_key(newest)))
	return {"id": "wavex", "name": "WaveX", "author": "uv32-wavex", "license": "GPL-3.0", "version": version,
		"codec": "wavex", "homepage": "https://wavexradio.com/dm32/", "source": f"https://github.com/{WAVEX}",
		"issues": f"https://github.com/{WAVEX}/issues", "from": f"https://github.com/{WAVEX}/tree/{commit}",
		"commit": commit, "builds": [{"id": "full", "label": f"WaveX {version}", "version": version,
			"image": RAW.format(repo=WAVEX, commit=commit, path=f"firmware/{newest}"), "manifest": None,
			"size": os.path.getsize(img), "sha256": sha256(img)}]}


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--nxdn", help="a clone of " + NXDN_SITE)
	ap.add_argument("--wavex", help="a clone of " + WAVEX)
	args = ap.parse_args()
	out = os.path.join(ROOT, "data", "thirdparty.json")
	old = json.load(open(out, encoding="utf-8")) if os.path.exists(out) else {}
	with tempfile.TemporaryDirectory() as tmp:
		projects = [nxdn(args.nxdn or clone(NXDN_SITE, tmp)), wavex(args.wavex or clone(WAVEX, tmp))]
	# the date moves only when a project changed, so an unchanged run makes no commit
	same = [p for p in old.get("projects", [])] == projects
	doc = {"about": "Other projects' DM-32UV firmware the flasher can install, fetched from their own repositories at "
		"the commit named, checked by SHA-256. Made by tools/thirdparty.py.",
		"checked": old.get("checked") if same and old.get("checked") else datetime.date.today().isoformat(),
		"projects": projects}
	with open(out, "w", encoding="utf-8", newline="\n") as f:
		json.dump(doc, f, ensure_ascii=False, indent=1)
		f.write("\n")
	for p in projects:
		print(f"{p['name']} {p['version']}: {len(p['builds'])} build(s), commit {p['commit'][:8]}")


if __name__ == "__main__":
	main()
