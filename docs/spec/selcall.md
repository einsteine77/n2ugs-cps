<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 N2UGS -->

# Five-tone SelCall, CCIR tones (`CONFIG_SELCALL`)

The N2UGS fork's five-tone selective calling on FM channels: a radio is called with five tones, one per digit of its
ID. Code: tones, matching and the decoder in `core/dtmf/ccir.c`, the settings in `core/dtmf/ccir_cfg.c`, sending and
the speaker gate in `core/radio/radio_sm.c` (`sel_*`, `ccir_heard`), the screen in `core/ui/ui_selcall.c`.

**Experimental.** Host tests cover it. It has not been checked against another maker's CCIR radio, so it is not to be
relied on for emergency calling.

## 1. Tones

| Digit | Hz | Digit | Hz |
|---|---|---|---|
| 0 | 1981 | 6 | 1540 |
| 1 | 1124 | 7 | 1640 |
| 2 | 1197 | 8 | 1747 |
| 3 | 1275 | 9 | 1860 |
| 4 | 1358 | A (group) | 2400 |
| 5 | 1446 | E (repeat) | 2110 |

- A call is five tones back to back, with no gap.
- A digit equal to the one before it goes out as E: 12334 is sent as 1 2 3 E 4.
- A group call has A in place of its last digits: 1234A calls 12340 to 12349. 123AA is sent as 1 2 3 A E.
- Tone lengths differ between systems: 100 ms and 70 ms are the common ones, and some radios offer 40 ms.

Other tone sets (ZVEI, EEA, EIA), six-tone calls, automatic replies and sending the radio's own ID are not supported.

## 2. Radio-wide record (codeplug settings key `0x7E09`)

`CODEPLUG_KEY_FORK_SELCALL`, in the settings area ([codeplug-settings.md](codeplug-settings.md)). The radio and the
editor both write it. Absent: no ID and the defaults.

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Version, 1. Another value reads as absent |
| 1 | 5 | This radio's ID, ASCII digits. Five NUL bytes: none, so the radio can call but not be called |
| 6 | 1 | Tone length sent, ms (40-100, default 100) |
| 7 | 2 | Lead-in, ms, little endian (0-4000, default 500) |

## 3. Per channel: the FM signaling ID, type 3

An FM channel's signaling ID ([open-firmware-cps.md](open-firmware-cps.md) 7.3.3.2) with type 3 is SelCall:

| Field | Meaning with type 3 |
|---|---|
| 0x27 bits 4-5 | Unused; kept as read |
| 0x27 bit 6 | Also show the calls heard for other radios |
| 0x28-0x29 | Flags, big endian: bit 0 keeps the speaker shut until the radio is called |

`channel_t.sel_ccir` is set. A channel has one signaling ID type: MDC-1200, DTMF or SelCall.

## 4. Receive

| Step | What happens |
|---|---|
| Detector | One Goertzel filter per tone over 20 ms windows, in two sets 10 ms apart. A tone counts once two windows in a row agree, so tones from 40 ms are read whatever length this radio sends |
| End of a call | 60 ms with no tone |
| Accepted | Five tones. A lead-in tone before them, and a group sent as one long A, are accepted too |
| A call for this radio | Its ID, or a group its ID is in: a ring, the SELCALL banner, and the speaker opens |
| Open speaker | Stays open while the channel is busy, through this radio's own transmissions, and for 30 s after the last carrier (`RADIO_SELCALL_HANG_MS`). Back shuts it at once |
| Another radio's call | Shown when 0x27 bit 6 is set. It never rings or opens the speaker |
| Monitor, or transmitting | Opens the speaker too |

## 5. Sending a call

`radio_req_selcall` sends the ID on the selected channel (`RREQ_SELCALL`). It is refused off a SelCall channel, while
scanning, while transmitting, and whenever PTT itself would be (busy lockout, receive only, a stunned radio).

| Step | What happens |
|---|---|
| Lead-in | A silent carrier for the time set, never less than 150 ms, or 300 ms with a sub-audio tone |
| Tones | Five, each timed from the start of the first, so tick jitter doesn't add up |
| End | The radio unkeys. PTT pressed meanwhile takes the transmission over, and it goes on after the tones |

## 6. Tests

| Test | Covers |
|---|---|
| `tests/host/ccirTest.c` | Tones, repeats, groups, the record, the decoder at each tone length, with noise and with speech-like audio |
| `tests/host/aprsRadioTest.c` (`test_selcall`) | The gate, the ring, sending, refusals, PTT taking a call over |
| `tests/host/uiFlowTest.c` | The SelCall screen and Home |
