// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// NXDN conventional voice on a channel (docs/spec/nxdn.md 7): the call layer (nxdn.h) on an air interface session
// (core/air/air_session.h). The radio core begins it on an NXDN channel and ends it on leaving; in between it
// receives calls, hands their voice frames to a sink, and transmits when the radio core says so. No RTOS call: the
// radio core's task and the provider's task use it as air_session.h describes, voice frames cross to and from the
// audio side through the caller's hooks.
#ifndef RFOUNDRY_NXDN_ENGINE_H
#define RFOUNDRY_NXDN_ENGINE_H

#include "nxdn.h"
#include "../air/air_session.h"

typedef struct {
	// Receive, from the provider's task. start: a call we take began (its fields may still fill in: update). voice:
	// a 72-bit VCH as on air, descrambled; its FEC (the same as DMR's voice frames) is the voice path's
	void (*rx_start)(const nxdn_call_t *c, void *ctx);
	void (*rx_update)(const nxdn_call_t *c, void *ctx);
	void (*rx_voice)(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx);
	void (*rx_end)(void *ctx);
	// Trunked: a control channel message (CAC, NXDN_CAC_MSG_BYTES) of our RAN, from the provider's task. NULL: the
	// receiver drops control channel frames
	void (*rx_cac)(const uint8_t *msg, void *ctx);
	// Transmit, from the provider's task: the next 72-bit voice frame with its FEC, false when none is ready. NULL:
	// every frame is `silence`
	bool (*tx_voice)(uint8_t ehr[NXDN_EHR_BYTES], void *ctx);
#if CONFIG_NXDN_SCRAMBLER
	// Seed for this key ID, or 0 when unavailable. Valid IDs are 0–63; seeds are 1–32767.
	uint16_t (*scramble_key)(uint8_t id, void *ctx);
#endif
#if CONFIG_AIR_AES
	// An encrypted transmission is about to start (cfg.aes_tx), from the task that starts it: an IV that no
	// transmission with the key has had before (NXDN_IV_BYTES). False: none can be made, PTT is refused
	bool (*tx_iv)(uint8_t iv[8], void *ctx);
#endif
} nxdn_engine_hooks_t;

typedef struct {
	bool dpmr_rx;		// standard dPMR conventional voice on a dedicated receive-only memory
	bool rate9600;		// 9600 bit/s, 12.5 kHz (EHR voice); else 4800 bit/s, 6.25 kHz
	uint8_t rx_ran;		// NXDN_RAN_ANY: every system's calls
	uint8_t tx_ran;
	// Which calls of our RAN are played: 0 every one (RAN squelch), or only group calls to this group, calls to all
	// (NXDN_ID_ALL) and individual calls to unit_id (TS 1-B 4.1.7)
	uint16_t rx_gid;
	uint16_t unit_id;	// ours: the source of what we send
	uint8_t tx_call_type;	// NXDN_CALL_GROUP or NXDN_CALL_INDIVIDUAL
	uint16_t tx_dst;	// the group or unit we call
	bool emergency;
	bool trunk;		// a trunked traffic channel: what we send is RTCH, not RDCH
	const uint8_t *silence;	// a voice frame of silence (NXDN_EHR_BYTES), from the vocoder
	bool repeater;		// W2WFP: what we send is RTCH (as a Kenwood in repeat mode), else RDCH: the channel's setting
	bool split;		// W2WFP: TX and RX frequencies differ (a repeater channel): the header goes three times
	// W2WFP (w2wfp.md 23): the alias sent with our calls (Kenwood format), alias_len 0: none
	char alias[NXDN_ALIAS_CHARS];
	uint8_t alias_len;
#if CONFIG_NXDN_SCRAMBLER
	uint8_t scramble_kid;	// the key ID advertised in a scrambled transmission
	bool scramble_tx;	// refuse PTT if the key is missing or the channel is trunked
#endif
#if CONFIG_AIR_AES
	const uint8_t *aes_key;	// this channel's AES-256 key (32 octets, valid while the engine runs), or NULL
	uint8_t aes_kid;	// its key id (6 bits): calls encrypted with another one stay silent
	bool aes_tx;		// what we send is encrypted with it. Without the key PTT is refused: never clear instead
#endif
} nxdn_engine_cfg_t;

