// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 voice (core/m17/m17_voice.c) on the vendored Codec 2 (core/codec2): the codec fits its arena, a synthetic
// voice through the encoder comes out as stream frames of the right size, those frames through the decoder come back
// as audio of about the same level, and the engine's filler (M17_C2_SILENCE) decodes as near silence.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "m17/m17_voice.h"
#include "codec2/codec2.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// A vowel-like test voice: a 120 Hz pulse train's harmonics under two formants, with a slow level change
static void voice(unsigned block, int16_t *pcm)
{
	for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		double t = (block * AUDIO_BLOCK_SAMPLES + i) / 8000.0, v = 0;

		for (int h = 1; h * 120 < 3600; h++) {
			double f = h * 120, a = exp(-pow((f - 700) / 200, 2)) + 0.5 * exp(-pow((f - 1200) / 300, 2));

			v += a * sin(2 * M_PI * f * t);
		}
		pcm[i] = (int16_t)(3000 * v * (0.6 + 0.4 * sin(2 * M_PI * 1.5 * t)));
	}
}

static double rms(const int16_t *p, int n)
{
	double s = 0;

	for (int i = 0; i < n; i++)
		s += (double)p[i] * p[i];
	return sqrt(s / n);
}

// Read a Gray-coded field from the standard 3200 bit/s frame.
static unsigned c2_field(const uint8_t *bits, unsigned start, unsigned width)
{
	unsigned gray = 0, value;

	for (unsigned i = 0; i < width; i++)
		gray = (gray << 1) | ((bits[(start + i) / 8] >> (7 - (start + i) % 8)) & 1);
	value = gray;
	while (gray >>= 1)
		value ^= gray;
	return value;
}

// The window's stack, as the HR_C7000's call_on_stack gives it: the codec runs on a stack of M17_VOICE_STACK bytes
// (a ucontext here), painted so the test sees how deep it went
#include <ucontext.h>
static uint64_t arena_mem[M17_VOICE_ARENA / 8];
static uint8_t alt_stack[M17_VOICE_STACK] __attribute__((aligned(16)));
static ucontext_t main_ctx, codec_ctx;
static void (*run_fn)(void *);
static void *run_arg;
static unsigned runs;
static void trampoline(void) { run_fn(run_arg); }
static void run_on_alt(void (*fn)(void *arg), void *arg, void *top)
{
	CHECK(top == alt_stack + sizeof(alt_stack));
	run_fn = fn;
	run_arg = arg;
	getcontext(&codec_ctx);
	codec_ctx.uc_stack.ss_sp = alt_stack;
	codec_ctx.uc_stack.ss_size = sizeof(alt_stack);
	codec_ctx.uc_link = &main_ctx;
	makecontext(&codec_ctx, trampoline, 0);
	swapcontext(&main_ctx, &codec_ctx);
	runs++;
}
static size_t alt_used(void)
{
	size_t i = 0;

	while (i < sizeof(alt_stack) && alt_stack[i] == 0xA5)
		i++;
	return sizeof(alt_stack) - i;
}

// Use the host clock for the codec performance test and a synthetic clock for deadline tests.
static uint32_t host_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000);
}
static uint32_t test_t, test_step;
static uint32_t test_us(void) { return test_t += test_step; }

