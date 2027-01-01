// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Copyright (c) 2026 lyra XE1POC (changes)
// TETRA receive on the radio (radio_tetra.h). The tap's blocks come in the modem's task, which must not wait for a
// decoder: they go through a queue to a task of this module's own
#include "config.h"
#if CONFIG_TETRA	// the whole file
#include <stddef.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "board.h"
#include "hal_time.h"
#include "radio/radio_tetra.h"
#include "radio/radio_p25.h"
#include "radio/beep.h"
#include "codeplug/codeplug_kv.h"
#include "ui/ui_svc.h"
#include "settings/settings.h"
#include "storage/storage.h"

#define RING		2048u	// samples, a power of two: 64 ms at 32 kHz
#define BLOCK		128u	// samples a turn
#define TICK_MS		20u
#define PCM_RING	2048u	// speech at 8 kHz, a power of two: 256 ms
#define PCM_PRIME	720u	// queued before a call starts to play: a frame in 18 carries no speech
#define TASK_STACK	256u	// words, the RTOS's; the work runs on the one below (on_stack.h)
#define STACK		6144u
#define STACK_FILL	0x5AA5A55Au
// The radio task's, below audio and the modem. Above input: where the keypad shares the display's bus, a key scan waiting
// for it lends the UI the input task's priority for a whole redraw, 80 ms, and the tap's queue holds 64
#define TASK_PRIORITY	4
#define HZ_START	390000000u

typedef struct {
	tetra_rx_t rx;
	tetra_scan_t scan;
	int16_t ring[RING];
	int16_t pcm[PCM_RING];
	uint64_t stack[STACK / 8u];
} mem_t;

static mem_t *volatile mem;		// while running
static volatile uint32_t head, tail;
static volatile bool stop, stopped;
static volatile uint32_t tune_hz;
static volatile int16_t level = -130;
static SemaphoreHandle_t lock;		// the receiver: its task and the UI's calls
static TaskHandle_t task;
static radio_tetra_stats_t st;

// What outlives a session: the mode, its frequency, the filter and the marked groups
static struct {
	bool direct, filter, individual;
	uint8_t n;
	uint32_t hz[2];
	uint32_t mark[TETRA_HEARD_MAX];
	uint32_t known[TETRA_SCAN_KNOWN];	// cells used, the latest first
	uint8_t band;			// tetra_bands[]
	bool by_hand;			// no search by itself
	bool vfo_freq;			// from the VFO: on the VFO's frequency, not the last cell
	uint8_t heard_n;
	uint32_t heard[TETRA_HEARD_MAX];	// not marked, the latest first; HEARD_ENC
} keep;
static volatile bool unsaved;

// The blob: version, flags, the count, the band; the two frequencies, the marked groups and the cells used, 32 bits
// little endian. After the marked groups the ones only heard, up to 32 in all: bits 24 and 25 tell them and an
// encrypted one. The cells were appended: an older one ends before them
#define BLOB_VERSION	1u
#define HEARD_ONLY	0x01000000u
#define HEARD_ENC	0x02000000u
#define SSI(x)		((x) & 0xFFFFFFu)
#define BLOB_HEAD	12u
#define BLOB_KNOWN	(BLOB_HEAD + 4u * TETRA_HEARD_MAX)
#define BLOB_LEN	(BLOB_KNOWN + 4u * TETRA_SCAN_KNOWN)
static volatile bool requested, unavailable;
bool radio_tetra_requested(void) { return requested; }
bool radio_tetra_unavailable(void) { return unavailable; }

static tetra_rx_t *take(void);

