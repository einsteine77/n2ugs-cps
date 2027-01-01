// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The HR_C7000 as an air interface provider and receive tap (see hrc7000_air.h; docs/spec/modem-hrc7000.md 10)
#include <stddef.h>
#include <string.h>
#include "hrc7000_air.h"

#if CONFIG_AIR	// the whole file

#define WORK_MODE_PHY		C7_WORK_MODE_PHY	// timeslot mode: on air back to back with every slot sent (10.2)
#define L2_PHY_TX_MASTER	0x82u	// txen, tx_master_mode: own TX slot timing
#define L2_PASSIVE		0xC0u
#define TXRX_NONE		0x00u
#define TXRX_SEND		0x80u	// txnextsloten
#define TXRX_SYNC_RELEASE	0xC00000u	// b23, b22: release the receive and transmit slot syncs
#define SYS_PHY_RDY		(1u << 12)
#define BW_COPY			0x00u	// FM_BANDWIDTH: band-pass off (b6), 12.5 kHz receive, no pre-emphasis
#define DEV_COEF_NARROW		0x40A25u	// FM_DEV_COEF for 12.5 kHz receive (8.2)
#define RAM_HALF0		0x00u
#define RAM_HALF1		0x24u
#define SYS_LOOPS		4u

#define SLOT_US			30000u
#define WIDE_DIV		(HRC7000_AIR_WIDE_HZ / HRC7000_AIR_RATE_HZ)
#define DIV_MASK		(0x7FFu << 16)	// AUDIO_DIV
#define DIV_NORMAL		(0x600u << 16)	// 8 kHz
#define SAMPLE_US		125u	// 8 kHz
#define HALF			HRC7000_FM_RX_SAMPLES	// samples per copy half
#define HALF_SYM_US		104u	// half a symbol at 4800 symbols/s: t_us is a symbol's center
#define TX_AIR_DELAY_US		5000u	// a slot set up at a boundary goes on air about 5 ms later (2.10)
#define STALL_US		200000u
#define NO_KEY_US		200000u	// transmitting this long without an RF TX interrupt: dropped
#define COPY_STALL_US		200000u	// receiving this long without a copy half (one every 32 ms): set up again

#if CONFIG_DSTAR_TX_GMSK
#define FM_TX_IRQ		(1u << 15)
#define FM_TX_AUDIO		(C7_TX_RAM + 0x30u)
#define FM_TX_RAM_SOURCE	(1u << 0)
#define FM_TX_TONES		((1u << 3) | (1u << 2) | (1u << 1)) // CTCSS, DCS, DTMF
#define FM_TX_STALL_US		(3u * HALF * SAMPLE_US / 2u)
#endif

_Static_assert((HRC7000_AIR_RING % HALF) == 0 && HRC7000_AIR_RING / HALF == 2, "the ring is two copy halves");

// The interrupt path runs from RAM on the SoC: flash busy time would add jitter to the 5 ms a slot boundary leaves for
// the next half (modem-hrc7000.md 9 #15). Host builds have no such section
#if defined(__csky__)
#define AIR_ISR		__attribute__((section(".ramfunc"), noinline))
#else
#define AIR_ISR
#endif

static inline void w(hrc7000_air_t *a, uint32_t off, uint32_t v) { hrc7000_wr(a->dev, off, v); }
static inline uint32_t r(hrc7000_air_t *a, uint32_t off) { return hrc7000_rd(a->dev, off); }
static inline uint32_t now(const hrc7000_air_t *a) { return a->ops->now_us(a->ops->ctx); }
static void lock(hrc7000_air_t *a) { if (a->ops->lock != NULL) a->ops->lock(a->ops->ctx); }
static void unlock(hrc7000_air_t *a) { if (a->ops->unlock != NULL) a->ops->unlock(a->ops->ctx); }
static AIR_ISR void notify(hrc7000_air_t *a) { if (a->ops->notify != NULL) a->ops->notify(a->ops->ctx); }

// --- Pure ---

#if CONFIG_DSTAR_TX_GMSK
static bool gmsk_profile(const air_profile_t *p)
{
	return p->sym_rate == 4800u && p->levels == 2 && p->shape == AIR_SHAPE_GAUSS &&
	       (p->shape_param == 45u || p->shape_param == 50u) && p->dev_outer_hz == 1200u;
}
#endif

uint32_t hrc7000_air_tx_fit(const air_profile_t *p)
{
	if (p->timing != AIR_TIMING_CONTINUOUS || (p->levels != 2 && p->levels != 4)) {
		return 0;	// the chip keys slot by slot only as the DMR engine; its own slot clock is not the profile's
	}
#if CONFIG_DSTAR_TX_GMSK
	if (gmsk_profile(p)) {
		return AIR_FIT_TX | AIR_FIT_DEV_APPROX | AIR_FIT_UNTESTED;
	}
#endif
	uint32_t f = AIR_FIT_TX;
	if (p->sym_rate == 2400u) {
		f |= AIR_FIT_RATE_DOUBLED | AIR_FIT_SHAPE_APPROX;	// the pulse filter is the 4800 one
	} else if (p->sym_rate != 4800u) {
		return 0;
	}
	if (p->shape != AIR_SHAPE_RRC || p->shape_param != 20u) {
		f |= AIR_FIT_SHAPE_APPROX;	// the chip's own DMR pulse: root raised cosine, roll-off 0.2
	}
	// The modulation bytes scale from a byte calibrated near 0x4A at 1944 Hz: 1 to 255 covers about 26 Hz to 6.7 kHz
	if (p->dev_outer_hz < 100u || p->dev_outer_hz > 6000u) {
		f |= AIR_FIT_DEV_APPROX;
	}
	return f;
}

