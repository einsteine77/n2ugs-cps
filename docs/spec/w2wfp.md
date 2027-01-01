<!-- SPDX-License-Identifier: MIT -->

# W2WFP build

The W2WFP build is RadioFoundry with changes for a radio run the way a Kenwood KPG-D1 personality-mode fleet runs:
the tones, the PTT feel, the buttons, the scan and the home screen, all set from the Codeplug Editor. Each change is
kept apart (`W2WFP` in comments) so it can be carried onto a newer upstream.

## 1. Keys

The build's settings go in the codeplug's settings area ([codeplug-settings.md](codeplug-settings.md) 3) under keys
0x7D01-0x7D37, each with its row in that table. They were first stored at 0x8001-0x8037, in the range upstream keeps
for development; that range is never released, so the N2UGS build moved them: key 0x8000 + n is now 0x7D00 + n. The
radio moves an entry from its old number when a codeplug lands (`codeplug_kv_rekey`; where both numbers are present
the new one wins and the old entry is dropped), and the N2UGS Codeplug Editor reads both and writes only the new
numbers. Firmware without the build keeps the keys and ignores them; the editor shows them on the Radio tab.

| Key | Setting | Section |
|---|---|---|
| 0x7D01 | PTT hold delay | 2 |
| 0x7D02 | Up/Down on Home | 3 |
| 0x7D03 | Auto lock | 3 |
| 0x7D04 | Home layout (Simple mode) | 4 |
| 0x7D05 | Start screen | 5 |
| 0x7D06 | Hide talkgroup (per channel) | 4 |
| 0x7D07 | Talkgroup display | 4 |
| 0x7D08-0x7D0A | KPG systems, personalities, linked copies (the editor's) | 7 |
| 0x7D29 | Display style (Standard, Tactical, Modern) | 29 |
| 0x7D2A | Mode (Bright mode, Dark mode) | 29 |
| 0x7D2B | Clock's hours from UTC | 29 |
| 0x7D2C | Home extras (last caller, protocol line) | 29 |

## 2. PTT

**Tones by mode.** The signaling tones' DMR column ([radio-features.md](radio-features.md) 4.3) is the digital column:
P25 and NXDN take it too (upstream gave them the FM column). The editor calls it "Digital output (DMR, P25, NXDN)".

**Press tone on P25 and NXDN.** With the digital start tone set to sound on the speaker, PTT plays it and the radio keys
when it is over: the tone, then the talk path, as a Kenwood does. Left at its default, the radio keys at once, as
upstream does.

**Release tone on P25 and NXDN.** With the digital end tone set to sound on the speaker, it plays once the transmission
is off the air (the air interface's TX done), so the switch back to receive doesn't cut it.

**Hold delay** (key 0x7D01, 0-3000 ms, absent or out of range = none). PTT pressed starts the delay; nothing keys.
Let go during it and nothing is sent. Held to its end: the press tone (P25, NXDN as above; on FM and on P25 or NXDN with
the start tone at its default, the short talk permit beep), then the radio keys. DMR keys at the end of the delay and its
own talk permit tone says when to talk. A PTT that would be refused (`tx_check`) skips the delay and is refused at once.
The delay is for the user's PTT only: VOX, the emergency hot mic and the host's audio key at once.

Code: `radio_sm.c` (`press_tone`, `ptt_gate_tick`, `ptt_request`, `ptt_go`), the radio core's `ptt_gate`,
`ptt_gate_ms`, `ptt_delay_ms` and `air_end_tone`. Tests: `test_w2_ptt_gate` in `tests/host/radioCoreTest.c` (NXDN
builds).

## 3. Buttons

**Key assignment from the editor.** The radio keeps what its programmable keys do in the codeplug's quick-key slots
([open-firmware-cps.md](open-firmware-cps.md) 7.2, `core/input/keyassign.h`); the radio's Settings > Keys writes them
there. The editor's Radio tab now reads and writes them too (Buttons): a row per key, its press and its hold, from the
`keyfn_t` list. A function a slot can't take (Monitor and Tone burst have no hold, nor a home key's press; Emergency is
hold only) isn't offered. An untouched image keeps its slots byte for byte; a change writes the layout 2 marker and all
nine roles. A board names its roles in `board_t`: the side keys (`side_keys`), then the home keys (`home_keys`).

**Up/Down on Home** (key 0x7D02: 0 channel, 1 zone, 2 talk target) and **Auto lock** (0x7D03: seconds, 0 never) live in
the radio's own settings. When a codeplug lands (the key slots' reload, `ui_svc_storage.c` `w2_ui_keys`) a present key
is set over them through the menu's own setter, so the menu shows it and can still change it until the next codeplug.

Tests: `site/tests/w2wfp.test.mjs` (the slots both layouts, the function list against `keyfn_t`).

## 4. Simple mode

Key 0x7D04 (enum: 0 standard, 1 simple; absent = standard) picks Home's layout, taken when a codeplug lands with the
other UI keys (`w2_ui_keys`) and kept in RAM (`UI_SET_W2_HOME`, `ui_state_t.w2_home`). Simple Home is how a Kenwood shows
a channel: the zone's name small with the position in it (right), then the channel's name alone in the band down to the
separator, in the largest font it fits whole, in the transmit color while transmitting. No channel number, no talk
line (TG 1), no chips (RAN, NAC, rate, timeslot, color code, power). The activity area, the call screens and the status
strip are as before. The VFO and typed entry keep the standard layout. Code: `ui_screens.c` `draw_w2_home`.
The simulator's `w2home` token turns it on (`uiSimMm`, the simulator with P25 and NXDN: `make -C tests/host uiSimMm`).

**Calls in simple mode.** While a digital call is heard (DMR, P25, NXDN) the area under the separator shows who calls
(`draw_w2_call`): large, the DMR talker alias, else the caller's name (DMR: a contact or the ID database; P25 and NXDN: a
private contact with the unit's ID, looked up by the radio core once per new caller, `w2_air_name`, into
`radio_view_t.air_src_name`), else "ID n"; a name too long for one line wraps onto two at the space nearest its middle.
Then the ID when a name took the large line, the talkgroup (or "Private call"; a channel can hide the talkgroup: key
0x7D06, a bitmap of channel numbers, the channel dialog's "Hide talkgroup (simple mode)", for an NXDN fleet that uses no
talkgroups), why the call isn't played (encrypted,
another talkgroup), and the signal meter at the area's foot. DMR's call screen and the standard activity area don't show
in simple mode; DMR's own TX screen still does (its talk permit and repeater states are said there). Tests: the NXDN
receive test checks the lookup (none for an unknown unit, a contact's name for a known one).

**Transmitting in simple mode** (every mode, DMR's too: no separate TX screen): TALKING in the transmit color and the
time, WAITING while a DMR transmission waits for the channel or the repeater, where PTT goes (unless the channel hides
the talkgroup), the time left (`draw_w2_tx`).

**Talkgroup display** (key 0x7D07: 0 the number and the name, 1 the number, 2 the name; absent = both), on calls in and
out (`w2_target`). A name: DMR's from the contacts as upstream finds it; P25 and NXDN's from a group contact with the ID
(`w2_lookup`: the group called and the group PTT calls, once per new ID). No name: the number. A unit: "Private" first.

**PTT tones in the editor.** The Radio tab's "PTT press tone" and "PTT release tone" set the start and end signaling
tones plainly: Beep is the standard sound on the speaker in both columns (every mode), Off is off, Not set leaves the
radio's own; anything else set on the Signaling tones cards shows as Custom and is left alone.

## 5. Start screen

Key 0x7D05 (enum: 0 RadioFoundry's, 1 the owner's; absent = RadioFoundry's), read once at start before the splash
(`ui_svc_w2_splash`, `ui_w2_splash`). The owner's start screen is the codeplug's boot text alone: line 1 centered in the
largest font it fits, in the accent color, a rule, line 2 under it; the board and the version small at the foot. With
no boot text it falls back to RadioFoundry's. Simulator token: `w2splash`.

## 6. W2WFP CPS, the Windows program

`desktop/` wraps the site (the Codeplug Editor, the flasher and the manual) as a Windows program, the way a vendor's CPS
installs. Electron, not the system WebView: Web Serial and WebUSB, which reach the radio, are Chromium's. `main.js`
serves the built site (`site/build.py --out desktop/app`) on 127.0.0.1 and a free port only, a secure context for Web
Serial that nothing on the network reaches; a path outside the site is refused. It grants the page serial, USB and HID
devices only, and picks the device itself (`select-serial-port`, `select-usb-device`): one candidate is taken, several
are listed by name and port. Links off the program open in the browser. Menu: File (Codeplug Editor, Install Firmware,
Quit), View, Help (Manual, About).

The workflow's `desktop` job (windows-latest) builds it: `W2WFP-CPS-Setup-<version>.exe` (an installer with a desktop
shortcut) and `W2WFP-CPS-Portable-<version>.exe` (runs without installing), the artifact `w2wfp-cps-windows`. Not
code-signed: Windows SmartScreen asks once ("More info", "Run anyway").

## 7. KPG-style System/Personality and Zone/Channel (editor)

Two Codeplug Editor tabs that program the radio the way Kenwood's KPG-D1/D3 do (`site/static/js/editor/kpg.js`, the
data in `site/static/js/codeplug/kpg.js`). The radio sees none of it: it reads plain channels and zones.

- **System/Personality.** The System List (add, delete, move); a system's General: name, protocol (Analog, DMR, NXDN,
  P25 conventional), and the Time-out Timer and Squelch Level its personalities share (Per personality: each keeps its
  own); its Personality List (add, copy, delete, move, edit). A personality is a channel record of the system; Edit (or a
  double click) opens the channel dialog. A new personality takes the system's protocol (NXDN and P25 with transmit on)
  and the lowest free "Per n" name. Changing a system's protocol changes its personalities'. Channels of no system
  (before systems, or made on the radio) are listed under "(no system)" until put in one.
