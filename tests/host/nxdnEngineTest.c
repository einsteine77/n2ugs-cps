// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The NXDN engine (core/nxdn/nxdn_engine.c) and the air interface session under it: two engines on two made-up
// providers whose transmit queues feed each other's receivers a chunk at a time. A call from one is heard by the
// other with its fields and its voice in order; an encoder that stalls is covered with silence and never underruns
// the air; late entry; the RAN and group squelch; encrypted calls seen, not played; an abort; 9600 bit/s; 4800 bit/s
// on a provider that sends each symbol twice, as the HR_C7000 does, keeping the same time in hand. Then a
// call through a modeled discriminator tap and the soft modem at 2400 symbols/s, with noise, to where it breaks.
// Voice frames are made-up 72-bit patterns.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nxdn/nxdn_engine.h"
#include "air/air_syms.h"
#include "air/air_softmodem.h"
#if CONFIG_AIR_AES
#include "dmr/ambe/ambeFec.h"
#endif

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng_state = 0xBADC0DE;
static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

// ── Two providers, each other's far end. A chunk is 30 ms of symbols at the session's rate ──
#define CHUNK_MAX	144
#define DEPTH		4
// As the HR_C7000 at 2400 symbols/s: AIR_FIT_RATE_DOUBLED, each symbol queued twice, 144 of them a chunk. The far end
// is given every other one, the symbols the mode sent
static bool doubled;
static bool dbl(const air_profile_t *pr) { return doubled && pr->sym_rate == 2400; }
typedef struct {
	air_event_cb_t cb;
	void *ctx;
	bool open, on, begun_ev;
	uint16_t chunk;
	air_tx_chunk_t q[DEPTH];
	uint8_t qn;
	uint32_t underruns, sent_syms, now_us;
	bool keyed;
	uint32_t keyed_violations;
	bool dbl;		// the session's rate is doubled (dbl)
	uint8_t min_qn;		// the fewest chunks waiting at a slot while a transmission runs, before its last chunk
} prov_t;
static prov_t prov[2];

static void ev(prov_t *p, uint8_t kind, const air_chunk_t *c)
{
	air_event_t e = { .kind = kind, .t_us = p->now_us, .chunk = c };

	if (p->cb)
		p->cb(&e, p->ctx);
}

static void deliver(prov_t *to, const uint8_t *syms, uint16_t n)
{
	int8_t soft[CHUNK_MAX];
	uint8_t half[CHUNK_MAX / 4];

	if (to->dbl) {
		memset(half, 0, sizeof(half));
		for (uint16_t i = 0; i < n / 2u; i++)
			air_sym_put(half, i, air_sym_get(syms, (uint16_t)(2u * i)));
		syms = half;
		n /= 2u;
	}
	air_chunk_t c = { .t_us = to->now_us, .nsyms = n, .sync_at = -1, .hard = syms, .soft = soft };

	for (uint16_t i = 0; i < n; i++)
		soft[i] = (int8_t)(32 * air_sym_level(air_sym_get(syms, i)));
	if (to->open && !to->on)
		ev(to, AIR_EV_RX, &c);
}

static void step(uint8_t i)
{
	prov_t *p = &prov[i], *far = &prov[i ^ 1];

	p->now_us += 30000;
	if (!p->on) {
		if (!far->on) {
			uint8_t noise[CHUNK_MAX / 4];

			for (uint8_t k = 0; k < sizeof(noise); k++)
				noise[k] = (uint8_t)rng();
			deliver(p, noise, p->chunk);
		}
		return;
	}
	if (!p->keyed)
		p->keyed_violations++;
	if (!p->begun_ev) {
		p->begun_ev = true;
		ev(p, AIR_EV_TX_STARTED, NULL);
	}
	bool last = p->qn && (p->q[p->qn - 1].flags & AIR_TX_LAST);

	if (!last && p->qn < p->min_qn)
		p->min_qn = p->qn;
	if (!p->qn) {
		uint8_t idle[CHUNK_MAX / 4];

		memset(idle, 0x5F, sizeof(idle));
		p->underruns++;
		deliver(far, idle, p->chunk);
		ev(p, AIR_EV_TX_UNDERRUN, NULL);
		return;
	}
	air_tx_chunk_t c = p->q[0];

	memmove(p->q, p->q + 1, (size_t)(--p->qn) * sizeof(c));
	p->sent_syms += c.nsyms;
	deliver(far, c.syms, c.nsyms);
	if (c.flags & AIR_TX_LAST) {
		p->on = false;
		ev(p, AIR_EV_TX_DONE, NULL);
	} else {
		ev(p, AIR_EV_TX_SPACE, NULL);
	}
}

// The board's answer: both NXDN rates (2400 and 4800 symbols/s), nothing else
static uint32_t p_fit(const air_profile_t *pr)
{
	if ((pr->sym_rate != 2400 && pr->sym_rate != 4800) ||
	    (pr->nsyncs != 2 && !(pr->nsyncs == 1 && pr->sync[0].nsyms == 12)))
		return 0;
	return AIR_FIT_RX | AIR_FIT_TX | AIR_FIT_SOFT | (dbl(pr) ? AIR_FIT_RATE_DOUBLED : 0);
}
static bool p_open(uint8_t i, const air_profile_t *pr, air_event_cb_t cb, void *ctx)
{
	memset(&prov[i], 0, sizeof(prov[i]));
	prov[i].cb = cb;
	prov[i].ctx = ctx;
	prov[i].open = true;
	prov[i].dbl = dbl(pr);
	prov[i].chunk = (uint16_t)(pr->sym_rate * 3 / 100 * (prov[i].dbl ? 2 : 1));
	prov[i].min_qn = DEPTH;
	return true;
}
static void p_close(uint8_t i) { prov[i].open = prov[i].on = false; prov[i].cb = NULL; }
static bool p_begin(uint8_t i) { if (!prov[i].qn) return false; prov[i].on = true; prov[i].begun_ev = false; return true; }
static bool p_queue(uint8_t i, const air_tx_chunk_t *c)
{
	if (prov[i].qn == DEPTH)
		return false;
	prov[i].q[prov[i].qn++] = *c;
	return true;
}
static void p_end(uint8_t i) { if (prov[i].qn) prov[i].q[prov[i].qn - 1].flags |= AIR_TX_LAST; }
static void p_abort(uint8_t i) { prov[i].qn = 0; prov[i].on = false; ev(&prov[i], AIR_EV_TX_DONE, NULL); }

