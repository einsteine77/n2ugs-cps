// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// NXDN Type-C trunking (docs/spec/nxdn-trunking.md): camp on a site's control channel, read its CAC, follow voice
// channel assignments (VCALL_ASSGN) for our group, every group, or calls to our unit, and come back when the call's
// voice stops. Channel numbers become frequencies through the site's direct frequency assignment (SITE_INFO) or,
// without it, the channel's linear plan. With the transmit side on it also registers (REG_REQ) and, on PTT, asks
// for a voice channel (VCALL_REQ); the assignment to us puts the caller on the voice channel to transmit. Section
// numbers are NXDN TS 1-A's; field positions as the open decoders read them (nxdn-trunking.md 2).
//
// Pure: no RTOS call, no board call. Time comes in as a millisecond tick; tuning and inbound bursts go out through
// the caller's hooks. One task calls everything (the radio task: CAC messages reach it through the caller's queue).
#ifndef RFOUNDRY_NXDN_TRUNK_H
#define RFOUNDRY_NXDN_TRUNK_H

#include <stdbool.h>
#include <stdint.h>

#define NXDN_TRUNK_VOICE_LOST_MS	1000	// no voice frame on the voice channel for this long: back to control
#define NXDN_TRUNK_CALL_MAX_MS		120000	// on a voice channel at most (listening)
#define NXDN_TRUNK_REJOIN_MS		1500	// the call just left: its repeated assignments are not followed again
// The transmit side
#define NXDN_TRUNK_SITE_MS		2000	// on the control channel without SITE_INFO yet: register anyway
#define NXDN_TRUNK_ANSWER_MS		1000	// a request without an answer: sent again
#define NXDN_TRUNK_TRIES		3	// sends of one request
#define NXDN_TRUNK_RETRY_MS		10000	// registration unanswered or refused: the wait before the next round, doubled
#define NXDN_TRUNK_RETRY_MAX		60000
#define NXDN_TRUNK_QUEUE_MS		10000	// a queued voice request: the longest wait for its assignment
#define NXDN_TRUNK_TALK_MAX_MS		(NXDN_TRUNK_CALL_MAX_MS + 10000)	// on our voice channel at most

// Layer 3 (6.4) as the control channel carries them
#define NXDN_MSG_VCALL_REQ	0x01	// inbound; outbound the same type is VCALL_RESP
#define NXDN_MSG_REG		0x20	// REG_REQ inbound, REG_RESP outbound
#define NXDN_CAUSE_VD_ACCEPTED	0x10
#define NXDN_CAUSE_VD_QUEUE_LO	0x30	// 0x30-0x3F: queued
#define NXDN_CAUSE_VD_QUEUE_HI	0x3F

enum { NXDN_TRUNK_OFF, NXDN_TRUNK_CONTROL, NXDN_TRUNK_VOICE };
// Why the last wanted assignment was not followed
enum { NXDN_TRUNK_REFUSE_NONE, NXDN_TRUNK_REFUSE_NO_PLAN, NXDN_TRUNK_REFUSE_REJOIN, NXDN_TRUNK_REFUSE_NO_RX };
// Registration (reg)
enum {
	NXDN_REG_OFF,		// the transmit side is off
	NXDN_REG_IDLE,		// to register once the control channel is heard
	NXDN_REG_WAIT,		// REG_REQ sent, waiting for REG_RESP
	NXDN_REG_READY,		// registered
	NXDN_REG_DENIED,	// refused (cause): tried again later
	NXDN_REG_RETRY,		// no answer: tried again later
};
// A voice request (req)
enum {
	NXDN_REQ_IDLE,
	NXDN_REQ_WAIT,		// VCALL_REQ sent (or to be sent), waiting for the assignment
	NXDN_REQ_QUEUED,	// the site queued it
	NXDN_REQ_TALK,		// assigned: on our voice channel, talk_hz is where to transmit
	NXDN_REQ_DENIED,	// refused (cause)
	NXDN_REQ_TIMEOUT,	// no answer, or queued too long
	NXDN_REQ_NO_CHAN,	// assigned a channel whose frequencies can't be known
};
// nxdn_trunk_can_talk
enum { NXDN_TALK_OK, NXDN_TALK_OFF, NXDN_TALK_NO_CC, NXDN_TALK_NOT_REG };