static uint32_t scale_byte(uint32_t b, uint16_t dev)
{
	uint32_t v = (b * dev + HRC7000_AIR_DMR_DEV_HZ / 2u) / HRC7000_AIR_DMR_DEV_HZ;
	return v < 1u ? 1u : v > 255u ? 255u : v;
}

uint32_t hrc7000_air_mod_bias(const air_profile_t *p, uint32_t dmr_mod_bias)
{
	uint32_t mod2 = scale_byte((dmr_mod_bias >> 8) & 0xFFu, p->dev_outer_hz);
	uint32_t mod1 = scale_byte(dmr_mod_bias & 0xFFu, p->dev_outer_hz);
	return (dmr_mod_bias & 0xFFFF0000u) | mod2 << 8 | mod1;
}

// --- Queues (free-running indexes: a power of two) ---

// TX_SPACE events in a row are one (the count is tx_space's), and the last place is kept for TX_DONE: the core's TX
// off waits on it
static AIR_ISR void ev_push(hrc7000_air_t *a, uint8_t kind, uint32_t t)
{
	uint8_t used = (uint8_t)(a->ev_head - a->ev_tail);
	if (kind == AIR_EV_TX_SPACE && used > 0 && a->evq[(uint8_t)(a->ev_head - 1u) % HRC7000_AIR_EVQ].kind == kind) {
		return;
	}
	if (used >= HRC7000_AIR_EVQ - (kind == AIR_EV_TX_DONE ? 0u : 1u)) {
		a->st.ev_overflow++;
		return;
	}
	hrc7000_air_ev_t *e = &a->evq[a->ev_head % HRC7000_AIR_EVQ];
	e->kind = kind;
	e->t_us = t;
	__atomic_thread_fence(__ATOMIC_RELEASE);
	a->ev_head++;
}

static uint8_t txq_count(const hrc7000_air_t *a)
{
	return (uint8_t)(a->txq_head - a->txq_tail);
}

static bool last_queued(const hrc7000_air_t *a)
{
	return txq_count(a) > 0 && (a->buf->txq[(uint8_t)(a->txq_head - 1u) % HRC7000_AIR_TXQ].flags & AIR_TX_LAST) != 0;
}

// --- The receive copy (10.1) ---

// n samples, in microseconds
static AIR_ISR uint32_t span_us(const hrc7000_air_t *a, uint32_t n)
{
	return a->wide ? n * SAMPLE_US / WIDE_DIV : n * SAMPLE_US;
}

// The time of sample i: the halves are whole in the ring, with one timestamp per half.
static uint32_t sample_time(const hrc7000_air_t *a, uint32_t i)
{
	return a->t_half[(i / HALF) % 2u] + span_us(a, i % HALF);
}

// The chip from DMR to the copy set-up: the FM receive path on the RF chip's DMR output, band-pass and playback off
// This runs after unkeying. Keeping it in flash leaves SRAM for the time-critical slot handlers.
static __attribute__((noinline)) void copy_on(hrc7000_air_t *a)
{
	if (!a->chip_saved) {
		a->saved_mask = r(a, C7_SYS_INTERP_MASK);
		a->saved_bw = r(a, C7_FM_BANDWIDTH);
		a->saved_coef = r(a, C7_FM_DEV_COEF);
		a->saved_div = r(a, C7_AUDIO_DIV);
		a->chip_saved = true;
	}
	if (a->wide)
		w(a, C7_AUDIO_DIV, (a->saved_div & ~DIV_MASK) | DIV_NORMAL / WIDE_DIV);
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
	w(a, C7_LAYER2_SLOTON, 0);
	w(a, C7_LAYER2_CONTROL, L2_PASSIVE);
	w(a, C7_FM_PTT, 0);
	// Rule 1 (hal_air.h): the copy goes to the codec DAC too while FM playback is on. Off before the mode changes
	hrc7000_audio_bits(a->dev, 0, C7_AUDIO_FM_PLAY);
	w(a, C7_FM_BANDWIDTH, BW_COPY);
	w(a, C7_FM_DEV_COEF, DEV_COEF_NARROW);
	w(a, C7_WORK_MODE, C7_WORK_MODE_FM);
	w(a, C7_SYS_INTERP_CLEAR, C7_SYS_FM_RX | SYS_PHY_RDY);
	w(a, C7_SYS_INTERP_MASK, C7_SYS_FM_RX | SYS_PHY_RDY);
	a->gap = true;		// the next half does not follow what the ring holds
	a->t_copy = now(a);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	a->copy = true;
}

// The interrupt mask as it was before the session. Only power-on sets it otherwise, so it goes back whatever mode the
// chip is in now; the FM bits only in DMR (an FM entry writes its own)
static void restore(hrc7000_air_t *a, bool fm_bits)
{
	if (a->chip_saved) {
		w(a, C7_SYS_INTERP_MASK, a->saved_mask);
		if (a->wide)
			w(a, C7_AUDIO_DIV, a->saved_div);
		if (fm_bits) {
			w(a, C7_FM_BANDWIDTH, a->saved_bw);
			w(a, C7_FM_DEV_COEF, a->saved_coef);
		}
		a->chip_saved = false;
	}
}

// Back to the DMR receive set-up the slot engine starts from (it restarts its receiver after)
static void copy_off(hrc7000_air_t *a)
{
	a->copy = false;
	restore(a, true);
	w(a, C7_SYS_INTERP_CLEAR, C7_SYS_FM_RX | SYS_PHY_RDY);
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
	w(a, C7_WORK_MODE, C7_WORK_MODE_FM);	// through FM, as every DMR entry: resets the state machine (5.1)
	w(a, C7_WORK_MODE, C7_WORK_MODE_DMR);
	w(a, C7_LAYER2_CONTROL, L2_PASSIVE);
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_SYNC_RELEASE);
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
}

