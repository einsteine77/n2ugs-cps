// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA trunked downlink (TMO, EN 300 392-2): bursts, the cell's identity and time, and the clear signalling that says
// which group talks on which timeslot. Receive only. Nothing is decrypted: an encrypted PDU gives only the address
// the standard leaves in clear. Message contents (SDS) are not read.
//
// Ported from portapack-tetra (pyopower), checked there against tetra-kit; the (30,14) Reed-Muller decoder follows
// tetra-kit's (GPL-3.0).
#ifndef TETRA_DL_H
#define TETRA_DL_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_NB_MAX	7		// neighbor cells in a D-NWRK-BROADCAST
#define TETRA_HIST_BITS	1024u		// a power of two, more than a burst and the next one's training

// CMCE PDUs (14.7.1) a resource may carry
enum { TETRA_D_CONNECT = 2, TETRA_D_RELEASE = 6, TETRA_D_SETUP = 7, TETRA_D_TX_CEASED = 9, TETRA_D_TX_GRANTED = 11,
       TETRA_PDU_NONE = 0xFF };

// A MAC-RESOURCE (21.4.3.1) with what could be read of its call control PDU
typedef struct {
	uint32_t ssi;			// the address: a group's for a group call; 0 with an event label alone
	uint32_t party;			// who talks (D-SETUP, D-TX-GRANTED), 0 not sent
	uint16_t carrier;		// allocated carrier number, with alloc
	uint16_t call_id;		// with pdu
	uint8_t addr_type;		// 6: ssi comes with usage_marker
	uint8_t usage_marker;		// ties a traffic timeslot (its AACH) to ssi
	uint8_t enc;			// air interface encryption, 0 clear
	uint8_t timeslots;		// allocated, bit 3 is timeslot 1
	uint8_t pdu;			// TETRA_D_xxx
	uint8_t service;		// D-SETUP: basic service; bit 4 end-to-end encryption
	uint8_t tn;			// timeslot it came on, 0 not known
	bool alloc;
} tetra_res_t;

typedef struct {
	uint16_t carrier, la;		// la 0: not sent
	uint8_t cell_id;
	uint8_t band, offset;		// band 0: the serving cell's
} tetra_nb_t;

typedef void (*tetra_res_fn)(void *ctx, const tetra_res_t *r);
// A traffic timeslot: 432 bits, descrambled, most significant first. stolen: its first half was signaling
typedef void (*tetra_slot_fn)(void *ctx, uint8_t usage_marker, const uint8_t slot[54], bool stolen);

typedef struct {
	tetra_res_fn on_res;
	void *res_ctx;
	tetra_slot_fn on_slot;		// NULL at first: set it after tetra_dl_init, with res_ctx for its context
	// Cell. valid: the BSCH was read; sysinfo: main_hz and la too
	bool valid, sysinfo;
	uint16_t mcc, mnc, la, services;
	uint8_t cc;
	uint8_t band, offset;
	uint32_t main_hz;
	uint8_t nb_n;
	tetra_nb_t nb[TETRA_NB_MAX];
	uint16_t resel;			// cell reselection parameters (18.5.4), 0 not sent
	// Time of the burst being received, with time_ok
	bool time_ok;
	uint8_t tn, fn, mn;
	uint8_t slot[4];		// what each timeslot's last AACH said: 2 common control, 0 free, 1 assigned
					// control, 4 and up traffic (its usage marker); 0xFF not seen
	uint32_t um_seen[2];		// bit n: usage marker n was on this carrier's AACH since the reader cleared it
	// Counters
	uint32_t bursts, traffic, crc_good, crc_bad, resources, bsch;

	// Private from here on
	uint64_t sr;
	uint32_t w, since, pending;
	uint8_t pend_type, pend_tn, pend_fn, missed, sb_count;
	bool synced, have_pend, second_stolen, frag_on;
	uint8_t hist[TETRA_HIST_BITS / 8];
	uint8_t seq[54];		// the cell's scrambling sequence
	uint8_t bits[36];		// the block decoded
	uint8_t frag[128];		// a fragmented TM-SDU so far
	uint16_t frag_len;
	uint8_t frag_tn;
	tetra_res_t frag_res;
	uint16_t surv[288];		// Viterbi survivors; free while on_slot runs
} tetra_dl_t;

void tetra_dl_init(tetra_dl_t *m, tetra_res_fn fn, void *ctx);
// A new carrier. same_cell: another carrier of this cell, its scrambling code stays
void tetra_dl_retune(tetra_dl_t *m, bool same_cell);
// One dibit as tetra_fm_rx gives it. Decodes a block when its burst ends: up to a 288-step Viterbi
void tetra_dl_rx(tetra_dl_t *m, uint8_t dibit);
// A carrier number as a frequency, with the band and offset given (band 0: the serving cell's); 0 not known
uint32_t tetra_dl_hz(const tetra_dl_t *m, uint16_t carrier, uint8_t band, uint8_t offset);

// The access assignment's Reed-Muller (30,14) code (8.2.3.2): bit i of w is the i-th received bit; the 14 bits, first on
// top, with up to three errors corrected
uint16_t tetra_dl_rm3014(uint32_t w);

#endif
