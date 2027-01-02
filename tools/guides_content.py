# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
# The text of the guides, the comparison and the changelog (tools/guides.py builds the pages). {root} is the path back
# to the site root from each page. Facts about other projects come from their own pages, as of December 2026.
import json
import os

SIZES = {"flash-tasks": (1280, 720), "flash-radio": (1280, 720), "flash-firmware": (1280, 720), "flash-connect": (1280, 720),
	"flash-power": (1280, 720), "flash-backup": (1280, 720), "flash-install": (1280, 720), "flash-warning": (1280, 720),
	"site-home": (1280, 720), "editor-dark": (1280, 800), "editor-light": (1280, 800), "channel-dialog": (1280, 800),
	"aprs-map-tab": (761, 1307), "radio-screens": (1280, 364), "mdc-styles": (1280, 427), "site-indicator": (960, 75),
	"boot-screen": (442, 622)}


def fig(name, alt, cap, maxw=None):
	w, h = SIZES[name]
	style = f' style="max-width:{maxw}px"' if maxw else ""
	return (f'<figure><img src="{{root}}static/img/guides/{name}.webp" width="{w}" height="{h}" alt="{alt}" loading="lazy" '
		f'decoding="async"{style}><figcaption>{cap}</figcaption></figure>')


VIDEO = ('<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/HF5ISaKQfKg" '
	'title="How to Flash the Baofeng DM-32UV: Free Firmware &amp; CPS in Your Browser" loading="lazy" '
	'allow="accelerometer; clipboard-write; encrypted-media; gyroscope; picture-in-picture; web-share" '
	'referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>')

def yt(vid, title):
	return VIDEO.replace("HF5ISaKQfKg", vid).replace("How to Flash the Baofeng DM-32UV: Free Firmware &amp; CPS in Your Browser", title)


# The how-to videos on other guides: YouTube ID, title, description, upload time, ISO length, seconds, chapters
PROG_VIDEO = {'id': 'P042ftkCJQ8', 'name': 'Baofeng DM32 Programming Software (Free): How to Program FM & DMR Channels Step by Step', 'desc': 'Program a Baofeng DM-32UV in your browser with the free N2UGS codeplug editor: add an FM repeater, a DMR channel, a talkgroup and a zone, check for problems, and write to the radio.', 'date': '2026-12-26T05:23:00-05:00', 'iso': 'PT2M21S', 'secs': 141, 'chapters': [(0, 'Program your DM-32 in a browser'), (13, 'What you need'), (30, 'Read the radio, save a copy'), (44, 'Add an FM repeater'), (61, 'Set your DMR ID, add a talkgroup'), (78, 'Add a DMR channel'), (89, 'Check the Problems tab'), (104, 'Make a zone, write to the radio'), (120, 'Free at flashmydm32.com')]}
FIRE_VIDEO = {'id': 'CYcIAFrA0_Q', 'name': 'Baofeng Fire Pager: How to Program Fire Tones on the DM32 (Two-Tone & DTMF, Free)', 'desc': 'Set up fire and EMS tone paging on a Baofeng DM-32UV: enter two-tone, long tone or DTMF pages in the free editor, pick the channel that listens, and mute it until your department is paged.', 'date': '2026-12-26T05:21:00-05:00', 'iso': 'PT2M12S', 'secs': 132, 'chapters': [(0, 'Turn a DM-32 into a fire pager'), (10, 'How two-tone paging works'), (23, 'What you need'), (34, 'Read the radio and add a dispatch channel'), (50, 'Add your tones and use the tone chart'), (68, 'Tone lengths, long tones and DTMF'), (82, 'Tell the channel what to listen for'), (95, 'Mute until paged'), (105, 'Check for problems and write to the radio'), (119, 'Free firmware and editor')]}

FLASH = "{root}flash/"
EDITOR = "{root}codeplug/"

PAGES = []

# ------------------------------------------------------------------ hub
PAGES.append(dict(slug="guides", kind="hub", nav="All guides", crumb="Guides",
	title="Baofeng DM-32UV Guides: Firmware, CPS, Trunking & APRS · N2UGS",
	h1="Baofeng DM-32UV guides",
	desc="Free step-by-step guides for the Baofeng DM-32UV (DM-32): flash new firmware, program it with a free browser CPS, set up P25 and DMR trunking, APRS maps, fire tones and recovery.",
	body=f"""<p class="lead">Everything you need to get more out of a Baofeng DM-32UV (also sold as the DM-32): install free firmware from your browser, program it without Baofeng's CPS, and set up the features stock firmware doesn't have.</p>
<div class="tldr"><p><strong>New here?</strong> Start with <a href="{{root}}guides/dm-32-vs-dm-32uv-vs-uv-32/">which radio you have</a>, then <a href="{{root}}guides/how-to-flash-dm-32uv/">flash the firmware</a> (about 5 minutes) and <a href="{{root}}guides/program-dm-32uv-cps/">program your channels</a>.</p></div>
<h2 id="start">Get started</h2>
<div class="cards">
<a class="card guide-card" href="{{root}}guides/how-to-flash-dm-32uv/"><h3>How to flash the DM-32UV</h3><p class="small muted">Back up, install and verify N2UGS Firmware with the web flasher. Includes a 2:37 video walkthrough.</p></a>
<a class="card guide-card" href="{{root}}guides/program-dm-32uv-cps/"><h3>Program it with the free CPS</h3><p class="small muted">Read from Radio, edit channels, zones and contacts, import RadioReference and RadioID, Write to Radio.</p></a>
<a class="card guide-card" href="{{root}}guides/dm-32-vs-dm-32uv-vs-uv-32/"><h3>DM-32 vs DM-32UV vs UV-32</h3><p class="small muted">Which Baofeng you have, and which one this firmware is for.</p></a>
</div>
<h2 id="features">Features</h2>
<div class="cards">
<a class="card guide-card" href="{{root}}guides/dm-32uv-cp38-new-features/"><h3>New in cp38: how to use it</h3><p class="small muted">TETRA, dPMR and AUTO receive, faster scanning, P25 keys and names, CTCSS tail, Talkaround and more, step by step.</p></a>
<a class="card guide-card" href="{{root}}guides/dm-32uv-p25-dmr-trunking/"><h3>P25 and DMR trunking</h3><p class="small muted">Follow a P25 Phase I, P25 Phase II or DMR Tier III / Connect Plus system from its control channel, and pick talkgroups.</p></a>
<a class="card guide-card" href="{{root}}guides/dm-32uv-aprs-map/"><h3>APRS and the APRS Map</h3><p class="small muted">A street map on the radio with every station you hear, built from OpenStreetMap in the editor.</p></a>
<a class="card guide-card" href="{{root}}guides/dm-32uv-fire-tones-mdc1200/"><h3>Fire tones and MDC-1200</h3><p class="small muted">Quick Call II paging alerts and MDC-1200 caller ID, decode and send.</p></a>
<a class="card guide-card" href="{{root}}guides/dm-32uv-dual-watch-dual-vfo/"><h3>Dual watch and dual VFO</h3><p class="small muted">Listen to two channels, or two frequencies you type in, and choose which one PTT talks on.</p></a>
</div>
<h2 id="help">Help</h2>
<div class="cards">
<a class="card guide-card" href="{{root}}guides/dm-32uv-troubleshooting/"><h3>Troubleshooting and recovery</h3><p class="small muted">Update mode, a radio stuck in update mode, cable problems and how to go back to stock firmware.</p></a>
<a class="card guide-card" href="{{root}}compare/"><h3>DM-32UV firmware compared</h3><p class="small muted">Stock, N2UGS, WaveX, RadioFoundry, NXDN-P25-DM32, OpenDMR and OpenGD77, side by side.</p></a>
<a class="card guide-card" href="{{root}}changelog/"><h3>Changelog</h3><p class="small muted">What changed in each N2UGS Firmware and CPS release.</p></a>
</div>
<h2 id="why">Why these guides exist</h2>
<p>The DM-32UV is a capable, inexpensive DMR handheld, but its stock programming software is Windows-only and owners report quirks such as it opening in Chinese. N2UGS Firmware and the N2UGS CPS replace both with free, open-source tools that run in Chrome or Edge on Windows, macOS, Linux and ChromeOS. These guides are written by the person who builds them, from the actual screens you'll see.</p>
"""))

