// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// HR_C7000 air interface provider and receive tap (drivers/modem/hrc7000/hrc7000_air.c; docs/spec/modem-hrc7000.md 10)
// on plain arrays standing in for the modem registers and buffers, with a stub soft modem that records what it is fed:
// the copy set-up and its undoing, every sample once and in order from the interrupt to the tap and the soft modem,
// time stamps, overrun and the receiver's restart at the gap, the copy set up again after a lost request, transmit
// halves per slot boundary with no stale half, idle on underrun, last-chunk padding, the modulation bytes set and put
// back, abort, the watchdog, suspend / resume, open / close / open, the DMR engine on the same memory after close, and
// a seeded fuzz of interrupt and task order.
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "modem/hrc7000/hrc7000_air.h"
#include "fuzz.h"

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

#define REG(off)	regs[(off) / 4]
#define PHY_RDY		(1u << 12)
#define HALF		HRC7000_FM_RX_SAMPLES
#define DMR_MOD_BIAS	0x01E94A4Au	// a board's DMR value: modulation bytes 0x4A
#define IDLE		0x77u

static uint32_t regs[0x600 / 4];
static uint8_t buf[0xA00];
static hrc7000_t dev;

// The board's memory lent to the session, as the glue lays it: the slot engine's queues
typedef struct {
	hrc7000_air_t a;
	hrc7000_air_buf_t b;
} air_mem_t;
static hrc7000_dmr_t eng;
_Static_assert(sizeof(air_mem_t) <= sizeof(eng.evq), "the session no longer fits the engine's event queue");
// The glue (platform/hrc7000/dmr_glue.c) puts the soft modem in the engine's TX queue at its first aligned address and
// checks the fit for the target. Here pointers are 64-bit and the state larger, so it gets its own aligned memory
static air_softmodem_t sm_mem;
#define A	(&((air_mem_t *)(void *)eng.evq)->a)
#define B	(&((air_mem_t *)(void *)eng.evq)->b)
#define SM	(&sm_mem)

// --- ops ---

static uint32_t now;
static int rf_on, rf_off, pa_arms, lock_depth, lock_max, notifies;
static bool rf_state;

static void op_rf(void *ctx, bool tx)
{
	if (tx) {
		rf_on++;
	} else {
		rf_off++;
	}
	rf_state = tx;
}
static void op_pa_arm(void *ctx) { pa_arms++; }
static uint32_t op_now(void *ctx) { return now; }
static void op_lock(void *ctx) { if (++lock_depth > lock_max) lock_max = lock_depth; }
static void op_unlock(void *ctx) { lock_depth--; }
// The chip clears SYS_INTERP_LIST when the CPU writes the bits back; an array can't, so the event hook does it
static void op_notify(void *ctx) { notifies++; REG(C7_SYS_INTERP_LIST) = 0; }

static const hrc7000_dmr_ops_t ops = {
	.rf = op_rf, .pa_arm = op_pa_arm, .now_us = op_now, .lock = op_lock, .unlock = op_unlock, .notify = op_notify,
};

// --- The stub soft modem: every sample it is given, and where it was reset ---

#define GOT_MAX	200000
static int16_t got[GOT_MAX];
static int ngot, nresets, sm_opens;
static int reset_at[4096];
static uint32_t sample_t[0x8000];	// the time each sample value was made (values wrap at 0x8000)
static int bad_times;

uint32_t air_softmodem_rx_fit(const air_profile_t *p, const hal_baseband_t *bb)
{
	return p->sym_rate * 5u <= bb->rx_rate_hz * 3u ? AIR_FIT_RX | AIR_FIT_SOFT : 0;
}

bool air_softmodem_rx_open(air_softmodem_t *m, const air_profile_t *p, uint32_t rate_hz, uint16_t counts_per_khz,
			   air_softmodem_out_t out, void *ctx)
{
	memset(m, 0, sizeof(*m));
	m->p = p;
	m->out = out;
	m->ctx = ctx;
	m->rate_hz = rate_hz;
	sm_opens++;
	return rate_hz == HRC7000_AIR_RATE_HZ;
}

void air_softmodem_rx_reset(air_softmodem_t *m)
{
	if (nresets < (int)(sizeof(reset_at) / sizeof(reset_at[0]))) {
		reset_at[nresets] = ngot;
	}
	nresets++;
}

// One chunk out per call: its first symbol's time is the first sample's, so the event path is checked too
void air_softmodem_rx(air_softmodem_t *m, const int16_t *samples, uint16_t n, uint32_t t_us)
{
	CHECK(n > 0 && n <= HALF);
	if (sample_t[(uint16_t)samples[0] & 0x7FFFu] != t_us) {
		bad_times++;
	}
	for (uint16_t i = 0; i < n && ngot < GOT_MAX; i++) {
		got[ngot++] = samples[i];
	}
	static const uint8_t hard[1] = { 0 };
	air_chunk_t c = { .t_us = t_us, .nsyms = 1, .sync_at = -1, .hard = hard };
	m->out(&c, m->ctx);
}

// --- Events ---

static air_event_t evs[4096];
static int nevs;

static void on_event(const air_event_t *ev, void *ctx)
{
	CHECK(lock_depth == 0);	// never called with the interrupts held off
	if (nevs < (int)(sizeof(evs) / sizeof(evs[0]))) {
		evs[nevs] = *ev;
		evs[nevs].chunk = NULL;
	}
	nevs++;
}

static int count_ev(uint8_t kind)
{
	int c = 0;
	for (int i = 0; i < nevs && i < (int)(sizeof(evs) / sizeof(evs[0])); i++) {
		c += evs[i].kind == kind;
	}
	return c;
}

// --- The chip ---

static uint16_t gen;	// the next sample value (15 bits)
static uint8_t next_sw = 1;

// The ADC fills a half at completed_us; the CPU may service its interrupt later.
static void copy_half_at(uint32_t completed_us, uint32_t latency_us, bool interrupt)
{
	now = completed_us + latency_us;
	uint32_t t0 = completed_us - (HALF - 1u) * 125u;
	uint32_t base = C7_FM_RX_AUDIO + (next_sw - 1u) * HALF * 2u;
	for (uint32_t i = 0; i < HALF; i++) {
		uint16_t v = gen;
		gen = (uint16_t)((gen + 1u) & 0x7FFFu);
		buf[base + 2u * i] = (uint8_t)(v >> 8);
		buf[base + 2u * i + 1u] = (uint8_t)v;
		sample_t[v] = t0 + i * 125u;
	}
	REG(C7_FM_ADDR_SW) = next_sw;
	next_sw = next_sw == 1 ? 2 : 1;
	REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
	if (interrupt) {
		hrc7000_air_isr_sys(A);
	}
	REG(C7_SYS_INTERP_LIST) = 0;
}

static void copy_half(void) { copy_half_at(now + 32000u, 0, true); }

