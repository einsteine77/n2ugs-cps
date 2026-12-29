// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// Digital RX level "Auto boost" and "Auto level" (core/radio/digital_rx_trim.c). Auto boost: a quiet voice comes up toward
// +12 dB, a voice of normal level is left alone sample for sample, a loud onset takes the gain down at once without
// clipping, pauses keep the gain and a long one ends it. Auto level: the same, and a loud voice is taken down too, so
// talkers of different loudness play at one level. The fixed levels behave as before.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal_audio.h"
#include "radio/digital_rx_trim.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static unsigned phase;

// One block of a 200 Hz tone of this amplitude, continuing the phase of the last block
static void tone(int16_t *b, int amp)
{
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++, phase++)
		b[i] = (int16_t)lround(amp * sin(2.0 * M_PI * 200.0 * phase / 8000.0));
}

static int peak_of(const int16_t *b)
{
	int p = 0;
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		int m = b[i] < 0 ? -(int)b[i] : b[i];
		if (m > p)
			p = m;
	}
	return p;
}

static int mean_of(const int16_t *b)
{
	long sum = 0;
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		sum += b[i] < 0 ? -(long)b[i] : b[i];
	return (int)(sum / AUDIO_BLOCK_SAMPLES);
}

static void test_normal_voice_untouched(void)
{
	int16_t in[AUDIO_BLOCK_SAMPLES], out[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned n = 0; n < 200; n++) {
		tone(in, 9000 + (int)(n * 37 % 7000));	// 9000..15999, wandering like a voice
		memcpy(out, in, sizeof in);
		digital_rx_trim_apply(out);
		CHECK(memcmp(in, out, sizeof in) == 0, "block %u of a normal voice is unchanged", n);
		CHECK(digital_rx_trim_auto_gain() == 256, "gain stays at unity (%u)", digital_rx_trim_auto_gain());
	}
	digital_rx_trim_set(0);
}

static void test_quiet_voice_comes_up(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];
	uint16_t last = 256;
	int outpeak = 0;

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);	// a block on another setting: Auto starts again from unity
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned n = 0; n < 80; n++) {
		tone(b, 1500);
		digital_rx_trim_apply(b);
		uint16_t g = digital_rx_trim_auto_gain();
		CHECK(g >= last && g <= 1024, "gain only rises for a steady quiet voice, never above +12 dB (%u after %u)", g, last);
		last = g;
		outpeak = peak_of(b);
		CHECK(outpeak <= 32767, "no wrap");
	}
	CHECK(last >= 900, "after 1.6 s the gain is near +12 dB (%u)", last);
	CHECK(outpeak >= 5500 && outpeak <= 6100, "a 1500 peak voice plays at about 6000 (%d)", outpeak);
	digital_rx_trim_set(0);
}

static void test_gain_in_between(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned n = 0; n < 200; n++) {
		tone(b, 4000);	// half the target: wants +6 dB
		digital_rx_trim_apply(b);
	}
	uint16_t g = digital_rx_trim_auto_gain();
	CHECK(g >= 480 && g <= 530, "a voice at half the target settles near +6 dB (%u)", g);
	digital_rx_trim_set(0);
}

static void test_loud_onset(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES], in[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned n = 0; n < 80; n++) {
		tone(b, 1500);
		digital_rx_trim_apply(b);
	}
	CHECK(digital_rx_trim_auto_gain() >= 900, "up at +12 dB first");

	tone(in, 30000);
	memcpy(b, in, sizeof in);
	digital_rx_trim_apply(b);
	CHECK(digital_rx_trim_auto_gain() == 256, "a loud voice takes the gain down at once (%u)", digital_rx_trim_auto_gain());
	CHECK(memcmp(in, b, sizeof in) == 0, "and its first block is not boosted or clipped");

	for (unsigned n = 0; n < 20; n++) {
		tone(in, 12000);
		memcpy(b, in, sizeof in);
		digital_rx_trim_apply(b);
		CHECK(memcmp(in, b, sizeof in) == 0, "the loud talker stays untouched");
	}

	// Full scale on both rails: no overflow in the arithmetic, no gain
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		b[i] = i & 1 ? INT16_MAX : INT16_MIN;
	memcpy(in, b, sizeof in);
	digital_rx_trim_apply(b);
	CHECK(memcmp(in, b, sizeof in) == 0, "full-scale samples pass as they are");
	digital_rx_trim_set(0);
}