# ------------------------------------------------------------------ flashing
PAGES.append(dict(slug="guides/how-to-flash-dm-32uv", nav="How to flash the DM-32UV", crumb="How to flash the DM-32UV",
	title="How to Flash the Baofeng DM-32UV: Free Firmware, Step by Step (2026)",
	h1="How to flash the Baofeng DM-32UV (free firmware, step by step)",
	desc="Install free N2UGS firmware on a Baofeng DM-32UV from Chrome or Edge: no drivers, no software. Back up, install and verify in about 5 minutes, with screenshots and a video.",
	image="flash-install", video=True, read="8 min", proficiency="Beginner",
	related=["guides/program-dm-32uv-cps", "guides/dm-32uv-troubleshooting", "compare"],
	faq=[("Can flashing brick my DM-32UV?", "The flasher never writes the radio's bootloader, so a radio that stops working can always be put back in update mode and installed again, or restored to Baofeng's firmware from your backup. An install that stops partway, for example on a loose cable, can simply be run again."),
		("Do I lose my channels when I flash?", "A first install from Baofeng's firmware may not carry your original channels over, so keep the backup the flasher saves. An Update from one N2UGS release to the next keeps your channels, settings, calibration and codec."),
		("Does it work on a Mac or Chromebook?", "Yes. The flasher uses Web Serial, which Chrome and Edge support on Windows, macOS, Linux and ChromeOS. Firefox and Safari don't support Web Serial."),
		("Where does the AMBE voice codec come from?", "From your own radio or from a Baofeng firmware file you pick. The flasher merges it in your browser; the codec is never in the download and never uploaded."),
		("How do I go back to the stock Baofeng firmware?", "Open the flasher and choose Restore, then pick the backup file the flasher saved before your first install. See the <a href='../dm-32uv-troubleshooting/'>troubleshooting guide</a>.")],
	body=f"""<p class="lead">This guide installs N2UGS Firmware on a Baofeng DM-32UV using the free web flasher at flashmydm32.com. It runs in your browser, backs up the radio first, and checks the result. Plan on about five minutes.</p>
<div class="tldr"><p><strong>Short version:</strong> open the <a href="{FLASH}">flasher</a> in Chrome or Edge → choose <strong>Install</strong> → select the DM-32UV → <strong>Choose Cable</strong> → turn the radio off and on → <strong>Back Up and Verify</strong> → <strong>Install</strong>. Keep the backup file.</p></div>
<h2 id="video">Watch it first (2:37)</h2>
{VIDEO}
<h2 id="need">What you need</h2>
<ul>
<li><strong>Chrome or Edge on a desktop computer:</strong> Windows, macOS, Linux or ChromeOS. Firefox and Safari don't support Web Serial, which the flasher needs to talk to the radio.</li>
<li><strong>The DM-32UV's USB programming cable</strong>, the one that plugs into the speaker-mic jack.</li>
<li><strong>A charged battery.</strong></li>
<li>Optional: a stock Baofeng firmware file for the radio. The flasher can take the AMBE voice codec from it instead of from the radio.</li>
</ul>
<div class="notice info"><p><strong>Want to try it without a radio?</strong> The flasher has a practice mode with a simulated radio. Every screenshot below was taken in practice mode, and the steps are the same with a real radio.</p></div>
<h2 id="steps">Step by step</h2>
<h3 id="step-1">1. Open the flasher and read the notes</h3>
<p>Go to <a href="{FLASH}">flashmydm32.com/flash</a>. The first screen explains what can go wrong: the firmware is experimental, and an install can stop partway on a slow or unreliable cable. Trying again is always safe. The important line: <em>the installer never writes the radio's bootloader</em>, so the radio can always be recovered.</p>
{fig("flash-warning", "The flasher's safety notice: your radio can always be recovered", "The notice before you start. The bootloader is never touched.")}
<h3 id="step-2">2. Choose Install or Update</h3>
<p>Pick <strong>Install</strong> if the radio still runs Baofeng's firmware. If it already runs N2UGS Firmware or Open25-DM32, pick <strong>Update</strong> instead: an update keeps your channels, settings, calibration and voice codec.</p>
{fig("flash-tasks", "The flasher's task list: Update, Install, Back Up, Restore, Radio Stuck in Update Mode and Troubleshooting", "Choose a task. Back Up, Restore and recovery tools are on the same screen.")}
<h3 id="step-3">3. Select the DM-32UV and check the firmware</h3>
<p>Select <strong>Baofeng DM-32UV</strong>. The next screen shows exactly what will be installed: the version, the size and its SHA-256 checksum. The flasher checks both before it writes anything. The image has no AMBE codec in it; the next steps take the codec from your radio or your Baofeng file and merge it in your browser.</p>
{fig("flash-firmware", "Firmware to install: version, size and SHA-256 checksum", "The firmware's version, size and checksum, shown before anything is written.")}
<h3 id="step-4">4. Connect the cable</h3>
<p>Plug the programming cable into the radio's speaker-mic jack and into your computer, then select <strong>Choose Cable</strong>. When the browser shows a list of ports, pick the cable. If it isn't listed, use <em>Show All Serial Ports</em>.</p>
{fig("flash-connect", "Connect Your Baofeng DM-32UV, with the Choose Cable button", "Choose Cable opens the browser's port list.")}
<h3 id="step-5">5. Turn the radio off, then on</h3>
<p>Turn the radio off and select <strong>Radio Is Off</strong>. Then turn it back on <em>without holding any keys</em>. The flasher catches the radio as it starts and puts it in update mode; the LED blinks yellow while it works.</p>
{fig("flash-power", "Turn the radio on: the page catches it in update mode", "The page answers the radio as it powers up. No key combination is needed here.")}
<h3 id="step-6">6. Back up and verify</h3>
<p>Select <strong>Back Up and Verify</strong>. The flasher reads the radio's program memory (the original firmware and its codec) and the factory calibration, and can also save all channels and settings. The backup downloads to your computer and is kept in your browser. <strong>Keep this file:</strong> it is your way back to the stock firmware.</p>
{fig("flash-backup", "Back Up and Verify the Radio, reading the program memory", "Reading the program memory takes one to two minutes on most cables.")}
<h3 id="step-7">7. Install</h3>
<p>Select <strong>Install</strong>. Each block is verified as it's written: the grid turns green block by block. When it says <em>Installation complete and verified</em>, the radio restarts by itself.</p>
{fig("flash-install", "Installation complete and verified, with every block shown green", "Green blocks are written and verified. Three green flashes on the radio mean it's done.")}
<h3 id="step-8">8. Verify and check the version</h3>
<p>The flasher checks the new firmware over the same cable. On the radio, open <strong>Settings › My radio › About</strong> to see the version. Then <a href="{{root}}guides/program-dm-32uv-cps/">program your channels</a> with the free codeplug editor.</p>
<h2 id="other-firmware">Installing NXDN-P25-DM32 or WaveX instead</h2>
<p>On the Firmware step, the <strong>Firmware</strong> list also offers the latest releases of two other open DM-32UV projects: NXDN-P25-DM32 by lyra XE1POC and WaveX. The flasher downloads them from each project's own repository, checks the SHA-256, and installs them with the same backup and the same steps. Your channels don't carry over: program the radio with that project's own CPS afterwards. To come back, run Install again with N2UGS Firmware. See how they <a href="{{root}}compare/">compare</a>.</p>
<h2 id="update-mode">Putting the radio in update mode by hand</h2>
<p>Usually the flasher does this for you. If it asks you to do it yourself: switch the radio off, hold <kbd>PTT</kbd> and <kbd>SK1</kbd>, and switch it on. A green LED means it's ready. A radio left in update mode can be restarted with <strong>Radio Stuck in Update Mode</strong> on the task list.</p>
<h2 id="after">After flashing</h2>
<ul>
<li>Open the <a href="{EDITOR}">codeplug editor</a> and choose <strong>Read from Radio</strong>.</li>
<li>Set up <a href="{{root}}guides/dm-32uv-p25-dmr-trunking/">P25 or DMR trunking</a>, the <a href="{{root}}guides/dm-32uv-aprs-map/">APRS Map</a> or <a href="{{root}}guides/dm-32uv-fire-tones-mdc1200/">fire tone alerts</a>.</li>
<li>Future updates: choose <strong>Update</strong> in the flasher. Your channels stay.</li>
</ul>
<div class="notice"><p>This is experimental, community-made firmware. Keep the backup the flasher makes. Transmit only on frequencies and in modes you are licensed for.</p></div>
"""))

# ------------------------------------------------------------------ CPS
PAGES.append(dict(slug="guides/program-dm-32uv-cps", nav="Program it with the free CPS", crumb="Program the DM-32UV",
	title="How to Program the Baofeng DM-32UV with a Free CPS (No Install)",
	h1="How to program the Baofeng DM-32UV with a free CPS",
	desc="Program the Baofeng DM-32UV without Baofeng's CPS: a free codeplug editor in your browser for channels, zones, contacts, talkgroups, RadioReference import and the DMR ID database.",
	image="editor-dark", read="9 min", proficiency="Beginner", videos=[PROG_VIDEO],
	related=["guides/how-to-flash-dm-32uv", "guides/dm-32uv-p25-dmr-trunking", "guides/dm-32uv-aprs-map"],
	faq=[("Is there free programming software for the Baofeng DM-32UV?", "Yes. The N2UGS codeplug editor at flashmydm32.com/codeplug is free and open source. It runs in Chrome or Edge with nothing to install, reads and writes the radio over its USB programming cable, and works offline once installed as an app."),
		("Do I need Windows?", "No. It works in Chrome or Edge on Windows, macOS, Linux and ChromeOS."),
		("Can I import channels from a spreadsheet?", "Yes. The editor imports its own CSV files and qdmr YAML, and exports both. Export first to see the columns it expects."),
		("Can I keep my codeplug as a file?", "Yes. Open and save .bin codeplugs. A single-file offline copy of the editor is also available as a download."),
		("Does it support encryption keys from Baofeng's CPS?", "When you open a codeplug with AES-256 channels, the editor can import the keys by their Encryption ID from Baofeng CPS; channels without a matched key stay receive-only."),
		("Does the DM-32UV support Motorola Basic Privacy?", "Yes, with N2UGS Firmware, on DMR channels: set Privacy to Motorola Basic Privacy and pick the key number, 1 to 255. It needs no traffic key. It hasn't been checked against a Motorola radio yet.")],
	body=f"""<p class="lead">The N2UGS CPS is a free codeplug editor that runs in your browser. It reads, edits and writes a DM-32UV running N2UGS Firmware, or works on files. Nothing to install, nothing uploaded: your codeplug never leaves your computer.</p>
<div class="tldr"><p><strong>Short version:</strong> open the <a href="{EDITOR}">codeplug editor</a> → <strong>Read from Radio</strong> → edit channels and zones → check the <strong>Problems</strong> tab → <strong>Write to Radio</strong>. Save a .bin copy before and after.</p></div>
{fig("editor-dark", "The N2UGS codeplug editor with the Channels tab open", "The editor in its dark theme. Every mode is tagged in its own color.")}
<h2 id="video">Watch it first (2:21)</h2>
{yt("P042ftkCJQ8", "How to program a Baofeng DM-32UV: FM and DMR channels, step by step")}
<h2 id="why">Why not Baofeng's CPS?</h2>
<p>Baofeng's software is Windows-only, and owners on forums report that it can open in Chinese and has other quirks. The N2UGS editor runs anywhere Chrome or Edge runs, in English or Spanish, checks your codeplug before writing, and handles the modes N2UGS Firmware adds: P25, NXDN, D-STAR, M17 and YSF, plus trunked systems.</p>
<h2 id="read">1. Read from Radio</h2>
<p>Connect the programming cable, turn the radio on and open the <a href="{EDITOR}">editor</a>. Select <strong>Read from Radio</strong> and pick the cable's port. Save the result as a .bin file right away: it's your known-good starting point.</p>
<h2 id="tabs">2. Find your way around</h2>
<p>The editor is organized in tabs that mirror the radio:</p>
<table><thead><tr><th>Tab</th><th>What it holds</th></tr></thead><tbody>
<tr><td>Radio</td><td>Your radio's identity (DMR ID, MDC ID), programmable keys, display settings and boot text</td></tr>
<tr><td>Channels</td><td>FM, AM, DMR, P25, NXDN, D-STAR, M17 and YSF channels, each tagged in its own color</td></tr>
<tr><td>Zones and Scan Lists</td><td>Groups of channels, and the lists the radio scans</td></tr>
<tr><td>Contacts, Talkgroups, RX Group Lists</td><td>DMR contacts and talkgroups, and the groups each channel listens to</td></tr>
<tr><td>Systems</td><td>Trunked systems: P25 Trunking and DMR Tier III Trunking, with their control channels</td></tr>
<tr><td>APRS and APRS Map</td><td>Beacon settings, and the street map you build and write to the radio</td></tr>
<tr><td>Fire Tones</td><td>Quick Call II paging departments and the FM channels that listen for them</td></tr>
<tr><td>DMR ID Database</td><td>The callsign lookup the radio shows on incoming calls, from RadioID.net</td></tr>
<tr><td>Problems</td><td>Everything that would stop a channel from working, found before you write</td></tr>
</tbody></table>
<h2 id="channels">3. Add or edit a channel</h2>
<p>Open a channel to edit its frequencies, mode, power, tones or talkgroup. For FM, enter a CTCSS tone such as <code>88.5</code> or a DCS code such as <code>D023N</code>; the editor tells you if a tone isn't valid.</p>
{fig("channel-dialog", "The channel dialog in the N2UGS editor", "The channel dialog. Mode-specific fields appear for DMR, P25, NXDN and the other modes.")}
<h3 id="basic-privacy">Motorola Basic Privacy on a DMR channel</h3>
<ol>
<li>Open the DMR channel and find <strong>Privacy</strong> under <strong>DMR</strong>.</li>
<li>Choose <strong>Motorola Basic Privacy</strong>.</li>
<li>In <strong>key ID</strong>, pick the key number the other radio uses, from 1 to 255. With no number picked, the channel can't transmit.</li>
</ol>
<p>There is no key to add under <strong>Traffic keys</strong>: that list is for Enhanced Privacy and AES. Basic Privacy is a fixed scrambling, not encryption, and it hasn't been checked against a Motorola radio yet. Check your license's rules first: amateur radio generally doesn't allow scrambled voice.</p>
<h2 id="import">4. Import instead of typing</h2>
<ul>
<li><strong>RadioReference:</strong> sign in, pick a trunked system or a county's frequencies, and tick what you want. <a href="#radioreference">Steps below</a>.</li>
<li><strong>RepeaterBook:</strong> look up a repeater by its callsign. <a href="#repeaterbook">Steps below</a>.</li>
<li><strong>RadioID.net:</strong> download the DMR ID database so the radio shows callsigns and names on incoming DMR calls.</li>
<li><strong>CHIRP and WaveX:</strong> use <strong>Open File</strong> on a channel file (.csv) saved in CHIRP's format. Its channels are added to the ones you have, up to the 1,024 the radio holds. Names longer than 16 characters are shortened.</li>
<li><strong>Files:</strong> the editor's own CSV, and qdmr YAML.</li>
</ul>
<h3 id="radioreference">Import from RadioReference</h3>
<p>You need your own RadioReference account with an active <strong>Premium</strong> subscription.</p>
<ol>
<li>On the <strong>Talkgroups</strong> tab, select <strong>Import from RadioReference…</strong> and sign in. Your password goes to RadioReference through N2UGS's relay, which doesn't store it, and the editor forgets it when you close the window.</li>
<li>Type a US ZIP code, or choose a state and county.</li>
<li>Pick a trunked system, then tick the sites and talkgroups you want. Or pick a county's frequencies.</li>
<li>Check the review page and select <strong>Import</strong>. Importing the same system again later updates it and keeps the names you gave.</li>
</ol>
<p>A system marked <strong>Follows calls</strong> is set up for trunking. One marked <strong>Frequencies only</strong> comes in as plain receive-only channels, because the radio can't follow that type.</p>
<h3 id="repeaterbook">Import from RepeaterBook</h3>
<p>This looks up one callsign in one US state or Canadian province, and finds open, on-air FM repeaters on 2 m and 70 cm. You need your own RepeaterBook account.</p>
<ol>
<li>On the <strong>Channels</strong> or <strong>Zones</strong> tab, select <strong>RepeaterBook</strong>.</li>
<li>Select <strong>Authorize with RepeaterBook</strong>, then sign in and approve in the small window that opens. If nothing opens, allow pop-ups for this site.</li>
<li>Choose the state or province, type the exact callsign and select <strong>Search</strong>.</li>
<li>Tick the repeaters you want, choose a zone and select <strong>Import</strong>.</li>
<li>Check the tones. If the listing doesn't give one, it says <strong>not listed</strong> and the channel's tone is left unset.</li>
</ol>
<p>The connection lasts up to 15 minutes. You can search every 10 seconds, up to 60 times a day. To pick from a county's list instead, use the <a href="#desktop">desktop app</a>. It doesn't work in the offline editor. <a href="https://www.repeaterbook.com/">Data courtesy of RepeaterBook.com</a>.</p>
<h2 id="problems">5. Check the Problems tab</h2>
<p>Before you write, the <strong>Problems</strong> tab lists anything that won't work on the radio: a trunked system with no control channel, an invalid tone, two fire tones too close to tell apart, a department no channel listens for, and more. Fix them first.</p>
<h2 id="write">6. Write to Radio</h2>
<p>Select <strong>Write to Radio</strong>. When it finishes, the radio restarts with your new codeplug. Save another .bin copy.</p>
<h2 id="offline">Use it offline</h2>
<p>In Chrome, use the install icon in the address bar to install the site as an app; it then works without a connection. There is also a single-file offline editor (zip) on the editor page.</p>
<h2 id="desktop">Desktop app</h2>
<p>The same editor as a program for your computer. It reads and writes the radio over the USB cable without a browser, and it can list a US county's repeaters from RepeaterBook.</p>
<ul>
<li><strong>Windows 10 or 11, 64-bit:</strong> <a href="https://github.com/einsteine77/n2ugs-cps/releases/download/v2027.01.02-desktop-0.4.0/N2UGS-CPS-Editor-0.4.0-windows-setup.exe">installer</a> or <a href="https://github.com/einsteine77/n2ugs-cps/releases/download/v2027.01.02-desktop-0.4.0/N2UGS-CPS-Editor-0.4.0-windows.zip">zip, nothing to install</a></li>
<li><strong>Linux, 64-bit:</strong> <a href="https://github.com/einsteine77/n2ugs-cps/releases/download/v2027.01.02-desktop-0.4.0/N2UGS-CPS-Editor-0.4.0-linux.deb">.deb</a> or <a href="https://github.com/einsteine77/n2ugs-cps/releases/download/v2027.01.02-desktop-0.4.0/N2UGS-CPS-Editor-0.4.0-linux.AppImage">AppImage</a>. Not tested with a radio yet.</li>
</ul>
<p>The app isn't signed, so Windows may say it doesn't know the publisher. If you downloaded it from the links above, select <strong>More info</strong>, then <strong>Run anyway</strong>. The app doesn't update itself: download the new version when there is one.</p>
<h3 id="desktop-repeaterbook">List a county's repeaters</h3>
<ol>
<li>On the <strong>Channels</strong> or <strong>Zones</strong> tab, select <strong>RepeaterBook</strong>.</li>
<li>The first time, select <strong>Get your token</strong>. Sign in to RepeaterBook, choose <strong>N2UGS CPS</strong>, generate a token and paste it into the app. It's free. Don't share it or post it anywhere.</li>
<li>Choose the state and county, then select <strong>Search</strong>.</li>
<li>Tick the repeaters you want, choose a zone and select <strong>Import</strong>.</li>
</ol>
<p>It covers US amateur repeaters. You can search every 10 seconds, up to 60 times a day. The app keeps your token on your computer and sends it only to RepeaterBook. <a href="https://www.repeaterbook.com/">Data courtesy of RepeaterBook.com</a>.</p>
{fig("editor-light", "The N2UGS codeplug editor in its light theme", "Prefer light? Switch themes with the ◐ button.")}
"""))