typedef struct {
	uint32_t cc_hz;		// the control channel
	uint32_t cc_tx_hz;	// its inbound frequency (where bursts go); 0 = cc_hz
	uint32_t base_hz;	// channel numbers without DFA: base_hz + number x spacing_hz; 0 none
	uint32_t spacing_hz;
	uint16_t group;		// the group followed, 0 none
	uint16_t unit_id;	// ours: individual calls to it are followed; the source of what we send
	bool all_groups;	// every group call of the site
	// The transmit side
	bool tx;		// register and ask for voice channels (unit_id set)
	uint16_t talk_dst;	// what PTT calls: a group, or a unit with talk_unit
	bool talk_unit;
	bool rate9600;		// the voice option asked for
} nxdn_trunk_cfg_t;

typedef struct {
	bool (*tune)(uint32_t hz, void *ctx);	// false: the receiver refused the frequency
	// One inbound burst on hz: msg is a long CAC message (NXDN_LCAC_MSG_BYTES). False: it can't go now (sent again
	// at the next try)
	bool (*send)(uint32_t hz, const uint8_t *msg, void *ctx);
	void *ctx;
	nxdn_trunk_cfg_t cfg;
	uint8_t state;		// NXDN_TRUNK_*
	uint8_t refused;	// NXDN_TRUNK_REFUSE_* of the last wanted assignment not followed
	bool site_known;	// SITE_INFO heard: dfa, step and base below are the site's
	bool dfa;
	uint8_t step, base;
	uint32_t location;	// the site's location ID (24 bits)
	uint32_t t_state, t_heard, t_left, t_cc;
	// The call followed (now, or last)
	uint32_t voice_hz;
	uint16_t chan, dst, src;
	bool unit_call;
	uint16_t left_chan, left_dst;
	// The transmit side
	uint8_t reg, req;	// NXDN_REG_*, NXDN_REQ_*
	uint8_t cause;		// the last refusal's cause
	uint8_t tries;
	bool sent;		// the pending request went: waiting for its answer
	bool ptt;
	uint32_t t_sent, t_req, backoff;
	uint32_t talk_hz;	// our voice channel's transmit frequency
	uint32_t msgs, assigns, follows, refusals, voice_lost, call_max;
	uint32_t assigned_hz;	// last grant derived RF, 0 when there is no plan
	uint16_t assigned_chan;	// channel number or outbound frequency number
	uint32_t reg_tx, reg_ok, req_tx, req_ok, denials, timeouts, send_fail;
} nxdn_trunk_t;

// Tune to the control channel and listen there
void nxdn_trunk_begin(nxdn_trunk_t *t, const nxdn_trunk_cfg_t *cfg, bool (*tune)(uint32_t hz, void *ctx),
		      bool (*send)(uint32_t hz, const uint8_t *msg, void *ctx), void *ctx, uint32_t now);
void nxdn_trunk_end(nxdn_trunk_t *t);
// A CAC message (NXDN_CAC_MSG_BYTES) from the control channel
void nxdn_trunk_msg(nxdn_trunk_t *t, const uint8_t *msg, uint32_t now);
// At least every 100 ms. rx_active: the engine is receiving a call (voice is coming on the channel tuned)
void nxdn_trunk_tick(nxdn_trunk_t *t, bool rx_active, uint32_t now);
// The frequency of an assignment's channel field (its message), 0 when it can't be known (tests and the view)
uint32_t nxdn_trunk_chan_hz(const nxdn_trunk_t *t, const uint8_t *msg);

// ── The transmit side (cfg.tx) ──
uint8_t nxdn_trunk_can_talk(const nxdn_trunk_t *t);	// NXDN_TALK_*
// PTT pressed: a VCALL_REQ for cfg.talk_dst goes out (from a voice channel heard, back to control first); released
// before the assignment: dropped
void nxdn_trunk_ptt(nxdn_trunk_t *t, bool down, uint32_t now);
// Our transmission on the assigned channel ended (or never started): back to the control channel
void nxdn_trunk_talk_end(nxdn_trunk_t *t, uint32_t now);

#endif