- **Zone/Channel.** The Zone List (add, delete, move, rename); the zone's Channel List (add, delete, move); for the entry
  selected, Personality Assignment (System, then Personality: any zone takes personalities of any system), Personality
  Information (protocol, RX and TX, spacing, color code and slot or QT/DQT, power) and Channel Information (Channel Name,
  Scan Add).
- **Linked copies.** A zone entry whose name or Scan Add differs from its personality's is a linked copy of it: a channel
  record that follows the personality (`syncKpg` before every save copies all but its number, name and scan skips) and
  goes when no zone uses it. Set the name and Scan Add back to the personality's and the entry is the personality again.
- **Storage** (settings area): 0x7D08 the systems (protocol, squelch, TOT, name), 0x7D09 each channel's system, 0x7D0A the
  links. A system's TOT and squelch go onto its personalities at each save. Undo covers the systems too.

Tests: `site/tests/w2wfp.test.mjs` (systems, membership and links through a save and a read; a copy following its
personality; a personality removed; no systems, no keys).

## 8. Trunked systems in System/Personality (editor)

A system's protocol can be **P25 Trunked** or **DMR Trunked (Tier III)**. Such a system is a front for one system of the
channel-mode layer (`channelmodes.js`, the Systems tab: identity, sites, control channels, band plan, roaming), made
with it and named as it. Nothing new runs on the radio: the firmware's P25 and DMR Tier III trunking followers do the
work (`docs/spec/p25-trunking.md`, `docs/spec/dmr-trunking.md`).

