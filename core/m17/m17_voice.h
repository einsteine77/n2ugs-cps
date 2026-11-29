// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 voice between the engine (m17_engine.h, 16 bytes per 40 ms stream frame) and the board's PCM audio
// (hal_audio_t), through Codec 2 at 3200 bit/s (core/codec2): one 8-byte Codec 2 frame per 20 ms audio block, two per
// stream frame. The shape of core/p25/p25Voice.c:
//
//  RX: the engine's rx_voice hook queues the two frames; the audio block callback decodes one per block. Playback
//      starts once M17_VOICE_PRIME frames are queued and M17_VOICE_LEAD silent blocks have passed. A block with
//      nothing queued during a call plays silence.
//  TX: while a transmission is on (m17VoiceTx) the audio block callback encodes each mic block; two frames make a
//      stream frame the engine's tx_voice hook takes. With none ready the engine sends silence.
//
// Threading as p25Voice.h: begin, poll, tx and end in the radio core's task, the hooks in the provider's task, the
// codec only in the audio callback; single producer / single consumer queues. No RTOS call.
//
// Memory: none of its own. Codec 2 allocates its state once, at the first audio block, from the arena m17VoiceBegin is
// given (M17_VOICE_ARENA bytes: the vocoder's code window, lent while M17 runs, radio_m17.c); nothing
// is allocated afterwards. Its frames (about 20 KB, M17_VOICE_STACK) go on the stack m17VoiceBegin is given, not the
// audio task's (docs/spec/m17.md 6).
#ifndef M17_VOICE_H
#define M17_VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hal_audio.h"
#include "m17_engine.h"

#define M17_C2_BYTES		8	// one 3200 bit/s Codec 2 frame (64 bits, 20 ms)
#define M17_VOICE_QUEUE		16	// frames (320 ms), power of two
#define M17_VOICE_PRIME		4	// frames queued before playback starts: two stream frames
#define M17_VOICE_LEAD		1	// blocks of silence after that, the margin for the next stream frame
#define M17_VOICE_TX_QUEUE	4	// stream frames (two Codec 2 frames each) waiting for the engine, power of two
#ifndef M17_VOICE_ARENA
#define M17_VOICE_ARENA		31744	// bytes for Codec 2's state and FFT tables (m17VoiceTest: 30752 on a 64-bit host)
#endif
// The PCM cadence is 20 ms. Leave 2 ms per block for scheduling and modem work.
#define M17_VOICE_BUDGET_US	18000u
#define M17_VOICE_MAX_LAG_US	20000u
#ifndef M17_VOICE_STACK
#define M17_VOICE_STACK		24576	// bytes of stack for Codec 2's frames (about 20 KB measured on a host)
#endif

typedef struct {
	uint32_t rx_in;		// Codec 2 frames the engine handed in
	uint32_t rx_frames;	// decoded and played
	uint32_t rx_calls;
	uint32_t rx_underruns;	// blocks with nothing queued during a call
	uint32_t rx_overflows;	// frames dropped, queue full
	uint32_t tx_frames;	// stream frames handed to the engine
	uint32_t tx_encoded;	// mic blocks encoded
	uint32_t tx_dropped;	// stream frames dropped, queue full
	uint32_t arena_used;	// bytes of the arena Codec 2 took
	uint32_t alloc_fails;	// allocations the arena could not give (Codec 2 then is not started)
	uint32_t create_us;	// how long codec2_create took (the clock m17VoiceBegin was given)
	uint32_t enc_us, enc_us_max;	// the latest encode of a 20 ms block, and the longest
	uint32_t dec_us, dec_us_max;	// the same for decode
} m17_voice_stats_t;

void m17VoiceInit(const hal_audio_t *audio);
// Runs fn(arg) with the stack pointer at top (hal_vocoder_t.call_on_stack)
typedef void (*m17_voice_runner_t)(void (*fn)(void *arg), void *arg, void *top);
// Start (radio task, before m17_engine_begin) with mem (len bytes, 8-byte aligned) for Codec 2's state, its clock
// (now_us: free-running microseconds, NULL: not timed) and its
// stack: run calls the codec with the stack pointer at top (NULL top or run: on the audio task's own stack). Codec
// 2 is made in the arena by the audio callback's first block (its
// set-up needs the codec's stack); one that does not fit leaves the voice silent (m17_voice_stats_t.alloc_fails)
void m17VoiceBegin(void *mem, size_t len, m17_voice_runner_t run, void *top, uint32_t (*now_us)(void));
// The current receive or transmit stream fell behind the PCM cadence. Any task.
bool m17VoiceSlow(void);
bool m17VoiceTxSlow(void);	// a receive overload must never deny PTT
void m17VoicePoll(void);	// every tick while M17 runs: starts the audio stream once a call is heard
void m17VoicePause(void);	// stop PCM before the RF provider switches clocks
void m17VoiceTx(bool on);
void m17VoiceSetMicGain(uint8_t step);
void m17VoiceEnd(void);
bool m17VoiceStreaming(void);
typedef bool (*m17_voice_mixer_t)(int16_t *spk);
void m17VoiceSetMixer(m17_voice_mixer_t mixer);
const m17_engine_hooks_t *m17VoiceHooks(void);
void m17VoiceGetStats(m17_voice_stats_t *out);

// The audio block callback (exposed for tests): one 20 ms block in, one out
void m17VoiceAudioBlock(const int16_t *mic, int16_t *spk, void *ctx);

// Codec 2's allocator (core/codec2 is built with malloc, calloc and free mapped to these): the arena
void *codec2_malloc(size_t size);
void *codec2_calloc(size_t nmemb, size_t size);
void codec2_free(void *ptr);

#endif
