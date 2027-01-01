// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Fire tones (N2UGS): Quick Call II two-tone and single long-tone paging, decoded on an FM channel's receive audio.
//
// The audio's pitch is measured over 100 ms blocks from its zero crossings (interpolated between samples, with
// hysteresis against noise), and a block counts as a tone only when its periods agree: voice, noise and a squelch tail
// don't. A department's tones are matched to ±1.5 % (adjacent Motorola tones are about 3 % apart) and timed: tone A for
// at least half its length, then tone B for at least 60 % of its length (a single tone: 60 % of its length). Where the
// listening began inside tone A (a scan that just stopped there), any 100 ms block of A will do before the B. Pure C
// and allocation-free, so the host tests run it as the radio does.
//
// The codeplug: the area at EEPROM image + FIRETONE_AREA (the color boot image's, which a fire tone build gives up,
// FIRETONE_AREA_BYTES long), little endian:
//   header   16 bytes: "FTN1", u16 departments (at most FIRETONE_TABLE_MAX), u16 watching channels, u32 CRC-32 (zlib)
//            of the rest, u32 the rest's length
//   then     16 bytes a department: u16 tone A in 0.1 Hz, u16 tone B in 0.1 Hz (0: a single tone), u8 A length in
//            0.1 s, u8 B length in 0.1 s, the name, FIRETONE_NAME_LEN bytes, NUL padded (Latin-1)
//            A DTMF page (N2UGS, cp33) is a department too: tone A FIRETONE_DTMF_MARK | n (n = 1..FIRETONE_DTMF_MAX
//            digits), then the code in the next 4 bytes (tone B, both lengths), a digit a nibble, the first digit in
//            the low nibble of the first byte ("0123456789ABCD*#" = 0..15), unused nibbles 0. Firmware from before
//            reads its tone A as out of range and ignores the department
//   then     a record a watching channel: u16 channel number (1-based), u8 n (1..FIRETONE_MAX), u8 flags (bits
//            1:0 FIRETONE_MUTE_*, whether the speaker stays shut until a page, cp34; 0 before), then n bytes,
//            each a department's index in the table (0-based)
// A channel listens for at most FIRETONE_MAX departments, two-tone and DTMF together; the table holds up to
// FIRETONE_TABLE_MAX.
#ifndef FIRETONE_H
#define FIRETONE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FIRETONE_MAX		32u	// departments a channel listens for
#define FIRETONE_TABLE_MAX	255u	// departments in the codeplug's table
#define FIRETONE_AREA		0xB000u
#define FIRETONE_AREA_BYTES	0x3000u
#define FIRETONE_MAGIC		0x314E5446u	// "FTN1"
#define FIRETONE_HEADER_BYTES	16u
#define FIRETONE_NAME_LEN	10u
#define FIRETONE_ENTRY_BYTES	16u
#define FIRETONE_WATCH_BYTES	4u
// A watch record's flags, bits 1:0 (3 reads as FIRETONE_MUTE_LATCH)
#define FIRETONE_MUTE_OFF	0u	// the channel is heard as usual, a page alerts
#define FIRETONE_MUTE_TIMED	1u	// mute until paged, then open for a time
#define FIRETONE_MUTE_LATCH	2u	// mute until paged, then open until the user resets it
#define FIRETONE_WATCHES	3u	// firetone_area_mutes only: listens for departments, FIRETONE_MUTE_OFF
#define FIRETONE_MIN_DHZ	2500u	// 250 Hz
#define FIRETONE_MAX_DHZ	32000u	// 3200 Hz
#define FIRETONE_DTMF_MARK	0xFF00u	// tone A of a DTMF page: the mark, the digit count in the low byte
#define FIRETONE_DTMF_MAX	8u	// digits a DTMF page code holds

typedef struct {
	uint16_t a_dhz, b_dhz;		// b_dhz 0: a single tone
	uint8_t a_ds, b_ds;
	char name[FIRETONE_NAME_LEN + 1];
} firetone_entry_t;

