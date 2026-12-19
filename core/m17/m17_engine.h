// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 stream mode voice on a channel (docs/spec/m17.md): the frames (m17_frame.h) on an air interface session
// (core/air/air_session.h), as the NXDN and YSF engines. The radio core begins it on an M17 channel and ends it on
// leaving; in between it receives calls, hands their stream contents to a sink, and transmits when the radio core says
// so. No RTOS call: the radio core's task and the provider's task use it as air_session.h describes; the stream
// contents (two 3200 bit/s Codec 2 frames each) cross to and from the audio side through the caller's hooks.
#ifndef M17_ENGINE_H
#define M17_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "air/air_session.h"
#include "m17_frame.h"
#if CONFIG_M17_PACKET
#include "m17_packet.h"
#endif
#if CONFIG_M17_META_TEXT
#include "m17_meta.h"
#endif

#define M17_CAN_ANY		0xFFu	// rx_can: every channel access number

// A call as the radio glue sees it
typedef struct {
	bool have_lsf;			// the LSF is known: from its frame, or rebuilt from six LICH chunks
	bool late;			// ... rebuilt (no LSF frame heard)
	uint16_t type;			// its TYPE
	char src[M17_CALLSIGN_LEN + 1];
	char dst[M17_CALLSIGN_LEN + 1];	// M17_DEST_ALL for the broadcast address
	uint32_t frames;		// stream frames of this call
} m17_call_t;

typedef struct {
	uint8_t rx_can;			// M17_CAN_ANY, or 0-15: calls with another CAN stay silent
	uint8_t tx_can;
	uint64_t src, dst;		// the addresses sent (m17_addr_encode, m17_dest_encode)
	const char *meta_text;		// N2UGS (CONFIG_M17_META_TEXT): the text sent in the META of voice, NULL or "" none;
					// the caller's, unchanged while the engine runs with it
} m17_engine_cfg_t;

typedef struct {
	// Receive, from the provider's task. start: a call we take began. voice: one stream frame's 16 bytes (two
	// Codec 2 frames, 40 ms)
	void (*rx_start)(const m17_call_t *c, void *ctx);
	void (*rx_voice)(const uint8_t data[M17_STREAM_BYTES], void *ctx);
	void (*rx_end)(void *ctx);
	// Transmit, from the provider's task: the next 16 bytes, false when none are ready. NULL: every frame is silent
	bool (*tx_voice)(uint8_t data[M17_STREAM_BYTES], void *ctx);
	// N2UGS (CONFIG_M17_PACKET), from the provider's task: a packet received whole with its CRC holding, of our CAN
	// (or any): its data without the CRC, protocol byte first. c: its LSF's fields
	void (*rx_packet)(const m17_call_t *c, const uint8_t *data, uint16_t n, void *ctx);
	// N2UGS (CONFIG_M17_META_TEXT), from the provider's task: a call's META text received whole (m17_meta.h)
	void (*rx_text)(const m17_call_t *c, const char *text, void *ctx);
} m17_engine_hooks_t;

typedef struct {
	bool rx_active;			// a call is being received (whether or not it is played)
	bool rx_played;
	m17_call_t rx;			// its fields; kept after it ends (the last call heard)
	uint8_t tx;			// air_tx_state_t
	uint32_t rx_calls, tx_calls;
	uint32_t rx_frames;		// stream frames decoded
	uint32_t rx_rejects;		// calls the CAN, data type or encryption kept silent
	uint32_t lsf_ok, lsf_late;	// N2UGS: LSFs taken from their frame, and rebuilt from LICH chunks (late entry)
	uint32_t lsf_bad;		// N2UGS: LSF sync bursts heard whose frame failed its FEC or CRC
	uint32_t tx_filler;		// silent frames sent because the encoder had none ready
	uint32_t pkt_ok, pkt_bad;	// N2UGS: packets received whole, and dropped (order, count or CRC)
} m17_engine_view_t;

