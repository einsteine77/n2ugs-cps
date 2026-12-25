#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""Search and sharing for the site's home, flasher, editor and screen mirror pages in every language (data/languages.json; this
script writes the English and Spanish ones, tools/langs.py builds the rest from English): titles and descriptions,
canonical and hreflang links, the Open Graph / Twitter card (static/img/og-card.jpg), schema.org JSON-LD (WebSite,
WebApplication, the firmware as SoftwareApplication, FAQPage, BreadcrumbList), the home page's visible FAQ (the same
words as its FAQPage), sitemap.xml and sitemap.txt, and noindex on the 404 pages. Idempotent; run after tools/set_firmware.py:

    python tools/seo.py
"""
import datetime
import html
import json
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = "https://www.flashmydm32.com/"
REPO = "https://github.com/einsteine77/n2ugs-cps"
OG = BASE + "static/img/og-card.jpg"
with open(os.path.join(ROOT, "data", "releases.json"), encoding="utf-8") as f:
	FW_VER = json.load(f)["releases"][0]["version"]
with open(os.path.join(ROOT, "data", "languages.json"), encoding="utf-8") as f:
	LANGS = json.load(f)["languages"]
CODES = [l["code"] for l in LANGS]
TAG = {l["code"]: l.get("tag", l["code"]) for l in LANGS}
LOCALE = {l["code"]: l["locale"] for l in LANGS}

FAQ = {'en': [('Is there free programming software for the Baofeng DM-32UV?',
         'Yes. The N2UGS codeplug editor is free and runs in Chrome or Edge on Windows, macOS, Linux and ChromeOS, '
         'with nothing to install. It reads and writes the radio over its USB programming cable, opens and saves '
         'codeplug files, and keeps working offline once installed as an app.'),
        ('Are the DM-32 and the DM-32UV the same radio?',
         'Yes. Baofeng sells the same radio as the DM-32 and the DM-32UV, and both work with this site. The UV-32 '
         'looks similar but is a different, analog-only radio, and this firmware is not for it.'),
        ('Does N2UGS Firmware work on the newer DM-32UV with stock firmware DM32.NRFB.01.050?',
         "Yes. Newer DM-32UVs ship with DM32.NRFB.01.050 and a revised RF section whose FD6818 needs a different set-up. The firmware detects which RF section is fitted every time it starts, and the flasher recognizes the 050 build, so DMR voice works too. AM airband receive is not available on the newer section yet. Don't load Baofeng's older firmware files (046 to 049) on these radios: they leave the receiver dead."),
        ('What does N2UGS Firmware add to the DM-32UV?',
         'P25 with trunking, DMR Tier III / Connect Plus trunking, NXDN, D-STAR, M17 and YSF voice, M17 text messages, '
         'DTMF signaling, AM airband receive, receive-only listening up to 1120 MHz, APRS with a street map on the radio, MDC-1200 caller ID, fire tone paging, scan lists and '
         'roaming. The radio keeps its calibration.'),
        ('Can I go back to the original Baofeng firmware?',
         'Yes. The flasher backs up the radio before the first install, and Restore puts the original Baofeng '
         "firmware back from that backup and your Baofeng firmware file. The installer never touches the radio's "
         'bootloader.'),
        ('Do I need Windows or a special driver?',
         "No. Chrome or Edge on macOS, Linux and ChromeOS work as well as on Windows. Firefox and Safari can't talk "
         'to the radio because they have no Web Serial. On Windows, update mode can need the WinUSB driver, and the '
         'flasher shows how to install it with Zadig.'),
        ('Where does the AMBE voice codec come from?',
         'From your own radio. The site never hosts or uploads the proprietary AMBE codec: the flasher reads it from '
         "your radio's backup or your Baofeng firmware file and merges it in your browser."),
        ('How do I make a DMR private call instead of a group call?',
         "Set it on the contact. In the Codeplug Editor, open the Contacts tab and set Call Type to Group, Private or All Call: each channel transmits the call type of its TX Contact. On BrandMeister, call the Parrot (9990) as a Private call and Disconnect (4000) as a Group call. A private call reaches only the radio whose ID it is addressed to, and private contacts don't go in RX group lists."),
        ('Is it open source?',
         'Yes. The firmware is GPL-3.0-or-later and the site is MIT, with all the source on GitHub. It builds on '
         "RadioFoundry, Open25-DM32, lyra XE1POC's P25 and NXDN work, and RadioWorks (W2WFP)."),
        ('Where can I get help with the DM-32UV firmware or CPS?',
         'Join the N2UGS Discord server (discord.gg/dTmbPCrXvA) for questions, flashing help and codeplug tips from '
         'other DM-32UV owners. Bugs can also be reported as issues on GitHub, with the report the flasher offers.')],
 'es': [('¿Hay un programa gratis para programar el Baofeng DM-32UV?',
         'Sí. El editor de codeplug de N2UGS es gratis y funciona en Chrome o Edge en Windows, macOS, Linux y '
         'ChromeOS, sin instalar nada. Lee y escribe la radio por su cable de programación USB, abre y guarda '
         'archivos de codeplug y sigue funcionando sin conexión una vez instalado como aplicación.'),
        ('¿El DM-32 y el DM-32UV son la misma radio?',
         'Sí. Baofeng vende la misma radio como DM-32 y como DM-32UV, y ambas funcionan con este sitio. La UV-32 se '
         'parece pero es otra radio, solo analógica, y este firmware no es para ella.'),
        ('¿Funciona el firmware N2UGS en el DM-32UV nuevo con el firmware de fábrica DM32.NRFB.01.050?',
         'Sí. Los DM-32UV nuevos vienen con DM32.NRFB.01.050 y una sección de RF revisada cuyo FD6818 necesita otra configuración. El firmware detecta qué sección de RF tiene la radio cada vez que arranca, y el instalador reconoce la versión 050, así que la voz DMR también funciona. La recepción AM de banda aérea aún no está disponible en la sección nueva. No cargues en estas radios los archivos de firmware antiguos de Baofeng (046 a 049): dejan el receptor sin funcionar.'),
        ('¿Qué añade el firmware N2UGS al DM-32UV?',
         'P25 con troncales, troncales DMR Tier III / Connect Plus, voz NXDN, D-STAR, M17 y YSF, mensajes de texto M17, '
         'señalización DTMF, recepción AM de aviación, escucha solo en recepción hasta 1120 MHz, APRS con un mapa de calles en la radio, identificador MDC-1200, avisos con tonos de bomberos, '
         'listas de escaneo y roaming. La radio conserva su calibración.'),
        ('¿Puedo volver al firmware original de Baofeng?',
         'Sí. El flasher respalda la radio antes de la primera instalación, y Restaurar vuelve a poner el firmware '
         'original de Baofeng con ese respaldo y tu archivo de firmware de Baofeng. El instalador nunca toca el '
         'cargador de arranque de la radio.'),
        ('¿Necesito Windows o un controlador especial?',
         'No. Chrome o Edge en macOS, Linux y ChromeOS funcionan igual que en Windows. Firefox y Safari no pueden '
         'comunicarse con la radio porque no tienen Web Serial. En Windows, el modo de actualización puede necesitar '
         'el controlador WinUSB, y el flasher muestra cómo instalarlo con Zadig.'),
        ('¿De dónde viene el códec de voz AMBE?',
         'De tu propia radio. El sitio nunca aloja ni sube el códec AMBE, que es propietario: el flasher lo lee del '
         'respaldo de tu radio o de tu archivo de firmware de Baofeng y lo une en tu navegador.'),
        ('¿Cómo hago una llamada privada DMR en lugar de una llamada de grupo?',
         'Se configura en el contacto. En el editor de codeplug, abre la pestaña Contactos y elige el Tipo de llamada: Grupo, Privada o Llamada a todos. Cada canal transmite con el tipo de llamada de su contacto de TX. En BrandMeister, llama al Parrot (9990) como llamada privada y a Disconnect (4000) como llamada de grupo. Una llamada privada solo llega a la radio cuyo ID es el destino, y los contactos privados no van en las listas de grupos de RX.'),
        ('¿Es de código abierto?',
         'Sí. El firmware es GPL-3.0 o posterior y el sitio es MIT, con todo el código en GitHub. Se basa en '
         'RadioFoundry, Open25-DM32, el trabajo de P25 y NXDN de lyra XE1POC y RadioWorks (W2WFP).'),
        ('¿Dónde puedo pedir ayuda con el firmware o el CPS del DM-32UV?',
         'Únete al servidor de Discord de N2UGS (discord.gg/dTmbPCrXvA) para dudas, ayuda con la instalación y '
         'consejos de codeplug de otros usuarios del DM-32UV. Los errores también se pueden reportar como issues en '
         'GitHub, con el informe que ofrece el flasher.')]}

PAGES = {('en', ''): {'title': 'Baofeng DM-32UV Firmware & Free CPS in Your Browser · N2UGS',
              'desc': 'Free, open-source firmware and CPS for the Baofeng DM-32UV (DM-32): P25 and DMR trunking, '
                      'NXDN, D-STAR, M17, YSF and an APRS map. Runs in Chrome or Edge.'},
 ('en', 'flash/'): {'title': 'DM-32UV Firmware Flasher: Install, Update and Back Up · N2UGS',
                    'desc': 'Install or update N2UGS Firmware on the Baofeng DM-32UV from your browser. It backs up '
                            'first, keeps calibration and codec, and restores stock firmware.',
                    'crumb': 'Flasher'},
 ('en', 'codeplug/'): {'title': 'DM-32UV Codeplug Editor (CPS) Online, Free · N2UGS',
                       'desc': 'Free Baofeng DM-32UV programming software (CPS) that runs online: channels, zones, '
                               'talkgroups, contacts, P25 and DMR trunking, the DMR ID database and APRS maps. No install.',
                       'crumb': 'Codeplug editor'},
 ('es', ''): {'title': 'Firmware y CPS gratis para el Baofeng DM-32UV · N2UGS',
              'desc': 'Firmware y CPS libres y gratis para el Baofeng DM-32UV (DM-32): troncales P25 y DMR, NXDN, '
                      'D-STAR, M17, YSF y mapa APRS. En Chrome o Edge.'},
 ('es', 'flash/'): {'title': 'Flasher del DM-32UV: instalar, actualizar y respaldar · N2UGS',
                    'desc': 'Instala o actualiza el firmware N2UGS en el Baofeng DM-32UV desde el navegador. '
                            'Respalda primero, conserva calibración y códec, y restaura el original.',
                    'crumb': 'Flasher'},
 ('es', 'codeplug/'): {'title': 'Editor de codeplug (CPS) del DM-32UV en línea, gratis · N2UGS',
                       'desc': 'Software de programación (CPS) gratis para el Baofeng DM-32UV, en línea: canales, zonas, '
                               'grupos, contactos, troncales P25 y DMR, ID DMR y mapas APRS. Sin instalar nada.',
                       'crumb': 'Editor de codeplug'},
 ('en', 'mirror/'): {'title': 'DM-32UV Screen Mirror: Your Radio on Your Computer · N2UGS',
                     'desc': "See the Baofeng DM-32UV's screen on your computer over the programming cable, full screen "
                             'or saved as a picture. Free, in Chrome or Edge.',
                     'crumb': 'Screen mirror'},
 ('es', 'mirror/'): {'title': 'Pantalla del DM-32UV en tu computadora · N2UGS',
                     'desc': 'Mira la pantalla del Baofeng DM-32UV en tu computadora por el cable de programación, en '
                             'pantalla completa o guardada como imagen. Gratis, en Chrome o Edge.',
                     'crumb': 'Pantalla remota'}}


# The how-to video on YouTube (@flashmydm32): shown on the home page and described as a VideoObject with its chapters as Clips
VIDEO_ID = "HF5ISaKQfKg"
VIDEO = {
	"en": ("How to Flash the Baofeng DM-32UV: Free Firmware & CPS in Your Browser",
		"Step-by-step: install the free N2UGS firmware on a Baofeng DM-32UV with the browser flasher at flashmydm32.com. Back up, install and verify, with no drivers or software to install."),
	"es": ("Cómo instalar el firmware gratis en el Baofeng DM-32UV desde el navegador",
		"Paso a paso (en inglés): instala el firmware N2UGS gratis en un Baofeng DM-32UV con el flasher del navegador en flashmydm32.com. Respaldo, instalación y verificación, sin drivers ni programas."),
}
VIDEO_CHAPTERS = [(0, 'What N2UGS firmware adds to the DM-32UV'),
	(18, 'What you need'),
	(31, 'Open the free web flasher'),
	(36, 'Safety: your radio can always be recovered'),
	(49, 'Install vs. Update'),
	(61, 'Select the DM-32UV and firmware'),
	(70, 'Connect the USB programming cable'),
	(79, 'Power-cycle into update mode'),
	(92, 'Back up and verify'),
	(109, 'Install the firmware'),
	(119, 'Verify the install'),
	(124, 'Manual update mode: PTT + SK1'),
	(136, 'Next: program your codeplug')]
VIDEO_SECONDS = 157

def video_ld(lang, home):
	name, desc = VIDEO[lang]
	watch = f"https://www.youtube.com/watch?v={VIDEO_ID}"
	clips = [{"@type": "Clip", "name": n, "startOffset": t,
		"endOffset": (VIDEO_CHAPTERS[i + 1][0] if i + 1 < len(VIDEO_CHAPTERS) else VIDEO_SECONDS), "url": f"{watch}&t={t}s"}
		for i, (t, n) in enumerate(VIDEO_CHAPTERS)]
	return {"@type": "VideoObject", "@id": home + "#video", "name": name, "description": desc,
		"thumbnailUrl": [f"https://i.ytimg.com/vi/{VIDEO_ID}/maxresdefault.jpg", f"https://i.ytimg.com/vi/{VIDEO_ID}/hqdefault.jpg"],
		"uploadDate": "2026-12-25T14:42:00-05:00", "duration": "PT2M37S", "inLanguage": "en",
		"contentUrl": watch, "embedUrl": f"https://www.youtube.com/embed/{VIDEO_ID}",
		"author": {"@type": "Person", "name": "N2UGS", "url": "https://www.youtube.com/@flashmydm32"},
		"about": {"@id": BASE + "#firmware"}, "hasPart": clips}

def video_section(lang):
	name, desc = VIDEO[lang]
	h = "Watch: how to flash the DM-32UV" if lang == "en" else "Video: cómo instalar el firmware (en inglés)"
	more = ("Chapters, captions and more videos on YouTube" if lang == "en" else "Capítulos y subtítulos en YouTube")
	return f"""<section class="wrap home-section" aria-labelledby="video-title" id="video">
	<h2 id="video-title">{e(h)}</h2>
	<p>{e(desc)}</p>
	<div style="position:relative;aspect-ratio:16/9;max-width:960px;border-radius:12px;overflow:hidden;background:#000">
		<iframe src="https://www.youtube-nocookie.com/embed/{VIDEO_ID}" title="{e(name)}" loading="lazy" style="position:absolute;inset:0;width:100%;height:100%;border:0" allow="accelerometer; clipboard-write; encrypted-media; gyroscope; picture-in-picture; web-share" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe>
	</div>
	<p class="small"><a href="https://www.youtube.com/watch?v={VIDEO_ID}">{e(more)}</a></p>
