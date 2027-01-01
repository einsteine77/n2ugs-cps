// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// NXDN conventional voice on a channel (nxdn_engine.h).
#include "nxdn_engine.h"
#include "hal_radio.h"
#if CONFIG_NXDN_SCRAMBLER
#include "nxdn_scramble.h"
#endif
#if CONFIG_AIR_AES
#include "nxdn_aes.h"
#endif

#include <string.h>

const air_mode_t *nxdn_engine_mode(bool rate9600)
{
	return rate9600 ? &nxdn_air_mode_9600 : &nxdn_air_mode;
}

uint32_t nxdn_engine_fit(const hal_air_t *air, bool rate9600)
{
	return air_session_fit(air, nxdn_engine_mode(rate9600));
}

// ── Receive (provider's task) ──
static void view_begin(nxdn_engine_t *e) { e->seq++; }
static void view_end(nxdn_engine_t *e) { e->seq++; }

// The squelch on top of the RAN (TS 1-B 4.1.7): every call, or only the ones to our group, to all or to us. Nothing
// is played before the VCALL is in (the call layer holds the voice too)
static bool wanted(const nxdn_engine_t *e, const nxdn_call_t *c)
{
	if (!c->have_vcall)
		return e->rx.fast && c->late;	// W2WFP: a late entry plays at once where every call is wanted (w2wfp.md 22)
	if (!e->cfg.rx_gid)
		return true;
	if (c->vcall.call_type == NXDN_CALL_INDIVIDUAL)
		return c->vcall.dst == e->cfg.unit_id;
	return c->vcall.dst == e->cfg.rx_gid || c->vcall.dst == NXDN_ID_ALL;
}

static bool clear(const nxdn_call_t *c)
{
	return (c->vcall.cipher == NXDN_CIPHER_NONE && !c->iv) || c->decrypt;	// clear, or decrypted by the call layer
}

#if CONFIG_NXDN_SCRAMBLER
static uint16_t scramble_key(const nxdn_engine_t *e, uint8_t id)
{
	if (id > 63u || e->hooks.scramble_key == NULL)
		return 0;
	uint16_t seed = e->hooks.scramble_key(id, e->ctx);

	return seed <= 32767u ? seed : 0;
}
#endif

static void rx_fields(nxdn_engine_t *e, const nxdn_call_t *c, bool start)
{
	bool readable = clear(c);
#if CONFIG_NXDN_SCRAMBLER
	if (!e->cfg.trunk && c->have_vcall && c->vcall.cipher == NXDN_CIPHER_SCRAMBLE && !c->iv) {
		e->rx.scramble_key = scramble_key(e, c->vcall.key_id);
		readable = e->rx.scramble_key != 0;
	} else
		e->rx.scramble_key = 0;
#endif
	bool play = wanted(e, c) && readable;

	view_begin(e);
	e->view.rx = *c;
	e->view.rx_active = true;
	e->view.rx_played = play;
	if (start)
		e->view.rx_calls++;
	view_end(e);
	if (play && !e->played) {
		e->played = true;
		if (e->hooks.rx_start)
			e->hooks.rx_start(c, e->ctx);
	} else if (e->played) {
		if (e->hooks.rx_update)
			e->hooks.rx_update(c, e->ctx);
		if (!play) {
			// A field that came in late says the call is not for us after all (or it turned encrypted)
			e->played = false;
			if (e->hooks.rx_end)
				e->hooks.rx_end(e->ctx);
		}
	}
}

static void on_start(const nxdn_call_t *c, void *ctx)
{
	nxdn_engine_t *e = ctx;

	e->played = false;
	rx_fields(e, c, true);
}

static void on_update(const nxdn_call_t *c, void *ctx)
{
	rx_fields(ctx, c, false);
}

static void on_voice(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	nxdn_engine_t *e = ctx;

	// The squelch settings changed inside this call: it is judged again with the fields it has
	if (e->recheck) {
		e->recheck = false;
		rx_fields(e, &e->rx.call, false);
	}
	if (e->played && e->hooks.rx_voice)
		e->hooks.rx_voice(ehr, e->ctx);
}

static void on_end(void *ctx)
{
	nxdn_engine_t *e = ctx;

	view_begin(e);
	e->view.rx_active = false;
	e->view.rx_played = false;
	view_end(e);
	if (e->played && e->hooks.rx_end)
		e->hooks.rx_end(e->ctx);
	e->played = false;
}

