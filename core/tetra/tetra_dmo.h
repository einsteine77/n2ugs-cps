// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA direct mode (DMO, EN 300 396-3 to -5): who talks to whom on a channel without a network, directly or through a
// repeater or gateway, and its traffic timeslots. Receive only. Nothing is decrypted, and messages (SDS) are not read.
// Ported from portapack-tetra (pyopower), checked there against libtetra
#ifndef TETRA_DMO_H
#define TETRA_DMO_H

#include "tetra_burst.h"
#include "tetra_code.h"
#include "tetra_dl.h"

typedef struct {
	tetra_slot_fn on_slot;		// with ctx; the usage marker is always 1. NULL: none
	void *ctx;
	// The call on the channel
	bool in_call;			// set up, or the channel kept for it
	bool talking;			// traffic now
	bool group, enc;		// enc: end to end, or on the air
	uint8_t comm;			// 0 direct, 1 repeater, 2 gateway, 3 both
	uint16_t relay;			// the repeater's or gateway's address
	uint32_t dst, talker;		// talker 0: nobody now
	uint16_t mcc, mnc;		// the talker's, 0 not sent
	uint32_t overs;			// counts: someone starts to talk
	uint32_t hidden;		// counts: signaling that is encrypted whole, addresses too
	uint32_t networks;		// counts: a network's synchronization bursts, so this is no direct mode channel
	uint32_t syncs, crc_good, crc_bad, traffic;

	// Private from here on
	bool timed, coded;
	uint8_t idx;			// the timeslot received, 0 to 71: timeslot and frame
	uint8_t traffic_fn;
	uint16_t repeater;		// timeslots since a repeater showed
	uint8_t ceased;			// timeslots since the last one talking stopped
	uint32_t master;		// whose synchronization the channel has
	uint8_t pdu[36];
	uint8_t seq0[27], seq[54];	// scrambling: synchronization bursts', and the call's
	uint16_t surv[TETRA_CODE_SURV];	// free while on_slot runs
} tetra_dmo_t;

void tetra_dmo_init(tetra_dmo_t *m, tetra_slot_fn on_slot, void *ctx);
// slots: since the burst before (tetra_burst_slots)
void tetra_dmo_rx(tetra_dmo_t *m, const tetra_burst_t *b, int32_t slots);
// The channel went quiet: the call is over
void tetra_dmo_quiet(tetra_dmo_t *m);

#endif
