// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 frames (docs/spec/m17.md, from the M17 Protocol Specification): the link setup frame (LSF), stream frames with
// their LICH, the address encoding and the CRC. Bytes in, channel symbols out, and back: no state, no RTOS call.
//
// A frame is 192 symbols: an 8-symbol sync burst, then 368 payload bits (184 dibits, the first bit of a dibit its
// MSB). Payload: Type 1 bits, plus 4 flush bits, coded by the rate 1/2 K=5 code (G1 = 1 + D^3 + D^4, G2 = 1 + D + D^2
// + D^4, core/fec/conv.h), punctured (P1 for the LSF, P2 for the stream contents), the stream frame's LICH coded by
// Golay (24,12) instead (core/fec/golay.h), then interleaved by pi(x) = (45x + 92x^2) mod 368 and randomized with the
// 46-byte sequence.
#ifndef M17_FRAME_H
#define M17_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define M17_FRAME_SYMS		192
#define M17_FRAME_BYTES		(M17_FRAME_SYMS / 4)
#define M17_SYNC_SYMS		8
#define M17_PAYLOAD_BITS	368
#define M17_LSF_BYTES		30	// DST 6, SRC 6, TYPE 2, META 14, CRC 2
#define M17_LICH_BYTES		6	// a 40-bit chunk of the LSF, then LICH_CNT in bits 7-5
#define M17_STREAM_BYTES	16	// 128 bits per frame: two 3200 bit/s Codec 2 frames
#define M17_CALLSIGN_LEN	9	// base-40 characters an address holds

// Sync bursts (16 bits, 8 outer symbols); the EoT marker repeats its pattern for 40 ms
#define M17_SYNC_LSF		0x55F7u
#define M17_SYNC_BERT		0xDF55u
#define M17_SYNC_STREAM		0xFF5Du
#define M17_SYNC_PACKET		0x75FFu
// N2UGS: the sync burst our packet frames go out with. The specification names both 0x75FF (its sync table) and 0xFF5D
// (its packet section); receive takes either after a packet LSF. make M17_PKT_TX_SYNC=0xFF5Du picks the other
#ifndef M17_PKT_TX_SYNC
#define M17_PKT_TX_SYNC		M17_SYNC_PACKET
#endif
#define M17_SYNC_EOT		0x555Du
#define M17_PREAMBLE_BYTE	0x77u	// +3 -3 +3 -3: ahead of an LSF, ending opposite its first symbol

#define M17_ADDR_BROADCAST	0xFFFFFFFFFFFFull	// a destination only
#define M17_ADDR_MAX		0xEE6B27FFFFFFull	// "........." : the last base-40 address
#define M17_DEST_ALL		"ALL"			// the broadcast address as this firmware shows and stores it

// TYPE (16 bits): bit 0 stream (1) or packet (0), bits 1-2 data type, 3-4 encryption type, 5-6 its subtype (the
// META type without encryption), 7-10 the channel access number, 11 signed stream, 12-15 reserved
#define M17_TYPE_STREAM		0x0001u
#define M17_TYPE_DT(t)		(((t) >> 1) & 3u)
#define M17_DT_DATA		1u
#define M17_DT_VOICE		2u	// 3200 bit/s Codec 2
#define M17_DT_VOICE_DATA	3u	// 1600 bit/s Codec 2 + data
#define M17_TYPE_ENC(t)		(((t) >> 3) & 3u)
#define M17_TYPE_CAN(t)		(((t) >> 7) & 15u)
// Two 3200 bit/s Codec 2 frames of silence: what the encoder makes of silent blocks once settled (m17VoiceTest decodes
// it). All-zero bits are no silence: they decode at speech level
#define M17_C2_SILENCE		{ 0x01, 0x00, 0x09, 0x43, 0x9C, 0xE4, 0x21, 0x08, 0x01, 0x00, 0x09, 0x43, 0x9C, 0xE4, 0x21, 0x08 }
#define M17_TYPE_VOICE(can)	((uint16_t)(M17_TYPE_STREAM | (M17_DT_VOICE << 1) | (((can) & 15u) << 7)))
// Packet Mode: the packet/stream bit clear, data type 01 (data), no encryption
#define M17_TYPE_PACKET(can)	((uint16_t)((M17_DT_DATA << 1) | (((can) & 15u) << 7)))
#define M17_CAN_MAX		15u
// N2UGS: frames of preamble before the LSF, and of EoT at the end, that this firmware transmits (the specification's
// minimum is one of each)
#ifndef M17_TX_PRE_FRAMES
#define M17_TX_PRE_FRAMES	3u
#endif
#ifndef M17_TX_EOT_FRAMES
#define M17_TX_EOT_FRAMES	3u
#endif
// N2UGS: a version 3 TYPE (top nibble the payload, nonzero) in the layout above; an older TYPE unchanged
uint16_t m17_type_from_v3(uint16_t t);

