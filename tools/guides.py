#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""The guides, the firmware comparison and the changelog: static pages in the site's own header, footer and docs layout,
each with its title, description, canonical link, Open Graph card and schema.org JSON-LD (TechArticle or CollectionPage,
BreadcrumbList, FAQPage where a page answers questions, VideoObject on the flashing guide). The page text lives in
tools/guides_content.py. Idempotent; run after tools/seo.py:

    python tools/guides.py
"""
import html
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import guides_content as C  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = "https://www.flashmydm32.com/"
OG = BASE + "static/img/og-card.jpg"
MODIFIED = "2026-12-20"
AUTHOR = {"@type": "Person", "name": "N2UGS", "url": "https://github.com/einsteine77"}
PUBLISHER = {"@type": "Organization", "name": "FlashMyDM32", "url": BASE, "logo": {"@type": "ImageObject", "url": BASE + "static/img/icon-192.png"}}


def e(t):
	return html.escape(t, quote=True)


def shell():
	"""The 404 page's head and header, made into a template (it carries the current CSS and script versions)"""
	with open(os.path.join(ROOT, "404.html"), encoding="utf-8") as f:
		s = f.read()
	head = s[:s.index('<main id="main">')]
	foot = s[s.index("</main>"):]
	head = head.replace('<meta name="robots" content="noindex">\n', "")
	head = re.sub(r'<details class="lang-switch">.*?</details>\s*', "", head, flags=re.S)
	head = head.replace('class="page-404"', 'class="page-guide"')
	if "station.css" not in head:  # the home page's look (the 404 page is plainer)
		head = re.sub(r'(<link rel="stylesheet" href="static/css/site.css[^"]*">)', r'\1\n<link rel="stylesheet" href="static/css/station.css?v=0000000000">', head, count=1)
	return head, foot


def rooted(s, root):
	# relative links of the shell (static/..., index.html, flash/...) become relative to the page's own folder
	return re.sub(r'(href|src)="(?!https?:|#|mailto:|/|data:)([^"]*)"', lambda m: f'{m.group(1)}="{root}{m.group(2)}"', s)


def page_url(slug):
	return BASE + (slug + "/" if slug else "")