static void phy_rdy(void)
{
	REG(C7_SYS_INTERP_LIST) = PHY_RDY;
	hrc7000_air_isr_sys(A);
	REG(C7_SYS_INTERP_LIST) = 0;
}

static void slot(void)
{
	now += 30000;
	hrc7000_air_isr_timeslot(A);
}

static const volatile uint8_t *ram_half(int h) { return &buf[C7_TX_RAM + (h == 0 ? 0x00u : 0x24u)]; }

// The bytes a boundary writes: all but the last, which waits for the next boundary (half_full)
static bool half_bytes(int h, const air_tx_chunk_t *c, int nbytes)
{
	const volatile uint8_t *ram = ram_half(h);
	for (int i = 0; i < nbytes; i++) {
		uint8_t want = IDLE;
		int n = c == NULL ? 0 : c->nsyms;
		if (4 * i + 4 <= n) {
			want = c->syms[i];
		} else if (4 * i < n) {
			uint8_t keep = (uint8_t)(0xFFu << (8 - 2 * (n - 4 * i)));
			want = (uint8_t)((c->syms[i] & keep) | (IDLE & ~keep));
		}
		if (ram[i] != want) {
			return false;
		}
	}
	return true;
}

static bool half_is(int h, const air_tx_chunk_t *c) { return half_bytes(h, c, HRC7000_AIR_HALF_BYTES - 1); }
static bool half_full(int h, const air_tx_chunk_t *c) { return half_bytes(h, c, HRC7000_AIR_HALF_BYTES); }

// The idle slots after the RF TX interrupt: the queue waits, nothing counted
static void lead(void)
{
	uint32_t under = A->st.tx_underruns;
	for (int i = 0; i < HRC7000_AIR_TX_LEAD_SLOTS; i++) {
		slot();
		CHECK(half_full(0, NULL) && half_full(1, NULL));
	}
	CHECK(A->st.tx_underruns == under);
}

static air_tx_chunk_t chunk(int k, uint16_t nsyms, uint8_t flags)
{
	air_tx_chunk_t c;
	memset(&c, 0, sizeof(c));
	c.nsyms = nsyms;
	c.flags = flags;
	for (int i = 0; i < HRC7000_AIR_HALF_BYTES; i++) {
		c.syms[i] = (uint8_t)(k * 37 + i * 5 + 1);
	}
	return c;
}

static air_profile_t prof;

static void setup(void)
{
	memset(regs, 0, sizeof regs);
	memset(buf, 0, sizeof buf);
	memset(&eng, 0x5A, sizeof eng);	// the engine's leftovers: the session must not care
	now = 1000000;
	rf_on = rf_off = pa_arms = lock_depth = lock_max = notifies = 0;
	rf_state = false;
	ngot = nresets = sm_opens = nevs = bad_times = 0;
	gen = 0;
	next_sw = 1;
	hrc7000_attach(&dev, regs, buf);
	// The chip as DMR receive leaves it
	REG(C7_SYS_INTERP_MASK) = 0x1234u;
	REG(C7_FM_BANDWIDTH) = 0x40u;
	REG(C7_FM_DEV_COEF) = 0x33500u;
	REG(C7_WORK_MODE) = C7_WORK_MODE_DMR;
	REG(C7_RF_MOD_BIAS) = DMR_MOD_BIAS;
	hrc7000_audio_bits(&dev, C7_AUDIO_FM_PLAY | 1u, 0);
	hrc7000_air_init(A, &dev, &ops, B, SM);

	memset(&prof, 0, sizeof prof);
	prof.sym_rate = 4800;
	prof.levels = 4;
	prof.shape = AIR_SHAPE_C4FM;
	prof.dev_outer_hz = 1800;
	prof.timing = AIR_TIMING_CONTINUOUS;
	prof.idle = IDLE;
	prof.nsyncs = 1;
	prof.sync[0].nsyms = 24;
}

static bool copy_set_up(void)
{
	return REG(C7_WORK_MODE) == C7_WORK_MODE_FM && REG(C7_FM_BANDWIDTH) == 0 &&
	       REG(C7_SYS_INTERP_MASK) == (C7_SYS_FM_RX | PHY_RDY) && (REG(C7_AUDIO_CONTROL) & C7_AUDIO_FM_PLAY) == 0 &&
	       REG(C7_LAYER2_CONTROL) == 0xC0u && REG(C7_LAYER2_TXRX_CTRL) == 0 && REG(C7_FM_PTT) == 0;
}

static bool dmr_set_up(void)
{
	return REG(C7_WORK_MODE) == C7_WORK_MODE_DMR && REG(C7_FM_BANDWIDTH) == 0x40u && REG(C7_FM_DEV_COEF) == 0x33500u &&
	       REG(C7_SYS_INTERP_MASK) == 0x1234u && REG(C7_LAYER2_TXRX_CTRL) == 0;
}

// Samples got in order, one apart, except right at a reset
static bool continuous(int from)
{
	int r = 0;
	for (int i = from + 1; i < ngot; i++) {
		while (r < nresets && reset_at[r] < i) {
			r++;
		}
		bool at_reset = r < nresets && reset_at[r] == i;
		if (!at_reset && got[i] != (int16_t)((got[i - 1] + 1) & 0x7FFF)) {
			printf("  sample %d: %d after %d\n", i, got[i], got[i - 1]);
			return false;
		}
	}
	return true;
}

// --- Tests ---

static void test_pure(void)
{
	air_profile_t p = { .sym_rate = 4800, .levels = 4, .shape = AIR_SHAPE_RRC, .shape_param = 20,
			    .dev_outer_hz = 1944, .timing = AIR_TIMING_CONTINUOUS };
	CHECK(hrc7000_air_tx_fit(&p) == AIR_FIT_TX);
	p.shape = AIR_SHAPE_C4FM;
	CHECK(hrc7000_air_tx_fit(&p) == (AIR_FIT_TX | AIR_FIT_SHAPE_APPROX));
	p.sym_rate = 2400;
	CHECK(hrc7000_air_tx_fit(&p) == (AIR_FIT_TX | AIR_FIT_SHAPE_APPROX | AIR_FIT_RATE_DOUBLED));
	p.sym_rate = 1200;
	CHECK(hrc7000_air_tx_fit(&p) == 0);
	p.sym_rate = 4800;
	p.timing = AIR_TIMING_TDMA;
	CHECK(hrc7000_air_tx_fit(&p) == 0);
	p.timing = AIR_TIMING_CONTINUOUS;
	p.dev_outer_hz = 7000;
	CHECK((hrc7000_air_tx_fit(&p) & AIR_FIT_DEV_APPROX) != 0);

	// Deviation is linear in the modulation bytes: both scaled, the bias half kept
	p.dev_outer_hz = HRC7000_AIR_DMR_DEV_HZ;
	CHECK(hrc7000_air_mod_bias(&p, DMR_MOD_BIAS) == DMR_MOD_BIAS);
	p.dev_outer_hz = 1800;	// 0x4A * 1800 / 1820 = 73.2 -> 73
	CHECK(hrc7000_air_mod_bias(&p, DMR_MOD_BIAS) == 0x01E94949u);
	p.dev_outer_hz = 2880;	// 117.1 -> 117, 0x21: 52.2 -> 52
	CHECK(hrc7000_air_mod_bias(&p, 0x01E94A21u) == (0x01E90000u | 117u << 8 | 52u));
	p.dev_outer_hz = 6000;	// clamped
	CHECK((hrc7000_air_mod_bias(&p, 0x0000FFFFu) & 0xFFFFu) == 0xFFFFu);
	p.dev_outer_hz = 1;
	CHECK((hrc7000_air_mod_bias(&p, DMR_MOD_BIAS) & 0xFFFFu) == 0x0101u);
}