# ------------------------------------------------------------------ trunking
PAGES.append(dict(slug="guides/dm-32uv-p25-dmr-trunking", nav="P25 and DMR trunking", crumb="P25 and DMR trunking",
	title="P25 Phase 1 & 2 and DMR Trunking on the Baofeng DM-32UV",
	h1="P25 and DMR trunking on the Baofeng DM-32UV",
	desc="Set up P25 Phase 1, P25 Phase 2 and DMR Tier III / Connect Plus trunking on a Baofeng DM-32UV with N2UGS Firmware: control channels, talkgroups, RadioReference import and listen-only scanning.",
	image="radio-screens", read="7 min", proficiency="Intermediate",
	related=["guides/program-dm-32uv-cps", "guides/how-to-flash-dm-32uv", "compare"],
	faq=[("Does the DM-32UV do P25 trunking?", "With N2UGS Firmware, yes: P25 Phase I and Phase II trunking on VHF and UHF control channels. The radio follows the control channel instead of scanning voice frequencies. Stock Baofeng firmware has no P25."),
		("Does the DM-32UV do P25 Phase II (Phase 2, TDMA)?", "Yes, since N2UGS Firmware cp37: it follows Phase II voice calls and control channels on trunked systems. It is receive only and experimental, tested with simulated signals and not yet on a live system. Encrypted Phase II calls aren't played."),
		("Can it follow 700 or 800 MHz systems?", "Not reliably yet. Since cp30 the radio receives 700 and 800 MHz, but only as an experimental receive-only extension with reduced sensitivity, and following a control channel there hasn't been tested. VHF and UHF systems are the ones known to work."),
		("Is Connect Plus supported?", "Yes. DMR Tier III trunking in N2UGS Firmware includes following a Connect Plus system from its control channel. Since cp38 it can also listen to a single-site Motorola Capacity Plus or a Hytera XPT system. Linked Capacity Plus isn't supported."),
		("Can I just listen without registering?", "Yes. Mark the trunked channel Listen only: the radio works as a scanner and never registers or transmits on the system."),
		("Can I import a system from RadioReference?", "Yes, with a RadioReference Premium account. Sign in from the editor, pick the system, and tick its sites and talkgroups. Systems the radio can't follow come in as plain receive-only channels.")],
	body=f"""<p class="lead">N2UGS Firmware lets the DM-32UV follow a trunked system the way a scanner does: it locks onto the control channel and goes wherever the system sends the call, instead of scanning a list of voice frequencies. It supports P25 Phase I and Phase II trunking and DMR Tier III, including Connect Plus.</p>
{fig("radio-screens", "N2UGS Firmware screens: APRS Map, APRS Track, light map, the app menu and a trunked DMR channel with the SITE marker", "Far right: a trunked channel. The green SITE marker means the radio is locked to the control channel.")}
<h2 id="how">How following the control channel works</h2>
<p>A trunked system announces each call on its control channel: which talkgroup, on which voice frequency. The radio listens to the control channel, and when a call for one of your talkgroups starts, it tunes to the voice frequency for that call and comes back when it ends. The <strong>SITE</strong> marker in the status bar stays on while the radio is locked to the control channel and blinks while it's hunting.</p>
{fig("site-indicator", "The SITE marker in the radio's status bar", "SITE: steady when locked, blinking while hunting.")}
<h2 id="setup">Set up a trunked system in the editor</h2>
<ol class="steps-big">
<li><strong>Add the system.</strong> In the <a href="{EDITOR}">editor</a>, on the <strong>Systems</strong> tab, add a <em>P25 Trunking</em> or <em>DMR Tier III Trunking</em> system.</li>
<li><strong>Enter the control channels.</strong> Add every control channel for the site, in MHz, separated by commas. The radio hunts them in order: the first is the primary. A system with no control channel can't be used, and the Problems tab will tell you.</li>
<li><strong>Add talkgroups.</strong> On the <strong>Talkgroups</strong> tab, add the talkgroups you want, or let <a href="{{root}}guides/program-dm-32uv-cps/#radioreference">Import from RadioReference</a> set up the whole system.</li>
<li><strong>Create a trunked channel</strong> that uses the system, in a zone.</li>
<li><strong>Choose Listen only</strong> if you only want to monitor: the radio never registers or transmits. For DMR Tier III on a system you're allowed to use, <em>Register for its talk groups</em> tells the system which talkgroups you listen to so their calls reach your site.</li>
<li>Check <strong>Problems</strong>, then <strong>Write to Radio</strong>.</li>
</ol>
<h2 id="phase-2">P25 Phase II (Phase 2, TDMA)</h2>
<p>Since cp37, a <em>P25 Trunking</em> channel also follows <strong>Phase II</strong>: voice calls the system sends to a Phase II (TDMA) channel, and Phase II control channels. There's nothing new to set up. Use the same system, control channels and talkgroups as before, and update the firmware.</p>
<div class="op-shots"><figure><img src="{{root}}static/img/screens/cp37/home-p25-phase2.png" width="220" height="310" alt="The Home screen during a P25 Phase II call: the P25 P2 label, the caller ID and the talkgroup" loading="lazy" decoding="async"><figcaption>A Phase II call: P25 P2</figcaption></figure></div>
<ul>
<li>Home shows <strong>P25 P2</strong> while the radio is on a Phase II channel, and <strong>P25</strong> on Phase I. The Tactical style's simple layout doesn't show the mode.</li>
<li>It's <strong>receive only</strong>: the radio never transmits on Phase II. Encrypted Phase II calls aren't played.</li>
<li>It's <strong>experimental</strong>. It was tested with simulated signals, not yet on a live system. If there's a Phase II system near you, tell us on <a href="https://github.com/einsteine77/n2ugs-cps/issues">GitHub</a> or Discord what you hear.</li>
<li>On Phase I <strong>simulcast</strong> systems, cp37 also adds echo correction, meant to make garbled calls clearer.</li>
</ul>
<h2 id="capacity-plus">Motorola Capacity Plus and Hytera XPT</h2>
<p>Since cp38 the radio can listen to a single-site Capacity Plus system or a Hytera XPT site. It never transmits there. Both are experimental: they were tested with simulated signals, not on a live system.</p>
<ol>
<li>On the <strong>Systems</strong> tab, add a <strong>DMR Tier III Trunking</strong> system.</li>
<li>Tick <strong>Motorola Capacity Plus</strong> or <strong>Hytera XPT</strong>, not both.</li>
<li>Enter every repeater's frequency with <strong>Control</strong> ticked. Its <strong>LCN</strong> is the repeater's number in the system, 1 to 8.</li>
<li>Set the color code: one for the whole system on Capacity Plus, one per repeater on XPT.</li>
<li>Add a channel on that system with your talkgroup, or turn on <strong>Follow every talkgroup</strong>.</li>
</ol>
<h2 id="encrypted">Encrypted P25 calls with your own keys</h2>
<p>Since cp38 the radio can play encrypted <strong>Phase I</strong> trunked calls when you have the key. Use only keys the system's operator gave you permission to use.</p>
<ol>
<li>On the <strong>Radio</strong> tab, under <strong>Traffic keys</strong>, add the key with its type and key ID.</li>
<li>Open the trunked channel and pick the key under <strong>Encryption</strong>.</li>
<li>If the system uses several keys, leave that off. Open the system and turn on <strong>Play encrypted calls with my keys</strong> instead.</li>
</ol>
<p>The channel only listens while it uses keys.</p>
<h2 id="talkgroups">Picking one talkgroup</h2>
<p>On a listen-only trunked channel, press <kbd>Up</kbd> or <kbd>Down</kbd> for the list of monitored talkgroups and pick one to listen to on its own. The Home screen's status card shows the talkgroup you're monitoring, or the one a call lands on.</p>
<h2 id="limits">Limits</h2>
<ul>
<li>VHF and UHF are the tested bands. Since cp30 the radio also receives 700 and 800 MHz (receive only, experimental, reduced sensitivity); trunking there is untested, and Home shows "No lock on this frequency" if the receiver can't tune it.</li>
<li>P25 Phase I and Phase II. Phase II (Phase 2, TDMA) is receive only.</li>
<li>Capacity Plus (single site) and Hytera XPT are listen only. Linked Capacity Plus isn't supported.</li>
<li>Transmit only on systems and talkgroups you are authorized to use. Listen only is the right setting for scanning public safety and business systems.</li>
</ul>
"""))