// ETSI TS 102 658 §§7.1–7.5, 11.1. Each 80 ms traffic frame carries six shortened
// Hamming(12,8) words, column-interleaved and whitened with PN9, followed by four AMBE+2 frames.
static bool dpmr_voice_cch(const uint8_t *air, uint8_t *fn)
{
	static const uint8_t syndrome[12] = {14,7,10,5,11,12,6,3,8,4,2,1};
	uint16_t words[6] = {0}, pn = 0x1FF;
	uint8_t data[6], crc = 0;
	for (unsigned i = 0; i < 72; i++) {
		unsigned bit = ((air[i / 8] >> (7 - i % 8)) ^ pn) & 1u;
		pn = (uint16_t)((pn >> 1) | (((pn ^ (pn >> 4)) & 1u) << 8));
		words[i % 6] = (uint16_t)((words[i % 6] << 1) | bit);
	}
	for (unsigned i = 0; i < 6; i++) {
		uint8_t err = 0;
		for (unsigned j = 0; j < 12; j++)
			if (words[i] & (0x800u >> j))
				err ^= syndrome[j];
		if (err) {
			unsigned j = 0;
			while (j < 12 && syndrome[j] != err) j++;
			if (j == 12) return false;
			words[i] ^= 0x800u >> j;
		}
		data[i] = (uint8_t)(words[i] >> 4);
		for (unsigned j = 0; j < 8; j++) {
			bool feedback = ((crc >> 6) ^ (data[i] >> (7 - j))) & 1u;
			crc = (uint8_t)(((crc << 1) & 0x7Fu) ^ (feedback ? 0x09u : 0u));
		}
	}
	*fn = data[0] >> 6;
	unsigned mode = ((data[1] & 3u) << 1) | (data[2] >> 7);
	return crc == 0 && mode <= 1 && (data[2] & 0x60u) == 0; // standard voice or voice with slow data
}

static uint16_t dpmr_head(const air_frame_t *f, void *ctx)
{
	uint8_t fn;
	(void)ctx;
	return dpmr_voice_cch(f->hard + 3, &fn) && !(fn & 1u) ? 384 : 0;
}

static void dpmr_frame(const air_frame_t *f, void *ctx)
{
	nxdn_engine_t *e = ctx;
	uint8_t fn;
	if (f->nsyms != 192 || !dpmr_voice_cch(f->hard + 3, &fn) ||
	    (f->offset ? fn != e->dpmr_next_fn : (fn & 1u) != 0)) {
		on_end(e);
		return;
	}
	e->dpmr_next_fn = (uint8_t)((fn + 1u) & 3u);
	if (!e->played) {
		view_begin(e);
		e->view.rx_active = e->view.rx_played = true;
		e->view.rx_calls++;
		view_end(e);
		e->played = true;
		if (e->hooks.rx_start)
			e->hooks.rx_start(&e->view.rx, e->ctx);
	}
	if (e->hooks.rx_voice) {
		for (unsigned i = 0; i < 4; i++)
			e->hooks.rx_voice(f->hard + 12 + i * NXDN_EHR_BYTES, e->ctx);
	}
}

// FS2 recurs every two 80 ms traffic frames. Cut each pair at the existing 192-symbol buffer boundary.
const air_mode_t dpmr_rx_mode = {
	.name = "dPMR", .frame_syms = 384, .head_syms = 48, .lost_frames = 1,
	.profile = { .sym_rate = 2400, .levels = 4, .shape = AIR_SHAPE_RRC, .shape_param = 20,
		.dev_outer_hz = 1050, .timing = AIR_TIMING_CONTINUOUS, .bw = RADIO_BW_12K5,
		.sync_any_syms = 384, .nsyncs = 1,
		.sync = { { .nsyms = 12, .max_errs = 1, .syms = {0x5F, 0xF7, 0x7D} } } },
	.head = dpmr_head, .rx_frame = dpmr_frame, .rx_lost = on_end,
};

static const nxdn_call_sink_t sink = { on_start, on_update, on_voice, on_end };

// ── Transmit ──
// Symbols to the session while its queue has room. A voice frame the encoder has not made yet is waited for as
// long as the air can spare: once less than the provider's lead plus one more chunk is queued, silence goes instead
static void tx_fill(void *ctx)
{
	nxdn_engine_t *e = ctx;
	uint16_t lead = air_session_tx_lead(&e->session, e->mode->profile.sym_rate);

	for (;;) {
		uint16_t first, n = nxdn_call_tx_ready(&e->tx, &first), space;

		if (nxdn_call_tx_done(&e->tx)) {
			air_session_tx_finish(&e->session);
			return;
		}
		if (e->tx_stop && !e->tx_ended) {
			e->tx_ended = true;
			nxdn_call_tx_end(&e->tx, e->cfg.silence);
			continue;
		}
		if (!n) {
			uint8_t ehr[NXDN_EHR_BYTES];

			// (not done and nothing ready: a frame waits for its next voice frame)
			if (e->hooks.tx_voice && e->hooks.tx_voice(ehr, e->ctx) && nxdn_call_tx_voice(&e->tx, ehr))
				continue;
			if (!e->hooks.tx_voice ||
				   (air_session_tx_state(&e->session) != AIR_TX_PRIMING && air_session_tx_queued(&e->session) < lead)) {
				// (before the transmitter is on nothing is lost by waiting: the preamble and header are queued)
				if (e->hooks.tx_voice)
					e->view.tx_filler++;
				if (!nxdn_call_tx_voice(&e->tx, e->cfg.silence))
					return;
			} else {
				return;
			}
			continue;
		}
		space = air_session_tx_space(&e->session);
		if (!space)
			return;
		if (n > space)
			n = space;
		if (!air_session_tx(&e->session, nxdn_call_tx_syms(&e->tx), first, n))
			return;
		nxdn_call_tx_sent(&e->tx, n);
	}
}

