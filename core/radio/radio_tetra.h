// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Copyright (c) 2026 lyra XE1POC (changes)
// TETRA receive on the radio (core/tetra, docs/spec/tetra.md): the receiver fed by the board's wide discriminator tap
// (hal_baseband_t.rx_wide_start) while Tools > TETRA is open. Receive only: the radio core holds the channel and
// refuses PTT meanwhile (RREQ_TETRA, radio_sm.c)
#ifndef RADIO_TETRA_H
#define RADIO_TETRA_H

#include "config.h"
#if CONFIG_TETRA
#include <stdbool.h>
#include <stdint.h>
#include "tetra/tetra_rx.h"

// The radio task, with the modem held: false when the board or the memory can't
bool radio_tetra_begin(void);
void radio_tetra_select(uint32_t hz, bool direct);
void radio_tetra_end(void);
bool radio_tetra_running(void);
bool radio_tetra_streaming(void);	// its audio stream is open: beeps are mixed into it
// The frequency to listen on as the receiver asked last (RREQ_TETRA), and the level there for it
uint32_t radio_tetra_hz(void);
void radio_tetra_level(int16_t rssi_dbm);

// radio_task.c: from any task. on: open the receiver or give the channel back; retune: the frequency above
bool radio_tetra_requested(void);
bool radio_tetra_unavailable(void);

typedef struct {
	uint32_t begins, begin_fails;
	uint32_t blocks, gaps, dropped;		// the tap's, and those that found the queue full
	uint32_t tunes, work_us, span_us;	// the receiver's CPU time, over this long
	uint32_t turn_us, wait_us, lock_us;	// the longest: work on one block, pause between two, wait for the lock
	uint32_t stack_free;			// bytes of its task's stack never used
	uint32_t crc_good, crc_bad;
	uint32_t voice_frames, voice_full, voice_dry;	// decoded; found the audio queue full; the queue ran dry in a call
	uint32_t audio_blocks;
	uint8_t err_deg;
	bool locked, running;
} radio_tetra_stats_t;
// What is kept across power off (CODEPLUG_KEY_TETRA_STATE): loaded at start-up, saved when Tools > TETRA closes or at power
// off if it changed. Save and load take the storage lock and save writes flash: housekeeping or the power-off path
void radio_tetra_load(void);
void radio_tetra_save(void);
void radio_tetra_stats(radio_tetra_stats_t *st);

#endif	// CONFIG_TETRA
#endif
