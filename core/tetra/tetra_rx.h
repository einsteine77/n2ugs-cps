// SPDX-License-Identifier: GPL-3.0-or-later
// The TETRA receiver as one piece, for a network (trunked) or a direct mode channel: samples in, a picture of the system out for the screen, and the list of groups heard
// with the marks the filter uses. One task; the owner copies the view for another one
#ifndef TETRA_RX_H
#define TETRA_RX_H

#include "tetra_fm.h"
#include "tetra_dl.h"
#include "tetra_dmo.h"
#include "tetra_follow.h"
#include "tetra_acelp.h"

#define TETRA_HEARD_MAX	32

typedef struct {
	uint32_t ssi;			// 0: a free entry
	uint32_t party;			// who talked last, 0 not known
	uint32_t ms;			// when, with heard
	bool heard;			// since the start (else only marked)
	bool mark;			// the filter lets it through
	bool enc;			// its last call was encrypted
	bool before;			// heard in an earlier session
} tetra_heard_t;

typedef struct {
	uint8_t state;			// tetra_follow_state_t
	bool cell;			// mcc, mnc, cc known; sysinfo: la, main_hz, air_enc too
	bool sysinfo;
	bool air_enc;			// the cell offers air interface encryption
	bool voice;			// the codebooks are there: calls are heard, not only shown
	bool filter;			// only the marked groups
	bool private_calls;		// private calls are heard too
	bool follow;			// the call is on another carrier than the cell's
	// Direct mode: state, cell, sysinfo, la, main_hz and the neighbors are a network's alone
	bool direct;
	bool network;			// a network's signal on the channel: nothing to hear in direct mode
	bool held;			// nobody talks now, the channel is kept for the call
	uint8_t comm;			// 0 direct, 1 repeater, 2 gateway, 3 both, relay its address
	uint16_t relay;
	uint8_t marks;
	uint8_t quality;		// blocks received right in the last second, percent; 0xFF none came
	uint8_t cc;
	uint16_t mcc, mnc, la;
	uint32_t hz, main_hz;
	int16_t rssi_dbm, off_hz;
	// A private call has no ssi unless it is the one being heard: then the radio called, party the caller
	// A call: the one being heard, else an encrypted or unwanted one on this carrier (playing false)
	uint32_t ssi, party, call_ms;	// ssi 0 none; call_ms when it began
	bool data;			// a data call
	bool playing, enc, individual;
	uint8_t calls;			// calls running on this carrier
	uint32_t last_ssi, last_party, last_ms;	// the last one heard that ended, last_ssi 0 none
	// The owner's (tetra_rx_view leaves them 0): what tetra_scan.h does, and the choices it goes by
	uint8_t scan, scan_percent;	// tetra_scan_phase_t
	bool listing;			// ... all the networks, not one to stay on
	uint8_t band;			// tetra_bands[]
	bool search;			// looks for a cell by itself
	bool vfo_last;			// opened from the VFO: stays on the last cell (the UI's setting, kept here)
	uint8_t nb_n;
	uint32_t nb_hz[TETRA_NB_MAX];
	uint16_t nb_la[TETRA_NB_MAX];
} tetra_view_t;

// Speech of the call being heard: 240 samples at 8 kHz, two of these every 57 ms or so
typedef void (*tetra_pcm_fn)(void *ctx, const int16_t pcm[TETRA_PCM_SAMPLES]);

typedef struct {
	bool direct;
	union {				// one mode at a time
		struct {
			tetra_fm_t fm;
			tetra_dl_t dl;
		};
		struct {
			tetra_burst_rx_t burst;
			tetra_dmo_t dmo;
			uint32_t burst_at, hz, networks, network_ms, hidden, hidden_ms, overs;
			uint16_t mcc, mnc;	// of the last one who talked
			int16_t off_hz;
			bool network, cloaked, locked;
		} d;
	};
	uint32_t rate_hz;		// the tap, to change the mode
	const int16_t *eq;
	uint16_t counts_per_khz;
	uint8_t eq_n;
	tetra_follow_t follow;
	tetra_heard_t heard[TETRA_HEARD_MAX];
	bool filter, individual;
	int16_t rssi;
	uint32_t now, win_ms, good, bad;
	uint8_t quality;
	uint32_t ssi, party, call_ms, last_ssi, last_party, last_ms;
	// Voice
	tetra_pcm_fn on_pcm;
	void *pcm_ctx;
	uint8_t voice_um;
	uint32_t voice_ms;
	tetra_acelp_t acelp;
	int16_t pcm[TETRA_PCM_SAMPLES];
} tetra_rx_t;

// The tap (tetra_fm_open) and the board's tuning; then tetra_rx_start on a frequency
bool tetra_rx_open(tetra_rx_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
		   void (*tune)(void *ctx, uint32_t hz), void *ctx);
// The voice, after tetra_rx_open: false without good codebooks, then calls are only shown. on_pcm is called from
// tetra_rx_samples
bool tetra_rx_voice(tetra_rx_t *m, const tetra_tables_t *t, tetra_pcm_fn on_pcm, void *ctx);
void tetra_rx_start(tetra_rx_t *m, uint32_t hz, uint32_t now_ms);
// Direct mode on a channel: radios that talk to each other without a network. tetra_rx_start goes back to the network.
// The marks, the filter and private calls are the same in both. False: the tap's rate is too high (tetra_burst_open)
bool tetra_rx_start_direct(tetra_rx_t *m, uint32_t hz, uint32_t now_ms);
// Samples as the tap gives them, and every 20 to 50 ms a tick
void tetra_rx_samples(tetra_rx_t *m, const int16_t *x, uint16_t n);
void tetra_rx_tick(tetra_rx_t *m, uint32_t now_ms, int16_t rssi_dbm);
void tetra_rx_view(const tetra_rx_t *m, tetra_view_t *v);

// The groups: marked ones first, then the latest heard. Row i, false past the end
bool tetra_rx_group(const tetra_rx_t *m, uint8_t i, tetra_heard_t *g);
// Marks or unmarks a group, heard or not; false when there is no room for another
bool tetra_rx_mark(tetra_rx_t *m, uint32_t ssi, bool on);
void tetra_rx_remember(tetra_rx_t *m, uint32_t ssi, bool enc);	// a group heard in an earlier session
void tetra_rx_filter(tetra_rx_t *m, bool on);
void tetra_rx_private(tetra_rx_t *m, bool on);

#endif