- **Trunking box**: the system identity, the control channels (P25: typed here as a list of MHz; DMR: counted, set in
  the dialog), **Listen only** (the system's transmit off: the radio never registers or keys, a scanner), and
  **Trunking Settings…**, the Systems tab's dialog for the same system.
- **Talkgroup List**: each talkgroup is a personality, a channel of the trunked kind (P25: 3, DMR: 1) whose TX contact is
  the group contact with that ID (made when the codeplug has none), or **Scan all talkgroups** (the kind's follow-all
  bit: every call on the system). A new talkgroup starts as Scan all.
- **Storage**: 0x7D08 ends with one byte per system, the number of its system on the channel-mode layer (0 none), only
  when some system is trunked; older readers stop before it. Without it a trunked system finds its system through its
  first talkgroup, then by type and name. Changing a system's protocol away from trunked, or deleting it, deletes its
  system on the channel-mode layer once no channel uses it.
- **Limits** (the firmware's, shown in the box): P25 is Phase 1, and Phase 2 (TDMA) receive only where the
  build has `CONFIG_P25_PHASE2` ([p25-trunking.md](p25-trunking.md) 10), the radio tunes only its own bands; DMR is ETSI Tier III only (not Capacity Plus, Connect Plus or XPT).

Tests: `site/tests/w2wfp.test.mjs` (a P25 trunked system, its control channel and talkgroups through a save and a read,
the link kept after its system is renamed).

## 9. One protocol per system; Group ID Scan; no Channels tab (editor)

- **Names**: personalities are called channels throughout (System/Channel tab, Channel List, Channel Assignment).
- **No Channels tab**: channels are made and edited in their systems; a problem on a channel opens its dialog.
- **A system holds its protocol's channels**: FM analog only; DMR, NXDN and P25 conventional their mode or analog
  (as KPG's); P25 and DMR trunked their kind or analog (v1.3.0: a trunked system's analog channels show their
  frequency in the talkgroup list); Mixed (v1.3.0) analog, DMR, NXDN and P25 conventional (`kpg.js` ALLOWED). Mixed is
  stored as protocol 6 at 0x7D08; an editor older than v1.3.0 reads it as FM and marks its digital channels. The channel dialog offers only those modes for a
  channel of a system. Changing a system's protocol changes the channels that no longer fit (analog stays where it
  may). Channels already in a system that don't fit are marked, with a button that moves each to the first system of
  its own protocol (made when there is none); channels of no system go the same way.
- **Group ID Scan** (DMR, NXDN, P25 conventional): an RX group list for the whole system, put on each of its digital
  channels at every save, as TOT and squelch are. A DMR channel hears only its TX contact's group without one.
  "New list from this system's talkgroups" makes a list of the groups its channels call (32 at most). Stored at
  0x7D0B, a list number per system, cut after the last set.

Tests: `site/tests/w2wfp.test.mjs` (the list onto DMR channels and not analog ones, through a save and a read; which
modes fit which protocol).

## 10. NXDN: radio ID per system, group ID display, receive diagnosis

- **NXDN Radio ID** (editor, an NXDN system's General): the unit ID its channels send. Set, it makes (or updates) a
  channel-mode NXDN system (type 4) whose own ID it is, and every NXDN channel of the system names it; the firmware
  then sends that ID unless the channel has its own (`radio_nxdn.c` params). Blank: the radio-wide NXDN unit ID. The
  link is stored as a trunked system's (8): the byte after the systems in 0x7D08.
- **Show talkgroup / group ID in simple mode** (editor, a digital system's General): sets every channel's own setting
  (`hideTg`, 0x7D06) at once; a new channel takes its system's. Firmware: simple mode never shows group 0 (what a
  radio with no group set calls, as a Kenwood in talk-around).
- **Receive diagnosis** (firmware, simple mode on an NXDN channel, no call): for 4 s after the receiver drops frames,
  a warning line says why: "Heard RAN n, RX RAN is m" (frames of another RAN), or "Skipped RTCH out use u" (a clean
  LICH of a channel type a conventional channel doesn't take: its RF channel type, direction and functional channel).
  `nxdn_rx_t` keeps the last rejected RAN and counts such LICHs (`odd_lich`); the NXDN view carries both.

## 11. NXDN without group calls

Kenwood NXDN conventional channels are often run without Group IDs (Optional Signaling None, Selcall on PTT Off): a
call goes to group 0 and the RAN alone decides who hears it.

- **Firmware**: an NXDN channel's block byte 0 bit 3 (`NXDN_CP_NO_GROUP`, [nxdn-codeplug.md](nxdn-codeplug.md)) makes
  PTT call group 0 whatever the contact or RX group list (`nxdn_conv_load`); a selective squelch then reads as the
  RAN's (the engine's rx_gid 0).
- **Editor**: the channel's NXDN fields have **No group calls**; an NXDN system's General has **Use Group IDs**, which
  sets it (and hides the group line in simple mode) on every NXDN channel of the system; a new NXDN channel follows its
  system. An NXDN system has no Group ID Scan list: NXDN receive doesn't read the list, and the firmware's PTT would
  call its first group.

## 12. NXDN through Kenwood repeaters: RTCH

Found on a Kenwood NXR-810 (NXDN conventional, repeat mode, 4800): the repeater and the radios in repeat mode send voice
frames with the LICH's RF channel type RTCH (`01`), not RDCH (`10`). Upstream took RDCH alone, so the radio heard
nothing through the repeater (the diagnosis line of 10 said "Skipped RTCH out use 2"), and sent RDCH, which the
repeater didn't repeat.

- **Receive** (`nxdn_rx.c` lich_ok): RTCH is taken as RDCH is. Of the frames taken, `rtch_mask` and `rdch_mask` keep
  which functional channels (bit n: USC n) came as which type; the session's engine starts them at 0. The screen's
  line says "Heard RTCH ... [usc]" for a few seconds after an RTCH frame.
- **Transmit**: a channel setting, **Transmit frame type** (editor) = the block's byte 0 bit 4 (`NXDN_CP_RTCH`):
  Direct (RDCH, the default and upstream's) or Repeater (RTCH), every frame (`nxdn_call_tx_t.rf_ns`, `rf_sf`). A
  repeater repeats each call in the type its sender used (on one site heard: a console's RDCH, a mobile's RTCH), so what is heard
  says nothing of what a repeater takes: the user sets it.
- **All Call**: simple mode shows NXDN group 65535 as "All Call".

Tests: `tests/host/nxdnTest.c` testRtch (an RTCH call heard whole, its masks; RCCH still not a call).

## 13. NXDN header repeated on repeater channels

Seen on the NXR-810: with RDCH the repeater reacted only when the radio let go of PTT, as if it caught the release
frame and not the start of the call. On a split channel (TX and RX frequencies differ: `cfg.split`) the header frame
now goes three times (`nxdn_call_tx_t.extra_heads` = 2) after the preamble, so a receiver that misses the first while
the transmitter's synthesizer moves to the TX frequency still gets one. Receivers take the call once (tests/host/nxdnTest.c).

## 14. NXDN 4800 through the FM path (test)

Measured on the SDR (2026-11-24): an HR_C7000 radio's NXDN 4800 signal is about 8.5 kHz wide against an NX-5300's 4.7 kHz.
The HR_C7000's 4FSK path sends 2400 symbols/s as doubled 4800 symbols/s through its DMR pulse filter, whose
response reaches about 2.9 kHz from the carrier where NXDN's reaches 1.4 kHz. A deviation change can't fix that, and
the modulator takes four levels only, so shaping in the symbol stream can't either.

The FM path (the APRS route: 8 kHz PCM through the prompt FIFO to the FM modulator, `hrc_afsk.c`) takes any waveform:

- `core/nxdn/nxdn_fm.c`: the call (`nxdn_call_tx`: header, superframes, release, the same LICH, RAN and frame types)
  as PCM, each symbol shaped with root raised cosine 0.2 at 2400 symbols/s: ten polyphase rows of eight taps, as 8 kHz
  is 10/3 samples a symbol. 25 ms of carrier first; after the release, the filter's tail.
- `hal_afsk_t.tx_gen_start` (`hrc_afsk.c`): a generator's samples instead of tones; `flat` clears FM_BANDWIDTH's
  band-pass and pre-emphasis bits for it.
- The radio core (`w2_fm_ptt`): with key 0x7D0C bit 0 set, PTT on a stored NXDN channel at 4800 leaves the digital
  mode, keys FM at 12.5 kHz on the channel's TX frequency and sends the call; PTT let go ends it with the release frame,
  then the channel is tuned again. Bit 1 inverts the waveform (the modulator's sense is not known yet), bit 2 sets
  `flat`. Key 0x7D0D is the PCM of an outer symbol (default 200).
- **Voice is silence for now**: the microphone is muted on this path, so a receiver shows the caller's ID with no
  audio. Step 1 is the waveform: width and shape on the SDR against a Kenwood, then a Kenwood showing the ID. Voice
  (the vocoder's frames from the microphone while the FM path sends) is step 2.

Tests: `tests/host/nxdnTest.c` testFmPath (the PCM read at symbol centres gives the call's symbols; its peak).

Retired in update 19: the FM path gave a narrow signal but its voice never decoded on a Kenwood (the FD6818 voice path
strips the low frequencies the 4FSK symbols need). The Radio tab no longer shows it, and the editor deletes keys 0x7D0C
and 0x7D0D on its next write. The firmware ignores 0x7D0C as well, so a radio that still holds the key from the test
transmits NXDN through the modem path without a codeplug write. The firmware code stays for a
later look.

## 15. Analog bandwidth, PTT when locked, night mode (update 19)

- **Analog Bandwidth** (System/Channel tab, General): Per channel, Narrow (12.5 kHz) or Wide (25 kHz), the Kenwood
  terms. Set, it goes onto every analog channel of the system at once and on each save (`syncKpg`), so a ham system can
  run Wide and a Part 90 one Narrow. Kept in key 0x7D0E (editor only). The channel form calls the choices Narrow and Wide.
- **PTT when locked** (Radio tab, Buttons): key 0x7D0F, 0 PTT is locked with the keys, 1 it still talks. Taken when a
  codeplug is written, as the radio's own Settings > Key lock > PTT when locked (`UI_SET_PTT_LOCKED`).
- **Night mode**: a key function, Night mode (`KEYFN_NIGHT` 20, `ACT_NIGHT`), on a press or a hold; it is last in the
  radio's own key menus. It toggles the screen between its colors and every color as its brightness in one hue, red or
  green (key 0x7D10), with the backlight at its own level (key 0x7D11, percent, 20 when absent). It works with the keys
  locked. RAM only: off at power up. On a 16-color panel the palette is tinted as it is sent
  (`gfx_night`), so drawing and screen captures keep the true colors; a 1 bpp or 16 bpp panel only dims. The editor
  puts Night mode on SK2's hold when a color is picked and SK2's hold is Default or Nothing.

## 16. W2WFP RadioWorks logo

- The start screen (`W2WFP_LOGO`, set in a board's `config.mk`): the mark (the tower in the navy and gold disc, 140 px,
  `core/ui/w2wfp_logo.h`, 1.6 KB of flash run-length coded in navy, gold and white), "W2WFP" and "RadioWorks" in the
  radio's fonts, the owner's boot lines small under them, and the board, version and "RadioFoundry" along the foot.
  Key 0x7D05: 0 (or absent) this screen, 1 the boot text large, 2 RadioFoundry's. `tools/w2wfp/logo_c.py` makes the
  header from `tools/w2wfp/w2wfp-mark.svg`.
- The editor and the Windows program: the mark as the site icon (icon.svg, icon-32.png, apple-touch-icon.png), the
  window and installer icon (desktop/icon.png, desktop/icon.ico; 16-32 px drop the outer waves), "W2WFP
  RadioWorks" in the header, and the Reverse-on-Navy lockup over the program's pages.

## 17. Import from RadioReference (editor)

The **EZ Importer…** (v1.3.0; it was Import RadioReference… and Import talkgroups…) on the System/Channel, Zone/Channel,
Talkgroups and Contacts tabs (codeplug/rr.js, editor/rrpart.js), and Open File for
a CSV with RadioReference's Alpha Tag column. It reads:

- a table copied from a RadioReference page and pasted: tab-separated lines; a line of one cell is a heading, and the
  last heading before a table names its section ("Amateur Radio", "2m Ham": "2m Ham")
- a CSV: the database's download ("Frequency Output", "Frequency Input", "Agency/Category", "PL Tone"…), a section per
  category, or any spreadsheet with the page's column names

Frequency tables become channels: Input is the transmit frequency (none: simplex); Tone is what the channel receives
with and Tone In what it sends (none: Tone). Tones: "114.8 PL", "023 DPL", "CSQ" (none), "NAC 293" (P25), "CC 1" (DMR),
"RAN 5" (NXDN). A DMR cell can hold the color code, talkgroup and slot in one ("CC 1|TG 100|SL 1", `*` = any, in any
order, also broken over lines by the copy): the color code and slot go to the channel, the talkgroup becomes its contact
(the group contact of that ID, made when there is none); any leaves the channel's default. Modes: FM Wide, FMN Narrow, DMR, P25 (conventional), NXDN/NXDN48 (4800) and NXDN96; AM, P25 Phase II and
the rest are skipped and counted. Deprecated rows are skipped unless asked. A channel transmits only when
RadioReference tags it Ham (or Amateur), both its frequencies are in an amateur band and neither is in 420-430 MHz
(land mobile near the Canadian border, Line A), and the dialog allows that; the rest come in receive only (update 20:
the frequency alone no longer counts). One import is one KPG
system (v1.3.0; before, a system per protocol split a county's table): the table's digital protocol (FM when it has
none), or Mixed when it has more than one. It is named for the zone name given ("Erie County"; the default
"RadioReference": "RR <protocol>"); a conventional system of that name takes the channels, made Mixed when they don't
all fit it. Each section goes into a zone of its name
(split at 80). Talkgroup tables (DEC, Alpha Tag, Mode) become group contacts and, when a trunked system is picked,
receive-only talkgroup channels of it, a zone per section (split at 80). Nothing is replaced; the import is one undoable
change.

A copy of a page breaks a talkgroup row where a badge sits in a cell: the DEC on a line of its own and "ONLINE" (a live
feed) starting the next, or the mode ("D ") ending a line and "ENC" starting the next. The import joins them, drops
ONLINE and keeps ENC in the mode. A heading followed by the page's "Copy" button names its table, even when a note line
comes between them and the header row. The page's newer layout (2026-11) copies no header row for talkgroup tables: each is
its heading with the Copy button on the same line ("Law Enforcement Copy"), then bare rows of DEC, HEX, Mode, Alpha
Tag, Description and Tag. A row of that shape (a number, a hex number, a mode letter) where no table is open starts
one under the last heading; "Online" under a DEC is joined as ONLINE was. That layout writes encryption as "Enc"
(encrypted) and "enc" (partly encrypted). Talkgroup modes: D digital, T TDMA (Phase II), A analog; E or an ENC badge is
encrypted, e or an enc badge partly encrypted. Encrypted talkgroups can be skipped (Skip encrypted talkgroups, on by
default); the rest are counted.

### 17.1 A P25 trunked system page

A RadioReference trunked system page copied whole (Ctrl+A, Ctrl+C) and pasted makes that trunked system
(`parseRrSystem`, `previewRrSystem`, `importRrSystem` in rr.js). A paste is a system page when it has an info block with
a System Type, or when it has the sites alone (a table with RFSS, Site and Freqs columns, or a site's card with
frequencies: P25's own, so the type is known); anything else is read as tables, as above. Sites alone don't name the
system or give its IDs: WACN and System ID are any, and the name is the dialog's zone name. A system of that name gets
the sites and keeps its IDs; with no name typed a new system is made ("RR P25", "RR P25 2"). The menus, buttons, notes and footers around the blocks are
ignored.

| Block | What a copy gives | What it makes |
|---|---|---|
| Info | "Label:⇥value" lines, or the value on the next line: System Name, System Type, System Voice, System ID ("Sysid: 4F1 WACN: BEE00"), or Sysid, WACN, NAC on lines of their own | A KPG system of protocol `p25t` and the trunked system (type 3) behind it, named from System Name (before a colon, without a trailing "System", cut at a word to 16 characters). `fields.wacn`, `fields.sysid`; `fields.ccNac` is the sites' NAC when they agree, the page's when no site has one, else any |
| Sites | A table (RFSS, Site, NAC, Name, County, Frequencies; "1 (1)", "002 (2)") or one site's card ("RFSS 1 · 1", "SITE 001 · 1", "NAC 4F1"); each frequency on a line of its own, a control channel's followed by a "CTRL" line; an older copy marks one with a `c` ("851.0125c") and puts the frequencies in the row's cells | Per site with frequencies, a `sites` entry (cls 1: rfss, site; numbers past 254 unknown) and its control channels as `control` entries (cls 0, `control: true`, rxHz) in that site's group (0, 1, …) |
| Talkgroups | Tables under category headings | Group contacts and receive-only talkgroup channels (kind 3) of the system, a zone per category (split at 80) |

**Control channels.** When any frequency of a site is marked (CTRL or `c`), only the marked ones are its control channels.
When none is, every frequency of the site is: the radio hunts through them, slower to lock but working. The preview says
how many sites that is.

**The same system again** (same WACN and System ID; without them, the same name) is updated, not doubled: its identity,
sites and control channels are replaced (band plan and other entries kept), talkgroups already there are skipped, and new
talkgroup channels join the zone of their category's name while it has room.

**Listen only.** The trunked system is made listen only (its type's default) and every talkgroup channel receive only. An
update leaves the system's transmit setting as it was.

**Limits.** The sites and control channels go into the radio's mode entries (256, shared by all systems) and, with the
talkgroup channels, into the settings area (4 KB): a site takes about 28 bytes, a control channel 18, a talkgroup channel
11. Sites get at most half of the free area when the talkgroups need the rest. If the result still doesn't fit (a save is
tried), the last talkgroups are left out, and their new contacts with them, then the last sites. Channels (1024),
contacts (1024) and zones (68) stop at their limits. Everything left out is counted in the result; the import never fails
for size. The preview warns before the import when a system won't fit whole.

**Phase II.** When the System Type says Phase II or a talkgroup's mode is T, the preview warns; those talkgroups are
imported and counted. The warning dates from before the radio could hear them: a build with `CONFIG_P25_PHASE2` receives
Phase II group calls ([p25-trunking.md](p25-trunking.md) 10).

**Not supported.** DMR trunking (Tier III, Capacity Max, Connect Plus,
Capacity Plus) is recognized and refused ("not supported yet"), as is any other non-P25 system (Motorola Type II, EDACS,
LTR): the System Type decides, so a Type II system with P25 voice is refused too.

**Preview.** Before Import the dialog shows the system's name and type, WACN, System ID and NAC, the sites and control
channels, the talkgroups and categories, and the Phase II, encrypted, partly encrypted and unmarked-site counts.

### 17.2 Spreadsheets, and the DMR ID Database in Contacts (v1.3.0)

The EZ Importer takes the user's own spreadsheet too, saved as CSV or copied from Excel (tab-separated), when its header
row has the editor's own column names (`csv.js`: a channels table needs Name and an RX frequency, a contacts table Name
and ID). It is tried before a RadioReference table: a sheet's Name and Talkgroup columns would otherwise read as a
talkgroup table. Unlike Open File's CSV, which replaces the whole table, the rows are added (`rr.js` `importSheet`).

- **Channels.** Every column the channel CSV knows (Mode FM or DMR, frequencies, power, bandwidth, tones, color code,
  timeslot, TX Contact...). Also: **Talkgroup** (a number; also TG, TG ID, DEC), a group contact found by ID or made
  (named from TX Contact, else "TG n"); a TX Contact named "TG n" makes that group too; **Zone**, a zone per value
  (with "A zone for each heading"; else one zone of the dialog's name). **RX Only** decides transmit; a sheet without
  that column comes in receive only, as a RadioReference table does. The channels go into one system, as 17 says.
- **Contacts.** Name, ID, Call Type, Timeslot. A contact with the same ID and type already in the codeplug is skipped.

Cells that don't read are left at their defaults and counted. The **DMR ID Database** (RadioID.net) is no longer a tab:
it sits folded under the Contacts tab's contacts, opened by anything that used to show its tab.

Tests: `site/tests/w2wfp.test.mjs` (a channel sheet with talkgroups, zones and RX Only added beside a channel already
there; one without RX Only; a contact sheet with a duplicate; RadioReference columns are not a sheet).

## 18. Scan lists

Scanning a Kenwood user recognizes, on top of the zone scan ([radio-features.md](radio-features.md) 2): a named list of
channels drawn from any zone, with priority channels, a revert channel for PTT and timing of its own. A radio whose
codeplug names no list scans exactly as it did before.

### 18.1 A scan list, and which list a zone scans

- A **scan list** is a named set of up to 80 channels from any zone and any protocol. A zone scans its own channels
  (the zone scan) or, when the codeplug gives it a list, that list's entries in order.
- **Priority 1**, and optionally **priority 2**, is each None, a channel (of the list or of any zone), or Selected: the
  channel the radio was on when the scan started. A priority channel outside the list still works on the radio (it is
  tuned by number), but the editor reports it as an error: a list that lost the channel its priority names is a
  mistake to fix, not one to write. KPG files do it, so an import shows it as a Problem rather than dropping it.
- The **revert channel** is where PTT transmits during a scan: Selected (the channel the scan started on), Last called
  (the channel of the last call the scan stopped on), Last used, Priority (priority 1), or Selected + Talkback (the
  stop the scan stopped on when it stopped there for a call, the start channel otherwise).
- **Timing**: dwell, dropout delay, look-back and look-back while holding, in ms. 0 dwell and dropout mean the
  radio's own setting (`zone_scan_dwell_ms`, `scan_delay_ms`). 0 look-back means 2000 ms when the list names a priority
  channel (a codeplug that names one means it to be looked at), and no check at all without one. 0 look-back while
  holding means the priority channels are not checked while the scan holds a signal (18.4).
- Each channel's Scan Add (its zone skip flag) holds in a list as in a zone, and a channel that is gone from the
  codeplug is skipped.

### 18.2 The codeplug

Two settings-area keys ([codeplug-settings.md](codeplug-settings.md) 3):

- **0x7D12 + n**, n = 0..15: scan list n + 1, a byte string: a 17-byte header, the name (UTF-8, at most 16 bytes, its
  stored length in the header), then the channels, u16 each.
- **0x7D22**: byte i was zone i's scan list + 1 (W2WFP). N2UGS: no longer read; the editor removes it on its next
  write. Which list a scan uses follows the channel (18.3).

| Offset | Bytes | Field |
|---|---|---|
| 0 | 1 | entries |
| 1 | 1 | priority 1 kind: 0 none, 1 a channel, 2 selected |
| 2 | 2 | priority 1 channel |
| 4 | 1 | priority 2 kind |
| 5 | 2 | priority 2 channel |
| 7 | 1 | revert channel: 0 selected, 1 last called, 2 last used, 3 priority, 4 selected + talkback |
| 8 | 2 | dwell ms, 0 = the radio's |
| 10 | 2 | dropout ms, 0 = the radio's |
| 12 | 2 | look-back ms, 0 = 2000 while a priority channel is named |
| 14 | 2 | look-back while holding ms, 0 = never while holding |
| 16 | 1 | the name's stored length |
| 17 | n | the name |
| 17 + n | 2 × entries | the channels |

The editor writes the list keys (`site/static/js/codeplug/scanlists.js`); a list it removes takes its entry with it. The radio reads a list when a scan starts and its
entries a chunk of 16 at a time (`codeplug_kv_get_at`), so a list is never held whole (18.6).

### 18.3 A scan of a list

N2UGS: which list. A zone scan uses the first list, by number, whose entries hold the channel the radio is on
(`radio_sm_scan_list_of`); a channel in no list, the VFO and the zone-only choice below scan the zone. No zone names a
list.

A list's entries take the place of zone positions: the sweep, the start's position and the nuisance bitmap are indices
into the list, and the core maps an entry to its channel's number, tuning it in whichever zone holds it. So a stop in
another zone, CANCEL and a nuisance skip work as they do inside a zone.

- The sweep goes on from the channel's place in the list. A list with
  one entry is nothing to scan, as a zone of one channel is.
- The radio's own priority revisit (`scan_priority`) is off for a list scan: the list's own priority channels replace
  it (18.4).
- The list's dwell and dropout hold over the radio's own settings; its hold time, resume mode and beep stay the
  radio's, so a codeplug still scans the way its owner set the radio up.
- FM, DMR, P25 conventional and NXDN channels mix in one list as they do in a zone ([radio-features.md](radio-features.md)
  2); parked and P25 trunked channels stay out.
- An entry that no zone holds can't be tuned (the radio tunes a channel by its zone position): the sweep passes it over
  for the rest of the scan (`scan_drop_pos`), without counting it as a nuisance skip. Until 2026-11-29 the first sweep
  that reached it ended the scan at once, so a list scan seemed not to start. The Codeplug Editor warns of such an
  entry (`scan_no_zone`).

### 18.4 The look-back check

The radio leaves its stop every look-back interval, in turn for priority 1 and priority 2, and listens on the priority
channel briefly. Two intervals, as a Kenwood has: **look-back A** while the scan searches, and **look-back B** while it
holds a signal - a call being listened to is not cut every A to check a quiet priority channel, and B 0 means the
priority channels are left alone until the call ends. A list that names a priority channel and no A gets 2000 ms.

A check is not a stop: it listens about 100 ms for a carrier, with no probe, so a quiet priority channel costs the scan
little. A carrier there takes the usual path (the probe, then a hold if it is a signal of the channel's own kind). When
nothing is heard the scan goes back to the stop it came from, the sweep where it was, so a check never costs the scan
its place. A paused scan (the monitor) is not moved.

### 18.5 The revert channel

PTT during a scan ends the scan and transmits on the revert channel: the radio goes there first when it isn't the stop
it is on. Selected + Talkback answers on the stop when the scan stopped there for a call, and is Selected while the
scan is still searching. Last used is the same as Last called here: the two differ only where a scan remembers a
channel it was put on without a call, which this engine has no use for, and the byte it would cost is not spent.

### 18.6 The screen, and what it costs

- The status strip shows the list's name where it shows SCAN, and a **P** on a priority channel and on a look-back
  check. A name with no room for it on the strip falls back to SCAN.
- The view carries `scan_list` (the list in use, 0 for none) and `scan_pri`; the debug link and the scan screens read
  them as they read the rest. The list's **name** is not in the view: the strip asks `ui_svc_scan_list_name` for it,
  which reads it from the codeplug once per list (`ui_svc_radio.c`), and a draw with no scan clears what it read.
- RAM, static: **104 bytes**. `radio_sm_t` grows 80: the engine's list state (`scan_t` 36) and the entry chunk read a
  chunk at a time with its index (36, plus 8 of padding). Each of the six copies of `radio_view_t` - the radio core's
  `view`, `shared_view`, the UI's, `ui_svc_view`, `hostlink_view` and dual watch's mixed one - grows 4 bytes for
  `scan_list` and `scan_pri`, 24 together. Measured as the difference of `sizeof` against the branch's base, one
  compiler and flags; the view's name would have cost 20 bytes in each copy, which is why it is not there. Flash is not
  tight.

Tests: `tests/host/radioFeaturesTest.c` (`test_scan_list`: a zone's list, its priority channel's look-back (the short
check, the 2000 ms default, Look-back B while holding), the revert channels, and a list drawn from two zones),
`tests/host/uiFlowTest.c` (the strip's name and P), and `site/tests/w2wfp.test.mjs` (the editor's round trip and its
Problems).

## 19. Scan, update 20

- **Resume after transmit.** PTT during a zone scan (a list's or the zone's own) pauses it rather than ending it: the
  radio transmits on the revert channel (18.5) or the stop, and the scan starts again by itself once neither PTT nor
  a signal has been heard for the resume time. A reply inside it starts the wait over. Moving the radio (a channel
  or zone step, the VFO, dual watch) or any scan request ends the wait; Back and the scan key end it too, since the UI
  shows the paused scan as scanning (`radio_view_t.scan_resume`). Key 0x7D23, seconds, 0-60: 0 PTT ends the scan as
  before, absent 5.
- **Scan screen.** Key 0x7D24: 0 static, 1 (or absent, `UI_SCAN_SHOW_DEFAULT`) the zone and SCANNING, 2 each channel.
  1 was each channel up to cp37, so a codeplug that stored it gets the new screen. 1: while a zone scan searches (`ui_scan_searching`), Home shows the zone's name and SCANNING in the channel's place,
  and leaves out all that changes with a stop (number, position, mode, power, talk line, chips, frequency). WaveX's
  main card is SCANNING at twice the medium font over a pixel wave (`wx_scanning`): it says that the scan runs, not
  what is heard, moves a step every 100 ms by the clock, and paces the redraws, a new stop alone draws nothing. Its
  status card keeps the latest caller heard, which each stop would clear (`wx_keep_last`). A stop
  holding a call shows its channel. A fast scan makes up to 50 stops a second and the screen redraws at most 20
  times, so with 2 (Home names the channel the scan is on) the names seem to skip channels. Absent was static up to
  cp37, and read as a scan that never moved. Static: while a zone scan searches
  (listen or probe), Home shows the channel the scan started from (its name, zone, frequencies and mode, kept by the
  UI while the radio isn't scanning, `ui_app_scan_view`), with the strip's scan chip; a stop holding a call shows as it
  is. The radio core's view is never changed: the UI's copy is.
- **List or zone, on the radio.** The key function "Scan: list / zone" (`KEYFN_SCAN_MODE` 21, `ACT_SCAN_MODE`) picks
  what the next scan covers: the channel's list (the default) or the zone. RAM only. A scan running starts
  again with the new choice. It reaches the core as `radio_req_scan_w2(cmd, zone_only)` (RREQ_SCAN's arg2).
- **The pop-up names it.** "Scanning <list>" or "Scanning <zone>" (the channel's list through
  `ui_svc_scan_list_for`), "Scanning this zone" only for a zone without a name.
- **Lighter traffic.** An FM stop without a tone that hears a carrier the squelch hasn't opened on yet probes it for
  250 ms (`RADIO_SCAN_FM_CARRIER_MS`) instead of moving on at once: a weak or just-keyed signal gets the time to open
  the squelch. A new scan list has no dwell of its own in the editor, so it scans at the radio's speed; up to cp37 it
  was given 250 ms, and the editor offers to clear that.
- **Editor:** the Scan tab's "Every scan" box (resume, display); the Scan tab says which list scans (the first holding the
  channel); undo covers scan lists.

## 20. Contact modes

One contact list serves DMR, NXDN and P25, and an ID means a different station in each. A contact may be marked with
its mode: key 0x7D25, two bits a contact (four a byte, low bits first; contact n at bits 2(n-1)): 0 any, 1 DMR,
2 NXDN, 3 P25; cut after the last byte that isn't 0, absent when every contact is any (`codeplug/contactmodes.js`).

- **The radio** names a P25 or NXDN call's caller, group and talk target (w2wfp.md 4's names), and a DMR call's caller,
  from a contact of the call's mode with that ID and call type, else from one marked any (`w2_contact_find`). With no
  key at all it searches as before.
- **The editor:** the Contacts tab's Mode column (Any, DMR, NXDN, P25); the table's filter finds a mode's contacts. An
  NXDN unit is 1-65519 and a group 1-65535, a P25 group 1-65535; the Problems tab says when an ID is out of its mode's
  range. A RadioReference trunked system's talkgroups (17.1) come in as P25 contacts, and an existing group contact is
  reused only when it is the same mode or any.

## 21. Editor tabs, update 20

System/Channel is **Mode/Channel**, Zone/Channel is **Zone**. The raw Zones and Systems tables, which Zone and
Mode/Channel edit as well, show only with "Show advanced tabs" (beside the tabs, remembered in the browser); a tab
in use stays until it is left.

## 22. NXDN through Kenwood repeaters, update 20

- **RTCH direction bit.** A radio on the Repeater (RTCH) frame type now sends LICH direction bit 1, the value this
  firmware's constants call outbound. A Kenwood NXR-810's own output read here as direction 0 ("RTCH in" on the
  diagnosis line), and it ignored the radio's RTCH sent with 0, as it would another repeater's output. Tested on the
  repeater (2026-11-27): no difference, the NXR still ignores RTCH from the radio. Direct (RDCH) is the setting for
  the NXR-810, and with it the ID passes both ways. The "no ID through the repeater" seen before was the test set-up:
  with the two radios side by side, the one transmitting on the input desensed the other's receiver on the output, so
  neither heard the repeater repeat the other. Radios a room apart see each other's IDs.
- **Fast late entry.** Through a repeater the radio often misses the header and joins late. It used to hold the voice
  until a whole superframe's SACCH had brought the VCALL (320-640 ms, and longer after a SACCH error). Where every call
  of the RAN is played (no group squelch: Use Group IDs off), a late entry now plays its voice at once, taken as clear
  voice of the channel's rate, and the caller's ID fills in when the VCALL arrives; a VCALL that says the call is
  encrypted or scrambled without the key stops it then. A call joined at its header is unchanged. In the engine test
  at 4800 bit/s the voice starts 12 frames (240 ms) sooner.

## 23. NXDN alias transmit (Kenwood format), update 20

Kenwood NXDN radios show the caller's name from an over-the-air alias, a manufacturer's message (PROP_FORM, type
0x3F) with Kenwood's MFID 0x68: `3F 68 82 04 SN a b c d`, SN the segment (1-based) in its high nibble and the segment
count in its low one, four bytes of the alias each. The four segments join to 14 ASCII characters (NUL padded) and
their 16-bit big-endian sum. The format is as published by others who decode it; the segment count, the length and the
placement were checked against DSD-FME logs of an NX-5300 and a dispatch
console. The meaning of `82 04` is not published; it is sent as the radios send it.

- **What the radio sends** (`nxdn_call.c`): in the first superframe, the first two frames' FACCH1 carry the four
  segments (two each, both halves stolen, as a Kenwood's first superframe does), so a receiver has the name at once.
  After that the SACCH superframes alternate: the VCALL, then the next segment, so a late entry still finds a VCALL
  every second superframe (640 ms at most) and the whole alias comes round every eight. The first superframe's two
  frames carry no voice: the call is 160 ms longer for the same speech.
- **Setting**: Radio tab, **NXDN alias** (key 0x7D26, up to 14 printable ASCII characters; blank sends none). Sent with
  clear calls only: an alias in the clear would name an encrypted caller. One alias for the radio, every NXDN channel.
- **Receive**: the radio ignores aliases it hears for now (to do: show a Kenwood's alias as the caller's name).

Tests: `tests/host/nxdnTest.c` testAlias (the block and its sum, the segments, a call's frames and superframes, the
voice whole, and a call without an alias as before).

## 24. NXDN talk confirmation, update 20

A Kenwood shows that a repeater took its call by a light after PTT is let go. The NXR-810 ends each repeated call
with TX_REL frames that carry the talker's unit ID. The radio now watches for them:

- **Receive** (`nxdn_call.c`): every TX_REL heard, in or out of a call, leaves its source and a count
  (`nxdn_call_rx_t.rel_src`, `rel_count`), shown in the NXDN view (`rel_src`, `rel_seq`, with our `unit_id`).
- **Radio core** (`w2_talk_confirm`): when our NXDN transmission ends, it waits up to 3 s for a release with our unit
  ID. One is a confirmation, shown as 31 says (no tone since then); another talker's release is passed over;
  nothing after the wait counts.
- **Screen**: "Repeater confirmed" as a toast (31: with the RANs, and not in simple mode).
- **Setting**: Radio tab, **NXDN talk confirmation** (key 0x7D27): On (the default) or Off (31).
- On simplex nobody sends a release with our ID, so nothing shows: the confirmation means the repeater took the call.

Tests: `tests/host/radioCoreTest.c` test_w2_talk_confirm (ours confirmed, another talker's passed over, none after
the wait), and testAlias's release check.

## 25. NXDN 4800: the transmit queue's margin

Found while chasing a choppy NXDN signal (2026-11-27). At 4800 bit/s the HR_C7000 sends NXDN's 2400
symbols/s as 4800, each symbol twice (`AIR_FIT_RATE_DOUBLED`, [modem-hrc7000.md](modem-hrc7000.md) 10.2). The
transmitter waits for a voice frame the encoder is late with only while the queue holds more than its margin: the
provider's 60 ms lead plus one 30 ms chunk. Below that it sends a silence frame instead
([air-interface.md](air-interface.md) 7).

- **The bug**: `air_session_tx_queued` counted the queue in the modem's symbols (144 a chunk), and the engines added
  one chunk in those too, but the lead was in NXDN's (2400 a second). At 4800 bit/s the transmitter kept 60 ms queued
  ahead of the air instead of 90 ms, so a late voice frame ran it closer to an underrun (an idle slot in the middle of
  the call). 9600 bit/s and P25 are not doubled and were not affected.
- **The fix** (`core/air/air_session.c`): every session count is in the mode's symbols, halved at a doubled rate, and
  the margin is one function, `air_session_tx_lead`, that the NXDN and P25 engines both use.

What to check on the radio: after a call at 4800, the NXDN view's `nxdn.tx_filler` (silence frames sent for late
voice) and `nxdn.tx_underruns` (idle slots). Both 0 on a call that still sounds choppy: the cause is the signal, not
the queue.

Tests: `tests/host/nxdnEngineTest.c` testCall on a provider that doubles the rate as the HR_C7000 does: an encoder
stall leaves the same chunks waiting and the same silence frames as at the plain rate (before the fix: 2 chunks
against 3).

## 26. P25 trunked: talk group scan and the RX group list

A trunked radio can't leave its control channel to visit scan stops: it scans talk groups, following the grants of
any talk group in its list from the control channel (as a Harris or Kenwood trunked radio does). Upstream followed one
talk group (the channel's own) or every one.

- **RX group list** (`radio_p25.c` trunk_params): a trunked channel also follows the group contacts of its RX group
  list (up to `RADIO_P25_TRUNK_GROUPS`, 64; P25 talk groups are 16 bits), always.
- **Scan** (`radio_sm.c` tscan_start): Scan on a P25 trunked channel no longer looks for stops. The radio stays on the
  control channel and also follows the talk groups of the zone's channels (or its scan list's entries) that are
  channels of the same trunked system, skipping those marked Scan Skip. The view shows a zone scan holding the channel.
  Scan again (or Stop), another channel, the VFO or the engine stopping ends it, and the channel's own talk groups stay.
- Conventional channels in the zone or list aren't visited while scanning a trunked system: one receiver can't watch
  both.

Tests: `tests/host/radioCoreTest.c` test_p25_trunk_scan (another channel's talk group not followed, then followed while
scanning, a talk group outside the zone never, stop and channel change end it, the RX group list's followed).

## 27. P25 trunked: the reply on the same voice channel

Seen on a county P25 system: a call heard, its reply missed. After a call's terminator the follower went back
to the control channel at once, and for 1.5 s skipped the grant updates of that channel and talk group, so as not to
rejoin a call that had ended. A site that keeps the channel for the group (message trunking, hang time) carries the
reply on the same channel and announces it only with those updates: a quick reply was missed, or joined late.

- **The fix** (`p25_follow.c`): a group call's simple terminator (TDU) no longer leaves the channel. The follower waits
  there for the reply (voice again: it plays) for up to `P25_FOLLOW_REPLY_HANG_MS` (1.5 s). The site's release (TDULC)
  ends the wait at once, as do PTT and the limits as before. A unit to unit call leaves on its terminator, as before.
- The cost: while waiting, grants of other talk groups on the control channel are missed (at most 1.5 s, and only
  right after a call), as on a trunked radio's hang.

Tests: `tests/host/p25TrunkTest.c` testReplyWait; `radioCoreTest.c` test_p25_trunk (the reply heard with no new grant;
back after the wait).

## 28. Contacts of a trunked system

A trunked system's talk groups and units use their own IDs, which a conventional channel or another system can use for
something else. A contact can now belong to one trunked system:

- **Key 0x7D28**: byte n-1 is contact n's system number (1-255), 0 none.
- **Radio** (`w2_contact_find`): a contact of a trunked system names only that system's calls (on its channels); on
  them its contacts come before the others of the same ID. A conventional call never takes a trunked system's name.
- **Editor**: the Contacts tab's **Trunked system** column (Conventional or a system; bulk edit sets many), and
  the **EZ Importer…**, the RadioReference import. Talkgroups imported for a trunked system (a system page, or a
  table with a system picked) become that system's contacts, apart from a conventional contact of the same ID. With
  "Also make a receive-only channel for each talkgroup" off, they are the system's contacts only.

Tests: `site/tests/w2wfp.test.mjs` (an import ties the talkgroups, a conventional contact of the same ID left alone, the
key's round trip, contacts only); `radioCoreTest.c` (a trunked contact doesn't name a conventional call).

## 29. P25 trunked: a short look on the updates of a call just left

Seen parked on one talk group: parts of a conversation missed. A site that gives each transmission its own grant
often gives the reply the same voice channel. The radio, back on the control channel after the terminator, can miss
the reply's grant while it retunes, and then hears only its updates. Those were skipped for 1.5 s (27), so the reply
was joined late or not at all.

- **Look** (`p25_follow.c` consider): within the 1.5 s, a clear group call's update for the channel and talk group
  just left tunes the channel for `P25_FOLLOW_PROBE_MS` (400 ms) instead of being skipped. Voice there (HDU, LDU)
  keeps the radio on the call.
- **Nothing there**: no voice, a terminator, or another group's call brings it back (`LEAVE_PROBE`), and the 1.5 s
  starts again. The next look comes no sooner than `P25_FOLLOW_PROBE_GAP_MS` (300 ms) later, so the updates of a call
  that really ended cost at most about half the control channel's time while they last.
- Unchanged: an encrypted call's grants and updates, and the grants of our own call, are still skipped.

Tests: `p25TrunkTest.c` testFollowHand (an update after the terminator: a look, back on nothing, the next skipped
for the gap, a later look finds the reply).

## 30. Display styles: Tactical and Modern, Bright mode and Dark mode (update 22)

Home can look like a one-channel radio of another kind. **Standard** is Home as before, untouched. **Tactical** is a
manpack LCD style: one ink on one background, short labels, boxes and inverted blocks, the channel name large, upper
case and spaced out. **Modern** is a public-safety portable style: centered, bold, an event banner while something
happens. Each style has a full layout and a simple mode layout (section 4's rules: no frequency, protocol, NAC, RAN,
talkgroup or tone). The VFO, typed entry, APRS and hotspot keep the standard Home. `CONFIG_W2_STYLES`
([build-config.md](../build-config.md)), on in the W2WFP build.

**Bright mode and Dark mode** are the Light and Dark color themes (Settings > Display > Theme): a style brings its own
colors for each. High contrast and Night (red) keep the standard Home. Night mode (section 15) tints whatever is drawn,
so Tactical in Dark mode with green night mode is the NVG look.

| Style | Bright mode | Dark mode |
|---|---|---|
| Tactical | ink #173404 on #B4B2A9 | ink #5DCAA5 on #04342C (no white) |
| Modern | black on white; bars and battery #3B6D11 | white on black; bars and battery #97C459 |

Modern's banners: receive #EF9F27 with #412402 text (RX, the caller under it), emergency #E24B4A with white text
(EMERGENCY, the caller), transmit #2F6FD0 with white text (TX, where PTT goes; simple mode: our ID), scan #5F5E5A with
white text (SCAN and the scan list's name). Each says its word: color is never the only sign.

**Layouts.**

| | Tactical | Modern |
|---|---|---|
| Status row | PT in an inverted block, the power boxed (D for the channel's default level, else L, M or H: which part of the power range it sits in), SQ, BAT nn% (inverted when low) | a tower and four bars, the clock, the battery (filled red when low) |
| Under it | a rule; PRESET nn (the channel's place in the zone) and the protocol (full mode) | a rule; the icons that apply: scan, key lock, the power boxed (D, L, M, H), GPS fix |
| Middle | the zone, the channel large | the channel large, the zone under it |
| Info | a rule, then: idle, the channel's identity (P25 NAC and TG, NXDN RAN and GRP, DMR CC, TS and TG, FM PL/DPL or CSQ); RX, TX, EMER or SCAN in an inverted block with the caller, our ID or the list; RX the signal in four boxes, TX the power; the talkgroup under it (full mode) | the banner, only while something happens, and who under it; the talkgroup under the caller (full mode) |

Simple mode drops PRESET, the protocol and the identity line; at idle Tactical's info line is blank. The received
emergency screen draws Home in the style with its EMER line or EMERGENCY banner and keeps "OK acknowledge  Back hide" small
at the foot, since it waits for OK. The other overlays (the low battery warning, message banners, toasts other than the
style's own) are the standard ones.

**Clock.** Modern's clock is GPS time (the radio keeps no other clock: its RTC has no driver), shown only while the GPS
runs and has given a time, never 00:00. Key 0x7D2B (int, -12..14, absent 0) is the hours from UTC; daylight saving time
is not applied.

**Home extras** (key 0x7D2C, enum bits, absent 0): bit 0 Modern's last caller at idle ("LAST: Engine 4", the name or
ID of the last call heard), bit 1 Modern's protocol line in full mode ("P25  TG 101  NAC 293"), bit 2 Tactical's last
caller at idle in simple mode.

**The Bright / Dark mode key.** A key function, Bright / Dark mode (`KEYFN_BRIGHT_DARK` 22, `ACT_BRIGHT_DARK`), on a
press or a hold, last in the radio's key menus. It switches the theme between Light and Dark (from High contrast or
Night red it goes to Dark), saves it as Settings > Display > Theme does, and shows "Bright mode" or "Dark mode" as a toast
in the style's look. It works with the keys locked, as night mode does.

**Keys.** 0x7D29 style (enum, 0 Standard, 1 Tactical, 2 Modern, 3 WaveX (N2UGS); absent or out of range: WaveX on color radios, Standard otherwise) and 0x7D2A mode (enum, 0 Bright mode, 1
Dark mode; absent: the radio's theme). The style, the offset and the extras are taken whenever a codeplug lands, as
section 4's keys are. The mode is the theme the key toggles, so it is taken only when it changes from the value last
seen: the load at power up notes it, a written codeplug with another mode sets the theme, the same codeplug again
leaves the key's choice. Firmware without the build keeps the keys and ignores them.

**Editor.** The Radio tab: Display style, Mode (Bright mode, Dark mode), Clock (hours from UTC), Home extras, and the
Buttons list's Bright / Dark mode. Picking a style or a mode puts Bright / Dark mode on SK2's press when that press is
Default or Nothing and no key has it yet (Night mode stays on SK2's hold).

**What it costs.** Flash about 5.4 KB with the switch on; static RAM 8 bytes (the UI state's style and offset, the
keys' copies); off, the image is as before. A frame uses at most 12 of the panel's 16 palette entries (Modern's busiest
screen with the low battery warning over it). Code: `core/ui/ui_w2_styles.c`, `ui_w2_facts` in `ui_screens.c`, the keys
in `ui_svc_storage.c` `w2_ui_keys`.

Tests: `tests/host/uiFlowTest.c` (the W2 flows: each style's Home, its call, transmit, scan and emergency, the clock with
and without GPS time, high contrast's fallback, the key in each direction and locked), `radioCoreTest.c`
`test_w2_style_keys` (the keys, out of range, the mode taken only when it changes), `keyassignTest.c` (the function's
value), `site/tests/w2wfp.test.mjs` (the keys' round trip, the function's place). The simulator's tokens: `style:`,
`utcoff:`, `w2opt:`, `w2toast:`, `night:`, `zonename:`, `p25ch:`, `nxdnch:`, `brightdarkkey`; `uiSim --batch` draws a
list of scripts to PNGs and one contact sheet.
## 31. NXDN talk confirmation: the light, no tone

A tone when the repeater confirms is not wanted. The confirmation is now a light, as on a Kenwood:

- **LED** (`led_signals`): the green LED flashes green, dark, green, `RADIO_LED_CONF_STEP_MS` (150 ms) each, unless
  the radio transmits.
- **Screen**: outside simple mode, the toast also gives the RANs: "Repeater confirmed: TX RAN 60, RX RAN 30" (the
  channel's transmit RAN, and the RAN of the release heard). In simple mode (key 0x7D04 = 1) the LED alone: the
  radio doesn't count the confirmation (`w2_conf_led_only`), so no toast.
- **No tone**, whatever the setting. Key 0x7D27: 0 off, any other value on; 2 (the former "screen and tone") is on.
  The CPS offers On and Off and shows a stored 2 as On.

Tests: `radioCoreTest.c` test_w2_talk_confirm (the LED and no tone; simple mode, the LED only; off, no wait).

## 32. P25 trunked scan: the title says which talk group is heard

A trunked talk group scan runs on one channel and follows the talk groups of the zone's (or the scan list's) channels
of the same system (26). The screen showed that channel's name and the caller's ID only, so a call on another
channel's talk group looked like the channel the scan runs on.

- **Radio core** (`w2_dst_names`, `tscan_name`): when a call's group changes during the scan, the scan's channel with
  that talk group is found; its name goes to `radio_view_t.air_dst_chan` (empty when it is the channel the scan runs
  on), and its contact's name names the group.
- **Screens** (`ui_title`): while that group is heard, Home's title is that channel's name: the standard and simple
  Homes, the large text Home, Tactical and Modern. Between calls it goes back to the channel the scan runs on.
- Off scan, a call on the channel's own talk group is named by the channel's contact first, so two contacts with
  one ID can't name it differently.
- **Modern shows the mode** (30): the protocol ("P25", "DMR", "NXDN", "FM") beside the power box on its top row, as
  Tactical shows it on its preset row.
- **Long names** (30): Modern scales its channel name, zone and caller down a font (large, medium, small) to show them
  whole; Tactical spaces its letters closer, then uses the medium font. Only a name too long for all of them is cut.

Tests: `radioCoreTest.c` test_p25_trunk_scan (the heard group's channel named, the scan's own not).

## 33. Display styles: the menus follow

A style (30) drew only Home; the menus kept the standard look. Now every screen takes the style while the theme is
Bright mode or Dark mode (high contrast and night red keep their own):

- **Tactical** (`ui_w2_style_colors`): the style's one ink on its background everywhere. The selection, the status
  strip and the pills are inverted (background on ink), and text is drawn in capitals (`gfx_text_upper`: a-z as A-Z;
  widths don't change). What the colors meant (TX red, RX green, warnings) the words still say (P5).
- **Modern**: the theme's colors, with Modern's blue for the selection and for transmitting (red stays the
  emergency's), and the selection a rounded bar.
- Standard: unchanged.
- **How**: `ui_style_set` (UI_SET_W2_STYLE) keeps the style and sets the theme again; `ui_theme_set` ends with the
  style's colors, so the accent, the theme and the style always agree.

**The strip, the title and the soft keys (update, 2026-11-30).** The colors alone left every screen's top and foot the
standard ones. Now, on a color display at least 200 px high (`UI_TALL_PX`), in the same heights as the standard strip
and title row, so every list keeps its rows (`ui_w2_style_top`, `ui_draw_hint`):

| | Tactical | Modern |
|---|---|---|
| Status strip | PT inverted (or the state: TX, RX, NO TX, SCAN), the power boxed, the mode; BAT nn% right, inverted when low | the tower and bars, the state as a chip in its banner color (TX blue, RX amber, NO TX red, SCAN gray), the clock in the middle with GPS time, the key lock and the battery right |
| Title row | the title in the ink, a 2 px rule under it | the title centered on the header band |
| Lists | as standard, inverted selection | rows 8 px taller, a rule under each, the text inset, no shortcut digit (the digit keys still work), a chevron on rows that open more; a flat blue selection |
| Hints | an inverted bar | Modern's blue bar, white text; the two groups centered in its halves when they fit |

Modern's strip and title sit on a dark slate header band (#1C2733, white on it) in both modes: a public-safety
portable's look (Will chose it, 2026-11-30). Its lists show about 8 rows on the 240x320 panel instead of 12. Both bars
set the Back group apart with a rule. The strip leaves out what the standard one shows beside these (the
unread count, GPS, the scan list's name, MON, DUAL, IP): the style's Home shows its own facts.

**Set on the radio.** Settings > Display > Display style (Standard, Tactical, Modern), after the standard rows so they
keep their places. A change is written back to key 0x7D29 by a storage job (`style_write_job`), so the CPS reads it and
a power cycle keeps it; a codeplug landing sets the value it holds and writes nothing (an absent or out-of-range key
reads as Standard). Color displays only. Cost: the row and the job, a few hundred bytes of flash, one byte of RAM.

Tests: `uiFlowTest.c` (Tactical's and Modern's menu and settings screens open in the style; Tactical's strip; Modern's
RX chip; the style set from Settings > Display; the layout check covers them), `radioCoreTest.c` `test_w2_style_keys`
(a style set on the radio is written once; a codeplug's own, out of range included, never is).


## 34. RadioWorks Firmware: its name, and the CPS ships it

The firmware is released as **RadioWorks Firmware**, built on RadioFoundry. The CPS carries the firmware it was built
with, so Install and Update need no build service and no custom build.

- **Name on the radio** (`W2_PRODUCT`, `W2_PRODUCT_SHORT` in `core/config.h`): About says "Firmware: RadioWorks
  Firmware" and "Based on: RadioFoundry"; the start screen's foot and word say RadioWorks. The license line keeps
  RadioFoundry's copyright, as MIT asks. What tools and the flasher recognize the firmware by (the host link's
  description, the image's marker) is unchanged.
- **Support line** (`W2_SUPPORT_URL`): About's "Support the project:" line, left out while it is empty.
- **The shipped firmware** (W2WFP's own workflow, not in this repository): the site job takes the firmware job's image as
  `static/firmware/radioworks_<board>.bin` with `static/firmware/bundled.json` (`tools/w2wfp/bundle_firmware.py`: name,
  board, version from `git describe`, commit, size, SHA-256). Neither is committed (`.gitignore`).
- **Flasher** (`site/static/js/flasher/app.js`): `bundledFor` reads `bundled.json` once. For its radio the build
  step has nothing to choose ("This program comes with RadioWorks Firmware ... Select Next"), and `requestBuild`
  (Install and Update) loads the shipped image, checks its size and SHA-256 and the board's checks (`verify`), instead
  of asking the build service. A version link, or "Use my own firmware build", still works as before.
- **Releases**: a `v*` tag runs the workflow and publishes a GitHub release with `radioworks_<board>.bin` and the CPS
  installer and portable program.

Tests: `site/tests/buildfit.test.mjs` (the shipped firmware's failure shows like a build's); `tools/w2wfp/
bundle_firmware.py` is run by the workflow.

**The public page** (34, continued): `README.md` is RadioWorks' front page (what it does, how to install and update,
legal notes, the Ko-fi link and RadioFoundry's credit), with screenshots in `docs/w2wfp/img`; the original front page
is `README.radiofoundry.md` (`tools/registry_docs.py` keeps its radio table there). Ko-fi (`ko-fi.com/w2wfp`) is on the
radio's About page (`W2_SUPPORT_URL`), every CPS page's header and footer (`SUPPORT_URL` in
`site/rfoundrysite/build.py`), GitHub's Sponsor button (`.github/FUNDING.yml`) and the issue chooser. The site's links
point at `github.com/w2wfp/radioworks` (`site/build.py` DEFAULT_REPO). The public repository's `main` branch and its
tags also publish the site, firmware included, on GitHub Pages (the workflow's `pages` job).

## 35. The web site as RadioWorks'

The site (GitHub Pages, and the CPS, which wraps it) is RadioWorks':

- **Home** (`site/templates/home.html`, `w2home.*` strings): the lockup, what RadioWorks is, Download for Windows (the
  latest release), Install in your browser, Ko-fi; the three styles' screens (`site/static/img/w2wfp`); what it does;
  four steps to start and how to update; a Ko-fi card with the next goal; good to know (the radio, the codec, amateur
  use, RadioFoundry's credit). The hero's radio drawing shows a RadioWorks screen (`hero-screen.png`, `W2_RADIO` in
  `site/rfoundrysite/build.py`).
- **Navigation**: Download (the latest release), Install, Codeplug, Docs, Features, Support. The other pages (radios,
  screenshots, tools) are still built and linked from the docs.
- **Name**: the site's text says RadioWorks where it named the product (every language). The footer says "RadioWorks
  is MIT licensed, built on RadioFoundry"; RadioFoundry's community card is replaced by Ko-fi's.

## 36. Audio: mic and receive sensitivity, EQ styles

From user feedback: Mic sensitivity, Receive sensitivity and EQ, on the radio (Settings > Audio) and in the Codeplug
Editor (Radio tab, Audio). The EQ and the receive sensitivity gate are behind `CONFIG_W2_AUDIO` (on in the W2WFP build;
[build-config.md](../build-config.md)); Mic sensitivity is always built.

### 36.1 Settings > Audio

A settings group of its own, before Advanced (which stays last, so the groups before it keep their keys). Mic gain, Mic
AGC and Mic noise reduction moved here from Talk & listen.

| Row | Values | Stored (`settings_t`) |
|---|---|---|
| Mic sensitivity | Low, Medium, High | `w2_audio[0]` bits 0-1: 0 Medium, 1 Low, 2 High |
| Mic gain | 0-10 | `mic_gain` (as before) |
| Mic AGC, Mic noise reduction | on / off | `accent` bits 6-7 (as before) |
| Mic EQ | Flat, Clear voice, Bright, Bass boost, Warm, Low cut | `w2_audio[1]` bits 0-2 |
| Speaker EQ | the same | `w2_audio[0]` bits 4-6 |
| Receive sensitivity | Normal, Medium, Low, Local | `w2_audio[0]` bits 2-3 |

`w2_audio` was `reserved11`: an older record reads Medium, Normal and Flat, so a radio behaves as before until set.

### 36.2 Mic sensitivity and Mic gain

The microphone level in dB is Mic gain's offset (2 dB a step around 5, -10..+10) plus Mic sensitivity's (Low -6, High
+6): -16..+16 dB (`radio/mic_gain.c`). A board with `hal_radio_t.mic_gain` gets the sum; otherwise the DMR / NXDN and
P25 voice paths scale the microphone samples by it, with saturation, before the vocoder (`ambeVoiceSetMicGainDb`,
`p25VoiceSetMicGainDb`). Medium sends the step as before. With Mic AGC on, the step is 5 as before; the sensitivity
still adds. On a board without the hook, FM's microphone level is the chip's and doesn't change.

### 36.3 EQ styles

Two shelving filters at 8 kHz, a low shelf at 400 Hz and a high shelf at 2 kHz (the RBJ cookbook's, slope 1), in
fixed point (Q12 coefficients, direct form I, 16-bit state; `radio/voice_audio.c`). A style is a pair of shelf gains:

| Style | Lows | Highs | For |
|---|---|---|---|
| Flat | 0 | 0 | the voice as decoded (no filter runs) |
| Clear voice | -4 dB | +4 dB | speech over noise: a truck, a fire scene |
| Bright | 0 | +6 dB | a muffled speaker or a hard of hearing listener |
| Bass boost | +6 dB | 0 | a fuller sound in a quiet room |
| Warm | +3 dB | -3 dB | harsh or hissy audio |
| Low cut | -8 dB | 0 | hum, wind, engine rumble |

Speaker EQ runs on each 20 ms block the DMR / NXDN (`ambeVoice`) and P25 (`p25Voice`) decoders give the speaker, before
the tone mixer, so beeps keep their sound. Mic EQ runs on the microphone block after the gain, before the vocoder.
Boosts saturate rather than wrap. FM audio stays inside the radio's chip and is not changed (a later step: FM through
the processor).

### 36.4 Receive sensitivity

The weakest signal that opens the speaker: Normal (no limit, as before), Medium (-115 dBm), Low (-107 dBm), Local
(-97 dBm), roughly S2, S4 and S7 (`rx_sens_floor_dbm`; `radio_settings_t.rx_sens`).

- **FM**: with the squelch set (not 0), a carrier under the level doesn't open it. Once open, the squelch's own hold
  decides when it closes, so a fade doesn't chop a call.
- **DMR, P25, NXDN**: a call is judged by its level when it starts to play (`rx_sens_gate`). Under the level, its voice
  plays as silence to the end of the call (`voice_audio_gate`); the screen and the green LED still show it. A DMR
  call's level at its start is the last call's, held, so with a level set its voice waits as silence until the level
  moves or `RADIO_RX_SENS_WAIT_MS` (400 ms) passes. P25 and NXDN use the receiver's level of the moment.
- It is a squelch on signal strength, not an attenuator: a strong signal nearby still desenses the receiver as before.

### 36.5 The Codeplug Editor

Radio tab, Audio: the five settings, keys 0x7D2D-0x7D31 ([codeplug-settings.md](codeplug-settings.md)). Not set leaves
the radio's own. The radio sets them too, so a codeplug value is taken only when it changes from the one last seen (as
the display mode, 30): the load at power up only notes it, and a change made on the radio outlives a power cycle and a
write of the same codeplug. Mic AGC and noise reduction stay radio settings.

Tests: `tests/host/voiceAudioTest.c` (each style's gain at 150 Hz, 1 kHz and 3.4 kHz on both paths, saturation, the
gate, the floors), `micGainTest.c` (sensitivity plus gain), `radioFeaturesTest.c` test_rx_sens (FM),
`radioCoreTest.c` test_dmr_rx (a weak and a strong DMR call with Local), `uiFlowTest.c` (the Audio group),
`site/tests/w2wfp.test.mjs` (the keys round-trip).

## 37. Talkgroups and Contacts: folders

The Codeplug Editor splits the contact table into two tabs. **Talkgroups** shows the group and all call contacts
(what a channel calls and listens to); **Contacts** shows the private ones (radios). The table itself stays one table
in the codeplug, as the radio and every other tool read it; it is still there as an advanced tab (Contact table).

### 37.1 The tree

Each tab is a tree: **Conventional** and **Trunked**, then folders. In Trunked each trunked system (from Mode/Channel)
is a folder. Inside either, an entry is a **group** (a folder of talkgroups or radios, named, e.g. "MHB") or a
**single** talkgroup or radio.

| Selected | The right side |
|---|---|
| Conventional, or a trunked system | New: a single entry or a group, made there |
| A group | Its name, mode (conventional only) and, for talkgroups, a timeslot for all (or each its own); for radios, a zone to set on all. Its members in a table (number, name, timeslot or zone, what uses each talkgroup), Add a range (talkgroups, up to 100 at a time), Delete the group (its members go too; Undo brings them back), and New, which adds to the group |
| A single entry | Name, number, mode (a conventional single only), timeslot or zone, the group it is in (None: single), Delete |

A group gives its members its mode and trunked system, and when set its timeslot. A number is checked against the
mode's range (contactmodes.js `ID_RANGES`): DMR talkgroups and unit IDs 1-16,777,215, P25 talkgroups 1-65,535 and unit
IDs 1-16,777,215, NXDN groups 1-65,535 and units 1-65,519. The radio still names a call from every contact as before
(20, 28).

### 37.2 Stored

In the settings area, never in the contact records (a codeplug read by another tool shows the same contacts):

| Key | What |
|---|---|
| 0x7D34 | The folders: a count, then per folder flags (bit 0 radios, else talkgroups; bits 1-2 the mode, 0 any, 1 DMR, 2 NXDN, 3 P25; bits 3-4 the timeslot, 0 each its own), the trunked system's number (0 none), the name's length and its UTF-8 bytes (16 at most). 100 folders at most |
| 0x7D35 | Byte n-1: contact n's folder + 1, 0 none (a single) |
| 0x7D36 | Byte n-1: radio contact n's zone + 1, 0 none |
| 0x7D37 | Byte n-1: channel n's contact list (a radios folder + 1) in bits 0-6, bit 7 private calls from it |

Each is cut after its last byte that isn't 0 and absent when none is used. An older codeplug has none of them: every
talkgroup and radio is a single in Conventional, or in its system where 0x7D28 names one.

### 37.3 A channel's contact list

Mode/Channel shows, for the personality selected, **Contact list** (a group of radios, or None) and **Private calls
from this list**. Stored in 0x7D37. The radio doesn't read it yet: it names calls from every contact as before, and its
private call picker is unchanged. Reading it (the picker offering the channel's list, with MDC IDs later) is the next
step.

