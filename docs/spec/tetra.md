<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
<!-- Copyright (c) 2026 lyra XE1POC (changes) -->
# TETRA receive

`CONFIG_TETRA`, `core/tetra`, `core/radio/radio_tetra.c`, `core/ui/ui_tetra.c`. Receive only: trunked mode (TMO,
EN 300 392-2) and direct mode (DMO, EN 300 396-3). Nothing here transmits, and PTT is refused while the receiver runs.

## Where it runs

- **Channels.** Kinds 12 (TETRA TMO) and 13 (TETRA DMO), [channel-modes.md](channel-modes.md) 4. The radio core starts
  the receiver when such a channel or VFO mode is tuned and stops it when it is left.
- **Tools > TETRA.** The same receiver with its searches, group filter and memories. Leaving it returns to the channel
  or the VFO.

A zone scan and dual watch leave TETRA channels out.

## Receiver

| Step | Where |
|---|---|
| Discriminator samples at 32 kHz | `hal_baseband_t.rx_wide_start`, the board's wide tap |
| pi/4-DQPSK symbols from the discriminator | `tetra_fm.c` |
| Bursts, training sequences | `tetra_burst.c` |
| Channel decoding: convolutional codes, CRC, Reed-Muller | `tetra_code.c` |
| Downlink signaling, call follow (TMO) | `tetra_dl.c`, `tetra_follow.c` |
| Direct mode | `tetra_dmo.c` |
| Speech frames and the ACELP decoder | `tetra_speech.c`, `tetra_acelp.c` |

The receiver's 20 KB of state and its task's stack are in the vocoder's code window (`hal_vocoder_t.lend_window`) while
it runs. The window goes back when it stops.

## Encryption

Encrypted calls, air interface or end to end, are shown as encrypted and never played. No key can be entered.

## Voice

The speech decoder needs two codebooks that ETSI publishes only in the archive of EN 300 395-2. They are not in this
repository, and no image built from it has them. An image has a place for them (`tetra_tables_t`, 8,976 bytes with an
unset CRC). `tools/tetra_tables.py`, or the flasher in the browser, copies the numbers from the archive the user
downloaded from ETSI into the user's own image. Never publish an image or a file with the tables.

Without them the receiver works, but shows "No sound: no tables".

## Searching

- **TMO:** measures every carrier of a band in 12.5 kHz steps, then tries the strong ones for a network.
- **DMO:** steps through the band or the direct mode memories and stops on a direct mode signal.

Only frequencies inside the board's receive ranges are tuned.

## Memories

Sixteen memories, a network or a direct mode frequency each, with a name and the groups: keys `0x2100`-`0x210F`
([codeplug-settings.md](codeplug-settings.md)). The receiver's state is key `0x2110`.

## Tests

`make -C tests/host run-tetra` and `uiFlowTestTetra`, on generated signals. Not checked on the air: the level, the
synchronization, TMO and DMO voice, lost samples, and the return to FM and DMR.

## Origin

M17Forge by pyopower and contributors (GPL-3.0-or-later), brought to this tree by lyra XE1POC (DM32-nxdn-p25). The ACELP
decoder has parts of mbelib-neo by arancormonk (GPL-2.0-or-later); the Reed-Muller code is from tetra-kit (GPL-3.0).
