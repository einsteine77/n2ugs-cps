// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// M17 text in the LSF's META field (N2UGS, CONFIG_M17_META_TEXT; docs/spec/m17.md 10), from the M17 Protocol
// Specification's Text Data META: a control byte, then 13 bytes of text, padded with NULs. A text of up to four blocks
// (52 characters) goes out one block per LSF: the LSF frame carries block 0, and each later LICH superframe the LSF
// with the next block. No state of its own, no RTOS call.
//
// The control byte as this firmware sends it (the layout of the TYPE field it uses, encryption subtype 00 = text):
// bits 7-4 a mask of the message's blocks (0x1, 0x3, 0x7, 0xF), bits 3-0 the bit of this block. The 3.0 draft counts
// instead (bits 7-4 the number of blocks, bits 3-0 this block's number from 1); a byte that is no valid mask but a
// valid count is read that way. A single block is 0x11 in both.
#ifndef M17_META_H
#define M17_META_H

#include <stdbool.h>
#include <stdint.h>

#define M17_META_BYTES		14
#define M17_META_BLOCK		13	// text bytes a block holds
#define M17_META_BLOCKS		4	// blocks this firmware sends and keeps
#define M17_META_TEXT_MAX	(M17_META_BLOCKS * M17_META_BLOCK)	// 52

// The blocks a text (cut to 52) takes: 0 for none (no text META is sent then)
uint8_t m17_meta_text_blocks(const char *text);
// Block k of n of text as the 14 META bytes
void m17_meta_text_block(const char *text, uint8_t n, uint8_t k, uint8_t meta[M17_META_BYTES]);

// Receive: the blocks of one message, gathered from successive LSFs
typedef struct {
	char text[M17_META_TEXT_MAX + 1];	// the message, ASCII (another character as '?'), ended
	uint8_t have, need;			// blocks in hand and needed (bit k: block k), need 0: none yet
} m17_meta_rx_t;

void m17_meta_rx_reset(m17_meta_rx_t *r);
// One LSF's META of a stream in the clear with text META: true when it completed a message (r->text holds it; a
// message of more than 4 blocks is cut to its first 4). A block of another message (another block count) starts over
bool m17_meta_rx(m17_meta_rx_t *r, const uint8_t meta[M17_META_BYTES]);

#endif
