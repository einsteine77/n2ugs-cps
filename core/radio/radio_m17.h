// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 on a channel, the radio core's side (docs/spec/m17.md 6): the engine (core/m17/m17_engine.h) on the memory it
// runs in, its stream contents to and from the Codec 2 voice path (core/m17/m17_voice.h), the channel's M17
// parameters, and a compact view for the radio view. radio_sm.c decides when M17 runs and keys the transmitter
// (radio_air.h); nothing here keys it.
//
// A stored M17 channel's parameters are its own (CAN and destination, docs/spec/m17.md 5); the VFO and a channel
// whose mode was changed to M17 for now take the RAM settings (CAN 0, destination ALL). The source is the radio-wide
// record's call sign, else the radio's name.
#ifndef RADIO_M17_H
#define RADIO_M17_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "codeplug/codeplug.h"
#include "m17/m17_frame.h"
#include "m17/m17_meta.h"

// The settings (RAM only, reset at start-up): the VFO's
typedef struct {
	uint8_t can;				// 0-15
	char dest[M17_CALLSIGN_LEN + 1];	// "ALL" when unset
} radio_m17_settings_t;

// view flags
#define RADIO_M17_ON		0x01u	// the engine runs on this channel
#define RADIO_M17_RX		0x02u	// a call is being received
#define RADIO_M17_PLAYED	0x04u	// ... and passes the squelch (its voice plays)
#define RADIO_M17_LATE		0x08u	// ... was entered without its LSF
#define RADIO_M17_SLOW		0x10u	// Codec 2 can't keep up on this core: voice off, PTT refused (m17VoiceSlow)

// N2UGS: why a call heard is not played (radio_m17_view_t.why)
enum {
	RADIO_M17_WHY_NONE,		// played, or no call
	RADIO_M17_WHY_NO_LSF,		// its LSF is not known yet (late entry still collecting the LICH)
	RADIO_M17_WHY_CAN,		// another CAN
	RADIO_M17_WHY_DATA,		// a packet, or not 3200 bit/s voice
	RADIO_M17_WHY_ENC,		// encrypted
};

// N2UGS: the M17 receive counters the Diagnostics screen shows, since the channel's engine started (saturated). Not
// part of the view's change test: they move every frame and must not redraw Home that often
typedef struct {
	uint16_t calls, frames, rejects;	// the engine: calls heard, stream frames decoded, calls kept silent
	uint16_t lsf_ok, lsf_late, lsf_bad;	// LSFs read, rebuilt (late entry), failed
	uint16_t played, underruns, overflows;	// the voice path: calls played, blocks with nothing queued, frames dropped
	uint16_t dec_t10;			// Codec 2's latest 20 ms decode, tenths of a millisecond
} radio_m17_diag_t;

// The radio view's part (radio_view_t.m17): the call heard now, or the last one
typedef struct {
	uint8_t flags;		// RADIO_M17_*
	uint8_t tx;		// air_tx_state_t of the engine
	uint8_t can;		// the CAN of the call heard
	uint8_t tx_can;		// the CAN in force for transmission
	uint16_t fit;		// what the board's provider gives M17 (AIR_FIT_*), 0: nothing
	// Codec 2's time for one 20 ms block, the longest measured, in tenths of a millisecond (0: not measured yet)
	uint16_t enc_t10, dec_t10;
	char src[M17_CALLSIGN_LEN + 1];		// the call heard's source
	char dst[M17_CALLSIGN_LEN + 1];		// its destination
	char talk[M17_CALLSIGN_LEN + 1];	// what PTT calls
	uint8_t why;		// N2UGS: RADIO_M17_WHY_* for the call heard now
	uint8_t text_seq;	// N2UGS: moves on with each META text heard (radio_m17_text)
	radio_m17_diag_t diag;	// N2UGS: last, outside the change test (radio_m17_poll)
} radio_m17_view_t;

#if CONFIG_M17
#include "radio/radio_air.h"
#include "hal_audio.h"

extern const radio_air_ops_t radio_m17_air;

void radio_m17_init(const hal_audio_t *audio);
// The board's provider gives M17 something (receive or transmit; any task)
bool radio_m17_fits(void);
uint32_t radio_m17_fit(void);
// A channel read from the codeplug, as the radio runs it: a live M17 channel (kind 7) becomes RADIO_MODE_M17 where the
// board carries M17 and its frequency allows a digital mode. False: left as read (parked)
bool radio_m17_take(channel_t *ch);
void radio_m17_settings(radio_m17_settings_t *out);
void radio_m17_set_settings(const radio_m17_settings_t *s);
// Radio task. begin: the board tuned in its digital mode, its DMR stack stopped. number: the stored channel ch is (0:
// the VFO). False: no provider or no fit (M17 then receives nothing and refuses PTT)
bool radio_m17_begin(const channel_t *ch, uint16_t number);
void radio_m17_end(void);
bool radio_m17_running(void);
void radio_m17_retuned(void);
// The parameters changed: the engine takes them (not while transmitting)
void radio_m17_apply(const channel_t *ch, uint16_t number);
// Digital monitor: while on, every CAN plays. Taken by the next begin or apply
void radio_m17_monitor(bool on);
// Every tick: the view. True when it changed
bool radio_m17_poll(radio_m17_view_t *v);
#if CONFIG_M17_META_TEXT
// N2UGS: the META texts heard with M17 voice (docs/spec/m17.md 10), newest first, one per caller: i 0.. (any task).
// False past the last
#define RADIO_M17_TEXTS		4
bool radio_m17_text(uint8_t i, char call[M17_CALLSIGN_LEN + 1], char text[M17_META_TEXT_MAX + 1]);
#endif
#if CONFIG_M17_PACKET
// N2UGS: the longest M17 text message kept and sent: what the Messages store it shares with APRS holds (M17 carries
// up to 821; a longer one heard is cut)
#define RADIO_M17_SMS_MAX	67
// N2UGS: an M17 text message (docs/spec/m17.md 9). queue (any task, through radio_req_m17_sms): the message to send,
// false while one waits; cancel drops it. take (radio task): the waiting message staged as the next transmission's
// packet when can_send, and filed in the inbox as sent (or as failed). True: staged
bool radio_m17_sms_queue(const char *to, const char *text);
void radio_m17_sms_cancel(void);
bool radio_m17_sms_take(bool can_send, uint32_t now_ms);
#endif
#endif

#endif