// A half is full (system interrupt bit 14): into the ring, or dropped when the task has not made room
static AIR_ISR void take_half(hrc7000_air_t *a, uint32_t t)
{
	uint32_t h = a->head;
	if (h - a->tail > HRC7000_AIR_RING - HALF) {
		a->st.overruns++;
		a->gap = true;		// the samples after the ring's are not the next ones
		a->t_copy = t;		// a half came: the reader, not the copy, is behind (a tap nobody reads for a while)
		return;
	}
	if (hrc7000_fm_rx_audio(a->dev, &a->buf->ring[h % HRC7000_AIR_RING]) == 0) {
		a->st.no_half++;
		a->gap = true;
		return;
	}
	uint32_t first = t - span_us(a, HALF - 1u);
	if (a->tap && !a->wide && !a->gap) {	// the wide tap's receiver has no use for the time
		// IRQ latency is not a hole in the ADC stream. Keep the tap's sample clock
		// across intact halves; a missing half exceeds the provider's time accuracy.
		uint32_t expected = sample_time(a, h - 1u) + SAMPLE_US;
		int32_t delta = (int32_t)(first - expected);
		if (delta >= -(int32_t)HRC7000_AIR_TIME_US && delta <= (int32_t)HRC7000_AIR_TIME_US) {
			first = expected;
		} else {
			a->gap = true;
		}
	}
	a->t_half[(h / HALF) % 2u] = first;
	a->gap_half[(h / HALF) % 2u] = a->gap;	// the task's receiver starts over at this half
	a->gap = false;
	a->t_copy = t;		// a half taken holds the watchdog off; an interrupt with no half (no_half) does not
	__atomic_thread_fence(__ATOMIC_RELEASE);
	a->head = h + HALF;
	a->st.halves++;
}

// --- Transmit (10.2) ---

static inline volatile uint8_t *half_ram(hrc7000_air_t *a, uint8_t h)
{
	return &a->dev->buf[C7_TX_RAM + (h == 0 ? RAM_HALF0 : RAM_HALF1)];
}

// The last byte a boundary held back, written at the next one: the chip reads a half's last byte after the boundary
// that rewrites the half, so written with the rest it went out with the chunk two slots later (10.2)
static AIR_ISR void last_byte_out(hrc7000_air_t *a)
{
	if (a->last_due) {
		half_ram(a, a->last_half)[HRC7000_AIR_HALF_BYTES - 1] = a->last_byte;
		a->last_due = false;
	}
}

// The TX RAM half the next slot reads: the chunk, idle after its last symbol; NULL = all idle. late: the last byte
// waits for the next boundary (last_byte_out)
static AIR_ISR void fill_half(hrc7000_air_t *a, const air_tx_chunk_t *c, bool late)
{
	volatile uint8_t *ram = half_ram(a, a->half);
	uint16_t n = c == NULL ? 0 : c->nsyms > HRC7000_AIR_SYMS ? HRC7000_AIR_SYMS : c->nsyms;
	uint8_t idle = a->p->idle;

	for (uint16_t i = 0; i < HRC7000_AIR_HALF_BYTES; i++) {
		uint8_t b = idle;
		if (4u * i + 4u <= n) {
			b = c->syms[i];
		} else if (4u * i < n) {
			// The chunk ends inside this byte: idle after its last symbol
			uint8_t keep = (uint8_t)(0xFFu << (8u - 2u * (n - 4u * i)));
			b = (uint8_t)((c->syms[i] & keep) | (idle & (uint8_t)~keep));
		}
		if (late && i == HRC7000_AIR_HALF_BYTES - 1) {
			a->last_byte = b;
			a->last_half = a->half;
			a->last_due = true;
		} else {
			ram[i] = b;
		}
	}
	a->half ^= 1u;		// only the half the next slot reads: writing both corrupted the end of the slot on air
}

static AIR_ISR void write_half(hrc7000_air_t *a, const air_tx_chunk_t *c)
{
	fill_half(a, c, true);
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_SEND);
	a->st.tx_slots++;
}

#if CONFIG_DSTAR_TX_GMSK
static __attribute__((noinline)) void gmsk_stop(hrc7000_air_t *a)
{
	w(a, C7_FM_PTT, 0);
	w(a, C7_SYS_INTERP_MASK, a->gmsk.mask);
	w(a, C7_SYS_INTERP_CLEAR, FM_TX_IRQ);
	w(a, C7_FM_BANDWIDTH, a->gmsk.bandwidth);
	w(a, C7_FM_DEV_COEF, a->gmsk.coefficient);
	w(a, C7_FM_MOD, a->gmsk.fm_mod);
	w(a, C7_RF_MOD_BIAS, a->mod_bias);
	hrc7000_audio_bits(a->dev, a->gmsk.audio_source, FM_TX_RAM_SOURCE);
	a->mod_saved = false;
	a->gmsk.on = false;
	a->dev->gmsk_raw_active = false;
}
#endif

