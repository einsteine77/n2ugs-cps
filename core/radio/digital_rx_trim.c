// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
#include "radio/digital_rx_trim.h"

#if CONFIG_DIGITAL_RX_TRIM
#include <stdbool.h>
#include "hal_audio.h"

// Auto: a gain that follows the voice, on the decoded 20 ms blocks (a peak and a mean per block), so it needs nothing
// of the call stack and serves every digital mode that calls digital_rx_trim_apply. Gains are Q8: 256 is unity.
//  - Auto boost: the gain only rises, for a quiet voice. A voice at the target or louder keeps unity, sample for sample.
//    It aims at a block peak, AGC_TARGET.
//  - Auto level: the gain also falls for a loud voice, so that every talker plays at about one level. It aims at the
//    mean of |sample| (AGC2_TARGET), which follows loudness better than a peak does, and leaves a voice within the dead
//    band around the target alone.
#define AGC_UNITY		256u
#define AGC_MAX			1024u	// +12 dB: the top of the fixed levels
#define AGC_MIN			64u	// -12 dB, Auto level only
#define AGC_TARGET		8192u	// Auto boost: block peak the gain aims for (-12 dBFS)
#define AGC2_TARGET		4000u	// Auto level: mean |sample| the gain aims for (-18 dBFS)
#define AGC2_BAND_LO		205u	// Auto level: a wanted gain from -2 dB to +2 dB (205..320) is unity
#define AGC2_BAND_HI		320u
#define AGC_GATE		256u	// a block whose peak is under this (-42 dBFS) is a pause: nothing is learned from it
#define AGC_UP_SHIFT		4	// the gain closes 1/16 of the way to its target per block (about 0.3 s) when it rises
#define AGC_RESET_BLOCKS	50u	// a second of pauses: the next voice is another talker and starts at unity

static uint8_t level;

typedef struct {
	uint16_t env;		// the voice's level (the peak, or the mean in Auto level): up fast, down slowly, learned from blocks above the gate only
	uint16_t gain;		// the gain the last block ended on
	uint8_t quiet;		// blocks in a row under the gate, up to AGC_RESET_BLOCKS
	uint8_t seen;		// the setting the last block saw: entering Auto starts from unity
} agc_t;

static agc_t agc = { 0, AGC_UNITY, 0, 0 };
static bool restart;	// a voice stream was (re)started: the audio callback clears the gain at its next block

void digital_rx_trim_set(uint8_t step)
{
	__atomic_store_n(&level, digital_rx_trim_step(step), __ATOMIC_RELAXED);
}

void digital_rx_trim_restart(void)
{
	__atomic_store_n(&restart, true, __ATOMIC_RELEASE);
}

uint16_t digital_rx_trim_auto_gain(void)
{
	uint8_t step = __atomic_load_n(&level, __ATOMIC_RELAXED);
	return step == DIGITAL_RX_AUTO_STEP || step == DIGITAL_RX_AUTO_LEVEL_STEP ? agc.gain : (uint16_t)AGC_UNITY;
}

static void agc_reset(void)
{
	agc.env = 0;
	agc.gain = AGC_UNITY;
	agc.quiet = 0;
}