# ------------------------------------------------------------------ APRS
PAGES.append(dict(slug="guides/dm-32uv-aprs-map", nav="APRS and the APRS Map", crumb="APRS Map",
	title="APRS on the Baofeng DM-32UV: Street Map, Tracking & Beacons",
	h1="APRS on the Baofeng DM-32UV: street map, tracking and beacons",
	desc="Put a real street map on your Baofeng DM-32UV with every APRS station you hear. Build it from OpenStreetMap in the free editor, write it to the radio, and track stations in real time.",
	image="aprs-map-tab", read="6 min", proficiency="Beginner",
	related=["guides/program-dm-32uv-cps", "guides/how-to-flash-dm-32uv", "changelog"],
	faq=[("Does the DM-32UV have an APRS map?", "With N2UGS Firmware cp28 or later, yes. Open Tools › APRS Map on the radio, or put APRS Map on a key. The map is built in the editor from OpenStreetMap and written to the radio."),
		("What happens if no map is loaded?", "You get radar rings around your position instead, with the stations you hear placed around you."),
		("Does the map work offline?", "Yes. The map is stored on the radio, so it works anywhere. Building it in the editor needs an internet connection to fetch OpenStreetMap data."),
		("Can I save a map?", "Yes. Maps save and open as .n2map files, so you can keep several areas and write the one you need.")],
	body=f"""<p class="lead">N2UGS Firmware draws a street map of your area on the DM-32UV's screen, with every APRS station you hear shown with its symbol and callsign. You build the map once in the free editor and write it to the radio.</p>
{fig("radio-screens", "The APRS Map and APRS Track screens on the DM-32UV", "From left: APRS Map, APRS Track, the bright map, the app menu and a trunked channel.")}
<h2 id="what">What APRS does on the radio</h2>
<ul>
<li><strong>Beacons, messages and a KISS TNC on FM</strong>, and positions over DMR.</li>
<li><strong>APRS Map:</strong> streets around you with the stations you hear drawn with their APRS symbols and calls.</li>
<li><strong>Tracking:</strong> tunes the radio to the APRS frequency while the map is open and gives your channel back when you leave.</li>
<li><strong>Radar rings</strong> when no map is loaded.</li>
</ul>
<h2 id="build">Build and write a map</h2>
{fig("aprs-map-tab", "The APRS Map tab in the N2UGS editor: search, radius, preview and write", "The editor's APRS Map tab.", maxw=420)}
<ol class="steps-big">
<li>Update the radio to <strong>cp28 or later</strong> with the <a href="{FLASH}">flasher</a>: writing a map needs it.</li>
<li>Open the <a href="{EDITOR}">editor</a> and the <strong>APRS Map</strong> tab.</li>
<li><strong>Search for a place</strong> and choose a <strong>radius</strong>.</li>
<li><strong>Build</strong> the map from OpenStreetMap and preview it.</li>
<li><strong>Write</strong> it to the radio. Only the blocks that changed are written, so later updates are quick.</li>
<li>Save it as an <code>.n2map</code> file to reuse later.</li>
</ol>
<h2 id="radio">Open it on the radio</h2>
<p>On the radio, open <strong>Tools › APRS Map</strong>, or assign APRS Map to a programmable key in the editor.</p>
<div class="notice info"><p>The DMR ID database shares the radio's storage with the map; it now stops below the map's space (up to about 5.4 MB).</p></div>
"""))

# ------------------------------------------------------------------ paging / MDC
PAGES.append(dict(slug="guides/dm-32uv-fire-tones-mdc1200", nav="Fire tones and MDC-1200", crumb="Fire tones and MDC-1200",
	title="Fire Tone Paging (Quick Call II) and MDC-1200 on the Baofeng DM-32UV",
	h1="Fire tone paging and MDC-1200 on the Baofeng DM-32UV",
	desc="Get a beep and banner on your Baofeng DM-32UV when your fire or EMS department is paged (Quick Call II two-tone), and see or send MDC-1200 unit IDs, with N2UGS Firmware.",
	image="mdc-styles", read="6 min", proficiency="Intermediate", videos=[FIRE_VIDEO],
	related=["guides/program-dm-32uv-cps", "guides/dm-32uv-p25-dmr-trunking", "guides/how-to-flash-dm-32uv"],
	faq=[("Can the DM-32UV decode fire pager tones?", "Yes, with N2UGS Firmware. Add Quick Call II departments (two-tone or long tone) in the editor and choose the FM channels that listen for them. When a department is paged, the radio sounds a pager-style alert and shows a banner."),
		("How many departments can one channel watch?", "Up to 32 departments per channel."),
		("Does it show MDC-1200 caller ID?", "Yes. MDC-1200 decode shows the unit ID of each burst heard on a channel, with its name from the MDC Units list, and the Last ID on the Home screen."),
		("Can it send MDC-1200?", "Yes. Each channel can send an MDC-1200 burst with a unit ID at the start, the end, or both, of each transmission. Leave the ID blank to send the radio's own MDC ID from the Radio tab.")],
	body=f"""<p class="lead">Two features usually found on commercial radios: an alert when your department's pager tones go out, and MDC-1200 caller ID. N2UGS Firmware brings both to the DM-32UV, and the free editor sets them up.</p>
<h2 id="video">Watch it first (2:12)</h2>
{yt("CYcIAFrA0_Q", "How to program fire tones on a Baofeng DM-32UV")}
<h2 id="fire">Fire and EMS tone alerts (Quick Call II)</h2>
<p>Most fire and EMS paging uses Motorola Quick Call II: a two-tone sequence (tone A then tone B), or a single long tone. The radio listens on the FM channels you choose. When one of your departments is paged, it plays a pager-style alert (one 1.5-second warble at twice the normal beep level) and shows a banner.</p>
<ol class="steps-big">
<li>In the <a href="{EDITOR}">editor</a>, open the <strong>Fire Tones</strong> tab and add a department.</li>
<li>Enter <strong>Tone A</strong> and <strong>Tone B</strong> in Hz (250 to 3200), or leave tone B empty for a single long tone. Lengths go from 0.1 to 25.5 seconds. The built-in <strong>Quick Call II tone chart</strong> lists the standard Motorola groups, and <strong>Play</strong> lets you hear a department's tones.</li>
<li>For a DTMF page, enter its 3 to 8 digit code in <strong>DTMF code</strong> instead of tones.</li>
<li>Pick the FM <strong>channels</strong> that listen for it: up to 32 departments per channel.</li>
<li>To keep a channel quiet until it is paged, edit the channel and set <strong>Speaker</strong> under Fire tones to <strong>Muted until paged</strong>: on for 30 seconds after the page, or on until you reset it (firmware cp34 or newer).</li>
<li>The <strong>Problems</strong> tab warns if two tones are too close for the radio to tell apart, or a department isn't watched by any channel.</li>
<li><strong>Write to Radio.</strong></li>
</ol>
<h2 id="mdc">MDC-1200</h2>
{fig("mdc-styles", "MDC-1200 caller ID in the display styles", "MDC-1200 caller ID in the Standard, Tactical, Modern and WaveX display styles.")}
<h3 id="mdc-decode">Decode: see who's talking</h3>
<p>With MDC decode on for a channel, the radio shows the unit ID of each MDC-1200 burst it hears, with the unit's name from the <strong>MDC Units</strong> list: a shared list for every zone, or a list per zone. Unit IDs are in hex. The Home screen keeps the Last ID.</p>
<h3 id="mdc-encode">Encode: send your ID</h3>
<p>Each channel can send an MDC-1200 burst <em>at the start</em>, <em>at the end</em>, or <em>at both ends</em> of each transmission, so dispatch and other radios see who is talking. Enter a unit ID in hex (1 to FFFF) or leave it blank to send the radio's MDC ID, set on the <strong>Radio</strong> tab under Identity.</p>
<h2 id="selcall">Five-tone SelCall (CCIR)</h2>
<p>SelCall calls one radio, or a group, by a five-digit ID sent as five short tones. It is <strong>experimental</strong>: it hasn't been checked against another maker's CCIR radio yet, so test it with yours first and don't rely on it for emergency calling.</p>
<ol>
<li>On the <strong>Radio</strong> tab, enter <strong>This radio's SelCall ID</strong>. Pick the tone length your other radios use (40, 70 or 100 ms) and a lead-in.</li>
<li>Open an FM channel and set <strong>SelCall (CCIR)</strong> to <em>On</em>, or to <em>On, muted until called</em> to keep the speaker quiet until someone calls you.</li>
<li>To call from the radio, open <strong>Quick</strong> on that channel, press 9, type the five digits and press OK. Fewer digits call a group.</li>
</ol>
<p>Other tone sets such as ZVEI, six-tone calls and automatic replies aren't supported.</p>
<div class="notice"><p>Monitor public safety channels only where it's legal, and transmit only where you are licensed and authorized.</p></div>
"""))

# ------------------------------------------------------------------ troubleshooting
PAGES.append(dict(slug="guides/dm-32uv-troubleshooting", nav="Troubleshooting and recovery", crumb="Troubleshooting",
	title="DM-32UV Troubleshooting: Update Mode, Recovery & Restore Stock Firmware",
	h1="DM-32UV troubleshooting: update mode, recovery and restoring stock firmware",
	desc="Fix a Baofeng DM-32UV that won't connect, is stuck in update mode, or failed an install. How to enter update mode (PTT + SK1), recover, and restore the stock Baofeng firmware.",
	image="flash-tasks", read="7 min", proficiency="Beginner",
	related=["guides/how-to-flash-dm-32uv", "guides/dm-32-vs-dm-32uv-vs-uv-32", "guides/program-dm-32uv-cps"],
	faq=[("How do I put the DM-32UV in update mode?", "Switch the radio off, hold PTT and SK1, and switch it on. A green LED means it's ready. The flasher usually does this for you by catching the radio as it powers on."),
		("My radio is stuck in update mode. What do I do?", "Open the flasher and choose Radio Stuck in Update Mode. It restarts a radio left in update mode without a backup or an install."),
		("The browser doesn't list my cable.", "Use Chrome or Edge on a desktop computer, plug the cable in fully at both ends, and use Show All Serial Ports. You need the programming cable for the speaker-mic jack."),
		("An install stopped halfway. Is my radio bricked?", "No. The installer never writes the bootloader. Run the install again, or use Troubleshooting on the task list to recover the radio after a failed or incomplete installation."),
		("How do I restore Baofeng's firmware?", "Choose Restore in the flasher and pick the backup file it saved before your first install. If you skipped the full backup, a Baofeng firmware file can also restore the original firmware.")],
	body=f"""<p class="lead">Most problems come down to the cable, the browser, or the radio's power state. This page covers each one, and how to get back to stock firmware if you want to. The short answer to "did I brick it?" is no: the flasher never writes the bootloader.</p>
{fig("flash-tasks", "The flasher's task list with Restore, Radio Stuck in Update Mode and Troubleshooting", "Recovery tools live on the flasher's first screen.")}
<h2 id="connect">The flasher can't find the radio</h2>
<ul>
<li><strong>Browser:</strong> use Chrome or Edge on a desktop computer. Firefox, Safari and phones don't support Web Serial.</li>
<li><strong>Cable:</strong> use the programming cable that plugs into the speaker-mic jack, pushed fully in.</li>
<li><strong>Port:</strong> if the cable isn't in the browser's list, select <em>Show All Serial Ports</em>.</li>
<li><strong>Other programs:</strong> close Baofeng's CPS, CHIRP or anything else that might hold the port.</li>
<li><strong>Battery:</strong> use a charged battery.</li>
</ul>
<h2 id="update-mode">Update mode</h2>
<p>To enter update mode by hand: switch the radio off, hold <kbd>PTT</kbd> and <kbd>SK1</kbd>, and switch it on. A green LED means it's ready. In the flasher's normal flow you don't need this: the page catches the radio as it starts.</p>
<h3 id="stuck">Stuck in update mode</h3>
<p>Choose <strong>Radio Stuck in Update Mode</strong> on the flasher's task list. It restarts the radio without a backup or an install. A radio whose firmware is missing or incomplete stays in update mode at every power-on (white screen, red LED); the flasher detects that and lets the install continue.</p>
<h2 id="failed">An install stopped partway</h2>
<p>A slow or unreliable cable can stop an install, backup or restore partway. Trying again is safe. If the radio won't start normally, choose <strong>Troubleshooting</strong> to recover it after a failed or incomplete installation. If a step fails, the page offers a report you can download and attach to an issue on GitHub.</p>
<h2 id="restore">Go back to stock Baofeng firmware</h2>
<ol class="steps-big">
<li>Open the <a href="{FLASH}">flasher</a> and choose <strong>Restore</strong>.</li>
<li>Pick the backup file the flasher saved before your first install. It holds the original firmware, its codec and the factory calibration.</li>
<li>Follow the prompts. If you used a stock firmware file instead of a full backup, that file can restore the original firmware too.</li>
</ol>
<h2 id="report">Still stuck?</h2>
<p>Download the report the flasher offers and <a href="https://github.com/einsteine77/n2ugs-cps/issues">open an issue on GitHub</a> describing what happened, or ask on the <a href="https://discord.gg/dTmbPCrXvA">N2UGS Discord server</a>, where other DM-32UV owners and N2UGS can help.</p>
"""))