static void test_tap(void)
{
	setup();
	CHECK(hrc7000_air_tap_start(A));
	CHECK(copy_set_up() && lock_depth == 0);
	CHECK(!hrc7000_air_tap_start(A));
	CHECK(!hrc7000_air_open(A, &prof, AIR_FIT_RX, on_event, NULL));	// one at a time

	// Halves read back in pieces of every size, each sample once, timed
	int16_t out[600];
	uint16_t want = 0;
	bool ok = true, times = true;
	for (int k = 0; k < 40; k++) {
		copy_half();
		uint16_t sizes[3] = { (uint16_t)(1 + k % 7), (uint16_t)(100 + k), 600 };
		for (int s = 0; s < 3; s++) {
			uint32_t t = hrc7000_air_tap_time(A);
			uint16_t n = hrc7000_air_tap_read(A, out, sizes[s]);
			if (n > 0 && t != sample_t[(uint16_t)out[0]]) {
				times = false;
			}
			for (uint16_t i = 0; i < n; i++) {
				ok &= out[i] == (int16_t)want;
				want = (uint16_t)((want + 1u) & 0x7FFFu);
			}
		}
	}
	CHECK(ok && times && want == (uint16_t)(40u * HALF));
	CHECK(A->st.halves == 40 && A->st.overruns == 0);

	// Not read: the ring takes two halves, the third is dropped, and the read after shows the jump by its time
	copy_half();
	copy_half();
	copy_half();
	CHECK(A->st.overruns == 1);
	CHECK(hrc7000_air_tap_read(A, out, 600) == 2 * HALF);
	CHECK(out[0] == (int16_t)want && out[2 * HALF - 1] == (int16_t)((want + 2 * HALF - 1) & 0x7FFF));
	copy_half();
	uint32_t t = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, 600) == HALF);
	CHECK(out[0] == (int16_t)((want + 3 * HALF) & 0x7FFF) && t == sample_t[(uint16_t)out[0]]);

	// FM_ADDR_SW naming neither half: nothing taken
	REG(C7_FM_ADDR_SW) = 0;
	REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
	hrc7000_air_isr_sys(A);
	REG(C7_SYS_INTERP_LIST) = 0;
	CHECK(A->st.no_half == 1 && hrc7000_air_tap_read(A, out, 600) == 0);

	hrc7000_air_tap_stop(A);
	CHECK(dmr_set_up() && lock_depth == 0 && rf_on == 0);
	CHECK((REG(C7_AUDIO_CONTROL) & C7_AUDIO_FM_PLAY) == 0);	// the board's DMR entry sets its own audio paths
	copy_half();
	CHECK(hrc7000_air_tap_read(A, out, 600) == 0);
}

// The Phase 2 consumer restarts if the next block is more than one sample from its
// expected time. Interrupt latency must not turn continuous ADC samples into gaps.
static void test_tap_interrupt_jitter(void)
{
	static const uint16_t latency[] = { 0, 250, 1000, 500, 0, 750 };
	for (unsigned wrap = 0; wrap < 2; wrap++) {
		setup();
		now = wrap ? UINT32_MAX - 40000u : 1000000u;
		CHECK(hrc7000_air_tap_start(A));
		uint32_t completed = now, expected = 0;
		unsigned discontinuities = 0;
		bool have_time = false, bounded = true, ordered = true;
		uint16_t want = 0;
		int16_t out[64];
		for (unsigned half = 0; half < 48; half++) {
			completed += 32000u;
			copy_half_at(completed, latency[half % (sizeof latency / sizeof latency[0])], true);
			for (unsigned block = 0; block < HALF / 64u; block++) {
				uint32_t stamp = hrc7000_air_tap_time(A);
				uint16_t n = hrc7000_air_tap_read(A, out, 64);
				CHECK(n == 64);
				int32_t delta = (int32_t)(stamp - expected);
				if (have_time && (delta < -125 || delta > 125)) {
					discontinuities++;
				}
				have_time = true;
				expected = stamp + n * 125u;
				int32_t error = (int32_t)(stamp - sample_t[(uint16_t)out[0]]);
				bounded &= error >= -(int32_t)HRC7000_AIR_TIME_US && error <= (int32_t)HRC7000_AIR_TIME_US;
				for (uint16_t i = 0; i < n; i++) {
					ordered &= out[i] == (int16_t)want++;
				}
			}
		}
		CHECK(discontinuities == 0 && bounded && ordered);
		CHECK(A->st.overruns == 0 && A->st.halves == 48);
		hrc7000_air_tap_stop(A);
	}
}

static void test_tap_sample_gaps(void)
{
	setup();
	CHECK(hrc7000_air_tap_start(A));
	uint32_t completed = now + 32000u;
	copy_half_at(completed, 250, true);
	int16_t out[2 * HALF];
	uint32_t stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
	uint32_t expected = stamp + HALF * 125u;

	// A lost interrupt still overwrites the hardware half. Never bridge that loss,
	// including two missed interrupts, when the half selector alternates as usual.
	for (unsigned missed = 1; missed <= 2; missed++) {
		for (unsigned i = 0; i < missed; i++) {
			completed += 32000u;
			copy_half_at(completed, 0, false);
		}
		completed += 32000u;
		copy_half_at(completed, 1000, true);
		stamp = hrc7000_air_tap_time(A);
		CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
		CHECK((int32_t)(stamp - expected) > 125);
		CHECK(stamp == sample_t[(uint16_t)out[0]] + 1000u);
		expected = stamp + HALF * 125u;
	}

	// A full software ring drops a whole half. The first surviving sample after
	// it must still carry the gap rather than the previous sample count's time.
	for (unsigned i = 0; i < 3; i++) {
		completed += 32000u;
		copy_half_at(completed, 500, true);
	}
	CHECK(A->st.overruns == 1);
	stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, 2 * HALF) == 2 * HALF);
	expected = stamp + 2 * HALF * 125u;
	completed += 32000u;
	copy_half_at(completed, 250, true);
	stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
	CHECK((int32_t)(stamp - expected) > 125);
	CHECK(stamp == sample_t[(uint16_t)out[0]] + 250u);
	hrc7000_air_tap_stop(A);
}