def ld(p):
	url = page_url(p["slug"])
	crumbs = [{"@type": "ListItem", "position": 1, "name": "FlashMyDM32", "item": BASE}]
	if p["slug"].startswith("guides/") and p["slug"] != "guides":
		crumbs.append({"@type": "ListItem", "position": 2, "name": "Guides", "item": page_url("guides")})
	crumbs.append({"@type": "ListItem", "position": len(crumbs) + 1, "name": p["crumb"], "item": url})
	g = [{"@type": "BreadcrumbList", "itemListElement": crumbs}]
	if p.get("kind") == "hub":
		g.append({"@type": "CollectionPage", "@id": url + "#page", "name": p["h1"], "description": p["desc"], "url": url,
			"isPartOf": {"@id": BASE + "#site"}, "dateModified": MODIFIED,
			"hasPart": [{"@type": "TechArticle", "name": q["h1"], "url": page_url(q["slug"])} for q in C.PAGES if q["slug"].startswith("guides/")]})
	else:
		art = {"@type": "TechArticle", "@id": url + "#article", "headline": p["h1"][:110], "description": p["desc"], "url": url,
			"mainEntityOfPage": url, "inLanguage": "en", "datePublished": p.get("published", MODIFIED), "dateModified": p.get("modified", MODIFIED),
			"author": AUTHOR, "publisher": PUBLISHER, "isPartOf": {"@id": BASE + "#site"},
			"about": [{"@type": "Thing", "name": "Baofeng DM-32UV"}],
			"image": [BASE + "static/img/guides/" + p["image"] + ".webp"] if p.get("image") else [OG]}
		if p.get("proficiency"):
			art["proficiencyLevel"] = p["proficiency"]
		g.append(art)
	if p.get("faq"):
		g.append({"@type": "FAQPage", "@id": url + "#faq", "mainEntity": [{"@type": "Question", "name": q,
			"acceptedAnswer": {"@type": "Answer", "text": re.sub(r"<[^>]+>", "", a)}} for q, a in p["faq"]]})
	if p.get("video"):
		import seo
		v = seo.video_ld("en", BASE)
		v["@id"] = url + "#video"
		g.append(v)
	for v in p.get("videos", []):
		watch = f"https://www.youtube.com/watch?v={v['id']}"
		ends = [t for t, _ in v["chapters"][1:]] + [v["secs"]]
		g.append({"@type": "VideoObject", "@id": url + "#video", "name": v["name"], "description": v["desc"],
			"thumbnailUrl": [f"https://i.ytimg.com/vi/{v['id']}/maxresdefault.jpg", f"https://i.ytimg.com/vi/{v['id']}/hqdefault.jpg"],
			"uploadDate": v["date"], "duration": v["iso"], "inLanguage": "en", "contentUrl": watch,
			"embedUrl": f"https://www.youtube.com/embed/{v['id']}",
			"author": {"@type": "Organization", "name": "FlashMyDM32", "url": "https://www.youtube.com/@flashmydm32"},
			"hasPart": [{"@type": "Clip", "name": n, "startOffset": t, "endOffset": z, "url": f"{watch}&t={t}s"}
				for (t, n), z in zip(v["chapters"], ends)]})
	return json.dumps({"@context": "https://schema.org", "@graph": g}, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")


def toc(body):
	items = re.findall(r'<h([23]) id="([^"]+)">(.*?)</h\1>', body)
	if len(items) < 3:
		return ""
	li = "".join(f'<li class="l{lvl}"><a href="#{i}">{re.sub("<[^>]+>", "", t)}</a></li>' for lvl, i, t in items)
	return f'<nav class="doc-toc" aria-label="On this page"><p class="eyebrow">On this page</p><ul>{li}</ul></nav>'


def side(current, root):
	groups = [("Guides", [q for q in C.PAGES if q["slug"].startswith(("guides", "operation"))]),
		("More", [q for q in C.PAGES if not q["slug"].startswith(("guides", "operation"))])]
	out = []
	for name, items in groups:
		li = "".join(f'<li><a href="{root}{q["slug"]}/"{" aria-current=\"page\"" if q["slug"] == current else ""}>{e(q["nav"])}</a></li>' for q in items)
		out.append(f'<p class="eyebrow">{name}</p><ul>{li}</ul>')
	tools = f'<p class="eyebrow">Tools</p><ul><li><a href="{root}flash/">Web flasher</a></li><li><a href="{root}codeplug/">Codeplug editor</a></li></ul>'
	return '<nav class="doc-side" aria-label="Guides">' + "".join(out) + tools + "</nav>"


def faq_html(p):
	if not p.get("faq"):
		return ""
	qs = "".join(f'<details class="faq-item"{" open" if i == 0 else ""}><summary>{e(q)}</summary><p>{a}</p></details>' for i, (q, a) in enumerate(p["faq"]))
	return f'<h2 id="faq">Questions</h2><div class="faq-list">{qs}</div>'


def related(p, root):
	rel = [q for q in C.PAGES if q["slug"] in p.get("related", [])]
	if not rel:
		return ""
	cards = "".join(f'<a class="card guide-card" href="{root}{q["slug"]}/"><h3>{e(q["nav"])}</h3><p class="small muted">{e(q["desc"])}</p></a>' for q in rel)
	return f'<h2 id="related">Related guides</h2><div class="cards">{cards}</div>'


STYLE = """<style>
.page-guide .prose img, .page-guide .prose video { image-rendering: auto; max-width: 100%; height: auto; border-radius: 10px; border: 1px solid var(--border); }
.page-guide figure { margin: var(--space-4) 0 var(--space-5); }
.page-guide figcaption { font-size: var(--text-sm); color: var(--muted); margin-top: var(--space-2); }
.page-guide .prose table { width: 100%; border-collapse: collapse; margin: var(--space-4) 0; display: block; overflow-x: auto; }
.page-guide .prose th, .page-guide .prose td { border: 1px solid var(--border); padding: 0.5rem 0.65rem; text-align: left; vertical-align: top; }
.page-guide .prose thead th { background: var(--surface-2, var(--code-bg)); position: sticky; top: 0; }
.page-guide .prose tr.us td { background: var(--accent-soft); }
.page-guide .byline { font-size: var(--text-sm); color: var(--muted); margin: var(--space-2) 0 var(--space-4); }
.page-guide .tldr { background: var(--accent-soft); border-left: 4px solid var(--accent); border-radius: var(--radius-sm); padding: var(--space-3) var(--space-4); margin: var(--space-4) 0; }
.page-guide .tldr > :last-child { margin-bottom: 0; }
.page-guide .guide-card { text-decoration: none; color: inherit; display: block; }
.page-guide .guide-card:hover { border-color: var(--accent); }
.page-guide .video { position: relative; aspect-ratio: 16/9; border-radius: 12px; overflow: hidden; background: #000; margin: var(--space-4) 0; }
.page-guide .video iframe { position: absolute; inset: 0; width: 100%; height: 100%; border: 0; }
.page-guide .doc-side .eyebrow { margin-top: var(--space-4); }
.page-guide .doc-side .eyebrow:first-child { margin-top: 0; }
@media (max-width: 760px) { .page-guide .doc-side { display: none; } }
.page-guide kbd { font: inherit; font-size: 0.85em; padding: 0.05em 0.4em; border: 1px solid var(--border); border-bottom-width: 2px; border-radius: 4px; background: var(--code-bg); }
.page-guide ol.steps-big > li { margin-bottom: var(--space-3); }
</style>"""


def build(p, head, foot):
	depth = p["slug"].count("/") + 1 if p["slug"] else 0
	root = "../" * depth
	url = page_url(p["slug"])
	title = p["title"]
	h = rooted(head, root)
	h = re.sub(r"<title>.*?</title>", f"<title>{e(title)}</title>", h, count=1)
	h = re.sub(r'<meta name="description" content="[^"]*">', f'<meta name="description" content="{e(p["desc"])}">', h, count=1)
	h = re.sub(r'<meta property="og:title" content="[^"]*">', f'<meta property="og:title" content="{e(title)}">', h, count=1)
	h = re.sub(r'<meta property="og:description" content="[^"]*">', f'<meta property="og:description" content="{e(p["desc"])}">', h, count=1)
	h = h.replace('<meta property="og:type" content="website">', '<meta property="og:type" content="article">')
	img = BASE + "static/img/guides/" + p["image"] + ".webp" if p.get("image") else OG
	seo = f"""<link rel="canonical" href="{url}">
<meta property="og:url" content="{url}">
<meta property="og:image" content="{OG}">
<meta property="og:image:width" content="1200">
<meta property="og:image:height" content="630">
<meta name="twitter:card" content="summary_large_image">
<meta name="twitter:title" content="{e(title)}">
<meta name="twitter:description" content="{e(p['desc'])}">
<meta name="twitter:image" content="{OG}">
<meta name="author" content="N2UGS">
<meta name="robots" content="index, follow, max-image-preview:large">
<meta property="article:modified_time" content="{p.get("modified", MODIFIED)}">
<script type="application/ld+json">{ld(p)}</script>
{STYLE}
"""
	h = h.replace('<meta name="generator"', seo + '<meta name="generator"', 1)
	h = h.replace('data-root=""', f'data-root="{root}"').replace('data-home=""', f'data-home="{root}"')
	nav = "nav-use" if p["slug"] == "operation" else "nav-guides"
	h = h.replace(f'class="{nav}" href', f'class="{nav}" aria-current="page" href', 1)
	body = p["body"].replace("{root}", root)
	crumb = f'<p class="small muted"><a href="{root}">Home</a>' + (f' › <a href="{root}guides/">Guides</a>' if p["slug"].startswith("guides/") else "") + f' › {e(p["crumb"])}</p>'
	main = f"""<main id="main">
<div class="wrap doc-layout">
{side(p["slug"], root)}
<article class="prose">
{crumb}
<h1>{e(p["h1"])}</h1>
<p class="byline">By <a href="https://github.com/einsteine77">N2UGS</a> · Updated <time datetime="{p.get("modified", MODIFIED)}">{p.get("updated", "December 13, 2026")}</time>{(" · " + p["read"] + " read") if p.get("read") else ""}</p>
{body}
{faq_html(p)}
{related(p, root)}
</article>
{toc(body + ('<h2 id="faq">Questions</h2>' if p.get("faq") else ""))}
</div>
"""
	f = rooted(foot, root)
	html_out = h + main + f
	path = os.path.join(ROOT, p["slug"], "index.html")
	os.makedirs(os.path.dirname(path), exist_ok=True)
	with open(path, "w", encoding="utf-8", newline="\n") as fh:
		fh.write(html_out)
	return path


SITE_PAGES = ["index.html", "404.html", "flash/index.html", "codeplug/index.html", "mirror/index.html",
	"es/index.html", "es/404.html", "es/flash/index.html", "es/codeplug/index.html", "es/mirror/index.html"]

HOME_EN = """<section class="wrap home-section" aria-labelledby="guides-title" id="guides">
	<h2 id="guides-title">DM-32UV guides</h2>
	<p class="muted">Step-by-step help, written from the real screens.</p>
	<div class="home-tools home-guides">
		<a class="tool-card" href="{r}guides/how-to-flash-dm-32uv/"><h3>How to flash the DM-32UV</h3><p>Back up, install and verify in about five minutes, with a video.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}guides/program-dm-32uv-cps/"><h3>Program it with the free CPS</h3><p>Channels, zones, talkgroups, RadioReference and RadioID imports.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}guides/dm-32uv-p25-dmr-trunking/"><h3>P25 and DMR trunking</h3><p>Follow a P25 Phase 1 or Connect Plus system from its control channel.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}guides/dm-32uv-aprs-map/"><h3>APRS street map</h3><p>Every station you hear, on a real map on the radio.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}guides/dm-32uv-fire-tones-mdc1200/"><h3>Fire tones and MDC-1200</h3><p>Quick Call II paging alerts and MDC-1200 caller ID.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}compare/"><h3>Firmware compared</h3><p>Stock, N2UGS, WaveX, RadioFoundry and more, side by side.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
	</div>
	<p><a href="{r}guides/">All guides →</a></p>
</section>

"""
HOME_ES = """<section class="wrap home-section" aria-labelledby="guides-title" id="guides">
	<h2 id="guides-title">Guías del DM-32UV (en inglés)</h2>
	<div class="home-tools home-guides">
		<a class="tool-card" href="{r}guides/how-to-flash-dm-32uv/" hreflang="en"><h3>Cómo instalar el firmware</h3><p>Copia de seguridad, instalación y verificación en unos cinco minutos, con video.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}guides/program-dm-32uv-cps/" hreflang="en"><h3>Programar con el CPS gratis</h3><p>Canales, zonas, grupos de conversación e importación de RadioReference y RadioID.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
		<a class="tool-card" href="{r}compare/" hreflang="en"><h3>Comparación de firmware</h3><p>Original, N2UGS, WaveX, RadioFoundry y más.</p><span class="tool-arrow" aria-hidden="true">→</span></a>
	</div>
	<p><a href="{r}guides/" hreflang="en">Todas las guías →</a></p>
</section>

"""


def wire_site():
	"""Operation, Screen mirror, Guides and the RadioID.net link in the main menu, Guides in the footer of every page, a guides section on both home pages (idempotent)"""
	for name in SITE_PAGES:
		path = os.path.join(ROOT, name)
		if not os.path.exists(path):
			continue
		with open(path, encoding="utf-8") as f:
			s = f.read()
		es = name.startswith("es/")
		depth = name.count("/")
		r = "../" * depth  # back to the site root, where the English guides live
		label, foot = ("Guías", "Guías") if es else ("Guides", "Guides")
		s = re.sub(r'<a class="nav-(?:guides|mirror|id|use)"[^>]*>[^<]*</a>', "", s)
		here = name.endswith("mirror/index.html")
		mirror = (f'<a class="nav-mirror" href="{"index.html" if here else ("../" * (depth - es) + "mirror/index.html")}"'
			f'{" aria-current=" + chr(34) + "page" + chr(34) if here else ""}>{"Pantalla remota" if es else "Screen mirror"}</a>')
		use = f'<a class="nav-use" href="{r}operation/"{" hreflang=" + chr(34) + "en" + chr(34) if es else ""}>{"Operación" if es else "Operation"}</a>'
		radio_id = f'<a class="nav-id" href="https://radioid.net/" target="_blank" rel="noopener">{"Obtén tu ID digital" if es else "Get your Digital ID"}</a>'
		s = re.sub(r'(<nav id="site-nav"[^>]*>.*?)(\s*</nav>)', lambda m: m.group(1) + use + mirror + f'<a class="nav-guides" href="{r}guides/"{" hreflang=\"en\"" if es else ""}>{label}</a>' + radio_id + m.group(2), s, count=1, flags=re.S)
		s = re.sub(r'\s*<p class="footer-links">.*?</p>', "", s, flags=re.S)
		links = (f'<a href="{r}guides/">{foot}</a> · <a href="{r}guides/how-to-flash-dm-32uv/">{"Cómo instalar" if es else "How to flash"}</a> · '
			f'<a href="{r}guides/dm-32uv-troubleshooting/">{"Solución de problemas" if es else "Troubleshooting"}</a> · <a href="{r}compare/">{"Comparación" if es else "Compare firmware"}</a> · '
			f'<a href="{r}changelog/">{"Cambios" if es else "Changelog"}</a> · <a href="https://www.youtube.com/@flashmydm32">YouTube</a> · <a href="https://www.facebook.com/flashmydm32">Facebook</a> · <a href="https://discord.gg/dTmbPCrXvA">Discord</a> · <a href="https://github.com/einsteine77/n2ugs-cps">GitHub</a>')
		s = s.replace('<p class="footer-brand">', f'<p class="footer-links">{links}</p>\n\t\t<p class="footer-brand">', 1)
		if name in ("index.html", "es/index.html"):
			s = re.sub(r'<section class="wrap home-section" aria-labelledby="guides-title".*?</section>\n\n', "", s, flags=re.S)
			k = s.index('<section class="wrap home-section" aria-labelledby="faq-title"')
			s = s[:k] + (HOME_ES if es else HOME_EN).replace("{r}", r) + s[k:]
		with open(path, "w", encoding="utf-8", newline="\n") as f:
			f.write(s)


def sitemap_add():
	urls = [page_url(p["slug"]) for p in C.PAGES]
	path = os.path.join(ROOT, "sitemap.xml")
	s = open(path, encoding="utf-8").read()
	for u in urls:
		if f"<loc>{u}</loc>" not in s:
			s = s.replace("</urlset>", f"  <url>\n    <loc>{u}</loc>\n    <lastmod>{MODIFIED}</lastmod>\n  </url>\n</urlset>")
	open(path, "w", encoding="utf-8", newline="\n").write(s)
	t = os.path.join(ROOT, "sitemap.txt")
	have = open(t, encoding="utf-8").read().split()
	open(t, "w", encoding="utf-8", newline="\n").write("".join(x + "\n" for x in have + [u for u in urls if u not in have]))


def main():
	wire_site()
	head, foot = shell()
	for p in C.PAGES:
		print("wrote", os.path.relpath(build(p, head, foot), ROOT), "·", len(re.sub(r"<[^>]+>", " ", p["body"]).split()), "words")
	sitemap_add()


if __name__ == "__main__":
	main()