# ------------------------------------------------------------------ which radio
PAGES.append(dict(slug="guides/dm-32-vs-dm-32uv-vs-uv-32", nav="DM-32 vs DM-32UV vs UV-32", crumb="DM-32 vs DM-32UV vs UV-32",
	title="DM-32 vs DM-32UV vs UV-32: Which Baofeng Do You Have?",
	h1="DM-32 vs DM-32UV vs UV-32: which Baofeng do you have?",
	desc="The Baofeng DM-32 and DM-32UV are the same DMR radio; the UV-32 looks alike but is analog only. How to tell them apart, and which one N2UGS Firmware supports.",
	image="boot-screen", read="4 min", proficiency="Beginner",
	related=["guides/how-to-flash-dm-32uv", "compare", "guides/program-dm-32uv-cps"],
	faq=[("Are the DM-32 and DM-32UV the same radio?", "Yes. Baofeng sells the same DMR handheld as the DM-32 and the DM-32UV, and N2UGS Firmware works on both."),
		("Will N2UGS Firmware work on the UV-32?", "No. The UV-32 looks similar but is a different, analog-only radio. This firmware is for the DM-32 / DM-32UV only."),
		("How can I tell if mine is a DM-32?", "Look for DMR in the radio's menus and channel modes, and check the model on the label under the battery. If it does digital DMR, it's a DM-32 / DM-32UV.")],
	body=f"""<p class="lead">Baofeng's naming causes a lot of confusion. The short version: <strong>DM-32 and DM-32UV are the same DMR radio</strong>, and the <strong>UV-32 is a different, analog-only radio</strong> that looks almost the same.</p>
<table><thead><tr><th></th><th>DM-32 / DM-32UV</th><th>UV-32</th></tr></thead><tbody>
<tr><td>Digital DMR</td><td>Yes</td><td>No (analog FM only)</td></tr>
<tr><td>N2UGS Firmware</td><td>Supported</td><td>Not supported</td></tr>
<tr><td>N2UGS codeplug editor</td><td>Supported</td><td>Not supported</td></tr>
<tr><td>Programming cable</td><td>Speaker-mic jack programming cable</td><td>Different software</td></tr>
</tbody></table>
<h2 id="tell">How to tell which one you have</h2>
<ul>
<li><strong>Check the menus:</strong> a DM-32 / DM-32UV has DMR channels, contacts and talkgroups. A UV-32 has none.</li>
<li><strong>Check the label</strong> under the battery for the model name.</li>
<li><strong>Check the box or listing:</strong> DMR, digital, or Tier II in the description means a DM-32 / DM-32UV.</li>
</ul>
<h2 id="what-changes">What N2UGS Firmware changes on a DM-32UV</h2>
<p>It replaces the stock firmware and keeps the radio's calibration and voice codec. It adds P25 and DMR Tier III / Connect Plus trunking, NXDN, D-STAR, M17 and YSF voice, M17 text messages, DTMF signaling, AM airband, receive-only listening up to 1120 MHz, an APRS street map, MDC-1200 caller ID, fire tone paging, scan lists and roaming, and display styles including a phone-style app menu.</p>
{fig("boot-screen", "The N2UGS start screen on the DM-32UV", "The N2UGS start screen.", maxw=300)}
<p>Ready? <a href="{{root}}guides/how-to-flash-dm-32uv/">Flash your DM-32UV</a>.</p>
"""))

# ------------------------------------------------------------------ comparison
PAGES.append(dict(slug="compare", nav="Firmware compared", crumb="DM-32UV firmware compared",
	title="Baofeng DM-32UV Firmware Compared (2026): Stock, N2UGS, WaveX, RadioFoundry",
	h1="Baofeng DM-32UV firmware compared (2026)",
	published="2026-12-13", image="radio-screens", read="8 min",
	related=["guides/how-to-flash-dm-32uv", "guides/dm-32uv-p25-dmr-trunking", "guides/dm-32-vs-dm-32uv-vs-uv-32"],
	desc="Every firmware and CPS option for the Baofeng DM-32UV side by side: stock Baofeng, N2UGS, WaveX, RadioFoundry, NXDN-P25-DM32, OpenDMR, OpenGD77 and NeonPlug. Modes, trunking, install and license.",
	faq=[("What is the best firmware for the Baofeng DM-32UV?", "It depends on what you need. For trunking that follows the control channel (P25 Phase I and Phase II, and DMR Tier III / Connect Plus), MDC-1200, fire tone paging and an APRS street map, with a browser flasher and CPS, N2UGS Firmware is built for that. WaveX focuses on a phone-style interface with apps; RadioFoundry is one codebase for several radios. Every open firmware on this page installs without Baofeng's software and can be reversed."),
		("Is custom DM-32UV firmware safe?", "The open firmware projects on this page say their installers leave the radio's update mode or bootloader alone, so stock firmware can be reinstalled. Always keep the backup your flasher makes."),
		("Which DM-32UV firmware supports P25?", "N2UGS Firmware, WaveX, RadioFoundry and NXDN-P25-DM32 all list P25. N2UGS Firmware follows P25 Phase I and Phase II trunked systems from the control channel (Phase II is receive only and experimental). OpenDMR lists P25 simplex group calls only.")],
	body="""<p class="lead">The DM-32UV has more firmware choices than most handhelds. This page lists them side by side, with what each project says about itself. It's written by the maintainer of N2UGS Firmware, so the N2UGS row is highlighted, and everything about the other projects links to their own pages (checked December 2026).</p>
<div class="tldr"><p><strong>Short answer:</strong> want P25 and DMR trunking that follows the control channel, MDC-1200, fire tone alerts and an APRS street map, all installed and programmed from the browser? That's what <a href="{root}guides/how-to-flash-dm-32uv/">N2UGS Firmware</a> is built for. Want phone-style apps, games and wide receive? Look at WaveX. Want one firmware across several radio models? RadioFoundry.</p></div>
<div class="notice info"><p><strong>Try them from here.</strong> The <a href="{root}flash/">N2UGS web flasher</a> can also install the latest NXDN-P25-DM32 and WaveX releases. Pick them under <em>Firmware</em> on the Firmware step. Each image is downloaded from the project's own GitHub repository and checked against its SHA-256. The flasher makes the same backup first, never writes the bootloader, and can always put N2UGS Firmware or Baofeng's firmware back. For WaveX it converts the voice codec into WaveX's own slot format.</p></div>
<h2 id="table">At a glance</h2>
<table><thead><tr><th>Project</th><th>What it is</th><th>Digital modes</th><th>Trunking</th><th>Install</th><th>License</th></tr></thead><tbody>
<tr><td>Stock Baofeng</td><td>Factory firmware + Windows CPS</td><td>DMR</td><td>No</td><td>Baofeng's Windows tools</td><td>Proprietary</td></tr>
<tr class="us"><td><strong>N2UGS Firmware</strong> (this site)</td><td>Firmware + browser flasher + browser CPS</td><td>DMR, P25, NXDN, D-STAR, M17 with text messages, YSF with WIRES-X room control (experimental)</td><td>P25 Phase I and Phase II (Phase II receive only, experimental) and DMR Tier III / Connect Plus, following the control channel</td><td>Browser (Chrome/Edge)</td><td>GPL-3.0 firmware, MIT site</td></tr>
<tr><td>WaveX</td><td>Firmware with a phone-style app interface</td><td>DMR, P25, NXDN, YSF with WIRES-X, M17, D-STAR, dPMR</td><td>P25 Phase 1 and DMR Tier III, receive</td><td>Browser</td><td>GPL-3.0</td></tr>
<tr><td>RadioFoundry</td><td>One firmware for several DMR radios + web installer and editor</td><td>DMR, P25, NXDN on the DM-32UV</td><td>P25 (Phase 1; Phase 2 receive)</td><td>Browser</td><td>MIT</td></tr>
<tr><td>NXDN-P25-DM32</td><td>Multimode firmware + web CPS and flasher</td><td>DMR, P25, NXDN, M17, YSF, D-STAR</td><td>P25, DMR Tier III and NXDN Type-C listed, not yet tested on a real system per the project</td><td>Browser (Chrome/Edge)</td><td>GPL-3.0</td></tr>
<tr><td>OpenDMR</td><td>Open firmware with an HTML CPS</td><td>DMR, P25 simplex group calls</td><td>No (P25 simplex only)</td><td>Release zip + guide</td><td>Non-commercial</td></tr>
<tr><td>OpenGD77</td><td>OpenGD77 firmware for the DM-32</td><td>DMR</td><td>No</td><td>Windows flasher + OpenGD77 CPS</td><td>See project</td></tr>
<tr><td>NeonPlug</td><td>Browser CPS only (no firmware)</td><td>Programs the stock DM-32UV</td><td>N/A</td><td>Browser</td><td>MIT</td></tr>
</tbody></table>
<h2 id="n2ugs">N2UGS Firmware</h2>
<p>Built on Open25-DM32, lyra XE1POC's P25 and NXDN work, RadioFoundry's flasher and editor, and W2WFP's RadioWorks features. What it adds:</p>
<ul>
<li><strong>Trunking that follows the control channel:</strong> P25 Phase I, P25 Phase II (receive only, experimental) and DMR Tier III / Connect Plus, with a listen-only scanner mode, talkgroup picking, and a SITE lock marker. <a href="{root}guides/dm-32uv-p25-dmr-trunking/">Guide</a>.</li>
<li><strong>APRS street map</strong> on the radio, built from OpenStreetMap in the editor. <a href="{root}guides/dm-32uv-aprs-map/">Guide</a>.</li>
<li><strong>MDC-1200</strong> caller ID decode and send, and <strong>Quick Call II fire tone alerts</strong>. <a href="{root}guides/dm-32uv-fire-tones-mdc1200/">Guide</a>.</li>
<li><strong>M17 voice and messaging</strong> (cp30): a fast voice decoder, text messages in the Messages inbox shared with APRS, and status text with every call.</li>
<li><strong>DTMF signaling</strong> (cp30): ANI / PTT ID, ANI decode on Home, selective call, and remote stun, kill and revive.</li>
<li><strong>More to listen to</strong> (cp38, receive only, experimental): TETRA, dPMR, Motorola Capacity Plus (single site) and Hytera XPT, and AUTO, which finds the digital mode on a frequency. <a href="{root}guides/dm-32uv-cp38-new-features/">Guide</a>.</li>
<li><strong>Five-tone SelCall</strong> (cp38, experimental): call a radio or a group by its five-digit CCIR ID, and stay muted until you are called. <a href="{root}guides/dm-32uv-fire-tones-mdc1200/#selcall">Guide</a>.</li>
<li><strong>Receive up to 1120 MHz</strong> (cp30, experimental): 700, 800 and 900 MHz receive only, with reduced sensitivity. The radio never transmits there.</li>
<li><strong>WIRES-X room control</strong> on YSF (cp29, experimental; requests for repeater nodes since cp35): find the node, connect by room ID or from favorite rooms set in the CPS, disconnect. Ported from lyra XE1POC's code.</li>
<li><strong>A full browser CPS:</strong> RadioReference system import, RadioID.net database, CSV and qdmr YAML, a problems checker, English and Spanish, offline app. <a href="{root}guides/program-dm-32uv-cps/">Guide</a>.</li>
<li><strong>Reversible:</strong> the flasher backs up first and never writes the bootloader. <a href="{root}guides/dm-32uv-troubleshooting/">Restore guide</a>.</li>
</ul>
<h2 id="wavex">WaveX</h2>
<p>Free, open-source firmware with its own code written for this radio, and a phone-style home screen with apps: a call app for private DMR calls, texting, a spectrum scope with waterfall, satellite passes with Doppler tuning, wide receive with air band and CB, NOAA weather, a hotspot mode, and games. It lists DMR, P25 Phase 1 and DMR Tier III trunking receive, NXDN, YSF with WIRES-X, M17, D-STAR and dPMR, and installs from the browser over the programming cable. <a href="https://wavexradio.com/dm32/">wavexradio.com/dm32</a> · <a href="https://github.com/uv32-wavex/wavex-dm32">GitHub</a>.</p>
<h2 id="radiofoundry">RadioFoundry</h2>
<p>MIT-licensed firmware with one shared codebase across several radios, including the DM-32UV, DM-1701, DM-1801 Pro, DB25-D PRO, TYT MD-380 and MD-UV380, plus a web installer, backup and codeplug editor. Its site lists FM, DMR, P25 and NXDN for the DM-32UV, with airband AM, and P25 trunking including Phase 2 receive. N2UGS CPS's flasher and editor are built on RadioFoundry's. <a href="https://radiofoundry.org/">radiofoundry.org</a> · <a href="https://github.com/radiofoundry/radiofoundry">GitHub</a>.</p>
<h2 id="nxdn-p25">NXDN-P25-DM32</h2>
<p>lyra XE1POC's multimode firmware, a derivative of Open25-DM32 that now builds on RadioFoundry. It lists DMR, P25 Phase 1, NXDN, M17, YSF and D-STAR, AES-256 voice, and P25, DMR Tier III and NXDN trunking that the project says hasn't been tested on a real system yet. Its web CPS and flasher are Spanish-first with an English version. <a href="https://donttellmeimcute.github.io/dm32-web-cps-flasher/">Web CPS</a> · <a href="https://github.com/donttellmeimcute/DM32-nxdn-p25">GitHub</a>.</p>
<h2 id="opendmr">OpenDMR</h2>
<p>Open firmware for the DM-32 / DM-32UV with its own HTML codeplug editor in each release. Its notes list P25 Phase 1 voice as simplex group calls in clear only (no encryption, private calls, trunking or Phase 2), and the license is non-commercial. <a href="https://github.com/va3bpf/OpenDMR/releases">GitHub releases</a>.</p>
<h2 id="opengd77">OpenGD77</h2>
<p>The long-running OpenGD77 project also runs on the DM-32. Installation uses a Windows flasher to back up both flash chips, then the OpenGD77 CPS and firmware loader.</p>
<h2 id="neonplug">NeonPlug</h2>
<p>Not firmware: an MIT-licensed web CPS that programs the stock DM-32UV and other radios. A good option if you want to keep Baofeng's firmware but skip Baofeng's CPS. <a href="https://neonplug.app/">neonplug.app</a>.</p>
<h2 id="stock">Stock Baofeng firmware</h2>
<p>The factory firmware does DMR and analog FM with Baofeng's Windows CPS. Owners on forums report CPS quirks, such as the software opening in Chinese, and differences between firmware builds. If you stay on stock, keep a copy of your codeplug and firmware.</p>
<h2 id="choose">How to choose</h2>
<ul>
<li><strong>Scanner use (trunked public safety or business systems):</strong> N2UGS Firmware's control-channel following and listen-only mode.</li>
<li><strong>Fire/EMS members:</strong> N2UGS Firmware for Quick Call II alerts and MDC-1200.</li>
<li><strong>Phone-style apps, games and wide receive:</strong> WaveX.</li>
<li><strong>P25 Phase 2 trunked receive:</strong> N2UGS Firmware (since cp37, experimental) and RadioFoundry both list it.</li>
<li><strong>Several radio models, one firmware:</strong> RadioFoundry.</li>
<li><strong>Keep stock, better CPS:</strong> NeonPlug.</li>
<li><strong>Not sure?</strong> Try one: the <a href="{root}flash/">flasher</a> installs N2UGS Firmware, NXDN-P25-DM32 or WaveX, and Restore takes you back.</li>
</ul>
<p class="small muted">Corrections welcome: <a href="https://github.com/einsteine77/n2ugs-cps/issues">open an issue</a> if anything about another project is out of date.</p>
"""))