#define PROVIDER(i) \
	static bool open##i(const air_profile_t *pr, air_event_cb_t cb, void *ctx) { return p_open(i, pr, cb, ctx); } \
	static void close##i(void) { p_close(i); } \
	static void restart##i(void) { } \
	static bool begin##i(void) { return p_begin(i); } \
	static bool queue##i(const air_tx_chunk_t *c) { return p_queue(i, c); } \
	static uint8_t space##i(void) { return (uint8_t)(DEPTH - prov[i].qn); } \
	static void end##i(void) { p_end(i); } \
	static void abort##i(void) { p_abort(i); } \
	static uint32_t now##i(void) { return prov[i].now_us; } \
	static hal_air_t air##i = { p_fit, open##i, close##i, restart##i, begin##i, queue##i, space##i, end##i, abort##i, \
				    now##i, NULL, NULL, NULL, NULL, 72, DEPTH, 60, 100 };
PROVIDER(0)
PROVIDER(1)

// ── The two radios ──
// The EHR silence pattern with its FEC (NXDN TS 1-A 7.2.1.2): a valid frame, as the AES cipher needs (below)
static const uint8_t silence[NXDN_EHR_BYTES] = { 0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B };
#define VMAX	240
typedef struct {
	nxdn_engine_t e;
	uint8_t starts, updates, ends;
	nxdn_call_t call;
	uint8_t voice[VMAX][NXDN_EHR_BYTES];
	uint16_t nvoice;
	uint8_t enc[VMAX][NXDN_EHR_BYTES];
	uint16_t enc_made, enc_taken;
} radio_t;
static radio_t r[2];

static void h_start(const nxdn_call_t *c, void *ctx) { radio_t *x = ctx; x->starts++; x->call = *c; }
static void h_update(const nxdn_call_t *c, void *ctx) { radio_t *x = ctx; x->updates++; x->call = *c; }
static void h_end(void *ctx) { radio_t *x = ctx; x->ends++; }
static void h_voice(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	radio_t *x = ctx;

	if (x->nvoice < VMAX)
		memcpy(x->voice[x->nvoice++], ehr, NXDN_EHR_BYTES);
}
static bool h_tx_voice(uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	radio_t *x = ctx;

	if (x->enc_taken == x->enc_made)
		return false;
	memcpy(ehr, x->enc[x->enc_taken++], NXDN_EHR_BYTES);
	return true;
}
static const nxdn_engine_hooks_t hooks = { .rx_start = h_start, .rx_update = h_update, .rx_voice = h_voice, .rx_end = h_end,
					   .tx_voice = h_tx_voice };

static void encode(radio_t *x, uint8_t n)
{
	while (n-- && x->enc_made < VMAX) {
#if CONFIG_AIR_AES
		// Frames whose FEC is whole, as a vocoder makes them: the cipher corrects the FEC before it decrypts, so
		// random bytes would come back as the nearest code word
		uint8_t bits[AMBE_PARAM_BITS];

		for (uint8_t k = 0; k < AMBE_PARAM_BITS; k++)
			bits[k] = (uint8_t)(rng() & 1u);
		ambeFecEncode(bits, x->enc[x->enc_made]);
#else
		for (uint8_t k = 0; k < NXDN_EHR_BYTES; k++)
			x->enc[x->enc_made][k] = (uint8_t)rng();
#endif
		x->enc_made++;
	}
}

static void begin(uint8_t i, const nxdn_engine_cfg_t *cfg, const nxdn_engine_hooks_t *h)
{
	hal_air_t *air = i ? &air1 : &air0;

	memset(&r[i], 0, sizeof(r[i]));
	const air_profile_t *pr = &nxdn_engine_mode(cfg->rate9600)->profile;

	air->tx_chunk_syms = (uint16_t)(pr->sym_rate * 3 / 100 * (dbl(pr) ? 2 : 1));
	CHECK(nxdn_engine_begin(&r[i].e, air, cfg, h, &r[i]), "radio %u begins", i);
}

static void steps(uint16_t n)
{
	while (n--) {
		step(0);
		step(1);
	}
}

// Radio 0 transmits: `n` chunk periods with the key down (the encoder makes 3 frames per 2 periods, none during
// stall_from..stall_to), then lets go and runs until the air is quiet. Returns the periods it took
static uint16_t over(uint16_t n_key, uint16_t stall_from, uint16_t stall_to)
{
	uint16_t n = 0;

	CHECK(nxdn_engine_tx_prepare(&r[0].e), "the preamble and header are queued");
	CHECK(nxdn_engine_tx_state(&r[0].e) == AIR_TX_PRIMING && !prov[0].on, "primed, not sending");
	prov[0].keyed = true;
	CHECK(nxdn_engine_tx_go(&r[0].e), "go");
	for (; n < 600; n++) {
		if (n == n_key)
			nxdn_engine_tx_stop(&r[0].e);
		if (n < n_key && !(n >= stall_from && n < stall_to))
			encode(&r[0], (uint8_t)(1 + (n & 1)));
		steps(1);
		if (nxdn_engine_tx_state(&r[0].e) == AIR_TX_DONE) {
			prov[0].keyed = false;
			nxdn_engine_tx_clear(&r[0].e);
			break;
		}
	}
	steps(20);
	return n;
}

// The frames heard against the frames made: the made ones in order (silence between them is filler), from the
// first heard. Returns the number out of order or wrong
static uint16_t check_order_from(const radio_t *rx, const radio_t *tx, uint16_t i, uint16_t *first)
{
	uint16_t bad = 0, k = 0;

	while (i < rx->nvoice && !memcmp(rx->voice[i], silence, NXDN_EHR_BYTES))
		i++;
	while (k < tx->enc_made && i < rx->nvoice && memcmp(rx->voice[i], tx->enc[k], NXDN_EHR_BYTES))
		k++;	// a late entry: the first ones are missing
	*first = k;
	for (; i < rx->nvoice; i++) {
		if (!memcmp(rx->voice[i], silence, NXDN_EHR_BYTES))
			continue;
		if (k >= tx->enc_made || memcmp(rx->voice[i], tx->enc[k++], NXDN_EHR_BYTES))
			bad++;
	}
	return bad;
}

static uint16_t check_order(const radio_t *rx, const radio_t *tx, uint16_t *first)
{
	return check_order_from(rx, tx, 0, first);
}