static const air_session_ops_t ops = { .tx_fill = tx_fill };	// tx_done, rx_chunk: none

// A TX destination of 0 is no destination: the layer-3 admission rule passes a VCALL with dst 0 nowhere, so
// Kenwood and Icom radios ignore the call (issues #21, #23; legacy 333739d). A channel with no talkgroup — the
// VFO's settings, or any caller that leaves tx_dst at 0 — sends all-call instead; the RAN still gates who
// receives it. An individual call to unit 0 is the same non-call, so it becomes a group all-call too. The
// engine is the choke point: every caller (radio core, debug link) goes through begin/set, and the view reads
// the normalized cfg back.
static void fix_dst(nxdn_engine_cfg_t *c)
{
	if (c->tx_dst == 0) {
		c->tx_dst = NXDN_ID_ALL;
		c->tx_call_type = NXDN_CALL_GROUP;
	}
}

// W2WFP (w2wfp.md 22): a late entry plays before its VCALL is in, as clear voice. Not on a scrambler channel (N2UGS):
// what is heard there is scrambled, noise until the call's key is known
static bool plays_unread(const nxdn_engine_cfg_t *c)
{
#if CONFIG_NXDN_SCRAMBLER
	if (c->scramble_tx)
		return false;
#endif
	return c->rx_gid == 0;
}

bool nxdn_engine_begin(nxdn_engine_t *e, const hal_air_t *air, const nxdn_engine_cfg_t *cfg,
		       const nxdn_engine_hooks_t *hooks, void *ctx)
{
	memset(e, 0, sizeof *e);
	e->cfg = *cfg;
	fix_dst(&e->cfg);
	e->hooks = *hooks;
	e->ctx = ctx;
	if (cfg->dpmr_rx) {
		e->mode = &dpmr_rx_mode;
		if (!(air_session_fit(air, e->mode) & AIR_FIT_RX))
			return false;
		return air_session_open(&e->session, air, e->mode, e, e->frame, e->soft, NXDN_FRAME_SYMS, &ops, e);
	}
	e->mode = nxdn_engine_mode(cfg->rate9600);
	nxdn_call_rx_init(&e->rx, cfg->rx_ran, &sink, e);
	e->rx.rx.cac = hooks->rx_cac;
	e->rx.rx.cac_ctx = ctx;
#if CONFIG_AIR_AES
	nxdn_call_rx_set_key(&e->rx, cfg->aes_key, cfg->aes_kid);
#endif
	e->rx.fast = plays_unread(cfg);
	return air_session_open(&e->session, air, e->mode, &e->rx.rx, e->frame, e->soft, NXDN_FRAME_SYMS, &ops, e);
}

void nxdn_engine_end(nxdn_engine_t *e)
{
	air_session_close(&e->session);
}

void nxdn_engine_retuned(nxdn_engine_t *e)
{
	air_session_retuned(&e->session);
}

void nxdn_engine_set(nxdn_engine_t *e, const nxdn_engine_cfg_t *cfg)
{
	bool rate = e->cfg.rate9600;

	e->cfg = *cfg;
	fix_dst(&e->cfg);
	e->cfg.rate9600 = rate;		// the mode is the session's: a new rate is a new session
	e->rx.rx.ran = cfg->rx_ran;
#if CONFIG_AIR_AES
	nxdn_call_rx_set_key(&e->rx, cfg->aes_key, cfg->aes_kid);
#endif
	e->rx.fast = plays_unread(cfg);
	e->recheck = true;
}