# ------------------------------------------------------------------ changelog (from data/changes.json)
def _changelog():
	path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "data", "changes.json")
	rel = json.load(open(path, encoding="utf-8"))["releases"]
	parts = []
	for r in rel:
		en = r.get("en", {})
		fw = "".join(f"<li>{x}</li>" for x in en.get("firmware", []))
		cps = "".join(f"<li>{x}</li>" for x in en.get("cps", []))
		note = f'<p class="small muted">{en["note"]}</p>' if en.get("note") else ""
		parts.append(f'<h2 id="r-{r["id"]}">{en.get("title", r["id"])}</h2><p class="small muted">{r.get("date", "")} · Firmware {r.get("firmware", "")} · CPS {r.get("cps", "")}</p>'
			+ (f"<h3 id=\"fw-{r['id']}\">On the radio</h3><ul>{fw}</ul>" if fw else "") + (f"<h3 id=\"cps-{r['id']}\">In the CPS</h3><ul>{cps}</ul>" if cps else "") + note)
	return "".join(parts)


PAGES.append(dict(slug="changelog", nav="Changelog", crumb="Changelog",
	title="N2UGS Firmware & CPS Changelog: Baofeng DM-32UV Releases",
	h1="N2UGS Firmware and CPS changelog",
	desc="What's new in each N2UGS Firmware and CPS release for the Baofeng DM-32UV: APRS Map, trunking, WaveX-style menus, talkgroup picking and more.",
	image="radio-screens",
	body='<p class="lead">Every N2UGS Firmware and CPS release for the Baofeng DM-32UV, newest first. Update with <strong>Update</strong> in the <a href="{root}flash/">flasher</a>: your channels stay. Full history is on <a href="https://github.com/einsteine77/n2ugs-cps/releases">GitHub</a>.</p>' + _changelog()))


# ---------------------------------------------------------------- Operation: the radio's keys and screens. The pictures
# (static/img/screens/cp36) are drawn by the firmware's own UI code, tests/host/uiSim --batch with style:wavex


def shots(*items, rel="cp36"):
	"""A row of radio screens: (file, caption) pairs, from the pictures of firmware `rel`"""
	return '<div class="op-shots">' + "".join(
		f'<figure><img src="{{root}}static/img/screens/{rel}/{n}.png" width="220" height="310" alt="DM-32UV screen: {c}" loading="lazy" '
		f'decoding="async"><figcaption>{c}</figcaption></figure>' for n, c in items) + "</div>"