// The transmission ends now: PA off, the queue dropped, the modulation bytes back, receiving (chip: the registers may
// be written)
static AIR_ISR void tx_stop(hrc7000_air_t *a, uint32_t t, bool chip)
{
	if (chip) {
		w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
	}
	if (a->pa) {
		a->ops->rf(a->ops->ctx, false);
		a->pa = false;
	}
#if CONFIG_DSTAR_TX_GMSK
	if (a->gmsk.on) {
		gmsk_stop(a);
	}
#endif
	a->txq_tail = a->txq_head;
	a->end_req = false;
	a->last_due = false;
	if (chip) {
		if (a->mod_saved) {
			w(a, C7_RF_MOD_BIAS, a->mod_bias);
		}
		if ((a->fit & AIR_FIT_RX) != 0 && !a->suspended) {
			copy_on(a);	// receiving again: the soft modem starts over at the gap
		} else {
			w(a, C7_LAYER2_CONTROL, L2_PASSIVE);
			w(a, C7_WORK_MODE, C7_WORK_MODE_FM);
		}
	}
	a->mod_saved = false;
	a->tx = HRC7000_AIR_RX;
	a->st.tx_done++;
	ev_push(a, AIR_EV_TX_DONE, t);
}

#if CONFIG_DSTAR_TX_GMSK
#include "hrc7000_gmsk_rfb.inc"
enum { RFB_GMSK_HISTORY = RFB_GMSK_FIRST_TAP + RFB_GMSK_TAPS, RFB_GMSK_TAIL = 27u };
_Static_assert(RFB_GMSK_HISTORY <= sizeof(((hrc7000_air_t *)0)->gmsk.history), "RF-B Gaussian history");

// Each row advances 3/5 of a symbol per 8 kHz sample. The BT 0.45 path folds in a
// symmetric output FIR fitted to off-air captures to reduce transition overshoot.
// Q14 FIR taps: 819, 2458, 9667, 2458, 819. The combined rows retain near-unity DC gain.
static const uint16_t gmsk_pulse_bt45[5][8] = {
	{    0,     0,   460,  5012,  9358,  1373,    17,     0 },
	{    0,     3,   831,  7277,  7277,   831,     3,     0 },
	{    0,    17,  1373,  9358,  5012,   460,     0,     0 },
	{    0,    72,  2160, 10482,  3295,   212,     0,     0 },
	{    0,   212,  3295, 10482,  2160,    72,     0,     0 },
};
static const uint16_t gmsk_pulse_bt50[5][8] = {
	{ 0,    1,  8191, 8191, 1 },
	{ 0,   21, 12673, 3690, 0 },
	{ 0,  193, 15116, 1075, 0 },
	{ 0, 1075, 15116,  193, 0 },
	{ 0, 3690, 12673,   21, 0 },
};

static inline volatile uint8_t *gmsk_ram(hrc7000_air_t *a, uint8_t half)
{
	return &a->dev->buf[FM_TX_AUDIO + (half - 1u) * HALF * 2u];
}

static bool gmsk_raw_enabled(const hrc7000_air_t *a)
{
	return a->dev->gmsk_rfb_raw || a->dev->gmsk_rfa_raw;
}

static int8_t gmsk_next_symbol(hrc7000_air_t *a, uint32_t t)
{
	if (txq_count(a) != 0) {
		const air_tx_chunk_t *c = &a->buf->txq[a->txq_tail % HRC7000_AIR_TXQ];
		unsigned i = a->gmsk.symbol++;
		unsigned dibit = c->syms[i / 4u] >> (6u - 2u * (i % 4u));
		if (a->gmsk.symbol == c->nsyms) {
			if (c->flags & AIR_TX_LAST) {
				a->end_req = true;
			}
			a->gmsk.symbol = 0;
			__atomic_thread_fence(__ATOMIC_RELEASE);
			a->txq_tail++;
			ev_push(a, AIR_EV_TX_SPACE, t);
		}
		a->underrun = false;
		return (dibit & 2u) ? -1 : 1;
	}
	if (a->end_req) {
		if (a->gmsk.zero_symbols < (gmsk_raw_enabled(a) ? RFB_GMSK_TAIL : 8u)) {
			a->gmsk.zero_symbols++;
		}
		return 0;
	}
	if (!a->underrun) {
		a->st.tx_underruns++;
		a->underrun = true;
		ev_push(a, AIR_EV_TX_UNDERRUN, t);
	}
	unsigned dibit = a->p->idle >> (6u - 2u * a->gmsk.idle_symbol);
	a->gmsk.idle_symbol = (a->gmsk.idle_symbol + 1u) % 4u;
	return (dibit & 2u) ? -1 : 1;
}

static void gmsk_fill(hrc7000_air_t *a, uint8_t half, uint32_t t)
{
	const uint16_t (*pulse)[8] = a->p->shape_param == 45u ? gmsk_pulse_bt45 : gmsk_pulse_bt50;
	const bool raw = gmsk_raw_enabled(a);
	const int32_t (*raw_pulse)[RFB_GMSK_TAPS] = a->dev->gmsk_rfa_raw ? rfa_gmsk_pulse : rfb_gmsk_pulse;
	const unsigned taps = raw ? RFB_GMSK_HISTORY : 8u;
	volatile uint8_t *ram = gmsk_ram(a, half);
	for (unsigned i = 0; i < HALF; i++) {
		unsigned phase = a->gmsk.phase;
		if (phase < 3u) {
			for (unsigned k = taps - 1u; k > 0; k--) {
				a->gmsk.history[k] = a->gmsk.history[k - 1u];
			}
			a->gmsk.history[0] = gmsk_next_symbol(a, t);
		}
		int32_t sample = 0;
		if (raw) {
			for (unsigned k = 0; k < RFB_GMSK_TAPS; k++)
				sample += a->gmsk.history[RFB_GMSK_FIRST_TAP + k] * raw_pulse[phase][k];
			sample = sample < 0 ? -((32768 - sample) / 65536) : (sample + 32768) / 65536;
			// RF-A uses the reference pulse and polarity with a ±2100-count drive.
			if (a->dev->gmsk_rfa_raw)
				sample = sample * 21 / 19;
		} else {
			for (unsigned k = 0; k < taps; k++)
				sample += (int32_t)a->gmsk.history[k] * pulse[phase][k];
		}
		uint16_t pcm = (uint16_t)sample;
		ram[2u * i] = (uint8_t)(pcm >> 8);
		ram[2u * i + 1u] = (uint8_t)pcm;
		a->gmsk.phase = phase < 2u ? phase + 3u : phase - 2u;
	}
	a->st.tx_slots++;
	if (a->gmsk.zero_symbols == (raw ? RFB_GMSK_TAIL : taps)) {
		a->gmsk.end_half = half;
	}
}