typedef struct {
	bool rx_active;		// a call is being received (whether or not it is played)
	bool rx_played;
	nxdn_call_t rx;		// its fields; kept after it ends (the last call heard)
	uint8_t tx;		// air_tx_state_t
	uint32_t rx_calls, tx_calls;
	uint32_t tx_filler;	// silence frames sent because the encoder had none ready
} nxdn_engine_view_t;

typedef struct {
	air_session_t session;
	const air_mode_t *mode;
	nxdn_call_rx_t rx;
	nxdn_call_tx_t tx;
	nxdn_engine_cfg_t cfg;
	nxdn_engine_hooks_t hooks;
#if CONFIG_AIR_AES
	uint8_t aes_key[32];		// room for the channel's key, which the radio core loads (cfg.aes_key points here)
#endif
	void *ctx;
	volatile bool tx_stop;		// the radio core let go: end at the next frame boundary
	bool tx_ended;			// ... and the call layer knows
	uint8_t dpmr_next_fn;	// odd numbered CCH expected after the last FS2
	bool played;			// the call in hand passes the squelch
	volatile bool recheck;		// nxdn_engine_set changed what passes it
	volatile uint8_t seq;		// odd while the provider's task writes view
	nxdn_engine_view_t view;
	uint8_t frame[NXDN_FRAME_BYTES];	// the framer's frame buffer ...
	int8_t soft[NXDN_FRAME_SYMS];		// ... and its soft values, for the Viterbi decoder
} nxdn_engine_t;

extern const air_mode_t dpmr_rx_mode;

// The mode for a rate
const air_mode_t *nxdn_engine_mode(bool rate9600);
// What the board's provider gives NXDN at a rate: AIR_FIT_xxx, 0 = this board can't
uint32_t nxdn_engine_fit(const hal_air_t *air, bool rate9600);
// Start on the tuned channel (the board in its digital mode, its DMR stack stopped). False: no provider, no fit
bool nxdn_engine_begin(nxdn_engine_t *e, const hal_air_t *air, const nxdn_engine_cfg_t *cfg,
		       const nxdn_engine_hooks_t *hooks, void *ctx);
void nxdn_engine_end(nxdn_engine_t *e);
// The receiver is on a new frequency: what it held is dropped
void nxdn_engine_retuned(nxdn_engine_t *e);
// Change what is received and sent while running (a RAN or group change that needs no retune; not the rate). Not
// while transmitting
void nxdn_engine_set(nxdn_engine_t *e, const nxdn_engine_cfg_t *cfg);

// Transmit (the radio core's task). prepare: the preamble and first frame are queued; then hal_radio_t.tx(), then
// go. stop: the operator let go: the frame on air is finished and a release frame sent. state: AIR_TX_DONE = switch
// the transmitter off (hal_radio_t.tx_off), then clear
bool nxdn_engine_tx_prepare(nxdn_engine_t *e);
bool nxdn_engine_tx_go(nxdn_engine_t *e);
// Trunking: one inbound control channel burst with msg (NXDN_LCAC_MSG_BYTES) on the TX RAN, primed as prepare does;
// then hal_radio_t.tx() on the control channel's inbound frequency and go. False: not idle, no transmit fit
bool nxdn_engine_tx_burst(nxdn_engine_t *e, const uint8_t *msg);
void nxdn_engine_tx_stop(nxdn_engine_t *e);
void nxdn_engine_tx_abort(nxdn_engine_t *e);
air_tx_state_t nxdn_engine_tx_state(const nxdn_engine_t *e);
void nxdn_engine_tx_clear(nxdn_engine_t *e);

// A copy of the state for the radio core's task
void nxdn_engine_view(const nxdn_engine_t *e, nxdn_engine_view_t *out);

#endif