static void put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static uint32_t get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void blob_fill(uint8_t *p, uint16_t len, void *ctx)
{
	(void)ctx;
	uint8_t n = keep.n, h = keep.heard_n;	// the UI may change it meanwhile: unsaved is then set again

	memset(p, 0, len);
	p[0] = BLOB_VERSION;
	p[1] = (uint8_t)(keep.direct | keep.filter << 1 | keep.individual << 2 | keep.by_hand << 3 | keep.vfo_freq << 4);
	h = h < TETRA_HEARD_MAX - n ? h : (uint8_t)(TETRA_HEARD_MAX - n);
	p[2] = (uint8_t)(n + h);
	p[3] = keep.band;
	put32(p + 4, keep.hz[0]);
	put32(p + 8, keep.hz[1]);
	for (unsigned i = 0; i < n; i++)
		put32(p + BLOB_HEAD + 4u * i, keep.mark[i]);
	for (unsigned i = 0; i < h; i++)
		put32(p + BLOB_HEAD + 4u * (n + i), keep.heard[i] | HEARD_ONLY);
	for (unsigned i = 0; i < TETRA_SCAN_KNOWN; i++)
		put32(p + BLOB_KNOWN + 4u * i, keep.known[i]);
}

static void blob_parse(const uint8_t *p, uint16_t len, void *ctx)
{
	(void)ctx;
	if (len < BLOB_HEAD || p[0] != BLOB_VERSION || p[2] > TETRA_HEARD_MAX || len < BLOB_HEAD + 4u * p[2])
		return;
	keep.direct = p[1] & 1u;
	keep.filter = (p[1] & 2u) != 0;
	keep.individual = (p[1] & 4u) != 0;
	keep.by_hand = (p[1] & 8u) != 0;
	keep.vfo_freq = (p[1] & 16u) != 0;
	keep.band = p[3] < TETRA_BANDS ? p[3] : 0;
	keep.hz[0] = get32(p + 4);
	keep.hz[1] = get32(p + 8);
	keep.n = keep.heard_n = 0;
	for (unsigned i = 0; i < p[2]; i++) {
		uint32_t g = get32(p + BLOB_HEAD + 4u * i);

		if (g & HEARD_ONLY)
			keep.heard[keep.heard_n++] = g & ~HEARD_ONLY;
		else
			keep.mark[keep.n++] = g;
	}
	for (unsigned i = 0; i < TETRA_SCAN_KNOWN && len >= BLOB_LEN; i++)
		keep.known[i] = get32(p + BLOB_KNOWN + 4u * i);
}

void radio_tetra_load(void)
{
	uint8_t buf[BLOB_LEN];
	int n = codeplug_kv_get(CODEPLUG_KEY_TETRA_STATE, buf, sizeof buf);
	if (n > 0 && (unsigned)n <= sizeof buf)
		blob_parse(buf, (uint16_t)n, NULL);
}

// The groups heard, for the next time
static void note_heard(const tetra_rx_t *rx)
{
	uint32_t was[TETRA_HEARD_MAX];
	uint8_t n = keep.heard_n;
	tetra_heard_t g;

	memcpy(was, keep.heard, sizeof was);
	keep.heard_n = 0;
	for (uint8_t i = 0; i < TETRA_HEARD_MAX && tetra_rx_group(rx, i, &g); i++)
		if (!g.mark)
			keep.heard[keep.heard_n++] = g.ssi | (g.enc ? HEARD_ENC : 0);
	if (n != keep.heard_n || memcmp(was, keep.heard, n * sizeof *was) != 0)
		unsaved = true;
}

void radio_tetra_save(void)
{
	tetra_rx_t *rx = take();

	if (rx != NULL) {
		note_heard(rx);
		xSemaphoreGive(lock);
	}
	if (!unsaved)
		return;
	unsaved = false;
	uint8_t buf[BLOB_LEN];
	blob_fill(buf, sizeof buf, NULL);
	const codeplug_kv_op_t ops[] = {
		{ CODEPLUG_KEY_TETRA_STATE, sizeof buf, buf },
	};
	if (codeplug_foreign() || !codeplug_kv_write(ops, 1))
		unsaved = true;
}

static void save_job(void *ctx)
{
	(void)ctx;
	radio_tetra_save();
}

static void on_tune(void *ctx, uint32_t hz)
{
	(void)ctx;
	tune_hz = hz;
	st.tunes++;
	// The radio task observes tune_hz on its next tick. No blocking queue from the decoder.
}