static __attribute__((noinline)) void gmsk_boundary(hrc7000_air_t *a, uint32_t t)
{
	// FM_ADDR_SW selects the half the CPU may write (HR_C7000 guide 11.2.2.28).
	uint8_t writable = r(a, C7_FM_ADDR_SW) & 3u;
	if (writable != 1 && writable != 2) {
		return;
	}
	if (a->tick_any && t - a->t_tick > FM_TX_STALL_US) {
		a->st.stalls++;
		tx_stop(a, t, true);
		return;
	}
	if (writable == a->gmsk.writable_half) {
		return;
	}
	a->gmsk.writable_half = writable;
	a->tick_any = true;
	a->t_tick = t;
	uint8_t playing = 3u - writable;
	if (a->lead != 0) {
		a->lead--;
		return;
	}
	if (playing == a->gmsk.start_half) {
		a->tx = HRC7000_AIR_RUN;
		ev_push(a, AIR_EV_TX_STARTED, t + 5u * HALF_SYM_US);
		a->gmsk.start_half = 0;
	}
	if (writable == a->gmsk.end_half) {
		tx_stop(a, t, true);
		return;
	}
	if (a->tx == HRC7000_AIR_START) {
		a->gmsk.start_half = writable;
	}
	if (a->gmsk.end_half == 0) {
		gmsk_fill(a, writable, t);
	} else {
		// The last half plays now. Keep the next half quiet until the interrupt unkeys the PA.
		volatile uint8_t *ram = gmsk_ram(a, writable);
		for (unsigned i = 0; i < 2u * HALF; i++) {
			ram[i] = 0;
		}
	}
}

static void gmsk_begin(hrc7000_air_t *a)
{
	memset(&a->gmsk, 0, sizeof(a->gmsk));
	a->gmsk.on = true;
	a->gmsk.mask = r(a, C7_SYS_INTERP_MASK);
	a->gmsk.bandwidth = r(a, C7_FM_BANDWIDTH);
	a->gmsk.coefficient = r(a, C7_FM_DEV_COEF);
	a->gmsk.fm_mod = r(a, C7_FM_MOD);
	a->gmsk.audio_source = a->dev->audio_ctl & FM_TX_RAM_SOURCE;
	w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
	w(a, C7_LAYER2_SLOTON, 0);
	w(a, C7_LAYER2_CONTROL, L2_PASSIVE);
	w(a, C7_FM_PTT, 0);
	w(a, C7_WORK_MODE, C7_WORK_MODE_FM);
	const bool raw = gmsk_raw_enabled(a);
	w(a, C7_FM_BANDWIDTH, BW_COPY);
	w(a, C7_FM_DEV_COEF, raw ? hrc7000_fm_tx_dev_coef(a->dev, false) : 0xF0A25u);
	a->dev->gmsk_raw_active = raw;
	w(a, C7_FM_MOD, a->gmsk.fm_mod & ~FM_TX_TONES);
	hrc7000_audio_bits(a->dev, FM_TX_RAM_SOURCE, C7_AUDIO_FM_PLAY | C7_AUDIO_RING_PLAY | C7_AUDIO_SIDETONE);
	volatile uint8_t *ram = gmsk_ram(a, 1);
	for (unsigned i = 0; i < 4u * HALF; i++) {
		ram[i] = 0; // two silent halves while the RF chain settles
	}
	w(a, C7_SYS_INTERP_CLEAR, FM_TX_IRQ | C7_SYS_FM_RX | SYS_PHY_RDY);
	w(a, C7_SYS_INTERP_MASK, FM_TX_IRQ);
	a->lead = 1; // a half-change may interrupt as soon as FM_PTT is set
	a->t_tick = a->t_begin;
	a->ops->rf(a->ops->ctx, true);
	a->ops->pa_arm(a->ops->ctx);
	a->pa = true;
	w(a, C7_FM_PTT, 1);
}
#endif

// A slot boundary: set up the slot that goes on air about 5 ms from now
static AIR_ISR void boundary(hrc7000_air_t *a, uint32_t t)
{
	if (a->tick_any && t - a->t_tick < SLOT_US / 2u) {
		return;		// the second interrupt of the same slot
	}
	a->tick_any = true;
	a->t_tick = t;
	last_byte_out(a);	// first thing: its half was set up at the boundary before
	if (a->tx == HRC7000_AIR_START && (!a->pa || a->lead > 0)) {
		// The RF chain is not modulating yet: idle until it is (the queue waits, no underrun)
		if (a->pa) {
			a->lead--;
		}
		write_half(a, NULL);
		return;
	}
	switch (a->tx) {
	case HRC7000_AIR_TAIL:
		tx_stop(a, t, true);	// the idle slot after the last chunk is on air: the PA ramps down in it
		return;
	case HRC7000_AIR_LAST:
		write_half(a, NULL);
		a->tx = HRC7000_AIR_TAIL;
		return;
	default:
		break;
	}
	if (txq_count(a) > 0) {
		air_tx_chunk_t *c = &a->buf->txq[a->txq_tail % HRC7000_AIR_TXQ];
		bool last = (c->flags & AIR_TX_LAST) != 0;
		write_half(a, c);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		a->txq_tail++;
		a->underrun = false;
		if (a->tx == HRC7000_AIR_START) {
			ev_push(a, AIR_EV_TX_STARTED, t + TX_AIR_DELAY_US + HALF_SYM_US);
		}
		a->tx = last ? HRC7000_AIR_LAST : HRC7000_AIR_RUN;
		ev_push(a, AIR_EV_TX_SPACE, t);
	} else if (a->end_req) {
		write_half(a, NULL);	// the last chunk is on air in the slot now starting
		a->tx = HRC7000_AIR_TAIL;
	} else {
		write_half(a, NULL);
		a->st.tx_underruns++;
		if (!a->underrun) {
			a->underrun = true;
			ev_push(a, AIR_EV_TX_UNDERRUN, t + TX_AIR_DELAY_US);
		}
	}
}