#if CONFIG_AIR_AES
// The first frame heard that is one the sender made (a fast late entry plays what it hears before it can decrypt)
static uint16_t first_match(const radio_t *rx, const radio_t *tx)
{
	for (uint16_t i = 0; i < rx->nvoice; i++)
		for (uint16_t k = 0; k < tx->enc_made; k++)
			if (!memcmp(rx->voice[i], tx->enc[k], NXDN_EHR_BYTES))
				return i;
	return rx->nvoice;
}
#endif

static nxdn_engine_cfg_t base_cfg(bool rate9600)
{
	nxdn_engine_cfg_t cfg = { .rate9600 = rate9600, .rx_ran = 5, .tx_ran = 5, .unit_id = 1001,
				  .tx_call_type = NXDN_CALL_GROUP, .tx_dst = 77, .silence = silence };

	return cfg;
}

static void testCall(bool rate9600)
{
	nxdn_engine_cfg_t cfg = base_cfg(rate9600);
	nxdn_engine_view_t v;
	uint16_t n, first, bad;
	const char *name = rate9600 ? "9600" : doubled ? "4800 doubled" : "4800";

	CHECK(nxdn_engine_fit(&air0, rate9600) ==
	      (AIR_FIT_RX | AIR_FIT_TX | AIR_FIT_SOFT | (doubled && !rate9600 ? AIR_FIT_RATE_DOUBLED : 0)) &&
	      nxdn_engine_fit(NULL, false) == 0, "fit");
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	begin(1, &cfg, &hooks);
	steps(10);
	CHECK(r[0].starts == 0 && r[1].starts == 0, "%s: noise starts no call", name);

	n = over(100, 0, 0);	// 3 s
	// The end: the frame in hand finished (80 ms, or 40 at 9600) and a release frame, plus the queue's lead. Filler:
	// a frame waits for its four voice frames only while the queue holds more than its lead, so the first ones and
	// the last (a frame finished after the key) may be silence
	CHECK(n > 100 && n < 112, "%s: the over ended %u periods after 100", name, n);
	CHECK(prov[0].underruns == 0 && prov[0].keyed_violations == 0 && r[0].e.session.stats.tx_underruns == 0,
	      "%s: underruns %u, keyed outside permission %u", name, prov[0].underruns, prov[0].keyed_violations);
	nxdn_engine_view(&r[0].e, &v);
	CHECK(v.tx == AIR_TX_IDLE && v.tx_calls == 1 && v.tx_filler <= 8, "%s: sender's view: tx %u calls %u filler %u", name, v.tx,
	      v.tx_calls, v.tx_filler);
	CHECK(r[1].starts == 1 && r[1].ends == 1 && !r[1].call.late && r[1].call.vcall.src == 1001 && r[1].call.vcall.dst == 77 &&
	      r[1].call.ran == 5, "%s: heard: starts %u ends %u src %u", name, r[1].starts, r[1].ends, r[1].call.vcall.src);
	CHECK((r[1].call.vcall.voice_opt & 7) == (rate9600 ? NXDN_VOICE_9600_EHR : NXDN_VOICE_4800_EHR), "%s: voice option", name);
	bad = check_order(&r[1], &r[0], &first);
	CHECK(bad == 0 && first == 0 && r[0].enc_taken == r[0].enc_made && r[1].nvoice % 4 == 0 && r[1].nvoice >= r[0].enc_made &&
	      r[1].nvoice < r[0].enc_made + 4 + v.tx_filler, "%s: frames made %u heard %u, %u wrong", name, r[0].enc_made,
	      r[1].nvoice, bad);
	nxdn_engine_view(&r[1].e, &v);
	CHECK(!v.rx_active && v.rx_calls == 1 && v.rx.vcall.src == 1001, "%s: receiver's view after the call", name);
	CHECK(r[0].starts == 0, "%s: the sender did not hear itself", name);
	printf("  %s bit/s: %u voice frames sent, %u heard, over ended %u periods after the key\n", name, r[0].enc_made, r[1].nvoice,
	       n - 100);

	// The encoder stalls for 300 ms mid-over: silence fills in, the air never runs dry
	r[1].starts = r[1].ends = 0;
	r[1].nvoice = 0;
	r[0].enc_made = r[0].enc_taken = 0;
	prov[0].min_qn = DEPTH;
	over(60, 20, 30);
	nxdn_engine_view(&r[0].e, &v);
	printf("  %s stall: filler %u, fewest chunks waiting %u\n", name, v.tx_filler, prov[0].min_qn);
	// A doubled rate keeps the same time in hand as the mode's own rate: the session counts the mode's symbols, not
	// the provider's twice as many (before, 4800 bit/s on the HR_C7000 kept one chunk less and sent silence later)
	static uint16_t plain_filler;
	static uint8_t plain_min;
	if (!rate9600 && !doubled) {
		plain_filler = (uint16_t)v.tx_filler;
		plain_min = prov[0].min_qn;
	} else if (doubled) {
		CHECK(v.tx_filler == plain_filler && prov[0].min_qn == plain_min,
		      "%s: stall as at the plain rate: filler %u (%u), fewest chunks waiting %u (%u)", name, v.tx_filler,
		      plain_filler, prov[0].min_qn, plain_min);
	}
	CHECK(prov[0].underruns == 0 && v.tx_filler >= 10 && v.tx_filler <= 30, "%s: stall: underruns %u filler %u", name,
	      prov[0].underruns, v.tx_filler);
	CHECK(r[1].starts == 1 && r[1].ends == 1 && check_order(&r[1], &r[0], &first) == 0, "%s: stall: starts %u ends %u", name,
	      r[1].starts, r[1].ends);

	// Late entry: radio 1 opens its session 1 s into the over. Its voice starts at a superframe's end, in order (the
	// queue's lead of about 90 ms puts the frame on air at 990 ms a few frames back)
	nxdn_engine_end(&r[1].e);
	r[0].enc_made = r[0].enc_taken = 0;
	CHECK(nxdn_engine_tx_prepare(&r[0].e), "prime");
	prov[0].keyed = true;
	CHECK(nxdn_engine_tx_go(&r[0].e), "go");
	for (n = 0; n < 300; n++) {
		if (n == 33)
			begin(1, &cfg, &hooks);
		if (n == 100)
			nxdn_engine_tx_stop(&r[0].e);
		if (n < 100)
			encode(&r[0], (uint8_t)(1 + (n & 1)));
		steps(1);
		if (nxdn_engine_tx_state(&r[0].e) == AIR_TX_DONE) {
			prov[0].keyed = false;
			nxdn_engine_tx_clear(&r[0].e);
			break;
		}
	}
	steps(20);
	bad = check_order(&r[1], &r[0], &first);
	printf("  %s late entry at 990 ms: first frame heard %u of %u (%u ms of voice), %u wrong\n", name, first, r[0].enc_made,
	       first * 20, bad);
	CHECK(r[1].starts == 1 && r[1].call.late && r[1].ends == 1 && bad == 0 && first >= 40 && first <= 49 + 40,
	      "%s: late entry: starts %u late %u first %u", name, r[1].starts, r[1].call.late, first);
	// W2WFP (w2wfp.md 22): every call of the RAN is played here (no group squelch), so the voice starts with the
	// first clean superframe frame, not after a whole superframe's VCALL: at most a superframe past the entry (49)
	CHECK(first <= 49 + 4, "%s: fast late entry: first %u", name, first);
	nxdn_engine_end(&r[0].e);
	nxdn_engine_end(&r[1].e);
}