static void test_tap_gap_boundary(void)
{
	setup();
	CHECK(hrc7000_air_tap_start(A));
	int16_t out[2 * HALF];
	copy_half();
	copy_half();
	copy_half();	// full ring: this half is lost
	CHECK(A->st.overruns == 1);
	CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
	copy_half();	// one old half and one new half, with a gap between them
	uint32_t stamp = hrc7000_air_tap_time(A);
	uint16_t n = hrc7000_air_tap_read(A, out, 2 * HALF);
	CHECK(n == HALF);	// one timestamp must never describe samples across a gap
	uint32_t expected = stamp + n * 125u;
	stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, 2 * HALF) == HALF);
	CHECK((int32_t)(stamp - expected) == (int32_t)(HALF * 125u));

	// An invalid completed-half selector is also a capture discontinuity.
	REG(C7_FM_ADDR_SW) = 0;
	REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
	hrc7000_air_isr_sys(A);
	REG(C7_SYS_INTERP_LIST) = 0;
	CHECK(A->st.no_half == 1 && A->gap);
	hrc7000_air_tap_stop(A);
}

static void test_tap_capture_restart(void)
{
	setup();
	CHECK(hrc7000_air_tap_start(A));
	uint32_t completed = now + 32000u;
	copy_half_at(completed, 250, true);
	int16_t out[HALF];
	uint32_t stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
	uint32_t expected = stamp + HALF * 125u;

	// A stalled copy's watchdog restarts the sample clock at the new capture.
	now += 201000u;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 1);
	copy_half();
	stamp = hrc7000_air_tap_time(A);
	CHECK(hrc7000_air_tap_read(A, out, HALF) == HALF);
	CHECK((int32_t)(stamp - expected) > 125);
	CHECK(stamp == sample_t[(uint16_t)out[0]]);
	hrc7000_air_tap_stop(A);
}

static void test_rx_session(void)
{
	setup();
	CHECK(!hrc7000_air_open(A, &prof, 0, on_event, NULL));
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	CHECK(copy_set_up() && sm_opens == 1 && lock_depth == 0);

	for (int k = 0; k < 30; k++) {
		copy_half();
		if (k % 3 != 2) {
			hrc7000_air_poll(A);
		}
	}
	hrc7000_air_poll(A);
	CHECK(ngot == 30 * HALF && got[0] == 0 && continuous(0) && bad_times == 0);
	CHECK(nresets == 1 && reset_at[0] == 0);	// the first half follows a new set-up
	CHECK(count_ev(AIR_EV_RX) > 0 && count_ev(AIR_EV_RX) == (int)A->st.chunks);

	// The task behind: the ring holds two halves, the third is lost, and the receiver restarts exactly where the
	// samples jump
	copy_half();
	copy_half();
	copy_half();
	hrc7000_air_poll(A);
	CHECK(A->st.overruns == 1 && ngot == 32 * HALF && nresets == 1 && continuous(0));
	copy_half();
	hrc7000_air_poll(A);
	CHECK(ngot == 33 * HALF && nresets == 2 && reset_at[1] == 32 * HALF);
	CHECK(got[32 * HALF] == (int16_t)((33 * HALF) & 0x7FFF) && continuous(0));

	// A restart drops what the ring holds and starts the receiver over at the next half
	copy_half();
	hrc7000_air_rx_restart(A);
	copy_half();
	hrc7000_air_poll(A);
	CHECK(ngot == 34 * HALF && nresets == 3 && reset_at[2] == 33 * HALF && continuous(0));
	CHECK(got[33 * HALF] == (int16_t)((35 * HALF) & 0x7FFF));
	CHECK(bad_times == 0 && lock_max == 1);

	hrc7000_air_close(A, true);
	CHECK(dmr_set_up());
	int before = nevs;
	copy_half();
	hrc7000_air_poll(A);
	CHECK(nevs == before);
}

// Four chunks, the last short: each boundary writes only the half the next slot reads
static void test_tx(void)
{
	setup();
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	air_tx_chunk_t c[4] = { chunk(0, 144, 0), chunk(1, 144, 0), chunk(2, 144, 0), chunk(3, 50, AIR_TX_LAST) };
	CHECK(!hrc7000_air_tx_begin(A));	// nothing queued
	CHECK(hrc7000_air_tx_space(A) == HRC7000_AIR_TXQ);
	for (int i = 0; i < 4; i++) {
		CHECK(hrc7000_air_tx_queue(A, &c[i]));
	}
	CHECK(hrc7000_air_tx_space(A) == 0 && !hrc7000_air_tx_queue(A, &c[0]));

	CHECK(hrc7000_air_tx_begin(A));
	CHECK(REG(C7_WORK_MODE) == C7_WORK_MODE_PHY && REG(C7_LAYER2_CONTROL) == 0x82u && REG(C7_AUDIO_BUFFER_CLR) == 3);
	CHECK(REG(C7_RF_MOD_BIAS) == 0x01E94949u);
	CHECK(half_is(0, NULL) && half_is(1, NULL));
	CHECK(!hrc7000_air_tx_begin(A) && hrc7000_air_tx_active(A));
	uint32_t t_begin = now;

	// Halves while the chip sends: ignored, not counted lost
	copy_half();
	CHECK(A->st.halves == 0 && A->st.overruns == 0);

	// A boundary before the RF TX interrupt: idle, the queue waits
	REG(C7_LAYER2_TXRX_CTRL) = 0;
	now = t_begin + 10000;
	hrc7000_air_isr_timeslot(A);
	CHECK(half_full(0, NULL) && half_full(1, NULL) && REG(C7_LAYER2_TXRX_CTRL) == 0x80u);
	CHECK(hrc7000_air_tx_space(A) == 0);

	// The RF TX interrupt keys the RF once, then idle slots while the RF chain comes up
	hrc7000_air_isr_rftx(A);
	hrc7000_air_isr_rftx(A);
	CHECK(rf_on == 1 && pa_arms == 1 && rf_state);
	lead();
	CHECK(hrc7000_air_tx_space(A) == 0);
	uint32_t slots0 = A->st.tx_slots;
	int h = A->half, g = h ^ 1;	// the idle slots moved which half comes first

	// Each boundary writes the half the next slot reads, its last byte at the boundary after
	slot();
	uint32_t b1 = now;
	CHECK(half_is(h, &c[0]) && !half_full(h, &c[0]) && half_full(g, NULL));
	// The same boundary's PHY_RDY: nothing more
	now += 800;
	phy_rdy();
	CHECK(A->st.tx_slots == slots0 + 1);

	slot();
	CHECK(half_is(g, &c[1]) && half_full(h, &c[0]));
	slot();
	CHECK(half_is(h, &c[2]) && half_full(g, &c[1]));
	slot();
	CHECK(half_is(g, &c[3]) && half_full(h, &c[2]));	// the last one padded with idle
	CHECK(rf_state && rf_off == 0);
	slot();
	CHECK(half_is(h, NULL) && half_full(g, &c[3]) && rf_state);	// the tail: idle while the last chunk leaves the air
	CHECK(A->st.tx_slots == slots0 + 5 && A->st.tx_underruns == 0);
	slot();
	CHECK(!rf_state && rf_off == 1 && !hrc7000_air_tx_active(A));
	CHECK(REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS && copy_set_up());

	hrc7000_air_poll(A);
	CHECK(count_ev(AIR_EV_TX_STARTED) == 1 && count_ev(AIR_EV_TX_SPACE) == 1 && count_ev(AIR_EV_TX_DONE) == 1);	// in a row: one
	CHECK(count_ev(AIR_EV_TX_UNDERRUN) == 0);
	CHECK(evs[0].kind == AIR_EV_TX_STARTED && evs[0].t_us == b1 + 5000u + 104u);
	CHECK(evs[nevs - 1].kind == AIR_EV_TX_DONE);

	// Receiving again, the receiver restarted
	int resets = nresets;
	copy_half();
	hrc7000_air_poll(A);
	CHECK(ngot == HALF && nresets == resets + 1 && lock_depth == 0);
	hrc7000_air_close(A, true);
	CHECK(dmr_set_up() && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);
}

