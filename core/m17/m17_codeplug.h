// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 channels in the codeplug (docs/spec/m17.md 5): the parameter block of a channel of kind 7 and the radio-wide
// record (the source call sign). Bytes in, values out. Built with CONFIG_M17
#ifndef M17_CODEPLUG_H
#define M17_CODEPLUG_H

#include <stdbool.h>
#include <stdint.h>
#include "codeplug/codeplug.h"
#include "m17/m17_frame.h"

#define M17_CP_CONV_LEN		10u	// byte 0 bits 0-3 CAN, bits 4-7 0; bytes 1-9 the destination
#define M17_CP_IDENTITY_LEN	9u	// the source call sign
#define M17_CP_CAN_MASK		0x0Fu

typedef struct {
	uint8_t can;				// channel access number, 0-15: what is sent and what is played
	char dest[M17_CALLSIGN_LEN + 1];	// NUL-terminated, M17_DEST_ALL (broadcast) when unset
} m17_conv_t;

// 9 ASCII characters, space padded; a byte outside the printable range reads as a space, trailing spaces are trimmed
void m17_callsign_pack(const char *s, uint8_t out[M17_CALLSIGN_LEN]);
void m17_callsign_unpack(const uint8_t b[M17_CALLSIGN_LEN], char out[M17_CALLSIGN_LEN + 1]);
// len bytes of a block (a short one, or none, takes the defaults: CAN 0, destination ALL); never fails
void m17_conv_decode(const uint8_t *b, int len, m17_conv_t *out);
void m17_conv_encode(const m17_conv_t *c, uint8_t out[M17_CP_CONV_LEN]);
// The source call sign: the radio-wide record's, else the radio's name (the CPS call sign), upper case
void m17_source_load(char out[M17_CALLSIGN_LEN + 1]);
// Channel number's block from its tag (read by codeplug_channel): false when it isn't a live M17 channel
bool m17_conv_load(uint16_t number, const channel_t *ch, m17_conv_t *out);
// Write ch at number as an M17 channel with conv's block (channel-modes.md 2.4), as ysf_conv_save: the VFO or a mode
// changed for now made a stored channel, or the channel editor's block
bool m17_conv_save(uint16_t number, const channel_t *ch, const m17_conv_t *conv);

#endif