// An encrypted call (as a radio with a key sends it: VCALL with the cipher, VCALL_IV in place of the VCALL in the
// header's second FACCH1) delivered to radio 1 as symbols
static void send_encrypted(void)
{
	nxdn_vcall_t v = { NXDN_MSG_VCALL, 0, NXDN_CALL_GROUP, NXDN_VOICE_4800_EHR, 1001, 77, NXDN_CIPHER_AES, 9 };
	static uint8_t syms[NXDN_PREAMBLE_SYMS / 4 + 12 * NXDN_FRAME_BYTES + CHUNK_MAX / 4];
	uint16_t at = 0;
	nxdn_call_tx_t t;
	bool ended = false;

	memset(syms, 0x5F, sizeof syms);
	nxdn_call_tx_begin(&t, &v, 5, NXDN_DIR_INBOUND, false);
	while (!nxdn_call_tx_done(&t)) {
		uint16_t first, n = nxdn_call_tx_ready(&t, &first);

		if (!n) {
			uint8_t ehr[NXDN_EHR_BYTES];

			if (at > 8 * NXDN_FRAME_SYMS && !ended) {
				ended = true;
				nxdn_call_tx_end(&t, silence);
				continue;
			}
			for (uint8_t k = 0; k < NXDN_EHR_BYTES; k++)
				ehr[k] = (uint8_t)rng();
			nxdn_call_tx_voice(&t, ehr);
			continue;
		}
		air_syms_copy(syms, at, nxdn_call_tx_syms(&t), first, n);
		// The header's second FACCH1 carries the VCALL_IV (TS 1-B 4.1.5)
		if (t.state == 1 && first == 0) {
			uint8_t iv[NXDN_FACCH1_BYTES] = { NXDN_MSG_VCALL_IV, 1, 2, 3, 4, 5, 6, 7, 8 };
			uint8_t frame[NXDN_FRAME_BYTES];

			memcpy(frame, nxdn_call_tx_syms(&t), sizeof frame);
			nxdn_facch1_put(frame, 1, iv);
			air_syms_copy(syms, at, frame, 0, NXDN_FRAME_SYMS);
		}
		at = (uint16_t)(at + n);
		nxdn_call_tx_sent(&t, n);
	}
	for (uint16_t k = 0; k + 72 <= at + 144; k = (uint16_t)(k + 72)) {
		uint8_t c[18];

		air_syms_copy(c, 0, syms, k, 72);
		prov[1].now_us += 30000;
		deliver(&prov[1], c, 72);
	}
	steps(20);
}

static void testSquelch(void)
{
	nxdn_engine_cfg_t cfg = base_cfg(false);
	nxdn_engine_view_t v;

	// A group squelch on another group: the call is seen, not played
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	cfg.rx_gid = 78;
	begin(1, &cfg, &hooks);
	CHECK(nxdn_engine_tx_prepare(&r[0].e), "prime");
	prov[0].keyed = true;
	CHECK(nxdn_engine_tx_go(&r[0].e), "go");
	for (uint8_t k = 0; k < 20; k++) {
		encode(&r[0], (uint8_t)(1 + (k & 1)));
		steps(1);
	}
	nxdn_engine_view(&r[1].e, &v);
	CHECK(v.rx_active && !v.rx_played && v.rx.vcall.dst == 77 && r[1].starts == 0 && r[1].nvoice == 0,
	      "another group: active %d played %d heard %u", v.rx_active, v.rx_played, r[1].nvoice);
	// The operator switches to that group mid-call: the next voice opens the squelch
	cfg.rx_gid = 77;
	nxdn_engine_set(&r[1].e, &cfg);
	for (uint8_t k = 0; k < 20; k++) {
		encode(&r[0], (uint8_t)(1 + (k & 1)));
		steps(1);
	}
	CHECK(r[1].starts == 1 && r[1].nvoice >= 8, "our group now: starts %u heard %u", r[1].starts, r[1].nvoice);
	// Abort: off the air at once, the far end sees the signal go
	nxdn_engine_tx_abort(&r[0].e);
	CHECK(nxdn_engine_tx_state(&r[0].e) == AIR_TX_DONE && !prov[0].on, "aborted");
	prov[0].keyed = false;
	nxdn_engine_tx_clear(&r[0].e);
	steps(30);
	nxdn_engine_view(&r[1].e, &v);
	CHECK(r[1].ends == 1 && !v.rx_active, "the far end's call ended after the abort: %u", r[1].ends);

	// An individual call to us passes the group squelch; one to another unit does not; a call to all does
	r[1].starts = r[1].ends = 0;
	cfg.unit_id = 1001;
	cfg.rx_gid = 0;
	cfg.tx_call_type = NXDN_CALL_INDIVIDUAL;
	cfg.tx_dst = 2002;
	nxdn_engine_set(&r[0].e, &cfg);
	r[1].e.cfg.rx_gid = 77;
	CHECK(over(20, 0, 0) > 20 && r[1].starts == 1 && r[1].call.vcall.call_type == NXDN_CALL_INDIVIDUAL &&
	      r[1].call.vcall.dst == 2002 && r[1].call.vcall.src == 1001, "individual call to us: starts %u", r[1].starts);
	r[1].starts = 0;
	cfg.tx_dst = 3003;
	nxdn_engine_set(&r[0].e, &cfg);
	over(20, 0, 0);
	CHECK(r[1].starts == 0, "individual call to another unit: starts %u", r[1].starts);
	cfg.tx_call_type = NXDN_CALL_GROUP;
	cfg.tx_dst = NXDN_ID_ALL;
	nxdn_engine_set(&r[0].e, &cfg);
	over(20, 0, 0);
	CHECK(r[1].starts == 1 && r[1].call.vcall.dst == NXDN_ID_ALL, "all call: starts %u", r[1].starts);
	r[1].starts = 0;
	// Another RAN: not even seen; RAN 0 on the receiver takes it
	cfg.tx_ran = 6;
	nxdn_engine_set(&r[0].e, &cfg);
	over(20, 0, 0);
	nxdn_engine_view(&r[1].e, &v);
	CHECK(r[1].starts == 0 && v.rx_calls == 4 && r[1].e.rx.rx.ran_rejects > 0, "another RAN: calls seen %u", v.rx_calls);
	r[1].e.cfg.rx_ran = NXDN_RAN_ANY;
	nxdn_engine_set(&r[1].e, &r[1].e.cfg);
	over(20, 0, 0);
	CHECK(r[1].starts == 1, "RAN 0 hears RAN 6: starts %u", r[1].starts);
	// Encrypted: seen, with its cipher, never played
	r[1].starts = 0;
	r[1].nvoice = 0;
	nxdn_engine_view(&r[1].e, &v);
	send_encrypted();
	{
		nxdn_engine_view_t w;

		nxdn_engine_view(&r[1].e, &w);
		CHECK(w.rx_calls == v.rx_calls + 1 && w.rx.vcall.cipher == NXDN_CIPHER_AES && w.rx.iv && r[1].starts == 0 &&
		      r[1].nvoice == 0 && r[1].e.rx.stats.voice_held >= 28, "encrypted: calls %u cipher %u iv %u voice %u held %u",
		      w.rx_calls, w.rx.vcall.cipher, w.rx.iv, r[1].nvoice, r[1].e.rx.stats.voice_held);
	}
	// A closed engine refuses
	nxdn_engine_end(&r[0].e);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e), "closed: no transmit");
	nxdn_engine_end(&r[1].e);
}

