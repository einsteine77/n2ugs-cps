// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 voice: engine stream contents <-> Codec 2 3200 <-> PCM blocks (m17_voice.h)
#include "config.h"
#if CONFIG_M17	// the whole file
#include "m17_voice.h"
#include "radio/digital_rx_trim.h"

#include <stddef.h>
#include <string.h>

#include "codec2/codec2.h"

#if (M17_VOICE_QUEUE & (M17_VOICE_QUEUE - 1)) != 0 || (M17_VOICE_TX_QUEUE & (M17_VOICE_TX_QUEUE - 1)) != 0
#error "the M17 voice queues must be powers of two"
#endif

#define LOAD(x)		__atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v)	__atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

// ── Codec 2's arena: a bump allocator over the memory m17VoiceBegin is given, emptied when the codec is made. Codec 2
// allocates only in codec2_create ──
static uint8_t *arena;			// 8-byte aligned
static size_t arena_len;
static size_t arena_at;
static m17_voice_stats_t stats;

void *codec2_malloc(size_t size)
{
	size = (size + 7u) & ~(size_t)7u;
	if (size > arena_len - arena_at) {
		stats.alloc_fails++;
		return NULL;
	}
	void *p = arena + arena_at;
	arena_at += size;
	stats.arena_used = (uint32_t)arena_at;
	return p;
}

void *codec2_calloc(size_t nmemb, size_t size)
{
	void *p = nmemb && size > ((size_t)-1) / nmemb ? NULL : codec2_malloc(nmemb * size);

	if (p)
		memset(p, 0, nmemb * size);
	return p;
}

void codec2_free(void *ptr)
{
	(void)ptr;	// the arena is emptied as a whole
}

static const hal_audio_t *aud;
static bool active;			// between begin and end (radio task writes, the audio callback reads)
static struct CODEC2 *c2;		// the audio callback's, made by it in the arena (codec)
static bool c2_failed;			// ... and it did not fit
static m17_voice_runner_t run_on;	// runs codec_block on stack_top (m17VoiceBegin), NULL: on the caller's stack
static void *stack_top;
static bool streaming;			// radio task only

// RX queue of Codec 2 frames: producer the provider's task (head), consumer the audio callback (tail)
static uint8_t rxq[M17_VOICE_QUEUE][M17_C2_BYTES];
static uint8_t rxq_seq[M17_VOICE_QUEUE];
static uint8_t rx_head, rx_tail;
static uint8_t rx_seq, rx_end_seq;	// a start bumps the sequence, an end copies it (provider's task)

// TX: transmissions counted by the radio task (odd while one is on); stream frames from the audio callback (head) to
// the provider's task (tail)
static uint8_t tx_gen;
static uint8_t txq[M17_VOICE_TX_QUEUE][M17_STREAM_BYTES];
static uint8_t txq_gen[M17_VOICE_TX_QUEUE];
static uint8_t tx_head, tx_tail;
static uint16_t mic_gain_q8 = 256;

// Audio callback state
static uint8_t cb_tx_gen, cb_seq, cb_lead, cb_half;
static bool cb_live, cb_playing, cb_speaker, cb_mixing;
static uint8_t cb_pair[M17_STREAM_BYTES];
static m17_voice_mixer_t mixer;

// ── Hooks (provider's task) ──
static void rx_start(const m17_call_t *c, void *ctx)
{
	(void)c;
	(void)ctx;
	STORE(rx_seq, (uint8_t)(rx_seq + 1));
}

static void rx_voice(const uint8_t data[M17_STREAM_BYTES], void *ctx)
{
	(void)ctx;
	for (unsigned k = 0; k < 2; k++) {
		uint8_t h = rx_head;

		stats.rx_in++;
		if ((uint8_t)(h - LOAD(rx_tail)) >= M17_VOICE_QUEUE) {
			stats.rx_overflows++;
			continue;
		}
		memcpy(rxq[h & (M17_VOICE_QUEUE - 1)], data + k * M17_C2_BYTES, M17_C2_BYTES);
		rxq_seq[h & (M17_VOICE_QUEUE - 1)] = rx_seq;
		STORE(rx_head, (uint8_t)(h + 1));
	}
}

static void rx_end(void *ctx)
{
	(void)ctx;
	STORE(rx_end_seq, rx_seq);
}

static bool tx_voice(uint8_t data[M17_STREAM_BYTES], void *ctx)
{
	uint8_t g = LOAD(tx_gen), t = tx_tail, h = LOAD(tx_head);

	(void)ctx;
	while (t != h && txq_gen[t & (M17_VOICE_TX_QUEUE - 1)] != g)
		t++;	// left over from an earlier transmission
	if (t == h) {
		STORE(tx_tail, t);
		return false;
	}
	memcpy(data, txq[t & (M17_VOICE_TX_QUEUE - 1)], M17_STREAM_BYTES);
	STORE(tx_tail, (uint8_t)(t + 1));
	stats.tx_frames++;
	return true;
}

