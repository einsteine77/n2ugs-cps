<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->
<!-- Copyright (c) 2026 lyra XE1POC (changes) -->
# AUTO receive

An AUTO channel (kind 11, [channel-modes.md](channel-modes.md) 4) or the VFO's AUTO mode receives one frequency,
identifies the digital mode on it and follows it. `CONFIG_MONITOR_SCAN`, `core/radio/radio_sm.c`. Never transmits.

## Steps

1. The receiver waits for a carrier: a level of -125 dBm or more (`AUTO_THRESHOLD_DBM`).
2. It tries each mode the build receives in turn, with that mode's own demodulator. DMR gets 660 ms
   (`AUTO_DMR_PROBE_MS`), so that both timeslots and a control channel's bursts are seen.
3. A mode is accepted on decoded evidence (checked frames), never on level or a sync pattern alone.
4. The mode found stays while its signal does. Then the search starts again.

A trunked system's control channel is followed as a call would be on a trunked channel of that system: DMR Tier III,
P25 (Phase 1, and Phase 2 where built) and NXDN.

## Limits

- The start of a call is lost while the mode is identified.
- A zone scan and dual watch leave AUTO channels out.
- The channel's record has no settings for a mode: color code, NAC and RAN filters are open.

Host tests: `radioCoreTestMonitor` and `radioCoreTestMonitorCw` (`test_monitor_control`, `test_auto_digital`).