// A TX destination of 0 is no destination: it goes out as all-call (issues #21, #23; legacy 333739d)
static void testAllCall(void)
{
	nxdn_engine_cfg_t cfg = base_cfg(false);

	// No talkgroup (tx_dst 0, group call): the far end hears all-call, not destination 0
	cfg.tx_dst = 0;
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	begin(1, &cfg, &hooks);
	over(20, 0, 0);
	CHECK(r[1].starts == 1 && r[1].call.vcall.dst == NXDN_ID_ALL && r[1].call.vcall.call_type == NXDN_CALL_GROUP,
	      "no talkgroup: starts %u dst %u type %u", r[1].starts, r[1].call.vcall.dst, r[1].call.vcall.call_type);
	nxdn_engine_end(&r[0].e);
	nxdn_engine_end(&r[1].e);

	// An individual call to unit 0 is the same non-call: group all-call, not an individual call to 0
	cfg.tx_call_type = NXDN_CALL_INDIVIDUAL;
	cfg.tx_dst = 0;
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	begin(1, &cfg, &hooks);
	over(20, 0, 0);
	CHECK(r[1].starts == 1 && r[1].call.vcall.dst == NXDN_ID_ALL && r[1].call.vcall.call_type == NXDN_CALL_GROUP,
	      "individual to unit 0: starts %u dst %u type %u", r[1].starts, r[1].call.vcall.dst,
	      r[1].call.vcall.call_type);
	nxdn_engine_end(&r[0].e);
	nxdn_engine_end(&r[1].e);

	// The set() path, mid-session: a group call whose destination is cleared to 0 goes out as all-call
	cfg = base_cfg(false);
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	begin(1, &cfg, &hooks);
	cfg.tx_dst = 0;
	nxdn_engine_set(&r[0].e, &cfg);
	over(20, 0, 0);
	CHECK(r[1].starts == 1 && r[1].call.vcall.dst == NXDN_ID_ALL && r[1].call.vcall.call_type == NXDN_CALL_GROUP,
	      "set to 0: starts %u dst %u type %u", r[1].starts, r[1].call.vcall.dst, r[1].call.vcall.call_type);
	nxdn_engine_end(&r[0].e);
	nxdn_engine_end(&r[1].e);

	// A real group still goes out as that group, not all-call
	cfg = base_cfg(false);
	begin(0, &cfg, &hooks);
	cfg.unit_id = 2002;
	begin(1, &cfg, &hooks);
	over(20, 0, 0);
	CHECK(r[1].starts == 1 && r[1].call.vcall.dst == 77 && r[1].call.vcall.call_type == NXDN_CALL_GROUP,
	      "group 77: starts %u dst %u", r[1].starts, r[1].call.vcall.dst);
	nxdn_engine_end(&r[0].e);
	nxdn_engine_end(&r[1].e);
}

// ── A call through a modeled discriminator tap and the soft modem (as airSoftmodemTest's channel model) ──
#define FS		240000
#define SPAN		8
#define LEAD		2000
#define LPF_HALF	120
#define SYMS_MAX	6000
#define TRIALS		8
#define WAVE_MAX	(SYMS_MAX * 100 + 2 * LEAD)
static double wave[WAVE_MAX];
static uint32_t wave_n;
static int16_t tap[WAVE_MAX / 10];
static uint32_t tap_n;
static uint8_t air[SYMS_MAX];
static uint32_t air_n;

static double gauss(void)
{
	double u = (rng() % 1000000 + 1) / 1000001.0, w = (rng() % 1000000) / 1000000.0;

	return sqrt(-2 * log(u)) * cos(2 * M_PI * w);
}

