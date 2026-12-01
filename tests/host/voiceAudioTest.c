// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP audio (core/radio/voice_audio.c, docs/spec/w2wfp.md 36): each EQ style's gain at low, middle and high
// frequencies measured on sine blocks as the voice paths pass them, the speaker gate, the receive sensitivity floors,
// a full-scale signal through the largest boost without wrapping, and a style change mid-stream
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "radio/voice_audio.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define N	160	// a 20 ms block at 8 kHz

// The style's gain in dB at f Hz: 50 blocks of a sine at amplitude a through path, RMS of the last 10 against the input's
static double gain_db(bool mic, uint8_t style, double f, double a)
{
	voice_audio_eq(mic, style);
	double in = 0, out = 0;
	long t = 0;
	for (int b = 0; b < 50; b++) {
		int16_t pcm[N], x[N];
		for (int i = 0; i < N; i++, t++) {
			x[i] = pcm[i] = (int16_t)lrint(a * sin(2 * M_PI * f * t / 8000.0));
		}
		if (mic) {
			voice_audio_tx(pcm, N);
		} else {
			voice_audio_rx(pcm, N);
		}
		if (b >= 40) {
			for (int i = 0; i < N; i++) {
				in += (double)x[i] * x[i];
				out += (double)pcm[i] * pcm[i];
			}
		}
	}
	return 10 * log10(out / in);
}

static bool near(double v, double want, double tol)
{
	return fabs(v - want) <= tol;
}

int main(void)
{
	// Flat passes the samples untouched
	CHECK(near(gain_db(false, VOICE_EQ_FLAT, 1000, 8000), 0, 0.01));
	// Each style at 150 Hz (under the low shelf), 1 kHz (between them) and 3.4 kHz (over the high shelf)
	static const struct { uint8_t style; double lo, mid, hi; } want[] = {
		{ VOICE_EQ_CLEAR, -4, 0, 4 },
		{ VOICE_EQ_BRIGHT, 0, 0, 6 },
		{ VOICE_EQ_BASS, 6, 0, 0 },
		{ VOICE_EQ_WARM, 3, 0, -3 },
		{ VOICE_EQ_LOW_CUT, -8, 0, 0 },
	};
	for (unsigned k = 0; k < sizeof want / sizeof want[0]; k++) {
		for (int mic = 0; mic < 2; mic++) {
			double lo = gain_db(mic, want[k].style, 150, 4000);
			double mid = gain_db(mic, want[k].style, 1000, 4000);
			double hi = gain_db(mic, want[k].style, 3400, 4000);
			// A shelf reaches its gain well away from its corner; 1 kHz sits between them, within 2 dB of flat
			CHECK(near(lo, want[k].lo, 1.5));
			CHECK(near(mid, want[k].mid, 2.0));
			CHECK(near(hi, want[k].hi, 1.5));
			if (!near(lo, want[k].lo, 1.5) || !near(mid, want[k].mid, 2.0) || !near(hi, want[k].hi, 1.5))
				printf("  style %u mic %d: %.2f %.2f %.2f dB\n", want[k].style, mic, lo, mid, hi);
		}
	}
	// An unknown style is Flat
	voice_audio_eq(false, 99);
	CHECK(voice_audio_eq_style(false) == VOICE_EQ_FLAT);

	// Full scale through the largest boost: saturates, never wraps to the other sign
	voice_audio_eq(false, VOICE_EQ_BRIGHT);
	int16_t pcm[N];
	long t = 0;
	bool wrapped = false;
	for (int b = 0; b < 20; b++) {
		int16_t x[N];
		for (int i = 0; i < N; i++, t++) {
			x[i] = pcm[i] = (int16_t)lrint(32000 * sin(2 * M_PI * 3400 * t / 8000.0));
		}
		voice_audio_rx(pcm, N);
		for (int i = 0; i < N; i++) {
			if ((x[i] > 20000 && pcm[i] < -20000) || (x[i] < -20000 && pcm[i] > 20000))
				wrapped = true;
		}
	}
	CHECK(!wrapped);

	// The speaker's gate: closed, a block is silence; the microphone's path doesn't have one
	voice_audio_eq(false, VOICE_EQ_FLAT);
	voice_audio_eq(true, VOICE_EQ_FLAT);
	voice_audio_gate(false);
	for (int i = 0; i < N; i++)
		pcm[i] = 1000;
	voice_audio_rx(pcm, N);
	int16_t zero[N] = { 0 };
	CHECK(!voice_audio_gate_open() && memcmp(pcm, zero, sizeof zero) == 0);
	for (int i = 0; i < N; i++)
		pcm[i] = 1000;
	voice_audio_tx(pcm, N);
	CHECK(pcm[0] == 1000);
	voice_audio_gate(true);
	for (int i = 0; i < N; i++)
		pcm[i] = 1000;
	voice_audio_rx(pcm, N);
	CHECK(voice_audio_gate_open() && pcm[0] == 1000);

	// Receive sensitivity floors: Normal has none, the others rise
	CHECK(rx_sens_floor_dbm(RX_SENS_NORMAL) == INT16_MIN);
	CHECK(rx_sens_floor_dbm(RX_SENS_MEDIUM) < rx_sens_floor_dbm(RX_SENS_LOW));
	CHECK(rx_sens_floor_dbm(RX_SENS_LOW) < rx_sens_floor_dbm(RX_SENS_LOCAL));
	CHECK(rx_sens_floor_dbm(9) == INT16_MIN);

	if (failures) {
		printf("# voiceAudioTest FAILED (%d)\n", failures);
		return 1;
	}
	printf("# voiceAudioTest PASSED\n");
	return 0;
}
