// SPDX-License-Identifier: GPL-3.0-or-later
// Follows a TETRA trunked system with one receiver: which groups to hear, the carrier a call is sent to, and the move to
// a neighbor cell when this one fades (portapack-tetra's rules). It only listens, so it picks cells by what it hears;
// the network never knows. Encrypted calls are never followed; private (individual) ones only with tetra_follow_private.
#ifndef TETRA_FOLLOW_H
#define TETRA_FOLLOW_H

#include "tetra_dl.h"

#define TETRA_GROUPS_MAX	32
#define TETRA_CALLS_MAX		8
#define TETRA_MEMBERS_MAX	32
#define TETRA_SETUPS_MAX	4

typedef struct {
	uint32_t ssi, party;		// the group, and who talks (0 not known)
	uint32_t ms;			// when it last showed
	uint8_t um;			// usage marker, 0: a free entry
	bool enc;			// end-to-end encrypted: shown, not played
	bool individual;		// a private call, ssi the radio called: played only with private_calls
	bool data;			// circuit mode data, as enc
	bool live;			// its traffic was seen on the carrier tuned
} tetra_call_t;

typedef enum {
	TETRA_CAMPED,			// on a control carrier
	TETRA_FOLLOWING,		// on a call's carrier
	TETRA_MEASURING,		// the neighbors' levels
	TETRA_TRYING,			// a candidate cell: waiting for its BSCH
	TETRA_LOST,			// no cell left to try: the owner searches the band and calls tetra_follow_start
} tetra_follow_state_t;

typedef struct {
	tetra_dl_t *dl;
	void (*tune)(void *ctx, uint32_t hz);
	void *ctx;
	tetra_follow_state_t state;
	uint32_t hz;			// tuned now
	bool lock_cell;
	uint32_t cell_hz;		// the cell's control carrier
	bool roam;			// look for better cells (tetra_follow_start turns it on)
	uint8_t groups_n;		// 0: every group
	uint32_t groups[TETRA_GROUPS_MAX];
	bool private_calls;		// hear private calls too: every one, or with groups those of their members
	tetra_call_t call[TETRA_CALLS_MAX];
	uint8_t play_um;		// the call to hear: the traffic bursts with this usage marker; 0 none

	// Private from here on
	uint32_t now, since, alive, left_ssi, left_ms, scan_ms, win_ms, burst_ms, bursts, good, bad;
	uint32_t bad_main;		// a main carrier that didn't answer
	uint32_t cand[TETRA_NB_MAX + 1];
	int16_t cand_dbm[TETRA_NB_MAX];
	int16_t cell_dbm;
	uint8_t cand_n, cand_at, follow_um, weak;	// weak: two a bad window, less one a good one
	bool poor;
	uint8_t member_at, setup_at;
	uint32_t member[TETRA_MEMBERS_MAX];	// radios heard talking in the groups; a private call names no group
	struct {
		uint32_t ssi, party, ms;
		uint8_t service;
	} setup[TETRA_SETUPS_MAX];	// announced before they had a channel
} tetra_follow_t;

void tetra_follow_init(tetra_follow_t *f, tetra_dl_t *dl, void (*tune)(void *ctx, uint32_t hz), void *ctx);
// On a carrier found by a search or kept from the last use
void tetra_follow_start(tetra_follow_t *f, uint32_t hz, uint32_t now_ms);
// The groups to hear, n 0: all. A call being heard that is no longer wanted ends
void tetra_follow_groups(tetra_follow_t *f, const uint32_t *ssi, uint8_t n);
// Private calls too (off at first), never encrypted ones. With groups set, only when one of the two radios has talked in
// one of them since they were set
void tetra_follow_private(tetra_follow_t *f, bool on);
// Each MAC-RESOURCE: give this, with the follower as context, to tetra_dl_init
void tetra_follow_res(void *follow, const tetra_res_t *r);
// Every 20 to 50 ms, from the task that feeds tetra_dl
void tetra_follow_tick(tetra_follow_t *f, uint32_t now_ms, int16_t rssi_dbm);
// Nothing tuned: the state is TETRA_LOST until tetra_follow_start. Direct mode runs the receiver meanwhile
void tetra_follow_stop(tetra_follow_t *f);
// Whether the groups and the private calls setting let a call through; and who talks in one, for the private calls
bool tetra_follow_shows(const tetra_follow_t *f, const tetra_call_t *c);	// its bursts are on this carrier now
bool tetra_follow_wants(const tetra_follow_t *f, const tetra_call_t *c);
void tetra_follow_learn(tetra_follow_t *f, const tetra_call_t *c);
// The call being heard, NULL none
const tetra_call_t *tetra_follow_playing(const tetra_follow_t *f);

#endif