// The transmit pulse: root raised cosine (3.4's H(f); its sinc shaper P(f) is left out), DC gain 1
static void modulate(const air_profile_t *p)
{
	static double h[2 * SPAN * 100 + 1];
	int osr = FS / p->sym_rate, n = 2 * SPAN * osr + 1;
	double a = p->shape_param / 100.0, sum = 0;

	for (int i = 0; i < n; i++) {
		double x = (double)(i - SPAN * osr) / osr, v;

		if (fabs(x) < 1e-9)
			v = 1 - a + 4 * a / M_PI;
		else if (fabs(fabs(4 * a * x) - 1) < 1e-6)
			v = a / sqrt(2) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a)));
		else
			v = (sin(M_PI * x * (1 - a)) + 4 * a * x * cos(M_PI * x * (1 + a))) / (M_PI * x * (1 - (4 * a * x) * (4 * a * x)));
		h[i] = v;
		sum += v;
	}
	for (int i = 0; i < n; i++)
		h[i] *= osr / sum;
	wave_n = LEAD + air_n * (uint32_t)osr + LEAD;
	memset(wave, 0, wave_n * sizeof(double));
	for (uint32_t k = 0; k < air_n; k++) {
		long at = LEAD + (long)k * osr - SPAN * osr;
		double lv = air_sym_level(air[k]) * (p->dev_outer_hz / 3.0);

		for (int i = 0; i < n; i++)
			if (at + i >= 0 && at + i < (long)wave_n)
				wave[at + i] += lv * h[i];
	}
}