</section>

"""


# The featured video on the home page, from the FlashMyDM32 channel: what the firmware does
CHANNEL = "https://www.youtube.com/@flashmydm32"
FEATURE_ID = "O95f_GShsb4"
FEATURE = {
	"en": ("Featured video: what N2UGS Firmware can do",
		"Baofeng DM-32 Firmware: P25, M17, DMR Trunking & APRS Maps",
		"Two minutes with N2UGS Firmware on the DM-32: digital modes, trunking, the APRS map, fire tone alerts and the free codeplug editor. It runs on both rf A and rf B radios.",
		"Play the video", "Watch on YouTube", "More on our YouTube channel"),
	"es": ("Video destacado: lo que hace el firmware N2UGS",
		"Firmware para el Baofeng DM-32: P25, M17, troncales DMR y mapas APRS",
		"Dos minutos con el firmware N2UGS en el DM-32 (en inglés): modos digitales, troncales, el mapa APRS, alertas por tonos de bomberos y el editor de codeplug gratis. Funciona en radios rf A y rf B.",
		"Reproducir el video", "Ver en YouTube", "Más en nuestro canal de YouTube"),
}
FEATURE_CHAPTERS = [(0, "Meet N2UGS Firmware"), (16, "Eight modes on one radio"), (29, "Works on rf A and rf B"),
	(44, "P25 and DMR trunking"), (55, "APRS maps and fire tone alerts"), (69, "Caller ID, M17 texts and wideband receive"),
	(84, "Display styles and the codeplug editor"), (105, "Back up, install, verify")]
FEATURE_SECONDS = 125


def feature_ld(lang, home):
	_, name, desc, *_ = FEATURE[lang]
	watch = f"https://www.youtube.com/watch?v={FEATURE_ID}"
	ends = [t for t, _ in FEATURE_CHAPTERS[1:]] + [FEATURE_SECONDS]
	return {"@type": "VideoObject", "@id": home + "#featured-video", "name": name, "description": desc,
		"thumbnailUrl": [f"https://i.ytimg.com/vi/{FEATURE_ID}/maxresdefault.jpg", f"https://i.ytimg.com/vi/{FEATURE_ID}/hqdefault.jpg"],
		"uploadDate": "2026-12-25T14:59:00-05:00", "duration": "PT2M5S", "inLanguage": "en",
		"contentUrl": watch, "embedUrl": f"https://www.youtube.com/embed/{FEATURE_ID}",
		"author": {"@type": "Organization", "name": "FlashMyDM32", "url": CHANNEL}, "about": {"@id": BASE + "#firmware"},
		"hasPart": [{"@type": "Clip", "name": n, "startOffset": t, "endOffset": z, "url": f"{watch}&t={t}s"}
			for (t, n), z in zip(FEATURE_CHAPTERS, ends)]}


def feature_section(lang):
	h, name, desc, play, watch, channel = FEATURE[lang]
	r = "" if lang == "en" else "../"
	link = f"https://www.youtube.com/watch?v={FEATURE_ID}"
	return f"""<section class="wrap home-section" aria-labelledby="featured-video-title" id="featured-video">
	<h2 id="featured-video-title">{e(h)}</h2>
	<div class="featured-video">
		<div class="fv-frame">
			<a href="{link}" data-embed="{FEATURE_ID}" data-title="{e(name)}" aria-label="{e(play)}"><img src="{r}static/img/video-features.webp?v=0000000000" alt="" width="1280" height="720"><span class="fv-play" aria-hidden="true"></span></a>
		</div>
		<div class="fv-copy">
			<p>{e(desc)}</p>
			<p class="fv-actions"><a class="btn btn-primary" href="{link}">{e(watch)}</a> <a class="btn" href="{CHANNEL}">{e(channel)}</a></p>
		</div>
	</div>
	<script type="module" src="{r}static/js/video.js?v=0000000000"></script>