// The modem's task, every 8 ms
static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	mem_t *m = ctx;
	uint32_t h = head;

	st.blocks++;
	st.gaps += gap;
	if (RING - (h - tail) < n) {
		st.dropped++;
		return;
	}
	for (uint16_t i = 0; i < n; i++)
		m->ring[(h + i) % RING] = s[i];
	__atomic_thread_fence(__ATOMIC_RELEASE);
	head = h + n;
	if (task != NULL)
		xTaskNotifyGive(task);
}

// --- The speaker ---

static volatile uint32_t pcm_head, pcm_tail;
static volatile bool streaming, stream_want;
static bool primed, routed;
static int16_t blk[AUDIO_BLOCK_SAMPLES];

static void on_pcm(void *ctx, const int16_t pcm[TETRA_PCM_SAMPLES])
{
	mem_t *m = ctx;
	uint32_t h = pcm_head;

	st.voice_frames++;
	stream_want = true;
	if (PCM_RING - (h - pcm_tail) < TETRA_PCM_SAMPLES) {
		st.voice_full++;
		return;
	}
	for (unsigned i = 0; i < TETRA_PCM_SAMPLES; i++)
		m->pcm[(h + i) % PCM_RING] = pcm[i];
	__atomic_thread_fence(__ATOMIC_RELEASE);
	pcm_head = h + TETRA_PCM_SAMPLES;
}

// A block at 8 kHz: speech when there is enough of it, beeps over it
static void next_block(void)
{
	mem_t *m = mem;
	uint32_t t = pcm_tail, n = pcm_head - t;
	bool on = false;

	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	if (n >= PCM_PRIME)
		primed = true;
	if (primed && n < AUDIO_BLOCK_SAMPLES) {
		primed = false;			// the call is over, or a hole in it
		st.voice_dry++;
	}
	if (m != NULL && primed) {
		for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
			blk[i] = m->pcm[(t + i) % PCM_RING];
		pcm_tail = t + AUDIO_BLOCK_SAMPLES;
		on = true;
	} else {
		memset(blk, 0, sizeof blk);
	}
#if CONFIG_BEEP
	on = beep_mix(blk) || on;
#endif
	if (on != routed) {
		routed = on;
		if (board.audio->speaker_pcm != NULL)
			board.audio->speaker_pcm(on);
	}
}

// The audio task, a block each time
static void audio_block(const int16_t *mic, int16_t *spk, void *ctx)
{
	(void)mic;
	(void)ctx;
	st.audio_blocks++;
	next_block();
	memcpy(spk, blk, sizeof blk);
}

bool radio_tetra_streaming(void) { return streaming; }

static bool fixed;			// tuned before it opened: it starts there, with no search

static bool band_ok(uint8_t i)
{
	return i < TETRA_BANDS && board_in_band(tetra_bands[i].lo_hz, false) && board_in_band(tetra_bands[i].hi_hz, false);
}

static void set_band(tetra_scan_t *s)
{
	if (!band_ok(keep.band) || !tetra_scan_set_band(s, tetra_bands[keep.band].lo_hz, tetra_bands[keep.band].hi_hz))
		(void)tetra_scan_set_band(s, 0, 0);
}

// The cells used changed: kept, and the last one is where a start without a search goes
static void note_cells(const tetra_scan_t *s)
{
	if (memcmp(keep.known, s->known, sizeof keep.known) != 0) {
		memcpy(keep.known, s->known, sizeof keep.known);
		keep.hz[0] = keep.known[0];
		unsaved = true;
	}
}

static void start_mode(tetra_rx_t *rx)
{
	tetra_scan_stop(&((mem_t *)rx)->scan);		// rx is its first member
	uint32_t hz = keep.hz[keep.direct];

	if (!keep.direct || !tetra_rx_start_direct(rx, hz, hal_millis()))
		tetra_rx_start(rx, hz, hal_millis());
}