// wave[] through the tap: a low-pass at hi_hz, sampled at rate, counts_per_khz, an offset, noise of sigma counts
static void sample_tap(uint32_t rate, double hi_hz, double counts_per_khz, double off, double sigma)
{
	static double lpf[2 * LPF_HALF + 1];
	uint32_t dec = FS / rate;
	double sum = 0;

	for (int i = -LPF_HALF; i <= LPF_HALF; i++) {
		double x = 2 * M_PI * hi_hz / FS * i, w = 0.54 + 0.46 * cos(M_PI * i / LPF_HALF);

		lpf[i + LPF_HALF] = (i ? sin(x) / x : 1) * w;
		sum += lpf[i + LPF_HALF];
	}
	tap_n = 0;
	for (uint32_t j = 7 + LPF_HALF; j + LPF_HALF < wave_n; j += dec) {
		double v = 0;

		for (int i = -LPF_HALF; i <= LPF_HALF; i++)
			v += wave[j + (uint32_t)i] * lpf[i + LPF_HALF];
		v = v / sum / 1000 * counts_per_khz + off + sigma * gauss();
		tap[tap_n++] = (int16_t)lround(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

static struct {
	uint32_t starts, ends, voice, voice_bits_bad;
	bool late;
} sm;
static uint8_t sm_sent[64][NXDN_EHR_BYTES];

static void sm_start(const nxdn_call_t *c, void *ctx) { (void)ctx; sm.starts++; sm.late = c->late; }
static void sm_update(const nxdn_call_t *c, void *ctx) { (void)c; (void)ctx; }
static void sm_end(void *ctx) { (void)ctx; sm.ends++; }
static void sm_voice(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	(void)ctx;
	// Which frame: the voice of a call joined late starts further on; compare with the best matching sent frame
	uint32_t best = 72;

	for (uint8_t k = 0; k < 64; k++) {
		uint32_t d = 0;

		for (uint8_t b = 0; b < NXDN_EHR_BYTES; b++)
			d += (uint32_t)__builtin_popcount(ehr[b] ^ sm_sent[k][b]);
		if (d < best)
			best = d;
	}
	sm.voice++;
	sm.voice_bits_bad += best;
}
static const nxdn_call_sink_t sm_sink = { sm_start, sm_update, sm_voice, sm_end };

static void out_chunk(const air_chunk_t *c, void *ctx)
{
	air_framer_rx(ctx, c);
}

static void testSoftModem(void)
{
	static const double sigmas[] = { 0, 100, 200, 300, 400, 500, 600, 700, 800 };
	static uint8_t fbuf[NXDN_FRAME_BYTES];
	static int8_t fsoft[NXDN_FRAME_SYMS];
	static nxdn_call_rx_t c;
	const air_profile_t *p = &nxdn_air_mode.profile;
	nxdn_vcall_t v = { NXDN_MSG_VCALL, 0, NXDN_CALL_GROUP, NXDN_VOICE_4800_EHR, 1001, 77, NXDN_CIPHER_NONE, 0 };
	nxdn_call_tx_t t;
	uint16_t nv = 0;
	bool ended = false;
	int last_whole = -1, last_found = -1;

	// The call: 1 s of noise symbols ahead (the tap carries noise there, below), preamble, 13 frames, release
	air_n = 0;
	for (uint8_t i = 0; i < 64; i++)
		for (uint8_t b = 0; b < NXDN_EHR_BYTES; b++)
			sm_sent[i][b] = (uint8_t)rng();
	for (uint16_t i = 0; i < 100; i++)
		air[air_n++] = (uint8_t)((i & 2) ? 3 : 1);
	nxdn_call_tx_begin(&t, &v, 5, NXDN_DIR_INBOUND, false);
	while (!nxdn_call_tx_done(&t)) {
		uint16_t first, n = nxdn_call_tx_ready(&t, &first);

		if (nv == 48 && !ended) {
			ended = true;
			nxdn_call_tx_end(&t, sm_sent[63]);
			continue;
		}
		if (!n) {
			nxdn_call_tx_voice(&t, sm_sent[nv++]);
			continue;
		}
		for (uint16_t i = 0; i < n; i++)
			air[air_n++] = air_sym_get(nxdn_call_tx_syms(&t), (uint16_t)(first + i));
		nxdn_call_tx_sent(&t, n);
	}
	for (uint16_t i = 0; i < 100; i++)
		air[air_n++] = (uint8_t)((i & 2) ? 3 : 1);
	modulate(p);
	printf("  soft modem, 2400 symbols/s, 8 kHz tap, 1050 Hz outer deviation = 2100 counts:\n");
	// sigma in counts at 2000 counts/kHz: a symbol level step is 700 Hz = 1400 counts. Eight calls at each level
	for (uint8_t si = 0; si < sizeof(sigmas) / sizeof(sigmas[0]); si++) {
		uint32_t whole = 0, found = 0, late = 0, voice = 0, bad = 0, lich = 0, sacch = 0, facch = 0, fec = 0;

		for (uint8_t trial = 0; trial < TRIALS; trial++) {
			static int16_t all[WAVE_MAX / 30 + 20000];
			air_softmodem_t m;
			air_framer_t fr;
			uint32_t n = 0;

			sample_tap(8000, 1800, 2000, 300, sigmas[si]);
			for (uint32_t j = 0; j < 8000; j++)	// 1 s without carrier: discriminator noise
				all[n++] = (int16_t)lround(300 + 5000 * gauss());
			for (uint32_t j = 0; j < tap_n; j++)
				all[n++] = tap[j];
			for (uint32_t j = 0; j < 4000; j++)
				all[n++] = (int16_t)lround(300 + 5000 * gauss());
			memset(&sm, 0, sizeof sm);
			nxdn_call_rx_init(&c, 5, &sm_sink, NULL);
			air_framer_init(&fr, &nxdn_air_mode, &c.rx, fbuf, fsoft, NXDN_FRAME_SYMS);
			CHECK(air_softmodem_rx_open(&m, p, 8000, 2000, out_chunk, &fr), "open");
			for (uint32_t from = 0; from < n; from += 256)
				air_softmodem_rx(&m, all + from, (uint16_t)(n - from < 256 ? n - from : 256), 0x10000000u + from * 125u);
			whole += sm.starts == 1 && !sm.late && sm.voice >= 48 && sm.ends == 1;
			found += sm.starts >= 1;
			late += sm.starts >= 1 && sm.late;
			voice += sm.voice;
			bad += sm.voice_bits_bad;
			lich += c.stats.lich_fail;
			sacch += c.stats.sacch_fail;
			facch += c.stats.facch_fail;
			fec += c.stats.fec_bits;
			if (si < 2)	// (the VCH bits are raw channel bits: their own FEC is the vocoder's)
				CHECK(sm.starts == 1 && !sm.late && sm.ends == 1 && sm.voice >= 48 && sm.voice_bits_bad == 0,
				      "noise %.0f: starts %u voice %u bad bits %u", sigmas[si], sm.starts, sm.voice, sm.voice_bits_bad);
		}
		printf("    noise %3.0f counts: calls whole %u/%u, found %u (%u late), voice %3u%% of frames, VCH bit errors %5.2f %%, "
		       "fails LICH %u SACCH %u FACCH1 %u, %u bits corrected\n", sigmas[si], whole, TRIALS, found, late,
		       voice * 100 / (48 * TRIALS), voice ? 100.0 * bad / (72.0 * voice) : 0.0, lich, sacch, facch, fec);
		if (whole == TRIALS && last_whole == si - 1)
			last_whole = si;
		if (found == TRIALS && last_found == si - 1)
			last_found = si;
	}
	printf("    break points: every call whole up to %.0f counts, every call found up to %.0f counts\n",
	       last_whole >= 0 ? sigmas[last_whole] : -1.0, last_found >= 0 ? sigmas[last_found] : -1.0);
}


#if CONFIG_AIR_AES
// ── AES-256 voice (docs/spec/air-encryption.md 3): the header carries the first IV, each session's second SACCH superframe the next ──
static uint8_t iv_calls;
static bool h_tx_iv(uint8_t iv[8], void *ctx)
{
	(void)ctx;
	for (uint8_t k = 0; k < 8; k++)
		iv[k] = (uint8_t)(0x21 + 5 * k + 17 * iv_calls);
	iv_calls++;
	return true;
}
static const nxdn_engine_hooks_t hooks_aes = { .rx_start = h_start, .rx_update = h_update, .rx_voice = h_voice,
					       .rx_end = h_end, .tx_voice = h_tx_voice, .tx_iv = h_tx_iv };
static uint8_t keyA[32], keyB[32];

static void testAes(bool rate9600)
{
	nxdn_engine_cfg_t tx = base_cfg(rate9600), rx = base_cfg(rate9600);
	uint16_t first, bad;
	const char *name = rate9600 ? "9600" : "4800";

	for (uint8_t i = 0; i < 32; i++) {
		keyA[i] = (uint8_t)(i * 5 + 9);
		keyB[i] = (uint8_t)(i * 13 + 2);
	}
	tx.aes_key = keyA;
	tx.aes_kid = 6;
	tx.aes_tx = true;
	rx.unit_id = 2002;
	rx.aes_key = keyA;
	rx.aes_kid = 6;
	// 1. An encrypted over: radio 1 holds the key, and every frame arrives as the encoder made it
	begin(0, &tx, &hooks_aes);
	begin(1, &rx, &hooks);
	over(100, 0, 0);
	CHECK(r[1].call.vcall.cipher == NXDN_CIPHER_AES && r[1].call.vcall.key_id == 6 && r[1].call.iv && r[1].call.decrypt,
	      "%s aes: cipher %u key %u iv %d decrypt %d", name, r[1].call.vcall.cipher, r[1].call.vcall.key_id, r[1].call.iv, r[1].call.decrypt);
	bad = check_order(&r[1], &r[0], &first);
	CHECK(bad == 0 && first == 0 && r[1].nvoice >= r[0].enc_made && r[0].enc_made >= 60, "%s aes: %u frames made, %u heard, %u wrong", name, r[0].enc_made, r[1].nvoice, bad);

	// 2. Another key, another key id, no key: no frame is the sender's (the first), and (the others) none is handed on
	rx.aes_key = keyB;
	begin(0, &tx, &hooks_aes);
	begin(1, &rx, &hooks);
	over(60, 0, 0);
	bad = check_order(&r[1], &r[0], &first);
	CHECK(r[1].nvoice > 0 && bad >= r[1].nvoice / 2, "%s: wrong key: %u frames, %u of them not what was sent", name, r[1].nvoice, bad);
	rx.aes_key = keyA;
	rx.aes_kid = 7;
	begin(0, &tx, &hooks_aes);
	begin(1, &rx, &hooks);
	over(60, 0, 0);
	CHECK(r[1].starts == 0 && r[1].nvoice == 0, "%s: other key id: silent (%u starts, %u frames)", name, r[1].starts, r[1].nvoice);
	rx.aes_key = NULL;
	rx.aes_kid = 6;
	begin(0, &tx, &hooks_aes);
	begin(1, &rx, &hooks);
	over(60, 0, 0);
	CHECK(r[1].starts == 0 && r[1].nvoice == 0, "%s: no key: silent (%u starts, %u frames)", name, r[1].starts, r[1].nvoice);

	// 3. Encryption asked for and no key: PTT refused
	tx.aes_key = NULL;
	begin(0, &tx, &hooks_aes);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e), "%s: aes_tx without a key: no transmission", name);
	tx.aes_key = keyA;
	// 4. Late entry: radio 1 starts 33 periods in, with no header. It waits for a VCALL_IV in a SACCH, then decrypts
	// from the session that IV starts, every frame right. With a group squelch (77) the voice waits for the VCALL; with
	// none, the fast late entry (w2wfp.md 22) plays what comes before it as clear voice, and on the VCALL stops until
	// the IV: from the first frame decrypted on, every frame is right
	rx.aes_key = keyA;
	for (uint8_t fast = 0; fast < 2; fast++) {
		rx.rx_gid = fast ? 0 : 77;
		begin(0, &tx, &hooks_aes);
		begin(1, &rx, &hooks);
		CHECK(nxdn_engine_tx_prepare(&r[0].e), "late: prime");
		prov[0].keyed = true;
		CHECK(nxdn_engine_tx_go(&r[0].e), "late: go");
		for (uint16_t n = 0; n < 300; n++) {
			if (n == 33)
				begin(1, &rx, &hooks);
			if (n == 100)
				nxdn_engine_tx_stop(&r[0].e);
			if (n < 100)
				encode(&r[0], (uint8_t)(1 + (n & 1)));
			steps(1);
			if (nxdn_engine_tx_state(&r[0].e) == AIR_TX_DONE) {
				prov[0].keyed = false;
				nxdn_engine_tx_clear(&r[0].e);
				break;
			}
		}
		steps(20);
		bad = check_order_from(&r[1], &r[0], fast ? first_match(&r[1], &r[0]) : 0, &first);
		CHECK(r[1].call.decrypt && r[1].nvoice >= 20 && bad == 0 && first > 0,
		      "%s: late entry%s: decrypt %d, %u frames heard from frame %u, %u wrong", name, fast ? " (fast)" : "",
		      r[1].call.decrypt, r[1].nvoice, first, bad);
	}
	rx.rx_gid = 0;
}
#endif

#if CONFIG_NXDN_SCRAMBLER
static uint16_t h_scramble_key(uint8_t id, void *ctx)
{
	(void)ctx;
	return id == 6 ? 12345u : 0;
}

static void testScramble(bool rate9600)
{
	nxdn_engine_hooks_t has_key = hooks;
	nxdn_engine_cfg_t tx = base_cfg(rate9600), rx = base_cfg(rate9600);
	uint16_t first;
	nxdn_engine_view_t v;

	has_key.scramble_key = h_scramble_key;
	tx.scramble_tx = true;
	tx.scramble_kid = 6;
	rx.unit_id = 2002;
	begin(0, &tx, &has_key);
	begin(1, &rx, &has_key);
	over(80, 10, 22);
	CHECK(r[1].call.vcall.cipher == NXDN_CIPHER_SCRAMBLE && r[1].call.vcall.key_id == 6 && !r[1].call.iv,
	      "scrambler advertises its own cipher and key ID without an AES IV");
	CHECK(r[1].nvoice >= 40 && check_order(&r[1], &r[0], &first) == 0 && first == 0,
	      "scrambler restores voice and filler through a full transmission");

	begin(0, &tx, &has_key);
	begin(1, &rx, &hooks);
	over(40, 0, 0);
	nxdn_engine_view(&r[1].e, &v);
	CHECK(v.rx.vcall.cipher == NXDN_CIPHER_SCRAMBLE && r[1].starts == 0 && r[1].nvoice == 0,
	      "no receive key: call is visible without audio");
	begin(0, &tx, &hooks);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e) && nxdn_engine_tx_state(&r[0].e) == AIR_TX_IDLE && prov[0].qn == 0,
	      "no transmit key: no clear fallback or queued symbols");
	tx.trunk = true;
	begin(0, &tx, &has_key);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e), "scrambler does not transmit on Type-C");
