<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# APRS Map (N2UGS)

A street map in the data flash, the APRS stations heard drawn on it with their symbols, and our own position. Built
with `CONFIG_APRS_MAP` (on with `CONFIG_W2_STYLES`; the screen uses the WaveX look). The CPS builds the map from
OpenStreetMap data and writes it; the radio only reads it.

Code: `core/aprs/aprs_map.c` (the format: open, check, walk; host tested in `tests/host/aprsMapTest.c`), the screen in
`core/ui/ui_aprs_map.c`, the flash read `ui_svc_map_read` in `core/ui/ui_svc_aprs.c`, the CPS side in
`static/js/codeplug/aprsmap.js` (builder, checked by `tools/check_aprsmap.mjs`).

## 1. Where it lives

The last 2 MiB of the open-firmware flash image (CPS image 0x600000 to 0x7FFFFF, `APRS_MAP_MAX`); where that is in a
radio's data flash is on its hardware page ([feature-matrix.md](../feature-matrix.md) lists the radios). The ID database ends below it: the CPS caps it at image 0x600000 (about
5.4 MiB). A radio whose image is shorter than twice the map area has no map.

The CPS writes only the 4 KB blocks that changed, the header block last, then `codeplug_written()`; the screen
follows `codeplug_serial()` and opens the map again.

## 2. The format (version 1, little endian)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `N2MP` |
| 4 | 1 | version, 1 |
| 5 | 1 | levels, 3 |
| 6 | 2 | header size, 256 |
| 8 | 4 | size of the whole map |
| 12 | 4 | CRC-32 (IEEE) of bytes 256 to size |
| 16 | 24 | name, NUL padded |
| 40 | 4+4 | south-west corner, latitude and longitude x 1e7 |
| 48 | 4+4 | kx, ky: meters per 1e-7 degree, x 2^32 |
| 56 | 4+4 | width and height in meters |
| 64 + 16k | 16 | level k: cell size m (u16), unit shift (u8), nx (u16 @+4), ny (u16 @+6), index (u32 @+8), data (u32 @+12) |

Positions are meters east and north of the corner. Each level is a grid of cells; its index holds nx·ny+1 offsets
(u32, from the level's data) so cell c is the bytes from index[c] to index[c+1]. A cell is a list of lines: class
(u8), point count (u8), first point (i16, i16, in units of 2^shift m from the cell's corner), then each next point as
an i8 pair, or 0x80 and an i16 pair when the step is too big.

| Level | Cell | Unit | Simplified to | Classes |
|---|---|---|---|---|
| 0 | 16384 m | 16 m | 60 m | motorway, trunk, primary, river, water |
| 1 | 4096 m | 4 m | 12 m | those, secondary, tertiary, rail |
| 2 | 1024 m | 1 m | 3 m | all |

Classes: 0 motorway, 1 trunk, 2 primary, 3 secondary, 4 tertiary, 5 street, 6 minor, 7 rail, 8 river, 9 stream,
10 water, 11 park. A line is split where it leaves a cell, so a cell draws on its own.

## 3. The screen

Tools > APRS Map (last row; a key can open it too, key function 24 `aprsMap`) asks first:

- **Tracking**: tunes the VFO to the APRS frequency in use (Tools > APRS), FM, no tones, 25 kHz, stopping scan;
  leaving the map puts the VFO or the channel back. Refused while transmitting or with no APRS frequency.
- **My position**: the radio stays where it is.

The map checks its CRC a little at each tick (16 KB), showing the percentage; a damaged or missing map gives radar
rings around us instead. Scales are 512 down to 2 m per pixel; level 0 is drawn at 64 m/px and above, level 1 at
16 and above, level 2 below. Nothing is copied to RAM: cells stream from flash, 64 bytes at a time, and lines are
clipped to the view.

Stations come from the APRS engine's list (12 stations). Symbols are drawn by our own code (common primary-table
symbols, then a disc with the symbol character); calls go right of the symbol, else left, else are left out, newest
stations first, and never over our own mark. Distances are in miles in the North America region, otherwise km.

Keys: Up/Down or 3/1 zoom, Left/Right and 2/4/6/8 pan, 5 back to us, Back leaves.