typedef struct {
	firetone_entry_t e[FIRETONE_MAX];
	uint8_t count;
	uint32_t mask;			// the two-tone departments this channel listens for
	uint32_t dtmf_mask;		// N2UGS: its DTMF pages (the receive audio's DTMF strings: firetone_dtmf_match)
	// the pitch measurement
	uint32_t rate;
	int32_t dc;			// the DC estimate, Q8
	int16_t prev;
	bool armed;			// went below -hyst since the last upward crossing
	int32_t hyst;
	uint32_t pos_q8;		// the block's sample clock, 1/256 samples
	uint32_t last_q8;		// the last upward crossing
	bool have_last;
	uint32_t prev_period;
	uint32_t sum_period, sum_jitter;
	uint16_t periods;
	uint32_t block_n, block_len;
	uint64_t energy;
	uint16_t last_dhz;		// the last block's pitch, 0: no tone (tests, a future learn mode)
	// the sequence
	uint8_t state;
	uint8_t heard;			// blocks since the listening began, up to LATE_BLOCKS + 1
	bool late;			// tone A was on when it did
	uint16_t tone_dhz;		// the tone being timed
	uint16_t blocks, gap;
	int8_t entry;			// IN_B: the department whose B is being timed
} firetone_t;

// Ready for a new channel: no departments, nothing heard
void firetone_init(firetone_t *f, uint32_t rate);
// The departments a 16-byte entry at a time (the radio reads the area in pieces): clear with the channel's selection,
// add each, then ready (0 when none is left)
void firetone_clear(firetone_t *f, uint32_t mask);
bool firetone_add(firetone_t *f, const uint8_t *entry);
uint8_t firetone_ready(firetone_t *f);
// The codeplug area (above) through read(ctx, offset, buf, len) -> bool: the departments channel listens for loaded
// into f (firetone_init first). Returns how many, 0 when the channel listens for none or the area isn't valid.
// checked: the area's CRC already passed for this codeplug (firetone_area_ok), so it isn't read through again
typedef bool (*firetone_read_t)(void *ctx, uint32_t offset, void *buf, uint32_t len);
uint8_t firetone_area_load(firetone_t *f, firetone_read_t read, void *ctx, uint16_t channel, bool checked);
// The channels that listen for departments: FIRETONE_MUTE_* in two bits a channel (channel 1 is bits 1:0 of map[0]),
// FIRETONE_WATCHES for one that doesn't mute, 0 for a channel that doesn't listen. Of a valid area (firetone_area_ok);
// none otherwise
void firetone_area_mutes(firetone_read_t read, void *ctx, uint8_t *map, uint16_t map_bytes);
// The area's header and CRC: true when it is whole (a half-written one listens for nothing)
bool firetone_area_ok(firetone_read_t read, void *ctx);
uint32_t firetone_crc32(uint32_t crc, const uint8_t *p, uint32_t n);
// The receive audio. A department paged: its index + 1 (once per page), else 0
uint8_t firetone_feed(firetone_t *f, const int16_t *pcm, size_t n);
// Forget a tone in progress (the receiver moved, TX), keep the departments
void firetone_reset(firetone_t *f);
// N2UGS DTMF pages: whether the channel listens for any, and the department a whole received string pages (its index
// + 1, 0 none). A string matches a code exactly: "123" doesn't page "1234", "12345" doesn't page "1234"
static inline bool firetone_has_dtmf(const firetone_t *f) { return f->dtmf_mask != 0; }
uint8_t firetone_dtmf_match(const firetone_t *f, const char *s);
// A DTMF page's code as text (FIRETONE_DTMF_MAX + 1 bytes), "" for a two-tone department
void firetone_dtmf_code(const firetone_entry_t *e, char out[FIRETONE_DTMF_MAX + 1]);

#endif