static void test_underrun_and_end(void)
{
	setup();
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_TX, on_event, NULL));	// transmit only: no copy set-up
	CHECK(REG(C7_WORK_MODE) == C7_WORK_MODE_DMR && (REG(C7_AUDIO_CONTROL) & C7_AUDIO_FM_PLAY) == 0);
	air_tx_chunk_t c0 = chunk(0, 144, 0), c1 = chunk(1, 144, 0);
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	lead();
	slot();
	CHECK(half_is(0, &c0));
	slot();
	CHECK(half_is(1, NULL) && half_full(0, &c0) && A->st.tx_underruns == 1);
	slot();
	CHECK(half_is(0, NULL) && A->st.tx_underruns == 2);
	CHECK(hrc7000_air_tx_queue(A, &c1));
	slot();
	CHECK(half_is(1, &c1));
	hrc7000_air_tx_end(A);	// nothing queued: ends with what went
	CHECK(hrc7000_air_tx_space(A) == 0 && !hrc7000_air_tx_queue(A, &c0));
	slot();
	CHECK(half_is(0, NULL) && rf_state);
	slot();
	CHECK(!rf_state && !hrc7000_air_tx_active(A));
	CHECK(REG(C7_WORK_MODE) == C7_WORK_MODE_FM && REG(C7_LAYER2_CONTROL) == 0xC0u);	// no copy: out of the PHY
	hrc7000_air_poll(A);
	CHECK(count_ev(AIR_EV_TX_UNDERRUN) == 1 && count_ev(AIR_EV_TX_SPACE) == 2 && count_ev(AIR_EV_TX_DONE) == 1);
	int order[5] = { AIR_EV_TX_STARTED, AIR_EV_TX_SPACE, AIR_EV_TX_UNDERRUN, AIR_EV_TX_SPACE, AIR_EV_TX_DONE };
	bool in_order = nevs == 5;
	for (int i = 0; i < 5 && in_order; i++) {
		in_order = evs[i].kind == order[i];
	}
	CHECK(in_order);

	// tx_end with a chunk queued makes it the last
	nevs = 0;
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_queue(A, &c1));
	hrc7000_air_tx_end(A);
	CHECK(hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	lead();
	slot();
	slot();
	CHECK(half_is(1, &c1));
	slot();
	slot();
	CHECK(!rf_state);
	hrc7000_air_poll(A);
	CHECK(count_ev(AIR_EV_TX_DONE) == 1 && count_ev(AIR_EV_TX_UNDERRUN) == 0);
	hrc7000_air_close(A, true);
}

static void test_abort_watchdog_suspend(void)
{
	setup();
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	air_tx_chunk_t c0 = chunk(0, 144, 0);

	// Abort mid-transmission: the RF off now, the bytes back, TX_DONE
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	slot();
	hrc7000_air_tx_abort(A);
	CHECK(!rf_state && !hrc7000_air_tx_active(A) && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS && copy_set_up());
	CHECK(hrc7000_air_tx_space(A) == HRC7000_AIR_TXQ);
	hrc7000_air_poll(A);
	CHECK(count_ev(AIR_EV_TX_DONE) == 1);

	// Never keyed (no RF TX interrupt): dropped after 200 ms
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	slot();
	hrc7000_air_poll(A);
	CHECK(hrc7000_air_tx_active(A));
	now += 200000;
	hrc7000_air_poll(A);
	CHECK(!hrc7000_air_tx_active(A) && A->st.stalls == 1 && rf_on == 1 && count_ev(AIR_EV_TX_DONE) == 2);

	// Keyed, then the slot clock stops: dropped after 200 ms
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	slot();
	now += 199000;
	hrc7000_air_poll(A);
	CHECK(rf_state);
	now += 2000;
	hrc7000_air_poll(A);
	CHECK(!rf_state && A->st.stalls == 2 && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);

	// The board leaves DMR under the session: the transmission ends, nothing taken until it is back
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	slot();
	hrc7000_air_suspend(A);
	CHECK(!rf_state && !hrc7000_air_tx_active(A));
	CHECK(!hrc7000_air_tx_queue(A, &c0) || !hrc7000_air_tx_begin(A));
	hrc7000_air_tx_abort(A);
	REG(C7_WORK_MODE) = 0x55;	// the board's FM set-up
	uint32_t halves = A->st.halves;
	copy_half();
	CHECK(A->st.halves == halves);
	hrc7000_air_resume(A);
	CHECK(copy_set_up());
	int resets = nresets;
	copy_half();
	hrc7000_air_poll(A);
	CHECK(A->st.halves == halves + 1 && nresets == resets + 1);
	hrc7000_air_close(A, true);
	CHECK(dmr_set_up() && lock_depth == 0);
}