</section>

"""


def url(lang, sub):
	return BASE + ("" if lang == "en" else lang + "/") + sub


def e(t):
	return html.escape(t, quote=True)


def ld(lang, sub, p):
	g = []
	home = url(lang, "")
	free = {"@type": "Offer", "price": "0", "priceCurrency": "USD"}
	if sub == "":
		g.append({"@type": "WebSite", "@id": BASE + "#site", "name": "FlashMyDM32",
			  "alternateName": ["Flash My DM32", "flashmydm32.com", "N2UGS CPS"], "url": BASE, "inLanguage": [TAG[c] for c in CODES]})
		g.append({"@type": "WebApplication", "@id": BASE + "#cps", "name": "N2UGS CPS", "url": home, "description": p["desc"],
			"applicationCategory": "UtilitiesApplication", "operatingSystem": "Windows, macOS, Linux, ChromeOS",
			"browserRequirements": "Chrome or Edge with Web Serial", "isAccessibleForFree": True, "offers": free,
			"license": "https://opensource.org/license/mit", "screenshot": OG, "image": OG, "codeRepository": REPO,
			"author": {"@type": "Person", "name": "N2UGS", "url": "https://github.com/einsteine77"},
			"featureList": ["DM-32UV firmware install, update, backup and restore",
				"Codeplug editor: channels, zones, talkgroups, contacts, scan lists",
				"P25 and DMR Tier III / Connect Plus trunked systems", "DMR ID database and RadioReference import",
				"APRS Map builder from OpenStreetMap", "Works offline as an installed app"]})
		g.append({"@type": "SoftwareApplication", "@id": BASE + "#firmware", "name": "N2UGS Firmware for the Baofeng DM-32UV",
			"softwareVersion": FW_VER, "applicationCategory": "UtilitiesApplication", "operatingSystem": "Baofeng DM-32UV",
			"isAccessibleForFree": True, "offers": free, "license": "https://www.gnu.org/licenses/gpl-3.0.html",
			"downloadUrl": home + "flash/", "codeRepository": REPO + "/tree/firmware-source", "image": OG})
		g.append(feature_ld(lang, home))
		g.append(video_ld(lang, home))
		g.append({"@type": "FAQPage", "@id": home + "#faq", "mainEntity": [{"@type": "Question", "name": q,
			"acceptedAnswer": {"@type": "Answer", "text": a}} for q, a in FAQ[lang]]})
	else:
		g.append({"@type": "BreadcrumbList", "itemListElement": [
			{"@type": "ListItem", "position": 1, "name": "FlashMyDM32", "item": home},
			{"@type": "ListItem", "position": 2, "name": p["crumb"], "item": url(lang, sub)}]})
		g.append({"@type": "WebApplication", "name": p["title"].split(" · ")[0], "url": url(lang, sub), "description": p["desc"],
			"applicationCategory": "UtilitiesApplication", "operatingSystem": "Windows, macOS, Linux, ChromeOS",
			"isAccessibleForFree": True, "offers": free, "isPartOf": {"@id": BASE + "#site"}})
	return json.dumps({"@context": "https://schema.org", "@graph": g}, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")


def page(lang, sub, p):
	path = os.path.join(ROOT, ("es/" if lang == "es" else "") + sub + "index.html")
	with open(path, encoding="utf-8") as f:
		s = f.read()
	s = re.sub(r"<title>.*?</title>", f"<title>{e(p['title'])}</title>", s, count=1)
	for k, v in (("name=\"description\"", p["desc"]), ("property=\"og:title\"", p["title"]), ("property=\"og:description\"", p["desc"])):
		s = re.sub(r'<meta ' + k + r' content="[^"]*">', f'<meta {k} content="{e(v)}">', s, count=1)
	s = re.sub(r"\n<!-- seo -->.*?<!-- /seo -->", "", s, flags=re.S)
	alt = "Baofeng DM-32UV firmware and CPS: the radio showing the APRS Map" if lang == "en" else \
		"Firmware y CPS del Baofeng DM-32UV: la radio con el Mapa APRS"
	others = "".join(f'<meta property="og:locale:alternate" content="{LOCALE[c]}">\n' for c in CODES if c != lang)
	alternates = "".join(f'<link rel="alternate" hreflang="{TAG[c]}" href="{url(c, sub)}">\n' for c in CODES)
	block = f"""