static void longest(uint32_t *max, uint32_t us)
{
	if (us > *max)
		*max = us;
}

static void run(void *arg)
{
	mem_t *m = arg;
	uint32_t ticked = hal_millis(), span = hal_micros(), work = 0, done = span;

	while (!stop) {
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(TICK_MS));
		while (!stop && head - tail >= BLOCK) {
			uint32_t t = tail, t0 = hal_micros();

			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			longest(&st.wait_us, t0 - done);
			xSemaphoreTake(lock, portMAX_DELAY);
			longest(&st.lock_us, hal_micros() - t0);
			if (tail == t) {
				tetra_rx_samples(&m->rx, &m->ring[t % RING], BLOCK);
				tail = t + BLOCK;
			}
			xSemaphoreGive(lock);
			done = hal_micros();
			work += done - t0;
			longest(&st.turn_us, done - t0);
		}
		uint32_t now = hal_millis(), us = hal_micros();

		if (now - ticked >= TICK_MS) {
			ticked = now;
			xSemaphoreTake(lock, portMAX_DELAY);
			tetra_scan_tick(&m->scan, &m->rx, now, level);
			note_cells(&m->scan);
			xSemaphoreGive(lock);
		}
		if (us - span >= 1000000u) {
			st.work_us = work;
			st.span_us = us - span;
			span = us;
			work = 0;
			const uint32_t *w = (const uint32_t *)m->stack;
			uint32_t n = 0;
			while (n < STACK / 4u && w[n] == STACK_FILL)
				n++;
			st.stack_free = n * 4u;
		}
	}
}

static void tetra_task(void *arg)
{
	mem_t *m = arg;

	board.vocoder->call_on_stack(run, m, m->stack + STACK / 8u);
	stopped = true;
	vTaskDelete(NULL);
}

bool radio_tetra_running(void) { return mem != NULL; }
uint32_t radio_tetra_hz(void) { return tune_hz; }

// The radio task, every poll
void radio_tetra_level(int16_t rssi_dbm)
{
	level = rssi_dbm;
	if (stream_want && !streaming && mem != NULL && board.audio != NULL && board.audio->start != NULL)
		streaming = board.audio->start(audio_block, NULL);
}

static void defaults(void)
{
	// Respect the board's RX limits, including a disabled extended receiver.
	if (!band_ok(keep.band))
		for (unsigned i = 0; i < TETRA_BANDS; i++)
			if (band_ok(i)) {
				keep.band = (uint8_t)i;
				break;
			}
	for (unsigned i = 0; i < 2; i++)
		if (!board_in_band(keep.hz[i], false))
			keep.hz[i] = band_ok(keep.band) ? tetra_bands[keep.band].lo_hz : HZ_START;
	for (unsigned i = 0; i < sizeof keep.known / sizeof keep.known[0]; i++)
		if (!board_in_band(keep.known[i], false))
			keep.known[i] = 0;
}