PAGES.insert(1, dict(slug="operation", nav="Operation", crumb="Operation",
	title="How to Use the Baofeng DM-32UV with N2UGS Firmware: Keys & Screens",
	h1="Operating the DM-32UV with N2UGS Firmware",
	desc="Every key and the main screens of N2UGS Firmware on the Baofeng DM-32UV: Home, menu, quick settings, VFO, talkgroups, trunking, scan, dual watch, messages and APRS.",
	image="radio-screens", read="8 min", proficiency="Beginner", published="2026-12-25", modified="2026-12-25", updated="December 25, 2026",
	related=["guides/dm-32uv-dual-watch-dual-vfo", "guides/program-dm-32uv-cps", "guides/dm-32uv-p25-dmr-trunking", "guides/dm-32uv-aprs-map", "guides/dm-32uv-fire-tones-mdc1200"],
	faq=[("How do I lock the keys on the DM-32UV?", "Hold * on the Home screen. PTT and SK1 still work while the keys are locked. Hold * again to unlock."),
		("How do I get to the VFO?", "Press OK, then 4 for Zones, move up to VFO and press OK. Or press * and then 4 on any channel to copy that channel to the VFO."),
		("Why did my change disappear?", "Changes made with quick settings are temporary. They end when you change the channel or press Back on Home. Hold OK to save them to the channel."),
		("How do I change the zone?", "Press P1 or P2 on Home. The zones go around, so P2 on the last zone takes you to the first."),
		("My screen looks different. How do I get this look?", "Open Settings, then Display, and set Display style to WaveX. The theme on the same page switches between dark and light.")],
	body=f"""<p class="lead">What each key does and what you'll see, using the WaveX screens of the current firmware (cp36). The names on the screens are sample channels and stations.</p>
<div class="tldr"><p><strong>Five things to remember:</strong> <kbd>OK</kbd> opens the menu. <kbd>Back</kbd> goes back, and held, returns to Home. <kbd>*</kbd> opens quick settings. <kbd>#</kbd> opens actions for the last caller. Holding <kbd>OK</kbd> saves a change to the channel.</p></div>
<h2 id="home">The Home screen</h2>
{shots(("home-dmr", "Ready on a DMR channel"), ("home-rx", "Receiving a call"), ("home-tx", "Transmitting"), ("light-home", "The light theme"))}
<ul>
<li><strong>Top card:</strong> the frequency, the channel name, and tags for the channel number, squelch and mode. Below them are the signal meter and the channel's access code, such as the tone, color code and timeslot, NAC or RAN.</li>
<li><strong>Middle card:</strong> the zone and the talkgroup. During a call it shows who is talking. While you transmit it shows who you're talking to.</li>
<li><strong>Bottom card:</strong> GPS, the last caller or the trunked talkgroup, and the battery.</li>
</ul>
<h2 id="keys">What the keys do</h2>
<table><thead><tr><th>Key</th><th>Press</th><th>Hold</th></tr></thead><tbody>
<tr><td><kbd>OK</kbd> (green)</td><td>Open the menu, or choose</td><td>Save the change to the channel</td></tr>
<tr><td><kbd>Back</kbd> (red)</td><td>Back one step. On Home, undo a temporary change or stop a scan</td><td>Home, from anywhere</td></tr>
<tr><td><kbd>Up</kbd> <kbd>Down</kbd> or the channel knob</td><td>Next or previous channel. In the VFO, step the frequency</td><td>Repeat (keys)</td></tr>
<tr><td><kbd>P1</kbd> <kbd>P2</kbd></td><td>Previous or next zone</td><td></td></tr>
<tr><td><kbd>*</kbd></td><td>Quick settings</td><td>Lock or unlock the keys</td></tr>
<tr><td><kbd>#</kbd></td><td>Actions for the last caller</td><td>On DMR, choose who to talk to</td></tr>
<tr><td><kbd>0</kbd> to <kbd>9</kbd></td><td>Find a channel, contact or setting. In the VFO, type a frequency</td><td></td></tr>
<tr><td><kbd>SK1</kbd></td><td>On DMR, P25 and NXDN: digital monitor on or off</td><td>On FM: open the squelch while held</td></tr>
<tr><td><kbd>SK2</kbd></td><td>In dual watch, switch between A and B</td><td>Dual watch on or off</td></tr>
</tbody></table>
<p>You can give <kbd>SK1</kbd>, <kbd>SK2</kbd>, <kbd>P1</kbd> and <kbd>P2</kbd> other jobs in <strong>Settings › Keys</strong> or in the <a href="{EDITOR}">codeplug editor</a>.</p>
{shots(("locked", "Keys locked"), ("keys", "Settings › Keys"), ("find", "Find: typing 5 6 3 finds Joe"))}
<h2 id="menu">The menu</h2>
<p>Press <kbd>OK</kbd> on Home. Move with the arrows and press <kbd>OK</kbd>, or press the tile's number: tiles count from the top left, so <kbd>6</kbd> is Tools and <kbd>9</kbd> is APRS.</p>
{shots(("menu", "The menu"), ("tools", "Tools"), ("settings", "Settings"), ("light-menu", "The menu in the light theme"))}
<h2 id="quick">Quick settings</h2>
<p>Press <kbd>*</kbd>, then the tile's number. Changes last until you change the channel or press <kbd>Back</kbd> on Home. Hold <kbd>OK</kbd> to keep them. In the VFO they are kept automatically.</p>
{shots(("quick-fm", "Quick settings on FM"), ("quick-dmr", "Quick settings on DMR"), ("squelch", "Setting the squelch"))}
<table><thead><tr><th>Key</th><th>On an FM channel</th><th>On a DMR channel</th></tr></thead><tbody>
<tr><td><kbd>1</kbd></td><td>Power</td><td>Power</td></tr>
<tr><td><kbd>2</kbd></td><td>Squelch</td><td>Timeslot</td></tr>
<tr><td><kbd>3</kbd></td><td>CTCSS or DCS tone</td><td>Color code</td></tr>
<tr><td><kbd>4</kbd></td><td>Copy to the VFO</td><td>Copy to the VFO</td></tr>
<tr><td><kbd>5</kbd></td><td>Keep the squelch open</td><td>Digital monitor: hear every talkgroup</td></tr>
<tr><td><kbd>6</kbd></td><td>Not used in this build</td><td>Privacy</td></tr>
<tr><td><kbd>7</kbd></td><td>Dual watch</td><td>Dual watch</td></tr>
<tr><td><kbd>8</kbd></td><td>Channel width</td><td>Talk target</td></tr>
<tr><td><kbd>9</kbd></td><td>Brightness</td><td>Brightness</td></tr>
<tr><td><kbd>0</kbd></td><td>All settings</td><td>All settings</td></tr>
</tbody></table>
<h2 id="channels">Channels and zones</h2>
<p><strong>Zones</strong> (<kbd>OK</kbd> <kbd>4</kbd>) lists your zones: <kbd>OK</kbd> goes to one, <kbd>#</kbd> shows its channels. <strong>Channels</strong> (<kbd>OK</kbd> <kbd>5</kbd>) lists every channel. Press <kbd>OK</kbd> on one to edit it on the radio, and hold <kbd>OK</kbd> to save.</p>
{shots(("zones", "Zones"), ("channels", "Channels"), ("channel-edit", "Editing a channel"))}
<h2 id="vfo">The VFO</h2>
<ol>
<li>Press <kbd>OK</kbd> <kbd>4</kbd>, move up to <strong>VFO</strong> and press <kbd>OK</kbd>. To start from a channel instead, press <kbd>*</kbd> <kbd>4</kbd> on it.</li>
<li>Type the frequency without a decimal point. For example, <kbd>1</kbd> <kbd>4</kbd> <kbd>6</kbd> <kbd>5</kbd> <kbd>2</kbd> and <kbd>OK</kbd> tunes 146.520 MHz.</li>
<li>For a repeater offset on FM, press <kbd>*</kbd> <kbd>5</kbd>. <kbd>Up</kbd> and <kbd>Down</kbd> step through the usual offsets, or type the transmit frequency.</li>
</ol>
{shots(("vfo", "The VFO"), ("vfo-type", "Typing a frequency"), ("vfo-offset", "A +600 kHz offset"), ("air-band", "Listening on the air band"))}
<p>Tune 108 to 137 MHz to hear the air band in AM. It is receive only, and isn't available yet on radios with the newer RF section.</p>
<h2 id="modes">The modes on Home</h2>
<p>The mode tag on the top card changes color with the mode. The channel sets the mode, so you program it in the <a href="{EDITOR}">codeplug editor</a> or on the radio.</p>
{shots(("home-fm", "FM"), ("home-dmr", "DMR"), ("home-p25", "P25"), ("home-nxdn", "NXDN"), ("home-dstar", "D-STAR"), ("home-ysf", "YSF"), ("home-m17", "M17"))}
<h2 id="talk">Choosing who to talk to on DMR</h2>
<p>Hold <kbd>#</kbd> to open <strong>Talk to</strong>. It lists the channel's talkgroup, the last call and the talkgroups you listen to. On the one you want:</p>
<ul>
<li><kbd>PTT</kbd> talks to it once.</li>
<li><kbd>OK</kbd> uses it for now.</li>
<li>Holding <kbd>OK</kbd> makes it the channel's default.</li>
</ul>
<p>To enter a talkgroup or ID that isn't listed, choose <strong>Dial a number</strong>. Press <kbd>#</kbd> on Home to call, message or check the last caller, and <kbd>OK</kbd> <kbd>3</kbd> to see recent calls.</p>
{shots(("talk-to", "Talk to"), ("actions", "Actions for a caller"), ("recent", "Recent calls"))}
<h2 id="trunking">Trunked channels</h2>
<p>Select the channel and the radio finds the control channel and follows calls. <strong>SITE</strong> in the top bar stays on when it's locked to a site and blinks while it's searching. During a call, <strong>VC</strong> marks the voice channel's frequency.</p>
<p>To listen to one talkgroup alone on a listen-only DMR trunked channel, set <strong>Settings › Keys › Up/Down on Home</strong> to <strong>Talk target</strong>. <kbd>Up</kbd> or <kbd>Down</kbd> on Home then opens the talkgroup list. Setup is in the <a href="{{root}}guides/dm-32uv-p25-dmr-trunking/">trunking guide</a>.</p>
{shots(("home-trunk", "A call on a DMR trunked channel"), ("trunk-list", "Picking one talkgroup"), ("home-p25-trunk", "Following a P25 call"))}
<h2 id="scan">Scan and dual watch</h2>
<ul>
<li><strong>Scan:</strong> press <kbd>OK</kbd> <kbd>8</kbd> to scan the zone. In the VFO it sweeps the band. <kbd>Back</kbd> stops it, and <kbd>#</kbd> lets you skip a channel or stay on it.</li>
<li><strong>Dual watch:</strong> hold <kbd>SK2</kbd>, or press <kbd>*</kbd> <kbd>7</kbd>. <kbd>SK2</kbd> then switches between the two channels. The radio has one receiver and alternates, so it can miss a call on one while it's on the other. The <a href="{{root}}guides/dm-32uv-dual-watch-dual-vfo/">dual watch and dual VFO guide</a> has every step, and shows how to watch two typed frequencies.</li>
</ul>
{shots(("scan", "Scanning a zone"), ("dual-watch", "Dual watch, with side B below"))}
<h2 id="messages">Messages</h2>
<p>A new message shows a banner. Press <kbd>#</kbd> while it's up to open it, or press <kbd>OK</kbd> <kbd>2</kbd> later. To send one, press <kbd>#</kbd> on a caller or contact, choose <strong>Message</strong>, then pick a ready-made text or write your own. Messages are cleared when the radio is switched off.</p>
{shots(("messages", "Messages"), ("message", "Reading a message"), ("compose", "Sending a message"))}
<h2 id="aprs">APRS and GPS</h2>
<p>Press <kbd>OK</kbd> <kbd>9</kbd> to send your position or set up beacons. The map is <strong>Tools › APRS Map</strong>, the last row. <strong>Tracking</strong> tunes the APRS frequency while the map is open. <strong>My position</strong> leaves your channel alone. On the map, <kbd>Up</kbd> and <kbd>Down</kbd> zoom, <kbd>2</kbd> <kbd>4</kbd> <kbd>6</kbd> <kbd>8</kbd> move and <kbd>5</kbd> returns to you. See the <a href="{{root}}guides/dm-32uv-aprs-map/">APRS Map guide</a> to load your own area.</p>
{shots(("aprs", "APRS"), ("aprs-map-mode", "Opening the map"), ("aprs-map", "The APRS Map"), ("gps", "GPS status"))}
<h2 id="paging">Fire tones and MDC-1200</h2>
<p>On FM channels set up for them, a fire tone page shows the department in a red banner, and an MDC-1200 radio's ID appears on the bottom card. Both are set up in the editor: see the <a href="{{root}}guides/dm-32uv-fire-tones-mdc1200/">fire tones and MDC-1200 guide</a>.</p>
{shots(("fire-page", "A fire tone page"), ("mdc", "The last MDC-1200 ID"))}
<h2 id="look">Changing the look</h2>
<p><strong>Settings › Display</strong> has the brightness, the backlight times, the dark, light and high-contrast themes, and the <strong>Display style</strong>: WaveX (shown here), Standard, Tactical or Modern.</p>
{shots(("display", "Settings › Display"),)}
"""))


# ---------------------------------------------------------------- Dual watch and dual VFO. The pictures
# (static/img/screens/cp38) are drawn as Operation's, each from the key presses its step gives
PAGES.insert([p["slug"] for p in PAGES].index("guides/dm-32uv-troubleshooting"), dict(slug="guides/dm-32uv-dual-watch-dual-vfo", nav="Dual watch and dual VFO", crumb="Dual watch and dual VFO",
	title="Baofeng DM-32UV Dual Watch and Dual VFO: How to Use Them",
	h1="How to use dual watch and dual VFO on the DM-32UV",
	desc="Watch two channels, or two typed frequencies, on a Baofeng DM-32UV with N2UGS Firmware: turn it on, switch sides, choose where PTT talks, and turn it off.",
	image="radio-screens", read="4 min", proficiency="Beginner", published="2026-12-31", modified="2026-12-31", updated="December 31, 2026",
	related=["operation", "guides/program-dm-32uv-cps", "guides/dm-32uv-troubleshooting"],
	faq=[("Which side does PTT talk on?", "The one in the top card. Press SK2 to swap the two sides."),
		("Can the DM-32UV receive both sides at once?", "No. It has one receiver and switches quickly between them, so it can miss the start of a call, or a whole call on one side while it plays the other."),
		("Why does SK2 say that dual watch is off?", "A short press of SK2 only swaps sides. Hold SK2 to turn dual watch on first."),
		("Why did typing a frequency open Find?", "The side in the top card is a channel, not a VFO. Press # then 2 for side A or 3 for side B, choose the Zone row, then VFO."),
		("Can one side be a channel and the other a VFO?", "Yes. Each side can be a channel from any zone or a VFO, in any mix."),
		("Can I watch a trunked channel?", "No. Trunked channels follow their own system, so dual watch leaves them out. Going to one turns dual watch off."),
		("Does it remember my two sides?", "Yes. Dual watch comes back with the same two when you turn it on again. If it was on when you switched the radio off, it starts again at power-on.")],
	body=f"""<p class="lead">Dual watch keeps an ear on two places, called side A and side B, by switching quickly between them. Each side can be a channel or a VFO. When both sides are VFOs, that is dual VFO: two frequencies you typed in yourself.</p>
<div class="tldr"><p><strong>Short version:</strong> hold <kbd>SK2</kbd> to turn dual watch on or off. Press <kbd>SK2</kbd> to swap sides. <kbd>PTT</kbd> always talks on the side in the <strong>top card</strong>.</p></div>
<p>These steps use the keys as they come and the WaveX display style. If you gave <kbd>SK2</kbd> another job, press <kbd>*</kbd> <kbd>7</kbd> to turn dual watch on or off.</p>
<h2 id="screen">Reading the screen</h2>
{shots(("dw-on", "Talking on A, with side B below"), ("dw-b", "After pressing SK2: talking on B, with side A below"), rel="cp38")}
<ul>
<li><strong>Top card:</strong> the selected side. <kbd>PTT</kbd>, <kbd>Up</kbd>, <kbd>Down</kbd>, the channel knob and quick settings all act on it.</li>
<li><strong>Middle card:</strong> the other side, marked <strong>SIDE A</strong> or <strong>SIDE B</strong>.</li>
<li><strong>DW</strong> means dual watch is on. The red <strong>SCAN</strong> tag beside it is normal: the radio is switching between the two sides.</li>
</ul>
<p>If you see only one side, turn off <strong>Settings › Display › Hide second pane</strong>.</p>
<h2 id="dual-watch">Dual watch: two channels</h2>
<ol class="steps-big">
<li>Go to the first channel you want. This is side A.</li>
<li>Hold <kbd>SK2</kbd>, or press <kbd>*</kbd> <kbd>7</kbd>. Side B appears in the middle card. The first time, it's the next channel in the zone.</li>
<li>Press <kbd>SK2</kbd> to bring side B to the top card.</li>
<li>Pick its channel with <kbd>Up</kbd>, <kbd>Down</kbd> or the channel knob. <kbd>P1</kbd> and <kbd>P2</kbd> change its zone.</li>
<li>Press <kbd>SK2</kbd> again to go back to side A.</li>
</ol>
<h2 id="dual-vfo">Dual VFO: two frequencies you type in</h2>
<p>This example puts 146.520 MHz on side A and 446.000 MHz on side B.</p>
<h3 id="vfo-a">Set side A</h3>
<ol class="steps-big">
<li>With dual watch off, press <kbd>OK</kbd> <kbd>4</kbd>, move <kbd>Up</kbd> to <strong>VFO</strong> and press <kbd>OK</kbd>.</li>
<li>Type <kbd>1</kbd> <kbd>4</kbd> <kbd>6</kbd> <kbd>5</kbd> <kbd>2</kbd> and press <kbd>OK</kbd>.</li>
<li>Hold <kbd>SK2</kbd> to turn dual watch on.</li>
</ol>
<h3 id="vfo-b">Set side B</h3>
<ol class="steps-big" start="4">
<li>Press <kbd>#</kbd> <kbd>3</kbd> to open <strong>Change B</strong>.</li>
<li>Move <kbd>Up</kbd> to the <strong>Zone</strong> row at the top and press <kbd>OK</kbd>.</li>
<li>Move <kbd>Up</kbd> to <strong>VFO</strong> and press <kbd>OK</kbd>. Both sides are now VFOs.</li>
<li>Press <kbd>SK2</kbd> to bring side B to the top card.</li>
<li>Type <kbd>4</kbd> <kbd>4</kbd> <kbd>6</kbd> <kbd>0</kbd> <kbd>0</kbd> <kbd>0</kbd> and press <kbd>OK</kbd>.</li>
</ol>
{shots(("dv-a", "Step 2: side A on 146.520"), ("dv-actions", "Step 4: press 3 for Change B"), ("dv-pick", "Step 6: choose VFO"), ("dv-type", "Step 8: typing side B's frequency"), ("dv-done", "Done: B selected, A below"), rel="cp38")}
<p>You only do this once: the radio remembers both frequencies. To change one later, press <kbd>SK2</kbd> until it's in the top card, then type the new frequency and press <kbd>OK</kbd>.</p>
<h3 id="vfo-settings">Tone, offset and mode for each VFO</h3>
<p>Each VFO has its own settings. Bring the side to the top card, press <kbd>*</kbd>, then:</p>
<table><thead><tr><th>Setting</th><th>FM VFO</th><th>DMR VFO</th></tr></thead><tbody>
<tr><td>Mode</td><td><kbd>4</kbd></td><td><kbd>4</kbd></td></tr>
<tr><td>Transmit frequency or repeater offset</td><td><kbd>5</kbd></td><td><kbd>6</kbd></td></tr>
<tr><td>CTCSS or DCS tone</td><td><kbd>3</kbd></td><td>Not used</td></tr>
<tr><td>Timeslot</td><td>Not used</td><td><kbd>2</kbd></td></tr>
<tr><td>Color code</td><td>Not used</td><td><kbd>3</kbd></td></tr>
</tbody></table>
<h2 id="talk">Answering a call on the other side</h2>
<p>Hearing a call doesn't move <kbd>PTT</kbd>. Press <kbd>SK2</kbd> to swap sides, then talk. Two settings under <strong>Settings › Talk &amp; listen</strong> change how this works:</p>
<ul>
<li><strong>Dual watch talk back:</strong> when a call ends on the other side, <kbd>PTT</kbd> answers there for 10 seconds, then goes back. It's off to begin with, so you never transmit on the other side by surprise.</li>
<li><strong>Dual watch delay:</strong> how long the radio waits for a reply before it goes on switching sides, from 0.5 to 5 seconds. It starts at 1 second.</li>
</ul>
<h2 id="stop">Turning it off</h2>
<p>Hold <kbd>SK2</kbd>, or press <kbd>Back</kbd> twice on Home. The radio stays on the side in the top card. Starting a scan turns dual watch off too.</p>
<h2 id="keys">All the keys</h2>
<table><thead><tr><th>Key</th><th>What it does in dual watch</th></tr></thead><tbody>
<tr><td>Hold <kbd>SK2</kbd>, or <kbd>*</kbd> <kbd>7</kbd></td><td>Dual watch on or off</td></tr>
<tr><td><kbd>SK2</kbd></td><td>Swap sides</td></tr>
<tr><td><kbd>PTT</kbd></td><td>Talk on the side in the top card</td></tr>
<tr><td><kbd>Up</kbd> <kbd>Down</kbd> or the knob</td><td>Change the top card's channel, or step its VFO frequency</td></tr>
<tr><td><kbd>P1</kbd> <kbd>P2</kbd></td><td>Change the top card's zone. On a VFO, this puts a channel back on that side</td></tr>
<tr><td><kbd>#</kbd> <kbd>2</kbd></td><td>Change A: a channel from any zone, or a VFO</td></tr>
<tr><td><kbd>#</kbd> <kbd>3</kbd></td><td>Change B: a channel from any zone, or a VFO</td></tr>
<tr><td><kbd>Back</kbd> twice</td><td>Dual watch off</td></tr>
</tbody></table>
<div class="notice"><p>Before you press <kbd>PTT</kbd>, look at the top card. Transmit only where you are licensed and authorized.</p></div>
"""))


