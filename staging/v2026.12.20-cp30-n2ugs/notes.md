M17 messaging, DTMF signaling, receive up to 1120 MHz, a new menu, and a much leaner firmware.

- M17 voice receive fixed: a new fixed-point Codec 2 decoder, 3–4x faster. M17 status on the WaveX Home.
- M17 text messages in the Messages inbox (shared with APRS), and text with voice.
- DTMF signaling: decode and show the caller's ANI, selective call, PTT ID (ANI) on transmit, stun/kill/revive codes.
- Fire tone page alert: now a pager-style warble, played once at twice the normal level.
- New menu: redrawn icons in a 3x3 grid, with Scan (8) and APRS (9).
- Receive past the bands is now On by default: 16–65, 174–400 and 480–1120 MHz, receive only. 700/800/900 MHz is experimental: expect reduced sensitivity, and the radio shows "No lock" if it can't tune there. It never transmits out there.
- Smaller and faster: flash use down from about 94% to 76%. Fixes for an NXDN glitch, the boot screen text and two clipped labels.
- Removed from the standard build to make room: USB network features (KISS over TCP, APRS-IS, status page), DMR IP gateway, control station, APRS iGate, Spanish radio menus, zone share, GPS UTM display.

CPS: DTMF signaling settings, receive-only channels up to 1120 MHz with checks, and WaveX settings move to their new numbers automatically.

After updating: read the radio in the Codeplug editor and write it back, so your WaveX settings move to their new place. 700/800/900 MHz reports welcome.

Install with Update at https://www.flashmydm32.com/flash/ — your channels stay. The AMBE codec is never included.