bool nxdn_engine_tx_prepare(nxdn_engine_t *e)
{
	if (e->cfg.dpmr_rx || !air_session_is_open(&e->session) || !(e->session.fit & AIR_FIT_TX) || !e->cfg.silence)
		return false;
	if (air_session_tx_state(&e->session) == AIR_TX_IDLE) {
		nxdn_vcall_t v = {
			.msg = NXDN_MSG_VCALL,
			.cc_opt = e->cfg.emergency ? NXDN_CC_EMERGENCY : 0,
			.call_type = e->cfg.tx_call_type,
			.voice_opt = e->cfg.rate9600 ? NXDN_VOICE_9600_EHR : NXDN_VOICE_4800_EHR,
			.src = e->cfg.unit_id,
			.dst = e->cfg.tx_dst,
			.cipher = NXDN_CIPHER_NONE,
		};

		e->tx_stop = e->tx_ended = false;
#if CONFIG_NXDN_SCRAMBLER
		if (e->cfg.scramble_tx) {
			uint16_t key = scramble_key(e, e->cfg.scramble_kid);
			uint8_t silence[NXDN_EHR_BYTES];

			memcpy(silence, e->cfg.silence, sizeof silence);
			if (e->cfg.trunk || !nxdn_scramble_vch(key, 0, 0, silence, false))
				return false;
#if CONFIG_AIR_AES
			if (e->cfg.aes_tx)
				return false;
#endif
			v.cipher = NXDN_CIPHER_SCRAMBLE;
			v.key_id = e->cfg.scramble_kid;
			nxdn_call_tx_begin(&e->tx, &v, e->cfg.tx_ran, NXDN_DIR_INBOUND, e->cfg.rate9600);
			e->tx.scramble_key = key;
			return air_session_tx_prime(&e->session);
		}
#endif
#if CONFIG_AIR_AES
		if (e->cfg.aes_tx) {
			uint8_t iv[NXDN_IV_BYTES];

			// Encryption asked for and not possible: nothing goes out, in the clear least of all
			if (e->cfg.aes_key == NULL || !e->hooks.tx_iv || !e->hooks.tx_iv(iv, e->ctx))
				return false;
			v.cipher = NXDN_CIPHER_AES;
			v.key_id = (uint8_t)(e->cfg.aes_kid & 0x3F);
			nxdn_call_tx_begin_enc(&e->tx, &v, e->cfg.tx_ran, NXDN_DIR_INBOUND, e->cfg.rate9600, e->cfg.aes_key, iv);
		} else
#endif
		// A subscriber unit sends inbound, direct or through a repeater (table 5.2-2). W2WFP (w2wfp.md 22): on RTCH
		// the other direction bit. A Kenwood NXR repeater's own output reads here as "inbound", and it ignored the
		// radio's RTCH sent with that bit, as a repeater would another repeater's output
		nxdn_call_tx_begin(&e->tx, &v, e->cfg.tx_ran, e->cfg.repeater ? NXDN_DIR_OUTBOUND : NXDN_DIR_INBOUND,
				   e->cfg.rate9600);
		if (e->cfg.trunk || e->cfg.repeater)
			e->tx.rf_ns = e->tx.rf_sf = NXDN_RF_RTCH;	// a trunked traffic channel, or W2WFP's repeater setting
		if (e->cfg.split && !e->cfg.trunk)
			e->tx.extra_heads = 2;	// W2WFP (w2wfp.md 13): a repeater that misses the first still gets a header
		// W2WFP (w2wfp.md 23): clear calls only, as an alias in the clear would name an encrypted caller
#if CONFIG_AIR_AES
		if (!e->cfg.aes_tx)
#endif
			nxdn_call_tx_alias(&e->tx, e->cfg.alias, e->cfg.alias_len);
	}
	return air_session_tx_prime(&e->session);
}

bool nxdn_engine_tx_burst(nxdn_engine_t *e, const uint8_t *msg)
{
	if (e->cfg.dpmr_rx || !air_session_is_open(&e->session) || !(e->session.fit & AIR_FIT_TX) ||
	    air_session_tx_state(&e->session) != AIR_TX_IDLE)
		return false;
	e->tx_stop = e->tx_ended = true;	// one burst: nothing to end
	nxdn_call_tx_burst(&e->tx, msg, e->cfg.tx_ran);
	return air_session_tx_prime(&e->session);
}

bool nxdn_engine_tx_go(nxdn_engine_t *e)
{
	if (!air_session_tx_go(&e->session))
		return false;
	if (!e->tx_ended)	// (a trunking burst is not a call)
		e->view.tx_calls++;
	return true;
}

void nxdn_engine_tx_stop(nxdn_engine_t *e)
{
	e->tx_stop = true;
}

void nxdn_engine_tx_abort(nxdn_engine_t *e)
{
	air_session_tx_abort(&e->session);
}

air_tx_state_t nxdn_engine_tx_state(const nxdn_engine_t *e)
{
	return air_session_tx_state(&e->session);
}

void nxdn_engine_tx_clear(nxdn_engine_t *e)
{
	air_session_tx_clear(&e->session);
}

void nxdn_engine_view(const nxdn_engine_t *e, nxdn_engine_view_t *out)
{
	uint8_t seq;

	// The provider's task writes the view in a few instructions: read again if it did meanwhile
	do {
		seq = e->seq;
		*out = e->view;
	} while ((seq & 1) || seq != e->seq);
	out->tx = (uint8_t)air_session_tx_state(&e->session);
}