bool radio_tetra_begin(void)
{
	const hal_baseband_t *bb = board.baseband;
	size_t len = 0;
	mem_t *m;

	if (mem != NULL)
		return true;
	if (unavailable)
		return false;
	st.begins++;
	if (lock == NULL)
		lock = xSemaphoreCreateMutex();
	if (!board.vocoder || !board.vocoder->lend_window || !board.vocoder->reclaim_window ||
	    !board.vocoder->call_on_stack) {
		unavailable = true;
		return false;
	}
	m = board.vocoder->lend_window(&len);
	if (lock == NULL || m == NULL || len < sizeof *m || bb == NULL || bb->rx_wide_start == NULL ||
	    bb->rx_wide_counts_per_khz == 0)
		goto fail;
	defaults();
	memset(m, 0, sizeof *m);
	for (unsigned i = 0; i < STACK / 4u; i++)
		((uint32_t *)m->stack)[i] = STACK_FILL;
	if (!tetra_rx_open(&m->rx, bb->rx_wide_rate_hz, bb->rx_wide_counts_per_khz, bb->rx_wide_eq, bb->rx_wide_eq_n,
			   on_tune, NULL))
		goto fail;
	for (unsigned i = 0; i < keep.n; i++)
		(void)tetra_rx_mark(&m->rx, keep.mark[i], true);
	for (unsigned i = 0; i < keep.heard_n && keep.n + i < TETRA_HEARD_MAX; i++)
		tetra_rx_remember(&m->rx, SSI(keep.heard[i]), (keep.heard[i] & HEARD_ENC) != 0);
	tetra_rx_filter(&m->rx, keep.filter);
	tetra_rx_private(&m->rx, keep.individual);
	(void)tetra_rx_voice(&m->rx, tetra_tables_room(), on_pcm, m);	// false without ETSI's tables: calls are only shown
	pcm_head = pcm_tail = 0;
	primed = routed = stream_want = false;
	st.voice_frames = st.voice_full = st.voice_dry = st.audio_blocks = 0;
	head = tail = 0;
	stop = stopped = false;
	st.turn_us = st.wait_us = st.lock_us = 0;
	st.blocks = st.gaps = st.dropped = st.tunes = 0;
	set_band(&m->scan);
	m->scan.again = !keep.by_hand;
	memcpy(m->scan.known, keep.known, sizeof keep.known);
	start_mode(&m->rx);			// the first on_tune
	if (!keep.direct && m->scan.again && !fixed)
		tetra_scan_search(&m->scan, &m->rx, hal_millis());
	m->scan.stay = fixed;
	fixed = false;
	if (xTaskCreate(tetra_task, "tetra", TASK_STACK, m, TASK_PRIORITY, &task) != pdPASS) {
		task = NULL;
		goto fail;
	}
	mem = m;
	if (!bb->rx_wide_start(on_samples, m)) {
		radio_tetra_end();
		m = NULL;
		goto fail;
	}
	return true;
fail:
	if (m)
		board.vocoder->reclaim_window();
	unavailable = true;
	st.begin_fails++;
	return false;
}

void radio_tetra_end(void)
{
	if (mem == NULL)
		return;
	if (streaming) {
		board.audio->stop();
		if (board.audio->speaker_pcm != NULL)
			board.audio->speaker_pcm(false);
		streaming = false;
	}
	board.baseband->rx_stop();
	stop = true;
	xTaskNotifyGive(task);
	// Never reclaim the borrowed stack while the decoder can still write it.
	while (!stopped)
		vTaskDelay(1);
	xSemaphoreTake(lock, portMAX_DELAY);
	mem = NULL;
	task = NULL;
	board.vocoder->reclaim_window();
	xSemaphoreGive(lock);
}

void radio_tetra_stats(radio_tetra_stats_t *out)
{
	*out = st;
	out->running = mem != NULL;
	if (mem != NULL && !mem->rx.direct) {
		out->crc_good = mem->rx.dl.crc_good;
		out->crc_bad = mem->rx.dl.crc_bad;
		out->err_deg = tetra_fm_err_deg(&mem->rx.fm);
		out->locked = mem->rx.fm.locked;
	}
}

// --- The screens' calls (ui_svc.h), from the UI's task ---

static tetra_rx_t *take(void)
{
	if (lock == NULL)
		return NULL;
	xSemaphoreTake(lock, portMAX_DELAY);
	if (mem != NULL)
		return &mem->rx;
	xSemaphoreGive(lock);
	return NULL;
}

// Only the radio task selects a VFO / memory. Stop a tool search before retuning.
void radio_tetra_select(uint32_t hz, bool direct)
{
	tetra_rx_t *rx = take();

	unavailable = false;
	keep.direct = direct;
	keep.hz[direct] = hz;
	if (!rx) {
		fixed = true;
		return;
	}
	// Drop old-channel samples at a decoder block boundary. The worker shares this mutex.
	tail = head & ~(BLOCK - 1u);
	taskENTER_CRITICAL();
	pcm_tail = pcm_head;
	primed = false;
	taskEXIT_CRITICAL();
	start_mode(rx);
	mem->scan.stay = true;
	xSemaphoreGive(lock);
}