static void test_pauses(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned n = 0; n < 60; n++) {
		tone(b, 1500);
		digital_rx_trim_apply(b);
	}
	uint16_t g = digital_rx_trim_auto_gain();
	CHECK(g > 800, "a quiet voice was boosted");

	for (unsigned n = 0; n < 40; n++) {	// 0.8 s of near silence: the gain waits
		tone(b, 40);
		digital_rx_trim_apply(b);
		CHECK(digital_rx_trim_auto_gain() == g, "a pause keeps the gain (block %u: %u)", n, digital_rx_trim_auto_gain());
		CHECK(peak_of(b) <= 40 * 4 + 4, "noise in a pause stays small (%d)", peak_of(b));
	}
	tone(b, 1500);
	digital_rx_trim_apply(b);
	CHECK(digital_rx_trim_auto_gain() >= g, "the voice resumes at the gain it had");

	for (unsigned n = 0; n < 60; n++) {	// a second of silence ends the turn
		memset(b, 0, sizeof b);
		digital_rx_trim_apply(b);
	}
	CHECK(digital_rx_trim_auto_gain() == 256, "a long silence returns to unity (%u)", digital_rx_trim_auto_gain());
	tone(b, 1500);
	digital_rx_trim_apply(b);
	CHECK(digital_rx_trim_auto_gain() < 320, "the next talker starts near unity (%u)", digital_rx_trim_auto_gain());
	digital_rx_trim_set(0);
}

static void test_ramp_has_no_step(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES], ref[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		ref[i] = 1000;	// a constant level, to see the gain itself
	memcpy(b, ref, sizeof b);
	digital_rx_trim_apply(b);	// the first block: from unity toward the new gain
	int rising = 1;
	for (unsigned i = 1; i < AUDIO_BLOCK_SAMPLES; i++)
		if (b[i] < b[i - 1])
			rising = 0;
	CHECK(rising && b[0] >= 1000 && b[AUDIO_BLOCK_SAMPLES - 1] > b[0], "the gain ramps up across the block (%d..%d)", b[0],
	      b[AUDIO_BLOCK_SAMPLES - 1]);
	digital_rx_trim_set(0);
}

static void test_fixed_levels_as_before(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	for (uint8_t step = 0; step <= DIGITAL_RX_TRIM_MAX; step++) {
		for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
			b[i] = 1000;
		digital_rx_trim_set(step);
		digital_rx_trim_apply(b);
		CHECK(b[5] == (1000 >> step), "step %u halves %u times (%d)", step, step, b[5]);
		CHECK(digital_rx_trim_auto_gain() == 256, "no Auto gain on a fixed level");
	}
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		b[i] = 1000;
	digital_rx_trim_set(DIGITAL_RX_TRIM_MAX + DIGITAL_RX_BOOST_MAX);
	digital_rx_trim_apply(b);
	CHECK(b[5] == 4000, "+12 dB is x4 (%d)", b[5]);

	digital_rx_trim_set(UINT8_MAX);
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		b[i] = 1000;
	digital_rx_trim_apply(b);
	CHECK(b[5] == 1000, "an unknown setting keeps unity");
	digital_rx_trim_set(DIGITAL_RX_AUTO_LEVEL_STEP + 1);
	digital_rx_trim_apply(b);
	CHECK(b[5] == 1000, "one past Auto level keeps unity too");
	digital_rx_trim_set(0);
}