// Packet Mode (docs/spec/m17.md 9): a packet (its data, then a CRC-16 over it, big-endian) goes out in 25-byte chunks,
// one per frame, each followed by a metadata byte: bit 7 EOF, bits 6-2 a counter, bits 1-0 zero. EOF clear: the counter
// is the frame's number (0-31); EOF set: the number of the packet's bytes in this last frame (1-25)
#define M17_PKT_CHUNK		25
#define M17_PKT_FRAME_BYTES	26	// a chunk and its metadata byte
#define M17_PKT_FRAMES_MAX	33	// 32 numbered frames, then the last
#define M17_PKT_MAX		(M17_PKT_FRAMES_MAX * M17_PKT_CHUNK)	// 825: data and CRC
#define M17_PKT_EOF		0x80u

typedef struct {
	uint64_t dst, src;		// 48-bit addresses
	uint16_t type;
	uint8_t meta[14];
} m17_lsf_t;

// The receive side's scratch (soft values of the coded bits, the decoder's decisions): the caller's, so the
// provider's task needs no stack for it
typedef struct {
	int8_t soft[488];
	uint16_t dec[244];
	uint8_t bits[31];
} m17_work_t;

// CRC-16, polynomial 0x5935, initial value 0xFFFF, MSB first, no final XOR
uint16_t m17_crc(const uint8_t *p, size_t n);

// Base-40 call sign (up to 9 characters of A-Z 0-9 - / . and space; lower case reads as upper, anything else as a
// space) to its address, and back. An empty call sign is address 0. The decoder gives "" for 0 and for an address it
// can't spell (above M17_ADDR_MAX), M17_DEST_ALL for the broadcast address
uint64_t m17_addr_encode(const char *cs);
void m17_addr_decode(uint64_t a, char out[M17_CALLSIGN_LEN + 1]);
// A destination as this firmware takes it: M17_DEST_ALL or empty is the broadcast address
uint64_t m17_dest_encode(const char *cs);

// The 30 LSF bytes (CRC included) from fields, and back; unpack is false when the CRC does not hold
void m17_lsf_pack(const m17_lsf_t *l, uint8_t out[M17_LSF_BYTES]);
bool m17_lsf_unpack(const uint8_t in[M17_LSF_BYTES], m17_lsf_t *l);

// A frame's 192 symbols (packed dibits, air_syms.h) from its contents. stream: lsf is the call's LSF (its LICH chunk
// cnt goes out, 0-5), fn the frame number (bit 15 marks the last frame)
void m17_lsf_frame(const uint8_t lsf[M17_LSF_BYTES], uint8_t syms[M17_FRAME_BYTES]);
void m17_stream_frame(const uint8_t lsf[M17_LSF_BYTES], uint8_t cnt, uint16_t fn,
		      const uint8_t data[M17_STREAM_BYTES], uint8_t syms[M17_FRAME_BYTES]);
// A packet frame: 25 bytes and the metadata byte (M17_PKT_*), coded with the 4 flush bits, P3 punctured (7 of 8 kept)
void m17_packet_frame(const uint8_t in[M17_PKT_FRAME_BYTES], uint8_t syms[M17_FRAME_BYTES]);
// The 192 symbols of the EoT marker
void m17_eot_frame(uint8_t syms[M17_FRAME_BYTES]);

// A received frame (sync burst first): hard dibits, and soft values (AIR_SOFT_OUTER for +3) or NULL. The LSF: its
// 30 bytes and the bits the Viterbi decoder corrected, -1 when the CRC does not hold
int m17_lsf_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, uint8_t lsf[M17_LSF_BYTES]);

typedef struct {
	bool lich_ok;			// all four Golay words decoded and LICH_CNT is 0-5
	uint8_t lich[M17_LICH_BYTES];
	uint16_t fn;
	uint8_t data[M17_STREAM_BYTES];
	int errs;			// bits the Viterbi decoder corrected in the stream contents
} m17_stream_t;
void m17_stream_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, m17_stream_t *out);
// A received packet frame: its 26 bytes, and the bits the Viterbi decoder corrected (no CRC of its own: the packet's
// CRC covers the whole packet)
int m17_packet_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, uint8_t out[M17_PKT_FRAME_BYTES]);

#endif
