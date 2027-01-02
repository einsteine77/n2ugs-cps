# N2UGS CPS — free Baofeng DM-32UV firmware and programming software (CPS)

**Open it in your browser: <https://www.flashmydm32.com/>**

A free, open-source **web flasher and codeplug editor for the Baofeng DM-32UV** (also sold as the **DM-32**), and
the **N2UGS firmware** it installs: P25 Phase I, P25 Phase II and DMR trunking, NXDN, D-STAR, M17 with text messages, YSF, AM airband, DTMF
signaling, receive-only listening up to 1120 MHz and an APRS street map on the radio. Everything runs in Chrome or Edge on Windows, macOS, Linux or ChromeOS, over the radio's USB programming
cable, with nothing to install. Your radio's data, backups and files never leave your computer.

**Latest firmware: N2UGS Firmware 2027.01.01-cp38-n2ugs** — more to listen to (TETRA, dPMR, Motorola Capacity Plus and
Hytera XPT, receive only and experimental), much faster scanning, P25 caller names and keys, and a rebuilt RadioReference
import. [How to use what's new](https://www.flashmydm32.com/guides/dm-32uv-cp38-new-features/). Most of it was tested with
simulated signals, not on the air. The site shows what changed in a *What's new* window after each release.

![The N2UGS CPS home page](.github/screenshots/home-page.png)

## What's in it

**The flasher** backs up the radio, installs or updates the N2UGS firmware, and restores the original Baofeng
firmware from your backup whenever you want.

**The codeplug editor** reads, edits and writes the radio, or works on files:

- Channels in FM, AM, DMR, P25, NXDN, D-STAR, M17 and YSF, each mode tagged in its own color
- Zones, scan lists, personalities, talkgroups with folders, contacts, RX group lists, DTMF contacts and APRS
- Trunked systems: P25 trunking, DMR Tier III / Connect Plus, and Motorola Capacity Plus and Hytera XPT (listen only)
- MDC-1200 ANI decode per channel, and MDC unit names (shared and per-zone lists, unit IDs in hex), kept in the DMR ID database
- Fire tones: Quick Call II paging departments by dispatch, and the FM channels that listen for them
- DTMF signaling: the radio's ANI (PTT ID), selective call, and stun, kill and revive codes; per FM channel, send the
  ANI, decode it or use selective call
- Receive-only channels up to 1120 MHz (700, 800 and 900 MHz), made RX Only automatically
- **APRS Map**: search for a place, choose a radius, build a street map from OpenStreetMap, preview it, and write it to
  the radio (only the blocks that changed). Maps save and open as `.n2map` files
- Import from RadioReference with your own Premium account: trunked systems with their sites and talkgroups, or a county's
  frequencies. Sign-ins go through [a relay](server/rr-relay/README.md) that stores nothing. Also the RadioID.net DMR ID
  database
- Look up a repeater by callsign on RepeaterBook, signed in with your own account, and add the channels you tick. The browser
  talks to RepeaterBook directly ([how](server/rb-connect/README.md)). Approved for this site; a fork needs its own approval.
  [Data courtesy of RepeaterBook.com](https://www.repeaterbook.com/)
- The desktop app (`electron/`) can list a county's repeaters from RepeaterBook, with each user's own free token. RepeaterBook
  approved this for the installed N2UGS app only
- The radio's keys, display styles (Standard, Tactical, Modern), night mode, audio, boot text and startup image
- Open and save `.bin` codeplugs, CSV and qdmr YAML. There is a problems checker before you write.
- Dark and light themes, in 12 languages with a flag menu in the header: English (default), Spanish, Brazilian
  Portuguese, French, Italian, German, Polish, Russian, Serbian (Latin), Greek, Filipino and Malay (`/es/`, `/pt/`,
  `/fr/`, `/it/`, `/de/`, `/pl/`, `/ru/`, `/sr/`, `/el/`, `/fil/`, `/ms/`). The guides, comparison and changelog are in English.
  Every language but English and Spanish is built from the English pages by `tools/langs.py` from
  `i18n/<code>.json`; run it after `tools/set_firmware.py`, `tools/seo.py` and `tools/guides.py`, then
  `tools/stamp.py` and `tools/make_pwa.py`.

**The [Operation page](https://www.flashmydm32.com/operation/)** shows how to run the radio, key by key, with the WaveX screens of the current
firmware.

**The screen mirror** shows the radio's screen on your computer over the programming cable, full screen or saved as a
picture. It only reads the screen. Based on EasyDV's by OE4JHW.

**The N2UGS firmware** builds on Open25-DM32 and lyra XE1POC's P25 and NXDN work, with:

- Connect Plus trunking (follows the control channel, no scanning)
- MDC-1200 decode with caller ID and Last ID on the Home screen
- Fire/EMS tone paging (Quick Call II two-tone and long tone) on chosen FM channels: a pager-style alert and a banner
- The RadioWorks (W2WFP) features: scan lists, personalities, display styles, programmable keys, PTT delay, night
  mode, NXDN alias and audio settings
- A **SITE** marker in the status bar on trunked channels. It stays on when the radio is locked to the control
  channel and blinks while it is hunting.
- The N2UGS start screen
- **New in cp38:**
  - **TETRA, dPMR and AUTO receive**, **Motorola Capacity Plus** and **Hytera XPT** systems, and Monitor Scan: receive only
    and experimental. TETRA voice needs speech tables you download from ETSI
  - **Much faster scanning**, with the zone and SCANNING on Home, and fire tones heard during a scan
  - **P25**: caller names, patched talkgroups, ARC4 (ADP), and encrypted Phase I trunked calls with your own keys
  - **FM**: CTCSS tail (180°, 120° or 55 Hz), a quiet end when a receive tone stops, and five-tone CCIR SelCall (experimental)
  - A **Talkaround key**, **Digital RX level**, and a new top bar and satellite count on the WaveX Home
- **New in cp37:**
  - **P25 Phase II (TDMA) trunking**, receive only and experimental. Same codeplug, and Home shows "P25 P2"
  - **Echo correction for P25 Phase I simulcast** systems, meant to make garbled calls clearer
  - Better **P25 and NXDN receive settings on newer radios** (`rf B` in Tools > Diagnostics)
  - A faster **screen mirror**
- **New in cp30:**
  - **M17 voice receive** with a fixed-point Codec 2 decoder, 3 to 4 times faster; M17 status on the WaveX Home
  - **M17 messaging** in the Messages inbox shared with APRS, and **text with voice** (your status text on every call)
  - **DTMF signaling**: ANI decode on Home, selective call, PTT ID, and remote stun, kill and revive
  - **Pager-style fire tone alert**: one 1.5-second warble at twice the normal beep level
  - **A 9-tile menu** with redrawn icons, Scan on 8 and APRS on 9
  - **Receive past the bands, on by default**: 16–65, 174–400 and 480–1120 MHz, receive only and experimental, with a
    "No lock" warning when the receiver can't tune a frequency
  - **Smaller and faster**: about 76% of program memory, down from about 94%. To make room, the standard build leaves
    out the USB network features (KISS over TCP, APRS-IS, status page, mDNS, TFTP, PPP), the DMR IP gateway, control
    station mode, the APRS iGate, Spanish radio menus, zone sharing, the GPS UTM display and crash-report extras
- **New in cp28:**
  - **APRS Map**: a street map of your area with the stations you hear, drawn with their APRS symbols and calls.
    Tracking tunes the APRS frequency and gives your channel back; with no map loaded you get radar rings.
    Tools > APRS Map, or a key
  - **WaveX-style menus**: a grid of app tiles on the menu and lists on rounded cards
  - **Talkgroups list** on listen-only trunked channels: press Up or Down and pick one talkgroup to listen to alone
  - **The talkgroup on the Home screen**: the status card shows the talkgroup monitored, or the one a call lands on

![N2UGS Firmware cp36 on the DM-32UV: the APRS Map, Tracking, the bright map, the WaveX menu and a trunked talkgroup](.github/screenshots/radio-cp36.png)

| | |
|---|---|
| ![Channel dialog](.github/screenshots/channel-dialog.png) | ![Light theme](.github/screenshots/editor-light.png) |
| ![Start screen](.github/screenshots/boot-screen.png) | ![MDC in the display styles](.github/screenshots/mdc-styles.png) |
| ![The APRS Map tab in the codeplug editor](.github/screenshots/aprs-map-tab.png) | |

## Getting started

1. Use **Chrome or Edge** on Windows, macOS, Linux or ChromeOS. Firefox and Safari have no Web Serial.
2. Plug in the DM-32UV's USB programming cable.

**Already on N2UGS Firmware (update):** switch the radio on, select an analog FM channel and stop scanning and dual
watch. Open the **[Flasher](https://www.flashmydm32.com/flash/)**, choose **Update**, then **Connect**,
and **Install**. An update keeps your channels, settings, calibration and codec. Check the version on the radio in
**Settings > My radio > About**.

**First install (Baofeng firmware):** open the Flasher and choose **Install**. Keep the backup it makes: it is your
way back to the stock firmware. If asked, put the radio in update mode (switch it off, hold **PTT** and **SK1**, switch
it on; a green LED means it's ready).

**Then:** open the **[Codeplug editor](https://www.flashmydm32.com/codeplug/)** and choose **Read from
Radio**. For the APRS Map, build a map of your area in the editor's **APRS Map** tab and write it to the radio.

The site also installs as an app (the install icon in Chrome's address bar) and then works offline. A single-file
offline editor is in [`downloads/`](downloads/).

The AMBE voice codec is **never** in this repository. The flasher takes it from your own radio, or from an official
Baofeng firmware file, and merges it in your browser.

## Running it yourself

Web Serial needs a secure origin, and `localhost` counts. Clone the repository and run `start-loader.bat`
(Windows) or `./start-loader.sh` (Linux and macOS). Either one serves this folder on <http://localhost:8320> and opens it.

## Firmware source

The firmware image in [`firmware/dm32/`](firmware/dm32/) is built from the
**[`firmware-source`](https://github.com/einsteine77/n2ugs-cps/tree/firmware-source)** branch of this repository
(GPL-3.0-or-later). That branch has the full history and credits every author. To build it:

```sh
make BOARD=dm32 CONFIG_M17=y CONFIG_MDC1200=y
```

You need the C-SKY toolchain; the branch's README covers setup. `tools/set_firmware.py` points this site at a new
build.

## Help and discussion

Questions, flashing help, codeplug tips and feature ideas: join the
[N2UGS Discord server](https://discord.gg/dTmbPCrXvA). Bugs can also go to
[GitHub issues](https://github.com/einsteine77/n2ugs-cps/issues), with the report the flasher offers.

## A word of caution

This is experimental, community-made firmware. Keep the backup the flasher makes. Transmit only on frequencies
and in modes you are licensed for, and only with equipment approved for them. CB, 6 m and channels marked receive
only stay receive-only for a reason.

## Credits

Built on the work of:

- [RadioFoundry](https://github.com/radiofoundry/radiofoundry): the original web flasher and codeplug editor (MIT)
- [Open25-DM32](https://github.com/tylerwatt12/Open25-DM32): the firmware base (GPL-3.0)
- [DM32-nxdn-p25](https://github.com/donttellmeimcute/DM32-nxdn-p25) by lyra XE1POC: P25, NXDN and the site this
  one grew from
- [RadioWorks](https://github.com/w2wfp/radioworks) by W2WFP: scan lists, personalities, display styles, audio
  and the RadioReference importer (MIT)

The N2UGS additions are Connect Plus, MDC-1200, the APRS Map, the start screen, the SITE marker and this CPS's design. Fonts:
Geist and Barlow Condensed (SIL OFL 1.1).

## License

The site (this branch) is under the [MIT License](LICENSE). The firmware is GPL-3.0-or-later; see
[`NOTICE`](NOTICE) and [`firmware/LICENSES/`](firmware/LICENSES/).

73 de N2UGS · Buffalo, NY

---

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20me%20a%20coffee-FFDD00?logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/jmedinacs)