// --- Interrupts ---

AIR_ISR void hrc7000_air_isr_sys(hrc7000_air_t *a)
{
	uint32_t t = now(a), seen = 0;
	bool any = false;

	for (uint32_t n = 0; n < SYS_LOOPS; n++) {
		uint32_t list = r(a, C7_SYS_INTERP_LIST);
		if (list == 0) {
			break;
		}
		w(a, C7_SYS_INTERP_CLEAR, list);	// else the line stays up and nothing later interrupts
		// Each event once per entry: a half takes 32 ms to fill and a slot 30 ms, so a bit set again within one entry
		// is the same event, read before its clear took
		uint32_t fresh = list & ~seen;
		seen |= list;
#if CONFIG_DSTAR_TX_GMSK
		if (a->gmsk.on) {
			if (fresh & FM_TX_IRQ) {
				gmsk_boundary(a, t);
				any = true;
			}
			continue;
		}
#endif
		if ((fresh & C7_SYS_FM_RX) != 0 && a->copy) {
			take_half(a, t);
			any = true;
		}
		if ((fresh & SYS_PHY_RDY) != 0 && a->tx != HRC7000_AIR_RX) {
			boundary(a, t);
			any = true;
		}
	}
	if (any) {
		notify(a);
	}
}

AIR_ISR void hrc7000_air_isr_timeslot(hrc7000_air_t *a)
{
	w(a, C7_INTERP_CLEAR, C7_INT_TS_TX | C7_INT_TS_RX);
#if CONFIG_DSTAR_TX_GMSK
	if (a->gmsk.on) {
		return;
	}
#endif
	if (a->tx != HRC7000_AIR_RX) {
		boundary(a, now(a));
		notify(a);
	}
}

AIR_ISR void hrc7000_air_isr_rftx(hrc7000_air_t *a)
{
	w(a, C7_INTERP_CLEAR, C7_INT_RF_TX);
	// Once per key-up, the RF TX lead before the first slot sent: the board's TX on runs from it, then held to the end
	if (a->tx != HRC7000_AIR_RX && !a->pa) {
		a->ops->rf(a->ops->ctx, true);
		a->ops->pa_arm(a->ops->ctx);
		a->pa = true;
	}
}

// --- Task side ---

void hrc7000_air_init(hrc7000_air_t *a, hrc7000_t *dev, const hrc7000_dmr_ops_t *ops, hrc7000_air_buf_t *buf,
		      air_softmodem_t *sm)
{
	memset(a, 0, sizeof(*a));
	a->dev = dev;
	a->ops = ops;
	a->buf = buf;
	a->sm = sm;
}

bool hrc7000_air_tap_start(hrc7000_air_t *a)
{
	if (a->open || a->tap) {
		return false;
	}
	lock(a);
	a->tap = true;
	a->head = a->tail = 0;
	memset(&a->st, 0, sizeof(a->st));
	copy_on(a);
	unlock(a);
	return true;
}

bool hrc7000_air_wide_start(hrc7000_air_t *a, hal_baseband_wide_fn_t fn, void *ctx)
{
	if (a->open || a->tap || fn == NULL)
		return false;
	uint32_t div = r(a, C7_AUDIO_DIV);

	// A restart without a power cycle keeps the divider: left wide by a firmware that stopped there, it goes back first
	if ((div & DIV_MASK) == DIV_NORMAL / WIDE_DIV) {
		div = (div & ~DIV_MASK) | DIV_NORMAL;
		w(a, C7_AUDIO_DIV, div);
	}
	if ((div & DIV_MASK) != DIV_NORMAL) {
		return false;
	}
	a->wide = true;
	a->wide_fn = fn;
	a->wide_ctx = ctx;
	if (!hrc7000_air_tap_start(a)) {
		a->wide = false;
		return false;
	}
	return true;
}

uint16_t hrc7000_air_tap_read(hrc7000_air_t *a, int16_t *buf, uint16_t max)
{
	if (!a->tap || a->wide) {
		return 0;
	}
	uint32_t t = a->tail, n = a->head - t;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	if (n > max) {
		n = max;
	}
	// A timed read has one timestamp. Leave any gap inside the queued samples
	// for the next read, where its new sample time makes the loss visible.
	uint32_t left = HALF - t % HALF;
	if (n > left && a->gap_half[((t + left) / HALF) % 2u]) {
		n = left;
	}
	for (uint32_t i = 0; i < n; i++) {
		buf[i] = a->buf->ring[(t + i) % HRC7000_AIR_RING];
	}
	__atomic_thread_fence(__ATOMIC_RELEASE);
	a->tail = t + n;
	return (uint16_t)n;
}

uint32_t hrc7000_air_tap_time(const hrc7000_air_t *a)
{
	return sample_time(a, a->tail);
}