// A copy request lost for good (modem-hrc7000.md 3.3): the line stays high and no half ever comes. After 200 ms with no
// half the poll clears the request, sets the copy up again and counts it; receive goes on at a gap. Not while halves
// come, while transmitting (no copy), suspended or closed
static void test_copy_watchdog(void)
{
	setup();
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	for (int k = 0; k < 20; k++) {
		copy_half();
		now += 5000;
		hrc7000_air_poll(A);
	}
	CHECK(A->st.copy_restarts == 0 && ngot == 20 * HALF && nresets == 1);

	// The request taken but its line left high: no interrupt from here on
	REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
	REG(C7_WORK_MODE) = 0x55;	// to see the set-up written again
	now += 199000 - 5000;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 0 && REG(C7_WORK_MODE) == 0x55);
	now += 2000;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 1 && copy_set_up() && REG(C7_SYS_INTERP_CLEAR) == (C7_SYS_FM_RX | PHY_RDY));
	CHECK(lock_depth == 0 && lock_max == 1);
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 1);	// the timer starts over at the set-up
	REG(C7_SYS_INTERP_LIST) = 0;

	// Receive back: the next half starts the receiver over
	int resets = nresets, got_before = ngot;
	for (int k = 0; k < 10; k++) {
		copy_half();
		hrc7000_air_poll(A);
	}
	CHECK(ngot == got_before + 10 * (int)HALF && nresets == resets + 1 && reset_at[resets] == got_before);
	CHECK(A->st.copy_restarts == 1 && bad_times == 0);

	// Copy interrupts that yield no half (FM_ADDR_SW naming neither): no proof of receive, so the watchdog still fires
	uint32_t no_half = A->st.no_half, halves = A->st.halves;
	for (int k = 0; k < 6; k++) {
		now += 32000;
		REG(C7_FM_ADDR_SW) = 0;
		REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
		hrc7000_air_isr_sys(A);
		REG(C7_SYS_INTERP_LIST) = 0;
		hrc7000_air_poll(A);
		CHECK(A->st.copy_restarts == 1);	// 192 ms since the last half
	}
	now += 32000;
	REG(C7_SYS_INTERP_LIST) = C7_SYS_FM_RX;
	hrc7000_air_isr_sys(A);
	REG(C7_SYS_INTERP_LIST) = 0;
	hrc7000_air_poll(A);
	CHECK(A->st.no_half == no_half + 7 && A->st.halves == halves && A->st.copy_restarts == 2 && copy_set_up());
	got_before = ngot;
	resets = nresets;
	copy_half();
	hrc7000_air_poll(A);
	CHECK(ngot == got_before + (int)HALF && nresets == resets + 1 && A->st.copy_restarts == 2);

	// The task behind (ring full): halves still come, only dropped, so no restart
	for (int k = 0; k < 10; k++) {
		copy_half();
	}
	hrc7000_air_poll(A);
	CHECK(A->st.overruns > 0 && A->st.copy_restarts == 2);

	// Transmitting: no copy, so nothing to watch, the slots keep the TX alive
	air_tx_chunk_t c0 = chunk(0, 144, 0);
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	for (int k = 0; k < 12; k++) {
		slot();
		if (hrc7000_air_tx_space(A) > 0) {
			hrc7000_air_tx_queue(A, &c0);
		}
		hrc7000_air_poll(A);
	}
	CHECK(hrc7000_air_tx_active(A) && A->st.copy_restarts == 2 && A->st.stalls == 0);
	hrc7000_air_tx_abort(A);
	CHECK(copy_set_up());
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 2);

	// Suspended: the chip is not in the copy
	hrc7000_air_suspend(A);
	REG(C7_WORK_MODE) = 0x55;
	now += 1000000;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 2 && REG(C7_WORK_MODE) == 0x55);
	hrc7000_air_resume(A);
	now += 150000;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 2);
	copy_half();
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 2);

	// Closed: nothing
	hrc7000_air_close(A, true);
	now += 1000000;
	hrc7000_air_poll(A);
	CHECK(dmr_set_up() && A->st.copy_restarts == 2);

	// The tap too (the glue polls it the same way)
	CHECK(hrc7000_air_tap_start(A));
	now += 201000;
	hrc7000_air_poll(A);
	CHECK(A->st.copy_restarts == 1 && copy_set_up());
	copy_half();
	int16_t tb[HALF];
	CHECK(hrc7000_air_tap_read(A, tb, HALF) == HALF);
	hrc7000_air_tap_stop(A);
	CHECK(dmr_set_up() && lock_depth == 0);
}

// Close mid-transmission, open again, then the DMR engine on the same memory
static void test_open_close_dmr(void)
{
	setup();
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	air_tx_chunk_t c0 = chunk(0, 144, 0);
	CHECK(hrc7000_air_tx_queue(A, &c0) && hrc7000_air_tx_begin(A));
	hrc7000_air_isr_rftx(A);
	slot();
	hrc7000_air_close(A, true);
	CHECK(!rf_state && dmr_set_up() && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);
	hrc7000_air_poll(A);
	CHECK(count_ev(AIR_EV_TX_DONE) == 0);	// the session is over: nothing goes out
	slot();
	CHECK(A->st.tx_slots == 1);

	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX, on_event, NULL));
	CHECK(copy_set_up() && hrc7000_air_tx_queue(A, &c0));
	CHECK(!hrc7000_air_tx_begin(A));	// receive-only fit
	hrc7000_air_tx_abort(A);
	int from = ngot;
	copy_half();
	hrc7000_air_poll(A);
	CHECK(ngot == from + (int)HALF);
	hrc7000_air_close(A, true);
	CHECK(dmr_set_up());

	// The board gives the queues back: the engine runs and receives as before
	eng.evq_head = eng.evq_tail = 0;
	eng.txq_head = eng.txq_tail = 0;
	hrc7000_dmr_init(&eng, &dev, &ops);
	hrc7000_dmr_run(&eng);
	CHECK(REG(C7_LAYER2_CONTROL) == 0xC0u && REG(C7_LAYER2_SLOTON) == 0x05u);
	for (int i = 0; i < 12; i++) {
		buf[C7_RX_RAM + i] = (uint8_t)(0x10 + i);
	}
	now += 30000;
	hrc7000_dmr_isr_timeslot(&eng, false);
	// A voice LC header: burst type 1, CC 3, MS sync, chip slot 1
	REG(C7_RX_TYPE_INFO) = 1u << 8 | 3u << 4 | 2u | 1u << 19;
	REG(C7_SYS_INTERP_LIST) = 1u << 3;
	hrc7000_dmr_isr_sys(&eng);
	REG(C7_SYS_INTERP_LIST) = 0;
	dmr_event_t ev;
	dmr_burst_t b;
	int bursts = 0;
	while (hrc7000_dmr_pop(&eng, &ev, &b)) {
		if (ev.kind == DMR_EV_BURST_RX) {
			bursts++;
			CHECK(b.kind == DMR_BURST_VOICE_LC_HEADER && b.cc == 3 && b.lc[0] == 0x10);
		}
	}
	if (bursts != 1) {
		printf("  dmr: rx_lc_header %u unusable %u crc %u ticks %u\n", (unsigned)eng.st.rx_lc_header,
		       (unsigned)eng.st.rx_unusable, (unsigned)eng.st.rx_crc_err, (unsigned)eng.st.ticks);
	}
	CHECK(bursts == 1);
	hrc7000_dmr_halt(&eng);
}

