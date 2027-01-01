// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Radio: what the core asks of the RF side, whatever chips the board has.
// The board composes its RF chip, modem / audio chip, band and PA switching and calibration behind this.
#ifndef HAL_RADIO_H
#define HAL_RADIO_H

#include <stdint.h>
#include <stdbool.h>

// RADIO_MODE_P25, RADIO_MODE_NXDN and RADIO_MODE_YSF are a channel's modes only (the radio core runs them with the
// board in RADIO_MODE_DMR, its modem chip's digital mode, docs/spec/p25.md 7, docs/spec/nxdn.md 6, docs/spec/ysf.md 8):
// set_mode never gets them
typedef enum { RADIO_MODE_FM, RADIO_MODE_DMR, RADIO_MODE_P25, RADIO_MODE_NXDN, RADIO_MODE_YSF, RADIO_MODE_M17,
	RADIO_MODE_DSTAR, RADIO_MODE_AUTO, RADIO_MODE_TETRA_TMO, RADIO_MODE_TETRA_DMO } radio_mode_t;

// Append to the four-bit VFO mode. The board itself always runs the wide digital tap.
static inline bool radio_mode_tetra(unsigned mode)
{
	return mode == RADIO_MODE_TETRA_TMO || mode == RADIO_MODE_TETRA_DMO;
}
typedef enum { RADIO_BW_12K5, RADIO_BW_25K } radio_bw_t;

typedef enum { TONE_NONE, TONE_CTCSS, TONE_DCS, TONE_DCS_INV } tone_type_t;
typedef struct {
	uint8_t type;		// tone_type_t
	uint16_t value;		// CTCSS: Hz x 10 (1000 = 100.0 Hz). DCS: the code as written, octal digits (023 -> 0x13 = 19 = 023 octal)
} subtone_t;

// How a CTCSS transmission ends (hal_radio_t.tx_ctcss_tail): unkeyed at once, the tone's phase turned (the reverse burst),
// or 55 Hz in its place. Stored in channels, so the values stay
typedef enum { CTCSS_TAIL_OFF, CTCSS_TAIL_180, CTCSS_TAIL_120, CTCSS_TAIL_55HZ, CTCSS_TAIL_COUNT } ctcss_tail_t;

typedef struct {
	int16_t rssi_dbm;
	uint8_t noise;		// chip noise reading, larger = more noise (1 dB units where the chip allows); UINT8_MAX when it can't hear
	bool carrier;		// the chip's own squelch says carrier (if it has one)
	bool tone_ok;		// the RX sub-audio tone or code matches (true when none is set)
	uint8_t pll;		// RADIO_PLL_*: the synthesizer's lock where the board reads it (past the rated bands)
} radio_status_t;

enum { RADIO_PLL_UNKNOWN = 0, RADIO_PLL_LOCK, RADIO_PLL_UNLOCK, RADIO_PLL_STATE = 0x03,
       RADIO_PLL_SECTION_B = 0x80 };	// with the state: the board's second RF section (its alternate RF chip set-up)