<!-- seo -->
<link rel="canonical" href="{url(lang, sub)}">
{alternates}<link rel="alternate" hreflang="x-default" href="{url('en', sub)}">
<meta property="og:url" content="{url(lang, sub)}">
<meta property="og:image" content="{OG}">
<meta property="og:image:width" content="1200">
<meta property="og:image:height" content="630">
<meta property="og:image:alt" content="{e(alt)}">
{others}<meta name="twitter:card" content="summary_large_image">
<meta name="twitter:title" content="{e(p['title'])}">
<meta name="twitter:description" content="{e(p['desc'])}">
<meta name="twitter:image" content="{OG}">
<meta name="author" content="N2UGS">
<meta name="robots" content="index, follow, max-image-preview:large">
<script type="application/ld+json">{ld(lang, sub, p)}</script>
<!-- /seo -->"""
	k = s.index('<meta name="generator"')
	s = s[:k].rstrip("\n") + block + "\n" + s[k:]
	if sub == "":
		qs = "".join(f'\t\t<details class="faq-item"{" open" if i == 0 else ""}><summary>{e(q)}</summary><p>{e(a)}</p></details>\n'
			for i, (q, a) in enumerate(FAQ[lang]))
		title = "Questions" if lang == "en" else "Preguntas frecuentes"
		sec = f"""<section class="wrap home-section" aria-labelledby="faq-title" id="faq">
	<h2 id="faq-title">{title}</h2>
	<div class="faq-list">
{qs}	</div>
</section>