static const m17_engine_hooks_t hooks = { rx_start, rx_voice, rx_end, tx_voice, NULL, NULL };

// Charge late blocks against one PCM period of slack and let faster blocks repay it. Limit a persistently slow
// codec so the higher-priority audio task cannot starve the radio and UI.
static uint32_t (*now_fn)(void);
static uint32_t codec_lag_us;
static bool rx_slow, tx_slow;

static uint32_t clock_us(void)
{
	return now_fn != NULL ? now_fn() : 0;
}

static bool on_time(uint32_t *last, uint32_t *max, uint32_t t0)
{
	uint32_t us = clock_us() - t0;

	*last = us;
	if (us > *max)
		*max = us;
	if (us <= M17_VOICE_BUDGET_US) {
		uint32_t spare = M17_VOICE_BUDGET_US - us;
		codec_lag_us = spare < codec_lag_us ? codec_lag_us - spare : 0;
		return true;
	}
	uint32_t late = us - M17_VOICE_BUDGET_US;
	if (late >= M17_VOICE_MAX_LAG_US - codec_lag_us)
		return false;
	codec_lag_us += late;
	return true;
}

// ── Audio callback ──
static void speaker(bool on)
{
	if (cb_speaker != on) {
		cb_speaker = on;
		if (aud != NULL && aud->speaker_pcm != NULL)
			aud->speaker_pcm(on);
	}
}

static void silence(int16_t *spk)
{
	memset(spk, 0, AUDIO_BLOCK_SAMPLES * sizeof(int16_t));
}

static void rx_block(struct CODEC2 *c, int16_t *spk)
{
	uint8_t seq = LOAD(rx_seq);

	if (seq != cb_seq) {
		cb_seq = seq;
		cb_live = true;
		cb_playing = cb_speaker = false;
		cb_lead = 0;
		codec_lag_us = 0;
		STORE(rx_slow, false);
	}
	if (LOAD(rx_slow)) {
		silence(spk);
		return;
	}
	uint8_t t = rx_tail, h = LOAD(rx_head);
	while (t != h && rxq_seq[t & (M17_VOICE_QUEUE - 1)] != cb_seq)
		t++;
	STORE(rx_tail, t);
	bool ended = LOAD(rx_end_seq) == cb_seq;
	uint8_t queued = (uint8_t)(h - t);

	if (!cb_live) {
		silence(spk);
		return;
	}
	if (!cb_playing) {
		if (queued < M17_VOICE_PRIME && !(ended && queued > 0)) {
			if (ended)
				cb_live = false;
			silence(spk);
			return;
		}
		cb_playing = true;
		cb_lead = M17_VOICE_LEAD;
		stats.rx_calls++;
		speaker(true);
	}
	if (cb_lead) {
		cb_lead--;
		silence(spk);
		return;
	}
	if (queued == 0) {
		if (ended) {
			cb_live = cb_playing = false;
			speaker(false);
		} else {
			stats.rx_underruns++;
		}
		silence(spk);
		return;
	}
	uint32_t t0 = clock_us();
	codec2_decode(c, spk, rxq[t & (M17_VOICE_QUEUE - 1)]);
	STORE(rx_tail, (uint8_t)(t + 1));
	if (!on_time(&stats.dec_us, &stats.dec_us_max, t0)) {
		STORE(rx_slow, true);
		speaker(false);
		silence(spk);
		return;
	}
	stats.rx_frames++;
}

