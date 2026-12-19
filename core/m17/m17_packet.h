// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// M17 Packet Mode (docs/spec/m17.md 9, from the M17 Protocol Specification's Packet Mode and its application layer):
// a packet's frames gathered back into the packet, a packet cut into frames, and the SMS protocol. No state of its
// own, no RTOS call: the engine (m17_engine.c) and the host tests use it.
#ifndef M17_PACKET_H
#define M17_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "m17_frame.h"

#define M17_PROTO_RAW		0x00u
#define M17_PROTO_SMS		0x05u	// a NUL-terminated UTF-8 text follows the protocol byte

// Receive: the frames of one packet transmission, in order. buf holds up to M17_PKT_MAX bytes (data and CRC)
typedef struct {
	uint8_t *buf;
	uint16_t len;		// bytes gathered
	uint8_t next;		// the frame number expected next
	bool on;		// a packet LSF opened it; a last frame or an error closes it
} m17_pkt_rx_t;

enum {
	M17_PKT_MORE,		// taken, more to come
	M17_PKT_DONE,		// the last frame: the packet is whole and its CRC holds (m17_pkt_rx_t.len - 2 data bytes)
	M17_PKT_BAD,		// out of order, too long, a bad count or the CRC failed: the packet is dropped
	M17_PKT_IDLE,		// no packet open
};

void m17_pkt_rx_open(m17_pkt_rx_t *r, uint8_t *buf);
// One frame's 26 bytes (m17_packet_decode): M17_PKT_*
uint8_t m17_pkt_rx_frame(m17_pkt_rx_t *r, const uint8_t f[M17_PKT_FRAME_BYTES]);

// Transmit: n data bytes at buf (room for n + 2) get their CRC; the total (n + 2), 0 when n is 0 or too long
uint16_t m17_pkt_seal(uint8_t *buf, uint16_t n);
// Frame k (0..) of a sealed packet of total bytes: its 26 bytes; true while frames follow it
bool m17_pkt_tx_frame(const uint8_t *buf, uint16_t total, uint8_t k, uint8_t out[M17_PKT_FRAME_BYTES]);
uint8_t m17_pkt_frames(uint16_t total);

// SMS: text (up to its NUL, or max bytes) as a packet's data, protocol byte first and the NUL last: the data's length,
// 0 if it does not fit in room. Control characters other than tab and newline go out as spaces
uint16_t m17_sms_encode(const char *text, uint16_t max, uint8_t *out, uint16_t room);
// A received packet's data (protocol byte first, CRC removed): its text for this radio's font in out (ASCII: other
// characters as '?', a UTF-8 sequence as one '?'; tab and newline as space; cut to outlen - 1 bytes, always ended).
// True for an SMS; anything else leaves out empty and returns false
bool m17_sms_decode(const uint8_t *data, uint16_t n, char *out, size_t outlen);

#endif
