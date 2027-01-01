// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Motorola Capacity Plus, listen only (docs/spec/dmr-trunking.md 13a). Ported from W2WFP's radioworks
// (core/dmr/trunk/cp_ms.{h,c}, github.com/w2wfp/radioworks, MIT) and changed for the N2UGS fork.
//
// A Capacity Plus site has no control channel. Its idle radios wait on a rest channel, a call starts there, and the rest
// channel moves to another repeater. The engine finds the rest channel, moves with it, follows the wanted calls and
// comes back. It is the Tier III engine's inner part for a system with T3_OPT_CAPACITY_PLUS (t3_ms.c): that one keeps
// the radio core's view of it (hunting, camped, following). No hardware, no RTOS, no codeplug.
//
// There is no public specification: the layouts are W2WFP's and SDRTrunk's readings of recorded systems. Changed from
// the original: a hunt waits longer than the beacon's period; what is heard just after a retune is left out; a call's
// slot is the one it was heard on; a new call isn't held off by the one before; another talkgroup taking the followed
// slot ends the following; each slot has its own status assembler; a restricted access site's LCs are read. Left out:
// the site list and roaming (one system per site), leaving a weak site
#ifndef RFOUNDRY_CAPPLUS_H
#define RFOUNDRY_CAPPLUS_H

#include <stdbool.h>
#include <stdint.h>

#define CAP_LSN_MAX		16	// logical slot numbers: 2n - 1 and 2n are slots 1 and 2 of repeater n
#define CAP_REP_MAX		8
#define CAP_FID			0x10
#define CAP_SEG_OCTETS		7	// activity octets in one site status block
#define CAP_SEG_MAX		56	// ... in a whole status

// Options
#define CAP_OPT_PRIVATE		0x01	// follow private calls to own_id
#define CAP_OPT_XPT		0x02	// a Hytera XPT site (xpt.h), its free repeater taken as the rest channel (GPL fork)

#define CAP_DWELL_MS		2600	// hunting: time on a repeater. The rest channel's beacon comes every 2 s
#define CAP_NOSIG_MS		5000	// nothing of Capacity Plus on the rest channel this long: hunt
#define CAP_XPT_NOSIG_MS	20000	// ... of XPT: an idle repeater's beacon may be set to every 18 s, and any repeater names the free one
#define CAP_SETTLE_MS		60	// after a retune: what is heard before this belongs to the old channel
#define CAP_GAP_MS		2500	// following: no voice this long, and no terminator: back
#define CAP_HANG_MS		4000	// ... after a terminator: the reply's time
#define CAP_CALL_MAX_MS		300000
#define CAP_REGRANT_MS		2000	// a status may still list the call just left: not followed again this soon
#define CAP_STATUS_GAP_MS	600	// between the blocks of one status

typedef enum { CAP_HUNT, CAP_REST, CAP_CALL } cap_state_t;

typedef struct {
	uint8_t have;		// bit n - 1: repeater n is programmed
	uint8_t cc[CAP_REP_MAX];
	uint8_t opts;		// CAP_OPT_*
	uint32_t own_id;
	bool (*wants)(const void *ctx, uint32_t tg);	// follow this talkgroup?
	const void *ctx;
} cap_cfg_t;

typedef struct {
	uint8_t lsn;
	uint8_t slot;
	uint32_t dst, src;	// src 0: not known (joined from a site status)
	bool group;
} cap_call_t;

// A voice LC as Capacity Plus sends it: a call's grant (FLCO 4, 7) or its continuation (0, 3; 32, 35 at a site with
// restricted access)
typedef struct {
	uint32_t dst, src;	// a talkgroup has 8 bits, a radio 16 (or the all-call ID)
	bool group;
	uint8_t rest;		// a grant's: the rest channel from now on, else 0
} cap_lc_t;

typedef struct {
	cap_cfg_t cfg;
	cap_state_t state;
	uint8_t tuned;		// repeater 1-8, 0 = none yet
	uint8_t tuned_slot;	// 0 = both
	uint8_t rest;		// the rest channel's LSN, 0 = not known
	bool retune;		// for the next cap_ms_poll
	bool hunting_on;	// a hunt is on a repeater already
	uint32_t tuned_ms;
	uint32_t last_ms;	// something of Capacity Plus heard
	struct {
		bool open;
		uint8_t len, rest;
		uint32_t ms;
		uint8_t d[CAP_SEG_MAX];
	} seg[2];		// a site status being put together, per slot
	cap_call_t call;
	uint32_t call_ms, voice_ms, end_ms;	// end_ms 0: no terminator since the last voice
	uint8_t others;		// signs of another call on the followed slot
	cap_call_t left;	// the last call left (lsn 0: none), when, and whether the user left it
	uint32_t left_ms;
	bool left_user;
	uint32_t msgs, calls, unmapped, hunts, returns;
} cap_ms_t;

// The parsers. lc: the 9 octets of a full LC. d: a CSBK, its CRC checked by the caller
bool cap_lc_parse(const uint8_t lc[9], cap_lc_t *out);
// The same LC as an ETSI group (FLCO 0) or private (3) call's, in place; any other is left alone
void cap_lc_std(uint8_t lc[9]);
// 28-bit CACH short LC: the rest channel's LSN, 0 when it isn't a rest channel announcement
uint8_t cap_slc_rest(uint32_t slc);

void cap_ms_start(cap_ms_t *ms, const cap_cfg_t *cfg, uint32_t now);
void cap_ms_slc(cap_ms_t *ms, uint32_t now, uint32_t slc);
void cap_ms_csbk(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, const uint8_t d[12]);
// Any other burst heard, an idle one's too: a sign of life. A modem may report a short LC only when it changes, so a rest
// channel that stays where it is may say nothing else
void cap_ms_alive(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc);
// A voice LC heard: a header's (sure: Reed-Solomon checked) or an embedded one (5 check bits)
void cap_ms_lc(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool sure);
// Whether an LC only tells where a call is (an XPT setup, often in a terminator's burst): no voice, and no call's end
bool cap_ms_setup(const cap_ms_t *ms, const uint8_t lc[9]);
// A voice burst or header; end: a terminator
void cap_ms_voice(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, bool end);
// Whether a voice burst belongs to the call followed (the only ones to play)
bool cap_ms_plays(const cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc);
// The user leaves the call: not joined again while the site still lists it
void cap_ms_leave(cap_ms_t *ms, uint32_t now);
// Every 10-30 ms. True: tune to repeater *rep and listen to *slot (0: both)
bool cap_ms_poll(cap_ms_t *ms, uint32_t now, uint8_t *rep, uint8_t *slot);

#endif