static void tx_block(struct CODEC2 *c, uint8_t g, const int16_t *mic)
{
	int16_t scaled[AUDIO_BLOCK_SAMPLES];
	int32_t gain = LOAD(mic_gain_q8);

	for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
		int32_t v = (mic[i] * gain) / 256;

		scaled[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
	uint32_t t0 = clock_us();
	codec2_encode(c, cb_pair + cb_half * M17_C2_BYTES, scaled);
	stats.tx_encoded++;
	if (!on_time(&stats.enc_us, &stats.enc_us_max, t0)) {
		STORE(tx_slow, true);
		return;
	}
	cb_half ^= 1;
	if (cb_half)
		return;		// the first half of a stream frame
	uint8_t h = tx_head;
	if ((uint8_t)(h - LOAD(tx_tail)) >= M17_VOICE_TX_QUEUE) {
		stats.tx_dropped++;
		return;
	}
	memcpy(txq[h & (M17_VOICE_TX_QUEUE - 1)], cb_pair, M17_STREAM_BYTES);
	txq_gen[h & (M17_VOICE_TX_QUEUE - 1)] = g;
	STORE(tx_head, (uint8_t)(h + 1));
}

// Codec 2 is made here, in the audio task, the first time a block comes: its set-up needs the stack the codec needs,
// which the radio task does not have
static struct CODEC2 *codec(void)
{
	if (c2 == NULL && !c2_failed) {
		arena_at = 0;
		uint32_t t0 = clock_us();
		c2 = codec2_create(CODEC2_MODE_3200);
		stats.create_us = clock_us() - t0;
		if (c2 == NULL || codec2_bits_per_frame(c2) != 8 * M17_C2_BYTES ||
		    codec2_samples_per_frame(c2) != AUDIO_BLOCK_SAMPLES) {
			c2 = NULL;
			c2_failed = true;
		}
	}
	return c2;
}

// What a block does with the codec: made on the first one, then encode or decode. Runs on the stack m17VoiceBegin was
// given where there is one (Codec 2's frames take about 20 KB: more than the audio task's stack)
typedef struct {
	const int16_t *mic;
	int16_t *spk;
} block_t;

static void codec_block(void *arg)
{
	const block_t *b = arg;
	struct CODEC2 *c = codec();
	uint8_t g = LOAD(tx_gen);

	if (c == NULL) {
		silence(b->spk);
	} else if (g & 1u) {
		if (g != cb_tx_gen) {
			cb_tx_gen = g;
			cb_half = 0;
			codec_lag_us = 0;
			STORE(rx_slow, false);
			speaker(false);
		}
		if (!LOAD(tx_slow))
			tx_block(c, g, b->mic);
		silence(b->spk);
	} else {
		if (cb_tx_gen != g)
			codec_lag_us = 0;
		cb_tx_gen = g;
		rx_block(c, b->spk);
	}
}

void m17VoiceAudioBlock(const int16_t *mic, int16_t *spk, void *ctx)
{
	block_t b = { mic, spk };

	(void)ctx;
	if (!LOAD(active))
		silence(spk);
	else if (run_on != NULL)
		run_on(codec_block, &b, stack_top);
#ifdef HAL_VOCODER_WINDOW
	else
		silence(spk);	// never on the audio task's stack, which has no room for the codec (and stack-check knows)
#else
	else
		codec_block(&b);
#endif
	digital_rx_trim_apply(spk);
	m17_voice_mixer_t mix = LOAD(mixer);
	if (mix != NULL && mix(spk)) {
		cb_mixing = true;
		speaker(true);
	} else if (cb_mixing) {
		cb_mixing = false;
		if (!cb_playing)
			speaker(false);
	}
}

// ── Radio task ──
void m17VoiceInit(const hal_audio_t *audio)
{
	aud = audio;
}

void m17VoiceBegin(void *mem, size_t len, m17_voice_runner_t run, void *top, uint32_t (*now_us)(void))
{
	// The stream is stopped and the engine not started: nothing else touches this state now
	arena = mem;
	arena_len = mem != NULL ? len : 0;
	run_on = top != NULL ? run : NULL;
	stack_top = top;
	now_fn = now_us;
	c2 = NULL;
	c2_failed = false;
	rx_head = rx_tail = rx_seq = rx_end_seq = 0;
	tx_head = tx_tail = tx_gen = cb_tx_gen = 0;
	cb_seq = 0;
	cb_half = 0;
	cb_live = cb_playing = cb_speaker = cb_mixing = false;
	codec_lag_us = 0;
	STORE(rx_slow, false);
	STORE(tx_slow, false);
	STORE(active, true);
}

void m17VoicePoll(void)
{
	if (!streaming && aud != NULL && LOAD(active) && LOAD(rx_seq) != 0) {
		digital_rx_trim_restart();
		streaming = aud->start(m17VoiceAudioBlock, NULL);
	}
}

void m17VoicePause(void)
{
	if (streaming && aud != NULL) {
		aud->stop();
		if (aud->speaker_pcm != NULL)
			aud->speaker_pcm(false);
	}
	streaming = false;
	cb_speaker = false;
	STORE(tx_slow, false);
}

void m17VoiceTx(bool on)
{
	if (!LOAD(active) || on == ((tx_gen & 1u) != 0))
		return;
	STORE(tx_gen, (uint8_t)(tx_gen + 1));
	if (on && !streaming && aud != NULL) {
		digital_rx_trim_restart();
		streaming = aud->start(m17VoiceAudioBlock, NULL);
	}
}

void m17VoiceSetMicGain(uint8_t step)
{
	// 2 dB a step around unity at 5, as the other voice paths
	static const uint16_t q8[11] = { 81, 102, 128, 161, 203, 256, 322, 406, 511, 643, 810 };

	STORE(mic_gain_q8, q8[step > 10 ? 10 : step]);
}

void m17VoiceEnd(void)
{
	m17VoicePause();
	STORE(active, false);	// the stream is stopped: the codec is made again by the next call
}

bool m17VoiceStreaming(void)
{
	return streaming;
}

void m17VoiceSetMixer(m17_voice_mixer_t m)
{
	STORE(mixer, m);
}

const m17_engine_hooks_t *m17VoiceHooks(void)
{
	return &hooks;
}

bool m17VoiceSlow(void)
{
	return LOAD(rx_slow) || m17VoiceTxSlow();
}

bool m17VoiceTxSlow(void)
{
	return LOAD(tx_slow);
}

void m17VoiceGetStats(m17_voice_stats_t *out)
{
	*out = stats;
}

#endif	// CONFIG_M17