void hrc7000_air_tap_stop(hrc7000_air_t *a)
{
	lock(a);
	if (a->tap) {
		if (!a->suspended) {
			copy_off(a);
		} else {
			restore(a, false);
		}
		a->tap = false;
		a->wide = false;
		a->suspended = false;
	}
	unlock(a);
}

// The soft modem's chunks to the session's callback (task level, inside hrc7000_air_poll)
static void sm_out(const air_chunk_t *c, void *ctx)
{
	hrc7000_air_t *a = ctx;
	air_event_cb_t cb = a->cb;

	a->st.chunks++;
	if (cb != NULL) {
		air_event_t ev = { .kind = AIR_EV_RX, .t_us = c->t_us, .arg = 0, .chunk = c };
		cb(&ev, a->cb_ctx);
	}
}

bool hrc7000_air_open(hrc7000_air_t *a, const air_profile_t *p, uint32_t fit, air_event_cb_t cb, void *ctx)
{
	if (fit == 0 || cb == NULL || a->open || a->tap) {
		return false;
	}
	if ((fit & AIR_FIT_RX) != 0
	    && !air_softmodem_rx_open(a->sm, p, HRC7000_AIR_RATE_HZ, 0, sm_out, a)) {
		return false;
	}
	lock(a);
	a->p = p;
	a->cb = cb;
	a->cb_ctx = ctx;
	a->fit = fit;
	a->ev_head = a->ev_tail = 0;
	a->txq_head = a->txq_tail = 0;
	a->tx = HRC7000_AIR_RX;
	a->pa = false;
	a->end_req = false;
	a->mod_saved = false;
	a->suspended = false;
	a->head = a->tail = 0;
	memset(&a->st, 0, sizeof(a->st));
	if ((fit & AIR_FIT_RX) != 0) {
		copy_on(a);
	} else {
		hrc7000_audio_bits(a->dev, 0, C7_AUDIO_FM_PLAY);	// rule 1 without the copy too
	}
	a->open = true;
	unlock(a);
	return true;
}

void hrc7000_air_close(hrc7000_air_t *a, bool chip)
{
	lock(a);
	if (a->open) {
		if (a->tx != HRC7000_AIR_RX) {
			bool mod = a->mod_saved;
#if CONFIG_DSTAR_TX_GMSK
			mod = mod && !a->gmsk.on;
#endif
			tx_stop(a, now(a), false);	// its TX_DONE goes nowhere: the session ends
			if (chip) {
				w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
				if (mod) {
					w(a, C7_RF_MOD_BIAS, a->mod_bias);
				}
			}
		}
		if (chip && !a->suspended) {
			copy_off(a);
		} else {
			a->copy = false;
			restore(a, false);
		}
		a->open = false;
		a->cb = NULL;
		a->ev_tail = a->ev_head;
	}
	unlock(a);
}

void hrc7000_air_rx_restart(hrc7000_air_t *a)
{
	lock(a);
	if (a->open && a->copy) {
		a->tail = a->head;	// what the ring holds is from the old channel
		a->gap = true;
	}
	unlock(a);
}

void hrc7000_air_suspend(hrc7000_air_t *a)
{
	lock(a);
	if (a->open || a->tap) {
		if (a->tx != HRC7000_AIR_RX) {
			tx_stop(a, now(a), false);
		}
		a->copy = false;	// the saved registers stay: they are put back at the end
		a->suspended = true;
	}
	unlock(a);
	notify(a);
}

void hrc7000_air_resume(hrc7000_air_t *a)
{
	lock(a);
	if ((a->open || a->tap) && a->suspended) {
		a->suspended = false;
		if (a->tap || (a->fit & AIR_FIT_RX) != 0) {
			copy_on(a);
		}
	}
	unlock(a);
}

// Samples the interrupt put in the ring, through the soft modem, a copy half at a time (each has its own time stamp
// and gap flag). Head, tail and a restart all move by whole halves, so each pass is one
static void rx_samples(hrc7000_air_t *a)
{
	for (;;) {
		uint32_t h = a->head, t = a->tail;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (t == h || !a->open) {
			return;
		}
		if (a->gap_half[(t / HALF) % 2u]) {
			air_softmodem_rx_reset(a->sm);	// lost samples or a new set-up before this one: timing starts over
		}
		uint32_t t0 = now(a);
		air_softmodem_rx(a->sm, &a->buf->ring[t % HRC7000_AIR_RING], HALF, sample_time(a, t));
		a->st.modem_us += now(a) - t0;
		a->st.modem_span_us += HALF * SAMPLE_US;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		a->tail = t + HALF;
	}
}

// The wide tap's halves to its receiver
static void wide_samples(hrc7000_air_t *a)
{
	while (a->tap && a->wide) {
		uint32_t h = a->head, t = a->tail;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (t == h) {
			return;
		}
		uint32_t t0 = now(a);
		a->wide_fn(&a->buf->ring[t % HRC7000_AIR_RING], HALF, a->gap_half[(t / HALF) % 2u], a->wide_ctx);
		a->st.modem_us += now(a) - t0;
		a->st.modem_span_us += span_us(a, HALF);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		a->tail = t + HALF;
	}
}