typedef struct {
	void (*init)(void);
	void (*set_mode)(radio_mode_t mode);
	// Tune and receive. Out-of-band frequencies are refused (false)
	bool (*rx)(uint32_t hz, radio_bw_t bw, const subtone_t *rx_tone);
	// Transmit FM (or key up for DMR) on hz at a board power level index. False: not allowed here
	bool (*tx)(uint32_t hz, radio_bw_t bw, uint8_t power, const subtone_t *tx_tone);
	// Back to receive with the last rx() settings
	void (*tx_off)(void);
	// Optional (DMR): the end of a DMR transmission, once the stack is off the air. Ends it as tx_off() does, but
	// leaves the receiver as the last burst's switch left it when that is on the last rx() settings: a reply can come
	// 30 ms after our terminator, in our own timeslot, and a receive set-up then misses it. The modem glue implements
	// it (hrc_dmr_tx_end, stm32_hrc_dmr_tx_end). False: nothing done, the core calls tx_off(). NULL = always tx_off()
	bool (*dmr_tx_end)(void);
	void (*status)(radio_status_t *st);
	// Speaker path (amp and mute) for received audio
	void (*audio)(bool on);
	// Optional: received audio level 0..100 % (radios whose volume knob is read by the MCU, not wired to the amp)
	void (*volume)(uint8_t percent);
	// With volume: true when that level also scales the PCM speaker path (beeps, DMR voice). False: beeps on the PCM
	// path would ignore it, so the core caps each beep at the volume percent (radio_beep_level)
	bool volume_pcm;
	// Extra noise units allowed to open FM at squelch 1. Must be less than the core's close hysteresis.
	uint8_t fm_squelch_l1_margin;
	// Optional: during FM TX, send a single audio tone of hz instead of the microphone (1750 Hz burst, roger beep);
	// 0 = the microphone again. False when the board can't (not in FM TX)
	bool (*tx_tone)(uint16_t hz);
	// Optional, with tx_tone: key the tone on and off without giving the microphone back (Morse keying, the hotspot's
	// CW ID): false = a silent carrier, true = the tone again. Only while a tone set with tx_tone runs. Without it the
	// core keys with tx_tone(hz) / tx_tone(0), which lets the microphone through in the gaps
	bool (*tx_tone_key)(bool down);
	// Optional, with tx_tone: the tone being sent is also heard on the speaker (the modem's sidetone) while on is true.
	// The core turns it on with the FM start tone on air, off when that tone ends or the transmission does. A board
	// without it plays the start tone's speaker copy with the beep engine
	void (*tx_tone_side)(bool on);
	// Optional (CONFIG_DTMF): during FM TX, send the DTMF pair of digit ('0'-'9', '*', '#', 'A'-'D'; hal_dtmf.h)
	// instead of the microphone until called again; 0 = the microphone again. A new digit replaces the one sounding.
	// False when the board can't (not in FM TX, not a digit). The core never mixes it with tx_tone
	bool (*tx_dtmf)(char digit);
	// Optional: the turn-off tail of the TX tone tx() set, at the end of an FM transmission (DCS: the 134.4 Hz tone that
	// closes the receivers' squelch before the carrier drops). on: start it; false when there is none (no DCS, or the
	// chip can't), and the core unkeys at once. off: stop it, still keyed. The core keeps the carrier up
	// RADIO_SUBTONE_TAIL_MS between the two, then calls tx_off(), which also ends a tail still running
	bool (*tx_tail)(bool on);
	// Optional, with tx_tail: the tail the next FM transmission ends with when its tone is CTCSS, set before each tx().
	// Without it tx_tail has none for CTCSS
	void (*tx_ctcss_tail)(ctcss_tail_t tail);
	// Optional: receiver power saving. true = receiver off (no status until woken), false = receive again with the
	// last rx() settings
	void (*rx_sleep)(bool sleep);
	// rx_sleep also works on a DMR channel (a trunked system's power save, dmr-trunking.md 7.13): the modem keeps
	// running, the receiver is off; waking tunes back and the core restarts the modem's receive
	bool rx_sleep_dmr;
	// Optional (CAP_AM_RX): tune and receive AM (the air band) instead of FM. Receive only: the core never calls tx()
	// while AM is on. The board leaves AM at the next rx() or set_mode(). No sub-audio in AM (the core takes
	// tone_ok as true). In AM status() reports noise on the squelch's scale (larger = weaker) from whichever of its
	// receiver's readings tells a carrier from an empty channel in AM, with its own scale and receiver gain taken into
	// account. False: out of band or the board can't. NULL = no AM on this radio
	bool (*rx_am)(uint32_t hz, radio_bw_t bw);
	// Optional: manual VFO AM eligibility on this RF revision and frequency. Queried by the UI and radio tasks.
	bool (*rx_am_vfo_ok)(uint32_t hz);
	// Optional: the microphone gain of FM and DMR transmissions, db relative to the board's own levels (the Mic gain
	// setting, -10..+10; core/radio/mic_gain.h). The board only stores it and applies it at the next transmission
	// start, so any task may call it. NULL = no gain in the board's audio path: DMR then scales the samples before the
	// vocoder and FM stays as it is
	void (*mic_gain)(int8_t db);
	// Optional D-STAR PCM preamp, Q8: zero keeps the captured microphone level.
	uint16_t dstar_mic_preamp_q8;
	// Optional: the reference oscillator trim, parts per billion (the Freq trim setting, -10000..+10000 in steps of
	// 100; core/radio/ref_trim.h). Positive raises the reference. It moves receive and transmit together, FM and DMR. Any task may call it. The board applies
	// it now (false) or at the next tune (true: the caller asks the radio task for one, radio_req_retune). NULL = the
	// radio has no trim
	bool (*ref_trim)(int16_t ppb);
	// Optional, both or neither: the PA drive, in the board's own units (its power control DAC counts), for transmit
	// power calibration with a wattmeter (docs/testing/power-calibration.md). tx_drive_level: the drive the board uses
	// for a power level at a transmit frequency, 0 when it has none (no calibration, out of band). tx_drive: the drive
	// for the next transmission instead of its level's, from the next tx() until tx_off() (one transmission); 0 = the
	// level's again. False: over the board's hardware limit. Any task may call it
	uint16_t (*tx_drive_level)(uint32_t hz, uint8_t level);
	bool (*tx_drive)(uint16_t drive);
	// Optional, for the PA drive sweep (radio/pa_sweep.h; needs tx_drive_level). tx_drive_top: during an FM
	// transmission, the drive of the board's highest power level at its frequency (the sweep's ceiling counts from it);
	// 0 otherwise, which refuses the sweep. tx_drive_now: during an FM transmission, the PA drive at once (0: the PA
	// off, the exciter on); false otherwise or over the board's hardware limit. tx_mark: a small step of the carrier's
	// frequency, -1, 0 (none) or +1, the sweep's timing marker; NULL: the sweep runs without one. Called from the
	// debug link's task while the radio task keeps the transmission
	uint16_t (*tx_drive_top)(void);
	bool (*tx_drive_now)(uint16_t drive);
	bool (*tx_mark)(int8_t step);
	// Optional: configure the detector for one candidate on the current FM receive frequency.
	// The board rearms the detector, and returns false if it cannot run now. Used by receive-only tone search.
	bool (*rx_tone_test)(const subtone_t *tone);
	// Optional, for a fast scan (radio_sm.c scan_fast_tick): the level and noise on hz now, without touching the AM gain
	// loop or the tone decoder. False unless the receiver is on hz, its synthesizer locked, at least 7 ms after the
	// retune. carrier and tone_ok are not read. NULL: scans wait for the regular poll
	bool (*scan_status)(uint32_t hz, radio_status_t *st);
	// Optional, FM: the same with tone_ok, read on the 10 ms tick to shut the speaker of a channel with an RX tone sooner
	// (radio_sm.c tone_tail_tick). NULL: the regular poll alone closes the squelch
	bool (*tail_status)(uint32_t hz, radio_status_t *st);
#if CONFIG_MONITOR_SCAN
	// Take/release physical RX-only ownership. A refused take leaves keying untouched.
	bool (*monitor_rx_only)(bool on);
	bool (*monitor_tx_blocked)(void);
#endif
} hal_radio_t;

#endif