"""
		s = re.sub(r'<section class="wrap home-section" aria-labelledby="faq-title" id="faq">.*?</section>\n\n', "", s, flags=re.S)
		s = re.sub(r'<section class="wrap home-section" aria-labelledby="video-title" id="video">.*?</section>\n\n', "", s, flags=re.S)
		s = re.sub(r'<section class="wrap home-section" aria-labelledby="featured-video-title" id="featured-video">.*?</section>\n\n', "", s, flags=re.S)
		k = s.index('<section class="wrap home-section" aria-labelledby="served-firmware">')
		s = s[:k] + feature_section(lang) + s[k:]
		k = s.index('<section class="wrap home-section" aria-labelledby="modes-title">')
		s = s[:k] + video_section(lang) + s[k:]
		k = s.index('<section class="wrap home-section home-help"')
		s = s[:k] + sec + s[k:]
	with open(path, "w", encoding="utf-8") as f:
		f.write(s)


def sitemap():
	# Plain sitemap 0.9, valid against its strict schema (loc and lastmod only): the language versions are declared in
	# each page's head (hreflang), not here, so nothing in this file can make a fetch fail
	today = datetime.date.today().isoformat()
	out = ['<?xml version="1.0" encoding="UTF-8"?>', '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">']
	for sub in ("", "flash/", "codeplug/", "mirror/"):
		for lang in CODES:
			out.append(f"  <url>\n    <loc>{url(lang, sub)}</loc>\n    <lastmod>{today}</lastmod>\n  </url>")
	out.append("</urlset>\n")
	with open(os.path.join(ROOT, "sitemap.xml"), "w", encoding="utf-8", newline="\n") as f:
		f.write("\n".join(out))
	# The same pages as a text sitemap (one URL per line), which Search Console also takes
	with open(os.path.join(ROOT, "sitemap.txt"), "w", encoding="utf-8", newline="\n") as f:
		f.write("".join(url(lang, sub) + "\n" for sub in ("", "flash/", "codeplug/", "mirror/") for lang in CODES))


def noindex_404():
	for name in ["404.html"] + [c + "/404.html" for c in CODES if c != "en"]:
		path = os.path.join(ROOT, name)
		if not os.path.exists(path):
			continue
		with open(path, encoding="utf-8") as f:
			s = f.read()
		if 'name="robots"' not in s:
			s = s.replace('<meta name="viewport"', '<meta name="robots" content="noindex">\n<meta name="viewport"', 1)
			with open(path, "w", encoding="utf-8") as f:
				f.write(s)


if __name__ == "__main__":
	for (lang, sub), p in PAGES.items():
		page(lang, sub, p)
	sitemap()
	noindex_404()
	print(f"seo: {len(PAGES)} pages, sitemap.xml for {len(CODES)} languages; firmware", FW_VER)
