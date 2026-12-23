<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 N2UGS -->

# DTMF signaling (`CONFIG_DTMF_PTTID`)

The N2UGS fork's DTMF signaling: the radio's ANI sent as DTMF PTT ID on FM channels, and the settings the DTMF
receive features use (decode and ANI display, selective call, remote stun, kill and revive). Transmit is in
`core/dtmf/dtmf_seq.c` and `core/radio/radio_sm.c` (`pid_*`); the settings in `core/dtmf/dtmf_cfg.c`
(`dtmf_cfg.h`). Manual touch tones from the keys are unchanged ([radio-features.md](radio-features.md) 3.7).

## 1. Radio-wide record (codeplug settings key `0x7E06`)

`CODEPLUG_KEY_FORK_DTMF`, a record in the codeplug settings area ([codeplug-settings.md](codeplug-settings.md)),
written by the N2UGS editor. Absent: no ANI, no codes, default timing.

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Version, 1. Another value reads as absent |
| 1 | 16 | ANI: the digits this radio sends as its PTT ID, then NUL bytes |
| 17 | 16 | Selective call code: the code that opens a selective call channel |
| 33 | 16 | Stun code |
| 49 | 16 | Kill code |
| 65 | 16 | Revive code |
| 81 | 1 | Tone length, ms (40-255; less reads as 80) |
| 82 | 1 | Gap between digits, ms (40-255; less reads as 80) |
| 83 | 2 | Clear token, little endian (0 none): see 3 |

Digits are `0-9`, `A-D`, `*` and `#`; lower case `a-d` read as upper case and anything else is skipped. An empty
string disables what it stands for. The record may end after byte 80 (the defaults) or after byte 82 (no token).

## 2. Per channel: the FM signaling ID, type 2

An FM channel's signaling ID ([open-firmware-cps.md](open-firmware-cps.md) 7.3.3.2) with type 2 is DTMF:

| Field | Meaning with type 2 |
|---|---|
| 0x27 bit 4 | PTT ID at the start of a transmission (BOT) |
| 0x27 bit 5 | PTT ID when PTT is released (EOT) |
| 0x27 bit 6 | Decode the DTMF heard on the channel and show the caller's ANI |
| 0x28-0x29 | Flags, big endian: bit 0 selective call. The digits sent are the radio's ANI (1), not these bytes |

The radio core reads these into `channel_t.dtmf_pttid` (0 off, 1 BOT, 2 EOT, 3 both), `dtmf_decode` and
`dtmf_selcall` (`codeplug_dtmf_sync`). A channel has one signaling ID type: MDC-1200 or DTMF, not both.

## 3. Stun and kill

A remote stun (1) or kill (2) is kept in the radio's settings (`settings_t.dtmf_inhibit`), not in the codeplug, so a
codeplug write alone never undoes it. While set, PTT is refused on every channel (`TXDENY_INHIBIT`). The revive code
clears it over the air. The editor can also clear it: it writes a new nonzero clear token, and the radio clears the
inhibit the first time it reads a token different from the last one it took (`settings_t.dtmf_clear_token`). The
same codeplug read again, or written again with the same token, changes nothing.

## 4. PTT ID

