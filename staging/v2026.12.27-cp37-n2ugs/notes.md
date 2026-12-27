**P25 Phase II trunking is here!** The DM-32UV now follows Phase II (TDMA) voice calls and Phase II control channels, on the P25 Trunking channels you already have. The codeplug stays the same, and Home shows "P25 P2".

**Phase II is receive only and experimental.** It has been tested with simulated signals, not yet on a live system. If there's a Phase II system near you, please try it and tell us on Discord what you hear. The radio never transmits on Phase II, and encrypted calls aren't played.

Also in this release:

- **P25 Phase I simulcast:** echo correction, meant to make garbled calls clearer.
- **Newer DM-32UV radios** (Tools > Diagnostics shows rf B): better P25 and NXDN receive settings.
- **Screen mirror:** faster, because only the parts of the screen that changed are sent.

Credits: Phase II and simulcast work by lyra XE1POC, receive settings from RadioFoundry, screen mirror by OE4JHW (EasyDV).

How to set it up: https://www.flashmydm32.com/guides/dm-32uv-p25-dmr-trunking/#phase-2

Install with Update at https://www.flashmydm32.com/flash/ — your channels stay. The AMBE codec is never included.