typedef struct {
	air_session_t session;
	m17_engine_cfg_t cfg;
	m17_engine_hooks_t hooks;
	void *ctx;
	// Receive: what the head hook decoded of the frame in hand, for rx_frame
	m17_work_t work;
	uint8_t kind;			// sync burst of the frame in hand (M17_SYNC_*), 0 none
	bool locked;			// the head hook took a frame since the last loss
	uint8_t lsf[M17_LSF_BYTES];	// the call's LSF
	uint8_t acc[M17_LSF_BYTES];	// LICH chunks of a late entry ...
	uint8_t acc_mask;		// ... which of the six are in
	m17_stream_t st;
	bool in_call, played;
	volatile bool recheck;		// m17_engine_set changed what passes the squelch
	m17_call_t call;
	// Transmit
	uint8_t tx_lsf[M17_LSF_BYTES];
	uint8_t tx_syms[M17_FRAME_BYTES];	// the frame being queued
	uint16_t tx_pos;		// its next symbol; M17_FRAME_SYMS: a new one is due
	uint8_t tx_phase;		// preamble, LSF, stream, EoT, done
	uint8_t tx_rep;			// N2UGS: preamble / EoT frames still to send in this phase
	uint16_t tx_fn;
	volatile bool tx_stop;		// the radio core let go: the next frame is the last
	volatile uint8_t seq;		// odd while the provider's task writes view
	m17_engine_view_t view;
#if CONFIG_M17_META_TEXT
	// N2UGS: META text. Receive: the call's blocks; transmit: the LSF's fields, and the blocks of the text sent
	m17_meta_rx_t meta;
	m17_lsf_t tx_l;
	uint8_t tx_meta_n;
#endif
#if CONFIG_M17_PACKET
	// N2UGS: Packet Mode. Receive: the packet being gathered (opened by a packet LSF); transmit: one staged by
	// m17_engine_tx_packet, sent instead of voice by the next transmission
	uint8_t pkt_frame[M17_PKT_FRAME_BYTES];
	m17_pkt_rx_t prx;
	uint8_t prx_buf[M17_PKT_MAX];
	bool tx_pkt;
	uint8_t tx_pkt_k;
	uint16_t tx_pkt_len;
	uint64_t tx_pkt_dst;
	uint8_t tx_pkt_buf[M17_PKT_MAX];
#endif
	uint8_t frame[M17_FRAME_BYTES];	// the framer's frame buffer ...
	int8_t soft[M17_FRAME_SYMS];	// ... and its soft values
} m17_engine_t;

extern const air_mode_t m17_air_mode;

// What the board's provider gives M17: AIR_FIT_xxx, 0 = this board can't
uint32_t m17_engine_fit(const hal_air_t *air);
bool m17_engine_begin(m17_engine_t *e, const hal_air_t *air, const m17_engine_cfg_t *cfg,
		      const m17_engine_hooks_t *hooks, void *ctx);
void m17_engine_end(m17_engine_t *e);
void m17_engine_retuned(m17_engine_t *e);
// Change what is received and sent while running. Not while transmitting
void m17_engine_set(m17_engine_t *e, const m17_engine_cfg_t *cfg);

// Transmit (the radio core's task), as nxdn_engine.h: prepare queues the preamble and the LSF, go after
// hal_radio_t.tx(); stop: the next stream frame is the last, then the EoT marker
bool m17_engine_tx_prepare(m17_engine_t *e);
bool m17_engine_tx_go(m17_engine_t *e);
void m17_engine_tx_stop(m17_engine_t *e);
void m17_engine_tx_abort(m17_engine_t *e);
air_tx_state_t m17_engine_tx_state(const m17_engine_t *e);
void m17_engine_tx_clear(m17_engine_t *e);

void m17_engine_view(const m17_engine_t *e, m17_engine_view_t *out);

#if CONFIG_M17_PACKET
// N2UGS: the next transmission is this packet (n data bytes, protocol byte first; the CRC is added) to dst instead
// of voice: preamble, a packet LSF, its frames, the EoT, then AIR_TX_DONE by itself. Radio core's task, before
// m17_engine_tx_prepare, while idle. False: too long, or busy
bool m17_engine_tx_packet(m17_engine_t *e, uint64_t dst, const uint8_t *data, uint16_t n);
bool m17_engine_tx_is_packet(const m17_engine_t *e);
#endif

#endif
