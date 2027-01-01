// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Hytera XPT (eXtended Pseudo Trunk), listen only (docs/spec/dmr-trunking.md 13b): what an XPT site sends, read into the
// terms of the Capacity Plus engine (capplus.h), which follows both. XPT has no control channel either. Its free
// repeater is the rest channel: an idle radio may wait there (Hytera's Follow Free Channel), and every repeater's site
// status lists the calls of the whole site.
//
// There is no public specification of the messages. The layouts are after trunk-recorder-pro (dmr/xpt.rs, checked there
// against recordings of a real site) and dsd-neo, both GPL-3.0; the repeaters' behavior and the ID ranges are from
// Hytera's XPT System Application Notes R5.0. No hardware, no RTOS
#ifndef RFOUNDRY_XPT_H
#define RFOUNDRY_XPT_H

#include <stdbool.h>
#include <stdint.h>

#define XPT_FID		0x68
#define XPT_BANK	6	// timeslots in one status block: bank 0 is LSN 1-6, 1 is 7-12, 2 is 13-18
#define XPT_BANKS	3
#define XPT_GROUP_ALL	255u	// the all-call. Talkgroups are 1-240, emergency groups 250-254

typedef enum { XPT_SLOT_IDLE, XPT_SLOT_UNKNOWN, XPT_SLOT_PRIVATE, XPT_SLOT_GROUP } xpt_slot_t;

typedef struct {
	uint8_t bank;			// 0-2
	uint8_t free;			// the free repeater, 0: none (or not a repeater's number)
	uint8_t state[XPT_BANK];	// xpt_slot_t
	uint8_t id[XPT_BANK];		// a talkgroup; for a private call a hash of its target, no ID
} xpt_status_t;

// A full LC: a voice LC (0, 3) or a call's setup (9), which names where the call is. An XPT ID has 16 bits, and the
// octet above it is something else
typedef struct {
	uint32_t dst, src;
	bool group;
	bool setup;
	uint8_t rep, slot;	// a setup's: repeater 1-8, slot 1-2
	uint8_t free;		// a setup's: the free repeater, 0: none
} xpt_lc_t;

// d: a CSBK, its CRC checked by the caller
bool xpt_status(const uint8_t d[12], xpt_status_t *out);
// lc: the 9 octets of a full LC
bool xpt_lc_parse(const uint8_t lc[9], xpt_lc_t *out);
// A voice LC as ETSI's 24-bit IDs, in place; any other is left alone
void xpt_lc_std(uint8_t lc[9]);
// A 28-bit CACH short LC of an XPT site, and its free repeater (0: none)
bool xpt_slc(uint32_t slc, uint8_t *free);

#endif