int main(void)
{
	const m17_engine_hooks_t *h = m17VoiceHooks();
	m17_voice_stats_t st;
	int16_t mic[AUDIO_BLOCK_SAMPLES] = { 0 }, spk[AUDIO_BLOCK_SAMPLES];
	static uint8_t frames[60][M17_STREAM_BYTES];
	unsigned nf = 0;
	double in_rms = 0, out_rms = 0;

	m17VoiceInit(NULL);	// no board audio: the callback is driven here
	memset(alt_stack, 0xA5, sizeof(alt_stack));
	m17VoiceBegin(arena_mem, sizeof(arena_mem), run_on_alt, alt_stack + sizeof(alt_stack), host_us);
	m17VoiceAudioBlock(mic, spk, NULL);	// the first block makes the codec
	m17VoiceGetStats(&st);
	printf("m17 voice: Codec 2 3200 takes %u of %u arena bytes\n", st.arena_used, M17_VOICE_ARENA);
	CHECK(st.alloc_fails == 0 && st.arena_used > 0 && st.arena_used <= M17_VOICE_ARENA);

	// TX: 120 blocks (2.4 s) of voice in, a stream frame (two Codec 2 frames) out every second block
	m17VoiceTx(true);
	for (unsigned b = 0; b < 120; b++) {
		uint8_t d[M17_STREAM_BYTES];

		voice(b, mic);
		in_rms += rms(mic, AUDIO_BLOCK_SAMPLES);
		m17VoiceAudioBlock(mic, spk, NULL);
		CHECK(rms(spk, AUDIO_BLOCK_SAMPLES) == 0);	// the speaker is silent while transmitting
		if (h->tx_voice(d, NULL)) {
			CHECK(b % 2 == 1);
			memcpy(frames[nf++], d, M17_STREAM_BYTES);
		}
	}
	m17VoiceTx(false);
	m17VoiceGetStats(&st);
	CHECK(nf == 60 && st.tx_encoded == 120 && st.tx_frames == 60);

	// The fixed TX path still emits standard Codec 2: the 120 Hz test voice must not collapse to noise or an octave error.
	unsigned voiced = 0, pitched = 0;
	for (unsigned f = 0; f < nf; f++) {
		for (unsigned half = 0; half < 2; half++) {
			const uint8_t *bits = frames[f] + half * M17_C2_BYTES;

			if ((bits[0] & 0xC0) != 0xC0)
				continue;
			voiced++;
			unsigned pitch = c2_field(bits, 2, 7);
			pitched += pitch >= 20 && pitch <= 32;
		}
	}
	printf("m17 voice: %u voiced frames, %u at the expected 120 Hz pitch\n", voiced, pitched);
	CHECK(voiced >= 100 && pitched >= 90);

	// RX: the frames back through the hooks as the engine delivers them, one stream frame per two blocks
	m17_call_t call = { .have_lsf = true };
	h->rx_start(&call, NULL);
	unsigned played = 0;
	for (unsigned b = 0; b < 140; b++) {
		if (b % 2 == 0 && b / 2 < nf)
			h->rx_voice(frames[b / 2], NULL);
		if (b / 2 == nf)
			h->rx_end(NULL);
		m17VoiceAudioBlock(mic, spk, NULL);
		double r = rms(spk, AUDIO_BLOCK_SAMPLES);
		out_rms += r;
		played += r > 0;
	}
	m17VoiceGetStats(&st);
	printf("m17 voice: in %.0f rms, decoded %.0f rms, %u blocks played, %u underruns\n", in_rms / 120, out_rms / played,
	       played, st.rx_underruns);
	CHECK(st.rx_in == 120 && st.rx_frames == 120 && st.rx_calls == 1 && st.rx_underruns == 0 && st.rx_overflows == 0);
	CHECK(played >= 110);
	// A vocoder is no waveform coder: the level, not the samples, survives
	CHECK(out_rms / played > 0.3 * in_rms / 120 && out_rms / played < 3 * in_rms / 120);

	// The engine's filler (M17_C2_SILENCE) through the decoder, a new call: near silence
	{
		static const uint8_t zero[M17_STREAM_BYTES] = M17_C2_SILENCE;
		double z = 0;

		h->rx_start(&call, NULL);
		for (unsigned b = 0; b < 24; b++) {
			if (b % 2 == 0)
				h->rx_voice(zero, NULL);
			m17VoiceAudioBlock(mic, spk, NULL);
			z += rms(spk, AUDIO_BLOCK_SAMPLES);
		}
		h->rx_end(NULL);
		printf("m17 voice: the silence frames decode at %.0f rms\n", z / 20);
		CHECK(z / 20 < 0.05 * in_rms / 120);
	}

	// Host speed, for scale only: the radio's core has no FPU and runs this as software floating point
	{
		clock_t t0 = clock();

		m17VoiceTx(true);
		for (unsigned b = 0; b < 500; b++) {
			uint8_t d[M17_STREAM_BYTES];

			voice(b, mic);
			m17VoiceAudioBlock(mic, spk, NULL);
			(void)h->tx_voice(d, NULL);
		}
		m17VoiceTx(false);
		double enc = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / 500;
		t0 = clock();
		h->rx_start(&call, NULL);
		for (unsigned b = 0; b < 500; b++) {
			if (b % 2 == 0)
				h->rx_voice(frames[(b / 2) % nf], NULL);
			m17VoiceAudioBlock(mic, spk, NULL);
		}
		printf("m17 voice: host time per 20 ms block: encode %.1f us, decode %.1f us\n", enc,
		       (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / 500);
	}
	m17VoiceGetStats(&st);
	printf("m17 voice: host create %u us, encode max %u us, decode max %u us\n", st.create_us, st.enc_us_max,
	       st.dec_us_max);
	CHECK(st.enc_us_max > 0 && st.dec_us_max > 0 && st.enc_us_max < M17_VOICE_BUDGET_US && !m17VoiceSlow());
	m17VoiceEnd();

	m17VoiceBegin(arena_mem, sizeof(arena_mem), run_on_alt, alt_stack + sizeof(alt_stack), test_us);
	m17VoiceTx(true);
	// An occasional 24 ms encode is absorbed by the next 10 ms encode, with a full outgoing voice frame.
	for (unsigned b = 0; b < 12; b++) {
		uint8_t d[M17_STREAM_BYTES];

		test_step = b % 2 == 0 ? 24000 : 10000;
		voice(b, mic);
		m17VoiceAudioBlock(mic, spk, NULL);
		CHECK(!m17VoiceSlow() && h->tx_voice(d, NULL) == (b % 2 == 1));
	}
	m17VoiceGetStats(&st);
	uint32_t before = st.tx_encoded;
	test_step = 24000;
	for (unsigned b = 0; b < 10; b++)
		m17VoiceAudioBlock(mic, spk, NULL);
	m17VoiceGetStats(&st);
	CHECK(m17VoiceTxSlow() && st.tx_encoded == before + 4 && st.enc_us_max >= 24000);
	m17VoiceTx(false);
	m17VoicePause();

	// An RX overload silences only that call. A subsequent receive call can decode speech again.
	uint32_t decoded = st.rx_frames;
	h->rx_start(&call, NULL);
	for (unsigned b = 0; b < 16; b++) {
		if (b % 2 == 0)
			h->rx_voice(frames[(b / 2) % nf], NULL);
		m17VoiceAudioBlock(mic, spk, NULL);
	}
	m17VoiceGetStats(&st);
	CHECK(m17VoiceSlow() && !m17VoiceTxSlow() && st.rx_frames == decoded + 3);
	CHECK(rms(spk, AUDIO_BLOCK_SAMPLES) == 0);
	h->rx_end(NULL);
	test_step = 10000;
	h->rx_start(&call, NULL);
	for (unsigned b = 0; b < 16; b++) {
		if (b % 2 == 0)
			h->rx_voice(frames[(b / 2) % nf], NULL);
		m17VoiceAudioBlock(mic, spk, NULL);
	}
	m17VoiceGetStats(&st);
	CHECK(!m17VoiceSlow() && st.rx_frames > decoded + 3 && rms(spk, AUDIO_BLOCK_SAMPLES) > 0);
	printf("m17 voice: codec ran %u times on its own stack, %zu of %u bytes used\n", runs, alt_used(),
	       (unsigned)M17_VOICE_STACK);
	CHECK(runs > 600 && alt_used() < sizeof(alt_stack) - 2048);
	m17VoiceEnd();
	printf("m17VoiceTest: %s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
