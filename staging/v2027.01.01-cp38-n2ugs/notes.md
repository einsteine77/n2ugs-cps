**More to listen to, a much faster scan, and a new RadioReference import.** Update keeps your channels, but save a copy of your codeplug first.

**How to use what's new:** https://www.flashmydm32.com/guides/dm-32uv-cp38-new-features/

**New receive modes** (receive only, experimental)
- TETRA, trunked and direct. Voice needs speech tables you download from ETSI; the flasher adds them. Encrypted calls stay silent.
- dPMR, and AUTO, which finds the digital mode on a frequency
- Motorola Capacity Plus (single site) and Hytera XPT
- Tools > Monitor Scan

**Scanning**
- About 20 ms per empty FM channel. For older scan lists, press **Use the radio's speed** in the CPS.
- Home shows the zone and SCANNING, and stopping goes back to the channel you started on.
- Fire tones are heard during a scan again.

**P25**
- Caller names, patched talkgroups and ARC4 (ADP)
- Encrypted Phase I trunked calls with your own keys, where you have permission

**FM and everything else**
- CTCSS tail: 180°, 120° or 55 Hz, and no noise burst when a receive tone stops
- Five-tone CCIR SelCall (experimental; don't rely on it for emergencies)
- Talkaround key, and Digital RX level to even out loud and quiet talkers
- WaveX: new top bar, and a satellite count colored by GPS status
- Dual watch works again after a P25 trunked channel

**CPS**
- Import from RadioReference: sign in with your own Premium account and pick systems, sites and talkgroups
- New guides, including dual watch and dual VFO

**Please note:** most of this was tested with simulated signals, not on the air. Tell us on Discord what works and what doesn't. Known issue: one user's radio restarts when opening the Scan tile. We haven't found the cause yet.

Credits: lyra XE1POC, M17Forge, W2WFP, RadioFoundry, sm00Z, trunk-recorder-pro and dsd-neo.

Install with Update at https://www.flashmydm32.com/flash/. The AMBE codec is never included.