// Interrupts and task calls in any order: every sample at most once and in order, a jump only at a receiver restart,
// the RF never keyed outside a transmission, every transmission ending in one TX_DONE, the lock always let go
static void test_fuzz(void)
{
	fuzz_t f;
	fuzz_init(&f, 0xA1C7);
	long iters = fuzz_iters(200);
	int begun = 0;
	bool rf_ok = true, locks_ok = true;

	for (long it = 0; it < iters; it++) {
		setup();
		begun = 0;
		CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
		for (int step = 0; step < 400; step++) {
			uint32_t op = fuzz_below(&f, 12);
			air_tx_chunk_t c = chunk((int)step, (uint16_t)(1 + fuzz_below(&f, 144)), 0);
			switch (op) {
			case 0: case 1: case 2:
				copy_half();
				break;
			case 3:
				hrc7000_air_poll(A);
				break;
			case 4:
				now += fuzz_below(&f, 40000);
				hrc7000_air_isr_timeslot(A);
				break;
			case 5:
				now += fuzz_below(&f, 2000);
				phy_rdy();
				break;
			case 6:
				hrc7000_air_isr_rftx(A);
				break;
			case 7:
				if (fuzz_below(&f, 8) == 0) {
					c.flags = AIR_TX_LAST;
				}
				hrc7000_air_tx_queue(A, &c);
				break;
			case 8:
				begun += hrc7000_air_tx_begin(A);
				break;
			case 9:
				if (fuzz_below(&f, 4) == 0) {
					hrc7000_air_tx_end(A);
				}
				break;
			case 10:
				if (fuzz_below(&f, 16) == 0) {
					hrc7000_air_tx_abort(A);
				} else if (fuzz_below(&f, 16) == 0) {
					hrc7000_air_rx_restart(A);
				}
				break;
			default:
				now += fuzz_below(&f, 100000);
				break;
			}
			rf_ok &= !rf_state || hrc7000_air_tx_active(A);
			locks_ok &= lock_depth == 0;
		}
		hrc7000_air_tx_abort(A);
		hrc7000_air_poll(A);
		CHECK(continuous(0) && bad_times == 0);
		CHECK(count_ev(AIR_EV_TX_DONE) == begun && count_ev(AIR_EV_TX_STARTED) <= begun);
		CHECK(!rf_state && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);
		hrc7000_air_close(A, true);
		CHECK(dmr_set_up());
		if (failures != 0) {
			printf("  fuzz iteration %ld\n", it);
			break;
		}
	}
	CHECK(rf_ok && locks_ok);
}

#if CONFIG_DSTAR_TX_GMSK
#define FM_TX_IRQ (1u << 15)
#define GMSK_SYMBOLS (2u * HRC7000_AIR_SYMS + 29u)

static void fm_tx_half(uint8_t writable)
{
	// The modem reads the opposite half while software services the interrupt.
	const uint8_t *playing = &buf[C7_TX_RAM + 0x30u + (2u - writable) * HALF * 2u];
	uint8_t before[HALF * 2u];
	memcpy(before, playing, sizeof before);
	now += HALF * 125u;
	REG(C7_FM_ADDR_SW) = writable;
	REG(C7_SYS_INTERP_LIST) = FM_TX_IRQ;
	hrc7000_air_isr_sys(A);
	CHECK(memcmp(before, playing, sizeof before) == 0);
	REG(C7_SYS_INTERP_LIST) = 0;
	hrc7000_air_poll(A);
}

static int gmsk_sign(int symbol)
{
	if (symbol < 0 || symbol >= (int)GMSK_SYMBOLS) {
		return 0;
	}
	return symbol < 12 || symbol % 11 > 5 ? 1 : -1;
}

static double gmsk_expected(double t, double scale)
{
	double value = 0;
	for (int j = 0; j < (int)GMSK_SYMBOLS; j++) {
		value += gmsk_sign(j) * (erf((t - j) * scale) - erf((t - j - 1) * scale));
	}
	return value;
}

static void check_gmsk_samples(unsigned half, unsigned start)
{
	const uint8_t *ram = &buf[C7_TX_RAM + 0x30u + (half - 1u) * HALF * 2u];
	const double scale = 6.283185307179586 * (prof.shape_param / 100.0) / sqrt(2.0 * log(2.0));
	const unsigned eq[] = { 819, 2458, 9667, 2458, 819 };
	for (unsigned i = 0; i < HALF; i++) {
		const double t = (start + i) * 3.0 / 5.0 - 2.0;
		double expected = 0;
		if (prof.shape_param == 45u) {
			for (unsigned k = 0; k < sizeof eq / sizeof *eq; k++) {
				expected += eq[k] * gmsk_expected(t - k * 3.0 / 5.0, scale) / 16384.0;
			}
		} else {
			expected = gmsk_expected(t, scale);
		}
		int16_t sample = (int16_t)((uint16_t)ram[i * 2u] << 8 | ram[i * 2u + 1u]);
		CHECK(fabs(sample - expected * 8192.0) <= 3.0);
	}
}

static void test_gmsk_tx(uint8_t bt)
{
	setup();
	prof.levels = 2;
	prof.shape = AIR_SHAPE_GAUSS;
	prof.shape_param = bt;
	prof.dev_outer_hz = 1200;
	CHECK(hrc7000_air_tx_fit(&prof) == (AIR_FIT_TX | AIR_FIT_DEV_APPROX | AIR_FIT_UNTESTED));
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	hrc7000_audio_bits(&dev, C7_AUDIO_PCM_MIC | C7_AUDIO_RING_PLAY, 1u);
	REG(C7_FM_MOD) = 0x20Eu;
	for (unsigned pos = 0; pos < GMSK_SYMBOLS;) {
		air_tx_chunk_t c = {0};
		while (c.nsyms < HRC7000_AIR_SYMS && pos < GMSK_SYMBOLS) {
			unsigned i = c.nsyms++;
			unsigned dibit = gmsk_sign(pos++) > 0 ? 1u : 3u;
			c.syms[i / 4u] |= dibit << (6u - 2u * (i % 4u));
		}
		c.flags = pos == GMSK_SYMBOLS ? AIR_TX_LAST : 0;
		CHECK(hrc7000_air_tx_queue(A, &c));
	}
	CHECK(hrc7000_air_tx_begin(A));
	CHECK(rf_state && REG(C7_FM_PTT) == 1 && REG(C7_SYS_INTERP_MASK) == FM_TX_IRQ);
	CHECK(REG(C7_WORK_MODE) == C7_WORK_MODE_FM && REG(C7_FM_BANDWIDTH) == 0 && REG(C7_FM_MOD) == 0x200u);
	CHECK((REG(C7_AUDIO_CONTROL) & (C7_AUDIO_PCM_MIC | C7_AUDIO_RING_PLAY | 1u)) == (C7_AUDIO_PCM_MIC | 1u));
	phy_rdy(); // an old DMR interrupt must not write symbol RAM or advance the PCM stream
	CHECK(A->st.tx_slots == 0 && A->txq_tail == 0);
	fm_tx_half(2);
	CHECK(rf_on == 1 && A->st.tx_slots == 0 && count_ev(AIR_EV_TX_STARTED) == 0);
	fm_tx_half(1);
	check_gmsk_samples(1, 0);
	CHECK(count_ev(AIR_EV_TX_STARTED) == 0);
	fm_tx_half(2);
	check_gmsk_samples(2, HALF);
	CHECK(count_ev(AIR_EV_TX_STARTED) == 1 && count_ev(AIR_EV_TX_DONE) == 0);
	fm_tx_half(1);
	check_gmsk_samples(1, 2u * HALF);
	fm_tx_half(2);
	CHECK(rf_state && count_ev(AIR_EV_TX_DONE) == 0);
	fm_tx_half(1);
	CHECK(!rf_state && rf_off == 1 && count_ev(AIR_EV_TX_DONE) == 1 && count_ev(AIR_EV_TX_UNDERRUN) == 0);
	CHECK(copy_set_up() && (REG(C7_AUDIO_CONTROL) & 1u) == 0 && REG(C7_FM_MOD) == 0x20Eu);
	CHECK(REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);

	air_tx_chunk_t c = { .nsyms = 5, .syms = { 0x55u, 0x40u } };
	CHECK(hrc7000_air_tx_queue(A, &c) && hrc7000_air_tx_begin(A));
	now += 50000u; // a dead PCM interrupt must unkey and restore receive
	hrc7000_air_poll(A);
	CHECK(!rf_state && A->st.stalls == 1 && count_ev(AIR_EV_TX_DONE) == 2 && copy_set_up());
	CHECK(hrc7000_air_tx_queue(A, &c) && hrc7000_air_tx_begin(A));
	hrc7000_air_tx_abort(A);
	hrc7000_air_poll(A);
	CHECK(!rf_state && count_ev(AIR_EV_TX_DONE) == 3 && copy_set_up());
	CHECK(hrc7000_air_tx_queue(A, &c) && hrc7000_air_tx_begin(A));
	hrc7000_air_close(A, true);
	CHECK(!rf_state && dmr_set_up() && REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);
}