void ui_svc_tetra_run(bool on)
{
	tetra_rx_t *rx = on ? NULL : take();

	if (rx != NULL) {
		note_heard(rx);
		xSemaphoreGive(lock);
	}
	if (on)
		unavailable = false;
	requested = on;
	if (!on && unsaved)
		(void)storage_job_post(save_job, NULL);	// refused: at power off
}

bool ui_svc_tetra_view(tetra_view_t *v)
{
	tetra_rx_t *rx;

	if (unavailable || board.baseband == NULL || board.baseband->rx_wide_start == NULL)
		return false;
	rx = take();
	if (rx == NULL) {			// about to start
		defaults();
		memset(v, 0, sizeof *v);
		v->state = TETRA_TRYING;
		v->quality = 0xFF;
		v->direct = keep.direct;
		v->filter = keep.filter;
		v->private_calls = keep.individual;
		v->marks = keep.n;
		v->hz = keep.hz[keep.direct];
		v->band = keep.band;
		v->search = !keep.by_hand;
		v->vfo_last = !keep.vfo_freq;
		v->voice = tetra_tables_ok(tetra_tables_room());
		return true;
	}
	tetra_rx_view(rx, v);
	v->scan = mem->scan.phase;
	v->scan_percent = mem->scan.percent;
	if (v->scan == TETRA_SCAN_LEVELS || v->scan == TETRA_SCAN_TRYING) {
		v->listing = mem->scan.listing;
		v->cell = false;		// passing by: not the one it stays on
	}
	if (v->scan != TETRA_SCAN_OFF)
		v->hz = mem->scan.hz;
	v->band = keep.band;
	v->search = !keep.by_hand;
	v->vfo_last = !keep.vfo_freq;
	xSemaphoreGive(lock);
	return true;
}

bool ui_svc_tetra_group(uint8_t i, tetra_heard_t *g)
{
	tetra_rx_t *rx = take();
	bool ok = rx != NULL && tetra_rx_group(rx, i, g);

	if (rx != NULL)
		xSemaphoreGive(lock);
	return ok;
}

bool ui_svc_tetra_mark(uint32_t ssi, bool on)
{
	tetra_rx_t *rx = take();
	bool ok = rx != NULL && tetra_rx_mark(rx, ssi, on);

	if (ok) {
		keep.n = 0;
		for (unsigned i = 0; i < TETRA_HEARD_MAX; i++)
			if (rx->heard[i].ssi && rx->heard[i].mark)
				keep.mark[keep.n++] = rx->heard[i].ssi;
		keep.filter = rx->filter;	// off with the last mark
		unsaved = true;
	}
	if (rx != NULL)
		xSemaphoreGive(lock);
	return ok;
}

void ui_svc_tetra_filter(bool on)
{
	tetra_rx_t *rx = take();

	keep.filter = on;
	unsaved = true;
	if (rx != NULL) {
		tetra_rx_filter(rx, on);
		xSemaphoreGive(lock);
	}
}

void ui_svc_tetra_private(bool on)
{
	tetra_rx_t *rx = take();

	keep.individual = on;
	unsaved = true;
	if (rx != NULL) {
		tetra_rx_private(rx, on);
		xSemaphoreGive(lock);
	}
}

void ui_svc_tetra_direct(bool on)
{
	tetra_rx_t *rx = take();

	keep.direct = on;
	unsaved = true;
	if (rx != NULL) {
		start_mode(rx);
		xSemaphoreGive(lock);
	}
}

void ui_svc_tetra_tune(uint32_t hz)
{
	tetra_rx_t *rx = take();

	keep.hz[keep.direct] = hz;
	unsaved = true;
	if (rx != NULL) {
		start_mode(rx);
		mem->scan.stay = true;
		xSemaphoreGive(lock);
	} else {
		fixed = true;
	}
}