// Off (0 dB): nothing is applied, whatever the block, and nothing of an Auto setting that ran before stays
static void test_off_applies_nothing(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES], in[AUDIO_BLOCK_SAMPLES];

	for (uint8_t from = DIGITAL_RX_AUTO_STEP; from <= DIGITAL_RX_AUTO_LEVEL_STEP; from++) {
		digital_rx_trim_set(0);
		digital_rx_trim_apply(b);
		digital_rx_trim_set(from);
		for (unsigned n = 0; n < 60; n++) {	// train the gain: a quiet voice up (Auto boost), a loud one down (Auto level)
			tone(b, from == DIGITAL_RX_AUTO_STEP ? 1500 : 20000);
			digital_rx_trim_apply(b);
		}
		CHECK(digital_rx_trim_auto_gain() != 256, "the Auto setting %u had a gain (%u)", from, digital_rx_trim_auto_gain());

		digital_rx_trim_set(0);
		static const int amps[] = { 0, 30, 1500, 8000, 20000, 32767 };
		for (unsigned i = 0; i < sizeof amps / sizeof amps[0]; i++) {
			tone(in, amps[i]);
			memcpy(b, in, sizeof in);
			digital_rx_trim_apply(b);
			CHECK(memcmp(in, b, sizeof in) == 0, "Off leaves a block of peak %d untouched (after Auto %u)", amps[i], from);
		}
		CHECK(digital_rx_trim_auto_gain() == 256, "and reports unity");
	}
}

static void test_stored_value(void)
{
	CHECK(digital_rx_trim_step(DIGITAL_RX_AUTO_STEP) == DIGITAL_RX_AUTO_STEP, "Auto is a stored step");
	CHECK(digital_rx_trim_step(DIGITAL_RX_AUTO_LEVEL_STEP) == DIGITAL_RX_AUTO_LEVEL_STEP, "Auto level is a stored step");
	CHECK(digital_rx_trim_step(DIGITAL_RX_AUTO_LEVEL_STEP + 1) == 0, "an older or unknown value is 0 dB");
	CHECK(digital_rx_trim_db(DIGITAL_RX_AUTO_STEP) == DIGITAL_RX_AUTO_VALUE, "Auto boost reads as its list value");
	CHECK(digital_rx_trim_db(DIGITAL_RX_AUTO_LEVEL_STEP) == DIGITAL_RX_AUTO_LEVEL_VALUE, "Auto level reads as its own");
	CHECK(DIGITAL_RX_AUTO_VALUE != DIGITAL_RX_AUTO_LEVEL_VALUE && DIGITAL_RX_AUTO_LEVEL_VALUE > DIGITAL_RX_TRIM_DB *
	      DIGITAL_RX_BOOST_MAX, "the two list values differ and no fixed level can be mistaken for them");
	CHECK(digital_rx_trim_db(0) == 0 && digital_rx_trim_db(1) == -6 && digital_rx_trim_db(4) == 6 &&
	      digital_rx_trim_db(5) == 12, "the fixed levels read as before");
	CHECK(DIGITAL_RX_AUTO_VALUE > DIGITAL_RX_TRIM_DB * DIGITAL_RX_BOOST_MAX, "no fixed level can be mistaken for it");
}

// Auto level
static void start_level(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	digital_rx_trim_set(0);
	digital_rx_trim_apply(b);
	digital_rx_trim_set(DIGITAL_RX_AUTO_LEVEL_STEP);
}

// A voice of this peak, played for n blocks; returns the last block's mean level and leaves it in b
static int play(int16_t *b, int amp, unsigned n)
{
	int m = 0;
	for (unsigned i = 0; i < n; i++) {
		tone(b, amp);
		digital_rx_trim_apply(b);
		m = mean_of(b);
	}
	return m;
}

static void test_level_normal_voice_untouched(void)
{
	int16_t in[AUDIO_BLOCK_SAMPLES], out[AUDIO_BLOCK_SAMPLES];

	start_level();
	for (unsigned n = 0; n < 200; n++) {
		tone(in, 5700 + (int)(n * 37 % 1200));	// mean level 3600..4400 around the 4000 target
		memcpy(out, in, sizeof in);
		digital_rx_trim_apply(out);
		CHECK(memcmp(in, out, sizeof in) == 0, "block %u of a voice at the target is unchanged", n);
		CHECK(digital_rx_trim_auto_gain() == 256, "gain stays at unity (%u)", digital_rx_trim_auto_gain());
	}
	digital_rx_trim_set(0);
}