void hrc7000_air_poll(hrc7000_air_t *a)
{
	lock(a);
	if (a->open && a->tx != HRC7000_AIR_RX) {
		uint32_t t = now(a);
		uint32_t last = a->tick_any ? a->t_tick : a->t_begin;
		uint32_t stall = STALL_US;
#if CONFIG_DSTAR_TX_GMSK
		if (a->gmsk.on) {
			stall = FM_TX_STALL_US;
		}
#endif
		if ((uint32_t)(t - last) > stall || (!a->pa && (uint32_t)(t - a->t_begin) > NO_KEY_US)) {
			a->st.stalls++;		// no slot clock or no RF TX interrupt: never leave the PA up without them
			tx_stop(a, t, true);
		}
	}
	// A copy request lost for good (modem-hrc7000.md 3.3): a request line still high after the interrupt took the
	// request never interrupts again, and receive goes deaf. No half for 200 ms: the request cleared, the copy set up
	// again. The halted slot engine's own check (dmr.modem_stuck) does not run in a session
	if ((a->open || a->tap) && a->copy && a->tx == HRC7000_AIR_RX && !a->suspended &&
	    (uint32_t)(now(a) - a->t_copy) > COPY_STALL_US) {
		a->st.copy_restarts++;
		w(a, C7_SYS_INTERP_CLEAR, r(a, C7_SYS_INTERP_LIST));
		copy_on(a);
	}
	unlock(a);
	if (a->open && !a->tap && (a->fit & AIR_FIT_RX) != 0) {
		rx_samples(a);
	}
	wide_samples(a);
	while (a->open && a->ev_tail != a->ev_head) {
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		hrc7000_air_ev_t e = a->evq[a->ev_tail % HRC7000_AIR_EVQ];
		a->ev_tail++;
		air_event_t ev = { .kind = e.kind, .t_us = e.t_us, .arg = 0, .chunk = NULL };
		air_event_cb_t cb = a->cb;
		if (cb != NULL) {
			cb(&ev, a->cb_ctx);
		}
	}
}

bool hrc7000_air_tx_begin(hrc7000_air_t *a)
{
	lock(a);
	bool ok = a->open && a->tx == HRC7000_AIR_RX && !a->suspended && (a->fit & AIR_FIT_TX) != 0 && txq_count(a) > 0;

	if (ok) {
		a->copy = false;	// the chip leaves FM: no copy halves while it sends
		// The modulation bytes the board wrote at hal_radio_t.tx() for this channel, scaled to the profile; back after
		a->mod_bias = r(a, C7_RF_MOD_BIAS);
		a->mod_saved = true;
		// RF-B raw FM RAM already uses the board's FM modulation calibration.
#if CONFIG_DSTAR_TX_GMSK
		if (!(a->dev->gmsk_rfb_raw && gmsk_profile(a->p)))
#endif
			w(a, C7_RF_MOD_BIAS, hrc7000_air_mod_bias(a->p, a->mod_bias));
		a->t_begin = now(a);
		a->tick_any = false;
		a->underrun = false;
		a->pa = false;
		a->tx = HRC7000_AIR_START;
#if CONFIG_DSTAR_TX_GMSK
		if (gmsk_profile(a->p)) {
			gmsk_begin(a);
			unlock(a);
			return true;
		}
#endif
		w(a, C7_LAYER2_TXRX_CTRL, TXRX_NONE);
		w(a, C7_LAYER2_SLOTON, 0);
		w(a, C7_WORK_MODE, C7_WORK_MODE_FM);	// through FM: resets the state machine
		w(a, C7_WORK_MODE, WORK_MODE_PHY);
		// Idle in both halves until the first chunk's slot, so an early key sends idle. Half 0 first
		a->half = 0;
		fill_half(a, NULL, false);
		fill_half(a, NULL, false);
		a->last_due = false;
		a->lead = HRC7000_AIR_TX_LEAD_SLOTS;
		w(a, C7_LAYER2_CONTROL, L2_PHY_TX_MASTER);	// own timing: the first boundary comes within a slot
		w(a, C7_AUDIO_BUFFER_CLR, 0x03);
	}
	unlock(a);
	return ok;
}

bool hrc7000_air_tx_queue(hrc7000_air_t *a, const air_tx_chunk_t *c)
{
	lock(a);
	bool ok = a->open && (a->tx == HRC7000_AIR_RX || a->tx == HRC7000_AIR_START || a->tx == HRC7000_AIR_RUN)
		  && !a->end_req && !last_queued(a) && c->nsyms > 0 && c->nsyms <= HRC7000_AIR_SYMS
		  && txq_count(a) < HRC7000_AIR_TXQ;

	if (ok) {
		a->buf->txq[a->txq_head % HRC7000_AIR_TXQ] = *c;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		a->txq_head++;
	}
	unlock(a);
	return ok;
}

uint8_t hrc7000_air_tx_space(const hrc7000_air_t *a)
{
	if (!a->open || a->end_req || last_queued(a) || a->tx == HRC7000_AIR_LAST || a->tx == HRC7000_AIR_TAIL) {
		return 0;
	}
	return (uint8_t)(HRC7000_AIR_TXQ - txq_count(a));
}

void hrc7000_air_tx_end(hrc7000_air_t *a)
{
	lock(a);
	if (a->open) {
		if (txq_count(a) > 0) {
			a->buf->txq[(uint8_t)(a->txq_head - 1u) % HRC7000_AIR_TXQ].flags |= AIR_TX_LAST;
		} else if (a->tx == HRC7000_AIR_START || a->tx == HRC7000_AIR_RUN) {
			a->end_req = true;
		}
	}
	unlock(a);
}

void hrc7000_air_tx_abort(hrc7000_air_t *a)
{
	lock(a);
	if (a->open) {
		if (a->tx != HRC7000_AIR_RX) {
			tx_stop(a, now(a), true);
		} else {
			a->txq_tail = a->txq_head;
			a->end_req = false;
		}
	}
	unlock(a);
	notify(a);
}

bool hrc7000_air_tx_active(const hrc7000_air_t *a)
{
	return a->open && a->tx != HRC7000_AIR_RX;
}

#endif	// CONFIG_AIR