static void test_gmsk_raw(bool rf_a)
{
	setup();
	dev.gmsk_rfb_raw = !rf_a;
	dev.gmsk_rfa_raw = rf_a;
	dev.fm_tx_limit[0] = 5;
	prof.levels = 2;
	prof.shape = AIR_SHAPE_GAUSS;
	prof.shape_param = 45;
	prof.dev_outer_hz = 1200;
	CHECK(hrc7000_air_open(A, &prof, AIR_FIT_RX | AIR_FIT_TX, on_event, NULL));
	air_tx_chunk_t chunk = { .nsyms = HRC7000_AIR_SYMS };
	memset(chunk.syms, 0x77, sizeof chunk.syms);
	CHECK(hrc7000_air_tx_queue(A, &chunk));
	CHECK(hrc7000_air_tx_queue(A, &chunk));
	CHECK(hrc7000_air_tx_begin(A));
	CHECK(dev.gmsk_raw_active && REG(C7_FM_BANDWIDTH) == 0x00u);
	CHECK(REG(C7_FM_DEV_COEF) == 0x50A25u);
	fm_tx_half(2);
	fm_tx_half(1);
	const uint8_t *ram = &buf[C7_TX_RAM + 0x30u];
	CHECK(REG(C7_RF_MOD_BIAS) == (rf_a ? hrc7000_air_mod_bias(&prof, DMR_MOD_BIAS) : DMR_MOD_BIAS));
	/* Raw bench PCM samples 600 and 601 after two silent 256-sample halves. */
	const unsigned index = 600u - 2u * HALF;
	CHECK((int16_t)((uint16_t)ram[2u * index] << 8 | ram[2u * index + 1u]) == (rf_a ? 1050 : 940));
	CHECK((int16_t)((uint16_t)ram[2u * index + 2u] << 8 | ram[2u * index + 3u]) == (rf_a ? -1776 : -1532));
	hrc7000_air_tx_abort(A);
	hrc7000_air_poll(A);
	CHECK(!rf_state && !dev.gmsk_raw_active && copy_set_up());
	CHECK(REG(C7_RF_MOD_BIAS) == DMR_MOD_BIAS);
}
#endif

static int wide_got, wide_gaps;
static bool wide_ok;
static void on_wide(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	wide_ok &= ctx == &wide_got && n == HALF;
	for (uint16_t i = 1; i < n; i++) {
		wide_ok &= s[i] == (int16_t)((s[0] + i) & 0x7FFF);
	}
	wide_got += n;
	wide_gaps += gap;
}

// The wide tap: the audio divider a quarter while it runs and through a copy restart, back after; halves by the task
static void test_wide(void)
{
	int16_t out[8];

	setup();
	REG(C7_AUDIO_DIV) = 0x2E001234u;
	wide_got = wide_gaps = 0;
	wide_ok = true;
	CHECK(hrc7000_air_wide_start(A, on_wide, &wide_got));
	CHECK(REG(C7_AUDIO_DIV) == 0x29801234u && copy_set_up() && lock_depth == 0);
	CHECK(!hrc7000_air_wide_start(A, on_wide, &wide_got) && !hrc7000_air_tap_start(A));
	CHECK(REG(C7_AUDIO_DIV) == 0x29801234u);
	for (int i = 0; i < 10; i++) {
		copy_half();
		hrc7000_air_poll(A);
	}
	CHECK(wide_got == 10 * HALF && wide_gaps == 1 && wide_ok);	// the first half follows nothing
	CHECK(A->st.modem_span_us == 80000u);				// 8 ms a half
	copy_half();
	CHECK(hrc7000_air_tap_read(A, out, 8) == 0);			// the task's, not the reader's
	hrc7000_air_suspend(A);
	hrc7000_air_resume(A);
	CHECK(REG(C7_AUDIO_DIV) == 0x29801234u);
	hrc7000_air_tap_stop(A);
	CHECK(REG(C7_AUDIO_DIV) == 0x2E001234u && dmr_set_up());

	setup();
	REG(C7_AUDIO_DIV) = 0x21001234u;	// a clock this doesn't know: refused, nothing touched
	CHECK(!hrc7000_air_wide_start(A, on_wide, NULL) && REG(C7_AUDIO_DIV) == 0x21001234u);
	REG(C7_AUDIO_DIV) = 0x2E001234u;
	CHECK(hrc7000_air_tap_start(A) && REG(C7_AUDIO_DIV) == 0x2E001234u);	// the plain tap leaves it
	hrc7000_air_tap_stop(A);
}
int main(void)
{
	test_pure();
	test_tap();
	test_tap_interrupt_jitter();
	test_tap_sample_gaps();
	test_tap_gap_boundary();
	test_tap_capture_restart();
	test_rx_session();
	test_tx();
	test_underrun_and_end();
	test_abort_watchdog_suspend();
	test_copy_watchdog();
	test_open_close_dmr();
	test_fuzz();
#if CONFIG_DSTAR_TX_GMSK
	test_wide();
	test_gmsk_tx(45);
	test_gmsk_tx(50);
	test_gmsk_raw(false);
	test_gmsk_raw(true);
#endif
	printf("hrc7000AirTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