#if CONFIG_AIR_AES
	tx.trunk = false;
	tx.aes_tx = true;
	begin(0, &tx, &has_key);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e), "ambiguous AES and scrambler selection is refused");
#endif
}
#endif

static void testDpmrReceive(void)
{
	// ETSI TS 102 658 CCH air vectors: FN0 voice, FN1 voice and FN0 data.
	static const uint8_t cch[][9] = { {0xFF, 0x83, 0xDF, 0x17, 0x32, 0x09, 0x4E, 0xD1, 0xE7}, {0xFD, 0x83, 0xDE, 0x13, 0x22, 0x08, 0x4C, 0xD9, 0xC6}, {0xDF, 0x83, 0xDF, 0x17, 0x22, 0x18, 0x6A, 0x47, 0xB6} };
	nxdn_engine_cfg_t cfg = base_cfg(false);
	cfg.dpmr_rx = true;
	begin(0, &cfg, &hooks);
	CHECK(!nxdn_engine_tx_prepare(&r[0].e) && !nxdn_engine_tx_burst(&r[0].e, NULL), "dPMR receive only");
	for (unsigned half = 0; half < 4; half++) {
		uint8_t frame[48] = {0x5F, 0xF7, 0x7D};
		if (half & 1u)
			memset(frame, 0x55, 3); // channel code between the two CCHs
		memcpy(frame + 3, cch[half < 2 ? half : 2], 9);
		if (!half) frame[3] ^= 0x10; // one correctable bit
		for (unsigned i = 12; i < sizeof frame; i++)
			frame[i] = (uint8_t)(i + half);
		for (unsigned pos = 0; pos < sizeof frame; pos += 12)
			deliver(&prov[0], frame + pos, 48);
	}
	CHECK(r[0].starts == 1 && r[0].nvoice == 8, "dPMR plays both voice halves and rejects data");
	for (unsigned i = 0; i < 8; i++)
		for (unsigned j = 0; j < 9; j++)
			CHECK(r[0].voice[i][j] == 12 + (i % 4) * 9 + i / 4 + j, "dPMR AMBE order");
	nxdn_engine_end(&r[0].e);
}

int main(void)
{
	testDpmrReceive();
	testCall(false);
	testCall(true);
#if CONFIG_AIR_AES
	testAes(false);
	testAes(true);
#endif
#if CONFIG_NXDN_SCRAMBLER
	testScramble(false);
	testScramble(true);
#endif
	doubled = true;		// the HR_C7000's 2400 symbols/s
	testCall(false);
	doubled = false;
	testSquelch();
	testAllCall();
	testSoftModem();
	printf("nxdnEngineTest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
