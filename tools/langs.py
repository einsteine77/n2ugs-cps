#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""The site in more languages. Builds the home page, flasher, Codeplug Editor and 404 page of each language in
data/languages.json other than English and Spanish from the English pages and i18n/<code>.json, and gives every page
in every language the flag language menu. Run last, after tools/set_firmware.py, tools/seo.py and tools/guides.py:

    python tools/langs.py

i18n/<code>.json: {"pages": {English text: translation}, "catalog": {key: translation}}. "pages" covers the pages'
own text (text nodes, alt/title/aria-label/meta descriptions, JSON-LD names and answers); "catalog" is the
flasher's and editor's string catalog (the page's <script id="i18n">). Anything missing stays in English. The Operation page, guides,
firmware comparison and changelog are English only; links to them carry hreflang="en".
"""
import html
import json
import os
import posixpath
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = "https://www.flashmydm32.com/"
PAGES = ("index.html", "flash/index.html", "codeplug/index.html", "mirror/index.html", "404.html")
SUBS = {"index.html": "", "flash/index.html": "flash/", "codeplug/index.html": "codeplug/", "mirror/index.html": "mirror/"}
EN_ONLY = ("operation/", "guides/", "compare/", "changelog/")

with open(os.path.join(ROOT, "data", "languages.json"), encoding="utf-8") as f:
	LANGS = json.load(f)["languages"]
CODES = [l["code"] for l in LANGS]
BY = {l["code"]: l for l in LANGS}
TAG = {l["code"]: l.get("tag", l["code"]) for l in LANGS}
BUILT = [c for c in CODES if c not in ("en", "es")]

TEXT_ATTRS = {"title", "alt", "aria-label", "placeholder", "data-title", "label"}
META_OK = {"description", "og:title", "og:description", "twitter:title", "twitter:description", "og:image:alt",
	"twitter:image:alt", "apple-mobile-web-app-title", "application-name"}
URL_ATTRS = {"href", "src", "action", "poster"}
LD_KEYS = {"name", "description", "text", "headline", "caption", "alternateName", "about"}
PLURAL_EXTRA = {"pl": ("few", "many"), "ru": ("few", "many"), "fr": ("many",), "it": ("many",), "pt": ("many",),
	"sr": ("few",)}


def lang_path(lang, page):
	"""Where a page lives in a language's tree"""
	return page if lang == "en" else f"{lang}/{page}"


def rel(target, from_page):
	"""target (a site path, "" = the root) as seen from from_page, keeping a trailing slash"""
	d = posixpath.dirname(from_page) or "."
	r = posixpath.relpath(target or ".", d)
	if r == ".":
		return ""
	return r + ("/" if (target == "" or target.endswith("/")) and not r.endswith("/") else "")


def root_of(page):
	return "../" * page.count("/")


def switcher(lang, page):
	"""The flag menu for page (an English page path) in lang"""
	me = lang_path(lang, page)
	root = root_of(me)
	cur = BY[lang]
	flag = lambda l: f'<img class="flag" src="{root}static/img/flags/{l["flag"]}.svg" alt="" width="20" height="14">'
	links = []
	for l in LANGS:
		c = l["code"]
		cur_attr = ' aria-current="true"' if c == lang else ""
		links.append(f'<a href="{rel(lang_path(c, page), me)}"{cur_attr} lang="{TAG[c]}" hreflang="{TAG[c]}" '
			f'data-hint="{html.escape(l["hint"])}" data-go="{html.escape(l["go"])}" data-no="{html.escape(l["no"])}">'
			f'{flag(l)}<span>{html.escape(l["name"])}</span></a>')
	label = cur.get("label", "Language")
	return (f'<details class="lang-switch"><summary aria-label="{label}: {html.escape(cur["name"])}" title="{label}">'
		f'{flag(cur)}<span class="lang-code">{lang.upper()}</span></summary><nav aria-label="{label}">{"".join(links)}</nav></details>')


def set_switcher(s, lang, page):
	return re.sub(r'<details class="lang-switch">.*?</details>', lambda m: switcher(lang, page), s, count=1, flags=re.S)


class Translator:
	def __init__(self, lang):
		self.lang = lang
		path = os.path.join(ROOT, "i18n", f"{lang}.json")
		with open(path, encoding="utf-8") as f:
			d = json.load(f)
		self.pages = d.get("pages", {})
		self.catalog = d.get("catalog", {})
		self.missing = set()

	def text(self, t):
		"""A text or attribute value (unescaped), keeping its outer whitespace"""
		core = t.strip()
		if not core or not re.search(r"[A-Za-zÀ-ÿ]", core):
			return t
		if core in self.pages:
			tr = self.pages[core]
		else:
			self.missing.add(core)
			return t
		lead = t[: len(t) - len(t.lstrip())]
		trail = t[len(t.rstrip()):]
		return lead + tr + trail

	def data(self, raw):
		"""A text node as it is in the file: an apostrophe is just a letter; otherwise translated in the pieces between
		character references (&amp;, &nbsp;), each on its own"""
		raw = raw.replace("&#x27;", "'").replace("&#39;", "'")
		parts = re.split(r"(&#?\w+;)", raw)
		return "".join(p if i % 2 else self.text(p) for i, p in enumerate(parts))


def remap(url, src, dst, lang):
	"""A link in the English page src, as it has to read in dst (the same page in lang's tree)"""
	if not url or re.match(r"^([a-z]+:|//|#)", url):
		return url, False
	m = re.match(r"^([^?#]*)(.*)$", url)
	path, tail = m.group(1), m.group(2)
	if not path:
		return url, False
	base = posixpath.dirname(src)
	t = posixpath.normpath(posixpath.join(base, path))
	if t == ".":
		t = ""
	if path.endswith("/") and t:
		t += "/"
	key = t[:-1] + "/index.html" if t.endswith("/") else (t or "index.html")
	if key in PAGES:
		target = lang_path(lang, t)
	else:
		target = t
	en_only = any(t.startswith(p) for p in EN_ONLY)
	return rel(target, dst) + tail, en_only


def translate_ld(o, tr, lang, sub):
	if isinstance(o, dict):
		out = {}
		for k, v in o.items():
			if isinstance(v, str) and k in LD_KEYS and not v.startswith("http"):
				out[k] = tr.text(v)
			elif isinstance(v, str) and v.startswith(BASE) and k in ("url", "item", "downloadUrl", "@id", "embedUrl"):
				out[k] = v if (o.get("@type") == "WebSite" or v.endswith(("#site", "#cps", "#firmware"))) else \
					BASE + lang + "/" + v[len(BASE):]
			else:
				out[k] = translate_ld(v, tr, lang, sub)
		return out
	if isinstance(o, list):
		return [translate_ld(v, tr, lang, sub) for v in o]
	return o


def catalog_for(en, tr):
	out = {}
	families = {k.rsplit(".", 1)[0] for k in en if re.search(r"\.(one|other)$", k)}
	for k, v in en.items():
		out[k] = tr.catalog.get(k, v)
	for fam in sorted(families):
		for form in PLURAL_EXTRA.get(tr.lang, ()):
			if f"{fam}.{form}" in tr.catalog:
				out[f"{fam}.{form}"] = tr.catalog[f"{fam}.{form}"]
	return out


TOKEN = re.compile(r"(<script\b[^>]*>.*?</script>|<style\b.*?</style>|<!--.*?-->|<[^>]+>)", re.S)
ATTR = re.compile(r'(\s)([\w:-]+)="([^"]*)"')


def build(lang, page):
	tr = Translator(lang)
	src_path = os.path.join(ROOT, page)
	with open(src_path, encoding="utf-8") as f:
		s = f.read()
	dst = lang_path(lang, page)
	info = BY[lang]
	sub = SUBS.get(page)
	out = []
	for tok in TOKEN.split(s):
		if not tok:
			continue
		if tok.startswith("<script"):
			m = re.match(r'(<script\b[^>]*>)(.*?)(</script>)', tok, re.S)
			open_tag, body, close = m.groups()
			if 'id="i18n"' in open_tag:
				body = json.dumps(catalog_for(json.loads(body), tr), ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")
			elif "application/ld+json" in open_tag:
				body = json.dumps(translate_ld(json.loads(body), tr, lang, sub), ensure_ascii=False,
					separators=(",", ":")).replace("</", "<\\/")
			open_tag = ATTR.sub(lambda a: a.group(1) + a.group(2) + '="' + (remap(a.group(3), page, dst, lang)[0]
				if a.group(2) in URL_ATTRS else a.group(3)) + '"', open_tag)
			out.append(open_tag + body + close)
		elif tok.startswith(("<style", "<!--", "</", "<!")):
			out.append(tok)
		elif tok.startswith("<"):
			tag = re.match(r"<([\w-]+)", tok).group(1).lower()
			attrs = dict((k, html.unescape(v)) for _, k, v in ATTR.findall(tok))
			en_only = False

			def fix(a):
				nonlocal en_only
				k, v = a.group(2), a.group(3)
				if k in URL_ATTRS:
					v, e = remap(v, page, dst, lang)
					en_only = en_only or (e and tag == "a")
				elif k == "srcset":
					v = ", ".join(" ".join([remap(p.split()[0], page, dst, lang)[0]] + p.split()[1:]) for p in v.split(","))
				elif k in TEXT_ATTRS or (k == "content" and tag == "meta" and (attrs.get("name") in META_OK or attrs.get("property") in META_OK)):
					v = html.escape(tr.text(html.unescape(v)), quote=True)
				elif k == "data-root":
					v = root_of(dst)
				elif k == "data-home":
					v = rel(lang + "/", dst)
				elif k == "data-gl-more":
					v = html.escape(info.get("more", v), quote=True)
				return a.group(1) + k + '="' + v + '"'
			tok = ATTR.sub(fix, tok)
			if en_only and "hreflang=" not in tok:
				tok = tok[:-1].rstrip("/") + ' hreflang="en">'
			out.append(tok)
		else:
			out.append(tr.data(tok))
	s = "".join(out)
	# The language in the head: <html lang>, Open Graph locale, canonical and og:url
	s = re.sub(r'<html lang="en"', f'<html lang="{TAG[lang]}"', s, count=1)
	s = s.replace('<meta property="og:locale" content="en_US">', f'<meta property="og:locale" content="{info["locale"]}">', 1)
	s = re.sub(r'\n<meta property="og:locale:alternate" content="[^"]*">', "", s)
	others = "".join(f'\n<meta property="og:locale:alternate" content="{l["locale"]}">' for l in LANGS if l["code"] != lang)
	s = s.replace('\n<meta name="twitter:card"', others + '\n<meta name="twitter:card"', 1) if sub is not None else s
	if sub is not None:
		url = BASE + lang + "/" + sub
		s = re.sub(r'<link rel="canonical" href="[^"]*">', f'<link rel="canonical" href="{url}">', s, count=1)
		s = re.sub(r'<meta property="og:url" content="[^"]*">', f'<meta property="og:url" content="{url}">', s, count=1)
	s = set_switcher(s, lang, page)
	path = os.path.join(ROOT, dst)
	os.makedirs(os.path.dirname(path), exist_ok=True)
	with open(path, "w", encoding="utf-8", newline="\n") as f:
		f.write(s)
	return tr.missing


def main():
	missing = {}
	for lang in BUILT:
		if not os.path.exists(os.path.join(ROOT, "i18n", f"{lang}.json")):
			print(f"langs: no i18n/{lang}.json, {lang} skipped", file=sys.stderr)
			continue
		for page in PAGES:
			missing.setdefault(lang, set()).update(build(lang, page))
	# The flag menu on the English and Spanish pages too
	for lang in ("en", "es"):
		for page in PAGES:
			path = os.path.join(ROOT, lang_path(lang, page))
			if not os.path.exists(path):
				continue
			with open(path, encoding="utf-8") as f:
				s = f.read()
			t = set_switcher(s, lang, page)
			if t != s:
				with open(path, "w", encoding="utf-8", newline="\n") as f:
					f.write(t)
	for lang, m in missing.items():
		print(f"langs: {lang}: {len(PAGES)} pages" + (f", {len(m)} texts left in English" if m else ""))
		for t in sorted(m)[:10]:
			print("   ", t[:90])


if __name__ == "__main__":
	main()