# ---------------------------------------------------------------- What cp38 adds, and how to use it
PAGES.insert([p["slug"] for p in PAGES].index("guides/dm-32uv-dual-watch-dual-vfo"), dict(slug="guides/dm-32uv-cp38-new-features", nav="New in cp38: how to use it", crumb="New in cp38",
	title="N2UGS Firmware cp38 for the Baofeng DM-32UV: How to Use What's New",
	h1="New in cp38: how to use it",
	desc="How to use the new features of N2UGS Firmware cp38 on a Baofeng DM-32UV: TETRA, dPMR and AUTO receive, faster scanning, P25 keys, CTCSS tail, Talkaround and RadioReference import.",
	image="radio-screens", read="6 min", proficiency="Beginner", published="2027-01-01", modified="2027-01-01", updated="January 1, 2027",
	related=["guides/dm-32uv-dual-watch-dual-vfo", "guides/dm-32uv-p25-dmr-trunking", "guides/program-dm-32uv-cps"],
	faq=[("Do I lose my channels when I update to cp38?", "No. Update in the flasher keeps your channels. Save a copy of your codeplug first anyway."),
		("Can the DM-32UV transmit TETRA or dPMR?", "No. TETRA, dPMR, AUTO, Capacity Plus and Hytera XPT are receive only in N2UGS Firmware."),
		("Why does TETRA show calls but stay silent?", "Either the call is encrypted, or the speech tables are missing. ETSI publishes the tables, so the firmware can't include them. Add them in the flasher under TETRA voice, and again after each firmware update."),
		("Why does my scan still stop slowly on every channel?", "Scan lists made in older versions of the CPS carry a 250 ms wait. Open Scan Lists in the CPS, press Use the radio's speed, and write the radio.")],
	body=f"""<p class="lead">N2UGS Firmware cp38 adds new things to listen to, a much faster scan and several requests from users. This page shows where each one is and how to turn it on.</p>
<div class="tldr"><p><strong>Before you start:</strong> read the radio in the <a href="{EDITOR}">editor</a> and save your codeplug to a file. Then use <strong>Update</strong> in the <a href="{FLASH}">flasher</a>: your channels stay.</p></div>
<p>The new receive modes, P25 keys and SelCall are <strong>experimental</strong>. They were tested with simulated signals, and most haven't been checked on the air yet. Tell us on <a href="https://github.com/einsteine77/n2ugs-cps/issues">GitHub</a> or Discord what you hear.</p>
<h2 id="modes">New receive modes</h2>
<p>In the editor, open a channel and choose the <strong>Mode</strong>. All of these are receive only.</p>
<table><thead><tr><th>Mode</th><th>What it's for</th></tr></thead><tbody>
<tr><td>AUTO</td><td>Finds the digital mode on the frequency and follows it. The start of a call can be lost while it looks</td></tr>
<tr><td>dPMR</td><td>dPMR and dPMR446. Enter the full frequency, such as 446.003125</td></tr>
<tr><td>TETRA TMO</td><td>A trunked TETRA network</td></tr>
<tr><td>TETRA DMO</td><td>Direct, radio to radio</td></tr>
</tbody></table>
<h3 id="tetra-voice">TETRA voice</h3>
<p>TETRA voice needs speech tables that only ETSI publishes. In the <a href="{FLASH}">flasher</a>, under <strong>TETRA voice</strong>, download ETSI's ZIP and choose it before you install. Do this again with every new firmware version. Encrypted calls are shown but stay silent, and many networks encrypt everything.</p>
<h3 id="monitor-scan">Monitor Scan</h3>
<p>To search a band for activity, open <strong>Tools › Monitor Scan</strong> on the radio, set the band, range and step, and choose <strong>Start sweep</strong>. When it stops on a signal, you can skip it or save it as a receive-only channel.</p>
<h3 id="cap-plus">Motorola Capacity Plus and Hytera XPT</h3>
<p>Both are set up as a system in the editor: <a href="{{root}}guides/dm-32uv-p25-dmr-trunking/#capacity-plus">steps in the trunking guide</a>.</p>
<h2 id="scan">Faster scanning</h2>
<p>An empty FM channel now takes about 20 ms. Scan lists made in an older CPS carry a 250 ms wait that keeps them slow, so clear it once:</p>
<ol>
<li>Read the radio in the editor and open <strong>Scan Lists</strong>.</li>
<li>Press <strong>Use the radio's speed</strong>.</li>
<li>Write the radio.</li>
</ol>
<ul>
<li>While a zone scan searches, Home shows the <strong>zone name</strong> and <strong>SCANNING</strong>. When it stops on a signal, Home shows the channel. To change this, use <strong>Scan Lists › Every scan › Scan display</strong>.</li>
<li>Stopping the scan while it searches goes back to the channel you started on.</li>
<li>If a scan passes weak stations, set <strong>Tools › Zone scan speed</strong> to 50 ms or slower.</li>
</ul>
<h2 id="p25">P25 names and keys</h2>
<ul>
<li><strong>Caller names</strong> show by themselves when the other radio sends one. To turn them off: <strong>Settings › Talk &amp; listen › Show talker alias</strong>.</li>
<li><strong>Send your name:</strong> open a regular P25 channel in the editor and turn on <strong>Talker alias</strong>. Bulk Edit sets many channels at once. It sends the first 8 characters of your radio name.</li>
<li><strong>Keys:</strong> under <strong>Radio › Traffic keys</strong>, add the key, including <strong>P25 ARC4-40 (ADP)</strong>, then pick it under <strong>Encryption</strong> on the channel. For trunked systems, see <a href="{{root}}guides/dm-32uv-p25-dmr-trunking/#encrypted">encrypted P25 calls</a>.</li>
</ul>
<p>Encryption isn't allowed on amateur frequencies in most countries.</p>
<h2 id="fm">FM: tail and SelCall</h2>
<h3 id="tail">CTCSS tail</h3>
<p>A tail tells the other radios to close their squelch before your signal drops, so they don't hear a burst of noise. Open an FM channel that sends a CTCSS tone and set <strong>CTCSS tail</strong> to 180°, 120° or 55 Hz, whichever the repeater or the other radios expect. It's off to begin with.</p>
<p>On receive there's nothing to set: a channel with a receive tone now goes quiet as soon as the tone stops.</p>
<h3 id="selcall">Five-tone SelCall (CCIR)</h3>
<p>Call one radio or a group by a five-digit ID: <a href="{{root}}guides/dm-32uv-fire-tones-mdc1200/#selcall">SelCall steps</a>.</p>
<h2 id="talkaround">Talkaround key</h2>
<p>Talkaround transmits on the repeater's output, so you can reach a nearby radio without the repeater. In <strong>Settings › Keys</strong>, pick a key and choose <strong>Talkaround</strong>. Press that key to turn it on: Home shows <strong>TA</strong>. Press it again, or change channel, to turn it off.</p>
<h2 id="level">Even out loud and quiet talkers</h2>
<p><strong>Settings › Sound › Digital RX level</strong> works on digital voice. <strong>Auto level</strong> brings quiet talkers up and loud ones down. <strong>Auto boost</strong> only raises the quiet ones.</p>
<h2 id="home">What moved on the WaveX Home screen</h2>
{shots(("dw-on", "The new top bar and satellite count, here with dual watch on"), rel="cp38")}
<ul>
<li><strong>Top bar:</strong> signal and GPS pin on the left, time in the middle, battery percentage and battery on the right.</li>
<li><strong>Bottom card:</strong> the number of satellites in use, left of the satellite. Green means your position is known, yellow means it's searching, and red means no satellites are heard.</li>
<li>Names too long for the screen now scroll.</li>
</ul>
<h2 id="more">More guides</h2>
<ul>
<li><a href="{{root}}guides/dm-32uv-dual-watch-dual-vfo/">Dual watch and dual VFO</a>, step by step.</li>
<li><a href="{{root}}guides/program-dm-32uv-cps/#radioreference">Import from RadioReference</a>: sign in and pick a system.</li>
<li><a href="{{root}}guides/program-dm-32uv-cps/#repeaterbook">Import from RepeaterBook</a>: look up a repeater by callsign.</li>
<li><a href="{{root}}guides/program-dm-32uv-cps/#basic-privacy">Motorola Basic Privacy</a> on a DMR channel.</li>
</ul>
"""))