static void agc_block(int16_t *speaker, bool both)
{
	uint32_t peak = 0, sum = 0;

	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		int32_t s = speaker[i];
		uint32_t m = (uint32_t)(s < 0 ? -s : s);
		if (m > peak)
			peak = m;
		sum += m;
	}
	uint32_t mean = sum / AUDIO_BLOCK_SAMPLES;
	uint32_t seen = both ? mean : peak;	// the level this mode follows

	uint32_t from = agc.gain, to = from;

	if (peak < AGC_GATE) {
		// A pause between words keeps the gain, so the next word does not start at a different level. A long one ends the
		// talker's turn: back to unity, and nothing more to do until a voice returns
		if (agc.quiet < AGC_RESET_BLOCKS)
			agc.quiet++;
		if (agc.quiet == AGC_RESET_BLOCKS) {
			agc.env = 0;
			agc.gain = AGC_UNITY;
			return;
		}
	} else {
		agc.quiet = 0;
		if (agc.env == 0 || seen > agc.env) {
			agc.env = (uint16_t)(agc.env == 0 ? seen : agc.env + ((seen - agc.env) >> 1));
		} else {
			uint32_t fall = (agc.env - seen) >> 4;
			agc.env = (uint16_t)(agc.env - (fall ? fall : agc.env > seen));
		}
		if (agc.env == 0)
			agc.env = 1;

		// The gain that would bring the voice to the target. Auto boost: between unity and the top, so a louder voice is
		// never cut. Auto level: between -12 and +12 dB; a block louder than the voice's level so far counts at its own
		// level, so a loud onset is taken down at once and not a block late
		uint32_t want;
		if (both) {
			uint32_t at = agc.env > mean ? agc.env : mean;
			want = ((uint32_t)AGC2_TARGET << 8) / (at ? at : 1u);
			want = want < AGC_MIN ? AGC_MIN : want > AGC_MAX ? AGC_MAX : want;
			if (want >= AGC2_BAND_LO && want <= AGC2_BAND_HI)
				want = AGC_UNITY;
		} else {
			want = ((uint32_t)AGC_TARGET << 8) / agc.env;
			want = want < AGC_UNITY ? AGC_UNITY : want > AGC_MAX ? AGC_MAX : want;
		}
		if (want < to) {
			to = want;	// a louder voice takes the gain down at once
		} else {
			uint32_t up = (want - to) >> AGC_UP_SHIFT;
			to += up ? up : (want > to);	// and comes up slowly, at least one step while it is short of the target
		}
		// This block's own peak never clips: the gain that would just reach full scale caps it
		uint32_t cap = ((uint32_t)INT16_MAX << 8) / peak;
		if (to > cap)
			to = cap < AGC_UNITY ? AGC_UNITY : cap;
	}

	agc.gain = (uint16_t)to;
	if (from == AGC_UNITY && to == AGC_UNITY)
		return;

	// A rising gain ramps across the block; a falling one holds its new value for the whole block, which a loud onset
	// needs before its peak clips
	int32_t g = (int32_t)(to < from ? to : from) << 8;
	int32_t step = to > from ? (((int32_t)to - (int32_t)from) << 8) / (int32_t)AUDIO_BLOCK_SAMPLES : 0;
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		g += step;
		int32_t v = ((int32_t)speaker[i] * (g >> 8)) / (int32_t)AGC_UNITY;
		speaker[i] = (int16_t)(v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v);
	}
}

void digital_rx_trim_apply(int16_t *speaker)
{
	uint8_t step = __atomic_load_n(&level, __ATOMIC_RELAXED);

	// The stream stops between calls in some modes, so the pause that ends a talker's turn is never seen
	if (__atomic_load_n(&restart, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&restart, false, __ATOMIC_RELAXED);
		agc_reset();
	}
	if (step != agc.seen) {
		agc.seen = step;
		agc_reset();
	}
	if (step == 0)
		return;
	if (step == DIGITAL_RX_AUTO_STEP || step == DIGITAL_RX_AUTO_LEVEL_STEP) {
		agc_block(speaker, step == DIGITAL_RX_AUTO_LEVEL_STEP);
		return;
	}

	if (step > DIGITAL_RX_TRIM_MAX) {
		// Each step doubles the amplitude, held at the PCM limits
		int32_t factor = 1 << (step - DIGITAL_RX_TRIM_MAX);
		for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
			int32_t v = speaker[i] * factor;
			speaker[i] = (int16_t)(v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v);
		}
		return;
	}

	// Each step halves the amplitude. Divide the magnitude so both signs round toward zero.
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		int32_t sample = speaker[i];
		int32_t magnitude = sample < 0 ? -sample : sample;
		int32_t scaled = magnitude >> step;
		speaker[i] = (int16_t)(sample < 0 ? -scaled : scaled);
	}
}
#endif