| Case | What happens |
|---|---|
| BOT | After key-up the radio waits 150 ms (300 ms with a sub-audio tone, so receivers' squelch opens) and sends the ANI: each digit for the tone length, then the gap. Manual DTMF keys do nothing meanwhile. The microphone is muted during each digit; it is live in the gaps |
| PTT released during the BOT ID | The ID finishes, then the transmission ends (PTT pressed again meanwhile: the transmission goes on) |
| EOT | On release the carrier stays up for the ANI, then the roger beep and the tail follow as usual. A BOT ID still going is dropped |
| PTT pressed during the EOT ID | The ID stops; the transmission goes on |
| Time-out, a 1750 Hz burst | The ID stops |
| No ANI, a DMR or digital channel, RX-only, hotspot or host audio | Nothing is sent |

## 5. Receive (`CONFIG_DTMF_RX`)

`core/dtmf/dtmf_rx.c` decodes the FM receive audio that MDC-1200 and fire tones already sample (the board's
`hal_afsk_t` receive path at 8000 samples/s, `mdc_rx_service`); a channel with `dtmf_decode` or `dtmf_selcall` starts
that path as an MDC-1200 decoding channel does. It needs `CONFIG_MDC1200` (the audio) and `CONFIG_DTMF_PTTID` (the
codes).

| Item | Rule |
|---|---|
| Detector | Goertzel on the 8 tones over 205-sample windows, two sets half a window apart (a result every 12.8 ms). 32-bit integer per sample (input >> 7): no 64-bit multiply in the sample loop |
| A window's digit | Strongest row and column tones each at least -36 dBFS and 8 dB above the rest of their group; column 8 dB below to 4 dB above the row (twist); the pair at least 70 % of the window's energy (talk-off) |
| Digit | Two windows in a row agree (about 40 ms of tone); released after a window without it (about 40 ms of gap) |
| String | Up to 16 digits, ended 600 ms after the last digit (or dropped when the audio path stops: our transmission, another channel) |
| Shown | On a `dtmf_decode` channel: `radio_view_t.dtmf_rx` (text, the DTMF contact's name from EEPROM 0x2F88 (`codeplug_dtmf_contact_find`), the last 5 strings) |
| Selective call | `dtmf_sel.c`: on a `dtmf_selcall` channel the speaker is off (`outputs`) until the selcall code; then the gate follows the carrier (and our TX) and closes 5 s after the last one, or at any key but PTT (`RREQ_DTMF_SEL`) |
| Stun / kill / revive | Exact match on any decoding channel: `dtmf_cfg_set_inhibit(1 / 2 / 0)`. Stun lightens no kill. A kill also mutes the FM speaker and the digital voice gate. Settings > My radio clears it on the radio (`RADIO_DTMF_SEL_REVIVE`) |

Tests: `tests/host/dtmfRxTest.c` (all 16 digits clean, noisy, weak, ±4 dB twist, 40 ms tones and gaps, string ends;
talk-off with a voice-like signal, music-like chords, single tones, noise and full-scale square waves; the matching,
inhibit and gate logic).

## 6. DTMF pages (N2UGS, cp33)

A DTMF page is a fire tone department paged by a DTMF code instead of two tones. It lives in the fire tone table
(`core/mdc/firetone.h`, EEPROM image `0xB000`), in the same 16-byte entry and the same per-channel watch lists, so a
channel listens for at most 32 departments, two-tone and DTMF together:

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 2 | `0xFF00` plus the digit count, 1 to 8 (little endian: the count, then `0xFF`) |
| 2 | 4 | The code, a digit a nibble, the first digit in the low nibble of byte 2; `0123456789ABCD*#` are 0 to 15, unused nibbles 0 |
| 6 | 10 | The department's name, as for a two-tone entry |

Firmware from before cp33 reads the first field as a tone out of range and ignores the department. On an FM channel
that listens for a DTMF page, the receiver in section 5 runs even when the channel neither shows DTMF nor has a
selective call. When a string ends (600 ms after its last digit) and equals a code exactly, the radio raises the fire
page: the "Fire/EMS PAGE" banner with the department's name and the pager alert, as a two-tone page does. "123" doesn't
page a "1234" department, "12345" doesn't either, and a pause of over 600 ms splits the code into two strings. The same
string still goes to the selective call and the remote codes, and it shows only on a channel that shows DTMF.

## 7. Mute until paged (N2UGS, cp34)

A channel's watch record in the fire tone area has a flags byte (its fourth, 0 before cp34). Bits 1:0:

| Value | Speaker |
| --- | --- |
| 0 | As usual: a page only alerts |
| 1 | Shut until one of the channel's departments is paged, then open for 30 s; a call going on at 30 s is heard to its end |
| 2 (and 3) | Shut until a page, then open until reset: any key but PTT (not while the keys are locked), or another channel |

While the speaker is shut the carrier is still received and shown, and Home says "MUTED: waiting for page". Another page
starts the 30 s again. Dual watch or a scan looking at another channel doesn't shut it. The monitor opens it while it is
on. On a channel that also has a selective call, a page or the selective call code opens the speaker. Firmware from
before cp34 ignores the byte: the channel is heard as usual.

## 8. Not verified

Host tested only (`tests/host/radioFeaturesTest.c` `test_dtmf_pttid`, `dtmfSeqTest`, `dtmfRxTest`). The decode rate of
the ANI at another maker's decoder, the levels on air, and receive talk-off and sensitivity on the radio's real FM
audio (de-emphasis, its level at the tap) are not measured.