static void test_level_loud_voice_comes_down(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	tone(b, 20000);	// mean level 12700: about -10 dB wanted
	digital_rx_trim_apply(b);
	int g = digital_rx_trim_auto_gain();
	CHECK(g > 70 && g < 90, "a loud voice takes the gain down at once (%d)", g);
	int m = mean_of(b);
	CHECK(m > 3500 && m < 4500, "and plays at the target level in its first block (%d)", m);
	CHECK(peak_of(b) <= 20000 * g / 256 + 2, "no boost on a loud voice");
	for (unsigned n = 0; n < 40; n++) {
		m = play(b, 20000, 1);
		CHECK(m > 3500 && m < 4500, "it stays there (%d)", m);
	}
	digital_rx_trim_set(0);
}

static void test_level_quiet_voice_comes_up(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	int m = play(b, 2000, 1);	// mean level 1270: about +10 dB wanted
	CHECK(m < 1900, "the first block has only started to rise (%d)", m);
	uint16_t last = digital_rx_trim_auto_gain();
	for (unsigned n = 0; n < 99; n++) {
		m = play(b, 2000, 1);
		CHECK(digital_rx_trim_auto_gain() >= last, "only rising for a steady quiet voice");
		last = digital_rx_trim_auto_gain();
	}
	CHECK(m > 3500 && m < 4500, "after two seconds a quiet voice plays at the target (%d)", m);
	digital_rx_trim_set(0);
}

static void test_level_equalizes_talkers(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];
	static const int amps[] = { 1500, 20000, 3000, 12000, 2000, 24000 };

	start_level();
	for (unsigned t = 0; t < sizeof amps / sizeof amps[0]; t++) {
		for (unsigned i = 0; i < 60; i++) {	// the pause between talkers
			memset(b, 0, sizeof b);
			digital_rx_trim_apply(b);
		}
		int m = play(b, amps[t], 120);
		CHECK(m > 3300 && m < 4700, "talker %u (peak %d) plays at the common level (%d)", t, amps[t], m);
		CHECK(peak_of(b) <= 32767, "no wrap");
	}
	digital_rx_trim_set(0);
}

static void test_level_limits(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	for (unsigned i = 0; i < 60; i++) {
		memset(b, 0, sizeof b);
		digital_rx_trim_apply(b);
	}
	int m = play(b, 800, 200);	// mean 510: more than +12 dB would be wanted
	CHECK(digital_rx_trim_auto_gain() >= 1000 && digital_rx_trim_auto_gain() <= 1024, "a very quiet voice stops at +12 dB (%u)",
	      digital_rx_trim_auto_gain());
	CHECK(m > 1900 && m < 2100, "and plays below the target (%d)", m);

	for (unsigned i = 0; i < 60; i++) {
		memset(b, 0, sizeof b);
		digital_rx_trim_apply(b);
	}
	m = play(b, 32000, 50);	// mean 20400: more than -12 dB would be wanted
	CHECK(digital_rx_trim_auto_gain() == 64, "a very loud voice stops at -12 dB (%u)", digital_rx_trim_auto_gain());
	CHECK(m > 5000 && m < 5300, "and plays above the target (%d)", m);
	digital_rx_trim_set(0);
}

static void test_level_loud_onset_no_blast(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	play(b, 1500, 100);
	CHECK(digital_rx_trim_auto_gain() > 900, "up at +12 dB first");
	tone(b, 30000);	// the next talker is loud and there was no pause
	digital_rx_trim_apply(b);
	CHECK(digital_rx_trim_auto_gain() == 64, "the gain drops at once, to -12 dB at most (%u)", digital_rx_trim_auto_gain());
	CHECK(peak_of(b) <= 30000 / 4 + 2, "the first block of the loud voice is not louder than its own level (%d)", peak_of(b));
	digital_rx_trim_set(0);
}