bool ui_svc_tetra_search(const uint32_t *hz, uint8_t n)
{
	tetra_rx_t *rx = take();
	bool ok = true;

	if (rx == NULL)
		return false;
	set_band(&mem->scan);
	if (rx->direct)
		ok = tetra_scan_direct(&mem->scan, rx, hz, n, hal_millis());
	else
		tetra_scan_search(&mem->scan, rx, hal_millis());
	ok = ok && mem->scan.phase != TETRA_SCAN_OFF;
	xSemaphoreGive(lock);
	return ok;
}

void ui_svc_tetra_search_stop(void)
{
	tetra_rx_t *rx = take();

	if (rx == NULL)
		return;
	start_mode(rx);			// back where it was
	xSemaphoreGive(lock);
}

void ui_svc_tetra_search_skip(void)
{
	tetra_rx_t *rx = take();

	if (rx == NULL)
		return;
	tetra_scan_skip(&mem->scan, rx, hal_millis());
	xSemaphoreGive(lock);
}

void ui_svc_tetra_search_auto(bool on)
{
	tetra_rx_t *rx = take();

	keep.by_hand = !on;
	unsaved = true;
	if (rx != NULL) {
		mem->scan.again = on;
		xSemaphoreGive(lock);
	}
}

void ui_svc_tetra_vfo_last(bool on)
{
	keep.vfo_freq = !on;
	unsaved = true;
}

// Which bands there are; the next search uses the one picked
bool ui_svc_tetra_band(uint8_t i) { return band_ok(i); }

void ui_svc_tetra_band_set(uint8_t i)
{
	if (band_ok(i)) {
		keep.band = i;
		unsaved = true;
	}
}

void ui_svc_tetra_cells(void)
{
	tetra_rx_t *rx = take();

	if (rx == NULL)
		return;
	set_band(&mem->scan);
	tetra_scan_cells(&mem->scan, rx, hal_millis());
	xSemaphoreGive(lock);
}

bool ui_svc_tetra_cell(uint8_t i, tetra_scan_cell_t *c)
{
	tetra_rx_t *rx = take();
	bool ok = rx != NULL && i < mem->scan.found_n;

	if (ok)
		*c = mem->scan.found[i];
	if (rx != NULL)
		xSemaphoreGive(lock);
	return ok;
}

bool ui_svc_tetra_now(tetra_mem_t *m)
{
	tetra_rx_t *rx = take();

	memset(m, 0, sizeof *m);
	if (rx == NULL)
		return false;
	m->direct = keep.direct;
	m->hz = mem->scan.phase != TETRA_SCAN_OFF ? mem->scan.hz : keep.direct ? rx->d.hz : rx->follow.cell_hz;
	m->filter = keep.filter;
	m->private_calls = keep.individual;
	m->n = keep.n;
	memcpy(m->group, keep.mark, keep.n * sizeof *keep.mark);
	xSemaphoreGive(lock);
	return m->hz != 0;
}

void ui_svc_tetra_recall(const tetra_mem_t *m)
{
	tetra_rx_t *rx = take();

	keep.direct = m->direct;
	keep.hz[m->direct] = m->hz;
	keep.individual = m->private_calls;
	keep.n = m->n;
	memcpy(keep.mark, m->group, m->n * sizeof *keep.mark);
	keep.filter = m->filter;
	unsaved = true;
	if (rx == NULL)
		return;
	for (unsigned i = 0; i < TETRA_HEARD_MAX; i++)
		if (rx->heard[i].mark)
			(void)tetra_rx_mark(rx, rx->heard[i].ssi, false);
	for (unsigned i = 0; i < keep.n; i++)
		(void)tetra_rx_mark(rx, keep.mark[i], true);
	tetra_rx_filter(rx, keep.filter);
	tetra_rx_private(rx, keep.individual);
	start_mode(rx);
	mem->scan.stay = true;
	xSemaphoreGive(lock);
}

#endif	// CONFIG_TETRA