static void test_level_pauses_and_modes(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	play(b, 20000, 20);
	uint16_t g = digital_rx_trim_auto_gain();
	CHECK(g < 100, "a loud voice is down");
	for (unsigned n = 0; n < 40; n++) {
		tone(b, 40);
		digital_rx_trim_apply(b);
		CHECK(digital_rx_trim_auto_gain() == g, "a pause keeps the gain");
	}
	for (unsigned n = 0; n < 60; n++) {
		memset(b, 0, sizeof b);
		digital_rx_trim_apply(b);
	}
	CHECK(digital_rx_trim_auto_gain() == 256, "a second of silence returns to unity");

	play(b, 20000, 20);
	CHECK(digital_rx_trim_auto_gain() < 100, "down again");
	digital_rx_trim_set(DIGITAL_RX_AUTO_STEP);	// to Auto boost: unity first, and a loud voice is left alone
	tone(b, 20000);
	int16_t in[AUDIO_BLOCK_SAMPLES];
	memcpy(in, b, sizeof in);
	digital_rx_trim_apply(b);
	CHECK(memcmp(in, b, sizeof in) == 0 && digital_rx_trim_auto_gain() == 256, "Auto boost never cuts a loud voice");

	digital_rx_trim_set(DIGITAL_RX_AUTO_LEVEL_STEP);	// and back: the other mode's state is gone
	tone(b, 6000);	// mean level 3800, inside the dead band around the target
	digital_rx_trim_apply(b);
	CHECK(digital_rx_trim_auto_gain() == 256, "a voice at the target keeps unity after a mode change");
	digital_rx_trim_set(0);
}

static void test_level_full_scale(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES];

	start_level();
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		b[i] = i & 1 ? INT16_MAX : INT16_MIN;
	digital_rx_trim_apply(b);
	CHECK(b[0] < 0 && b[1] > 0 && digital_rx_trim_auto_gain() == 64, "full-scale samples are cut without overflow (%u)",
	      digital_rx_trim_auto_gain());
	digital_rx_trim_set(0);
}

// A stream that stopped between calls (no blocks, so no pause seen) starts the next voice at unity
static void test_stream_restart(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES], in[AUDIO_BLOCK_SAMPLES];

	start_level();
	play(b, 24000, 20);
	CHECK(digital_rx_trim_auto_gain() < 100, "a loud talker is down");
	digital_rx_trim_restart();
	tone(in, 6000);
	memcpy(b, in, sizeof in);
	digital_rx_trim_apply(b);
	CHECK(memcmp(in, b, sizeof in) == 0, "the next call's first block is at unity (%u)", digital_rx_trim_auto_gain());
	play(b, 24000, 1);
	CHECK(digital_rx_trim_auto_gain() < 100, "one restart clears it once only");
	digital_rx_trim_set(DIGITAL_RX_TRIM_MAX);
	digital_rx_trim_restart();
	for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
		b[i] = 8000;
	digital_rx_trim_apply(b);
	CHECK(b[5] == 1000, "a fixed level is not changed by a restart (%d)", b[5]);
	digital_rx_trim_set(0);
}

static void test_fixed_boost_limits(void)
{
	int16_t b[AUDIO_BLOCK_SAMPLES] = { 20000, -20000, INT16_MAX, INT16_MIN, 100, -100 };

	digital_rx_trim_set(DIGITAL_RX_TRIM_MAX + 1);
	digital_rx_trim_apply(b);
	CHECK(b[0] == INT16_MAX && b[1] == INT16_MIN && b[2] == INT16_MAX && b[3] == INT16_MIN, "+6 dB stops at full scale");
	CHECK(b[4] == 200 && b[5] == -200, "and doubles what fits");
	digital_rx_trim_set(0);
}

int main(void)
{
	test_stream_restart();
	test_fixed_boost_limits();
	test_stored_value();
	test_off_applies_nothing();
	test_normal_voice_untouched();
	test_quiet_voice_comes_up();
	test_gain_in_between();
	test_loud_onset();
	test_pauses();
	test_ramp_has_no_step();
	test_fixed_levels_as_before();
	test_level_normal_voice_untouched();
	test_level_loud_voice_comes_down();
	test_level_quiet_voice_comes_up();
	test_level_equalizes_talkers();
	test_level_limits();
	test_level_loud_onset_no_blast();
	test_level_pauses_and_modes();
	test_level_full_scale();
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
