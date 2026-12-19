// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 stream mode voice on a channel (m17_engine.h).
#include "m17_engine.h"

#include <string.h>

#include "../../hal/hal_radio.h"

// The sync bursts are 8 symbols, so they turn up in payload and noise too: the head hook takes a stream frame only
// when its LICH decodes (four Golay words, a counter of 0-5), or, inside a call, when the Viterbi decoder corrected
// no more than this many of the 272 coded bits (frames of noise: 27 or more in m17Test's 500)
#define M17_ERRS_MAX	15
// N2UGS: a packet frame is taken (only while a packet LSF has opened one) when the Viterbi decoder corrected no more
// than this many of its 368 coded bits; the packet's CRC checks the rest
#define M17_PKT_ERRS_MAX	24

enum { SYNC_STREAM, SYNC_LSF, SYNC_EOT, SYNC_PACKET };
enum { TX_PRE, TX_LSF, TX_STREAM, TX_EOT, TX_END };

static uint16_t rx_head(const air_frame_t *f, void *ctx);
static void rx_frame(const air_frame_t *f, void *ctx);
static void rx_lost(void *ctx);

const air_mode_t m17_air_mode = {
	.name = "M17",
	.profile = {
		.sym_rate = 4800,
		.levels = 4,
		.shape = AIR_SHAPE_RRC,		// 4FSK Generation: root raised cosine, alpha 0.5
		.shape_param = 50,
		.dev_outer_hz = 2400,		// Dibit, Symbol, and Frequency-shift: +-2.4 kHz, +-0.8 kHz
		.timing = AIR_TIMING_CONTINUOUS,
		.bw = RADIO_BW_12K5,
		.sync_every_syms = 0,		// no 24-symbol pattern
		.sync_any_syms = M17_FRAME_SYMS,	// a sync burst opens every frame
		.idle = M17_PREAMBLE_BYTE,
		.nsyncs = CONFIG_M17_PACKET ? 4 : 3,
		.sync = {
			{ .id = SYNC_STREAM, .nsyms = 8, .max_errs = 1, .flags = AIR_SYNC_PERIODIC, .frame_at = 0,
			  .syms = { 0xFF, 0x5D } },
			// The preamble's last 8 symbols with the LSF sync burst: an LSF only ever follows the preamble
			{ .id = SYNC_LSF, .nsyms = 16, .max_errs = 2, .flags = AIR_SYNC_START_ONLY, .frame_at = 8,
			  .syms = { 0x77, 0x77, 0x55, 0xF7 } },
			// The EoT marker: the head hook ends the call on it
			{ .id = SYNC_EOT, .nsyms = 8, .max_errs = 1, .flags = AIR_SYNC_PERIODIC, .frame_at = 0,
			  .syms = { 0x55, 0x5D } },
#if CONFIG_M17_PACKET
			// N2UGS: packet frames (taken only after a packet LSF)
			{ .id = SYNC_PACKET, .nsyms = 8, .max_errs = 1, .flags = AIR_SYNC_PERIODIC, .frame_at = 0,
			  .syms = { 0x75, 0xFF } },
#endif
		},
	},
	.frame_syms = M17_FRAME_SYMS,
	.head_syms = M17_FRAME_SYMS,	// the interleaver spreads the LICH over the whole frame
	.lost_frames = 3,
	.head = rx_head,
	.rx_frame = rx_frame,
	.rx_lost = rx_lost,
};

uint32_t m17_engine_fit(const hal_air_t *air)
{
	return air_session_fit(air, &m17_air_mode);
}

// ── Receive (provider's task) ──
static void view_begin(m17_engine_t *e) { e->seq++; }
static void view_end(m17_engine_t *e) { e->seq++; }

static void view_call(m17_engine_t *e)
{
	view_begin(e);
	e->view.rx = e->call;
	e->view.rx_active = e->in_call;
	e->view.rx_played = e->played;
	view_end(e);
}

// What is played: a stream of 3200 bit/s voice in the clear, of our CAN (or any, rx_can M17_CAN_ANY)
static bool wanted(const m17_engine_t *e)
{
	uint16_t t = e->call.type;

	return e->call.have_lsf && (t & M17_TYPE_STREAM) && M17_TYPE_DT(t) == M17_DT_VOICE && M17_TYPE_ENC(t) == 0 &&
	       (e->cfg.rx_can == M17_CAN_ANY || M17_TYPE_CAN(t) == e->cfg.rx_can);
}

static void judge(m17_engine_t *e)
{
	bool play = wanted(e);

	if (play && !e->played) {
		e->played = true;
		if (e->hooks.rx_start)
			e->hooks.rx_start(&e->call, e->ctx);
	} else if (!play && e->played) {
		e->played = false;
		if (e->hooks.rx_end)
			e->hooks.rx_end(e->ctx);
	}
	view_call(e);
}

// N2UGS: an LSF of the call (its frame, or rebuilt from a superframe's LICH): its META text, for a stream in the clear
// whose META is text (encryption subtype 00)
static void meta_take(m17_engine_t *e, const m17_lsf_t *l)
{
#if CONFIG_M17_META_TEXT
	if ((l->type & M17_TYPE_STREAM) && M17_TYPE_ENC(l->type) == 0 && ((l->type >> 5) & 3u) == 0 &&
	    m17_meta_rx(&e->meta, l->meta) && e->hooks.rx_text)
		e->hooks.rx_text(&e->call, e->meta.text, e->ctx);
#else
	(void)e;
	(void)l;
#endif
}

static void call_begin(m17_engine_t *e)
{
	memset(&e->call, 0, sizeof(e->call));
#if CONFIG_M17_META_TEXT
	m17_meta_rx_reset(&e->meta);
#endif
	e->in_call = true;
	e->played = false;
	e->acc_mask = 0;
	view_begin(e);
	e->view.rx_calls++;
	view_end(e);
}

static void call_end(m17_engine_t *e)
{
	if (!e->in_call)
		return;
	e->in_call = false;
	if (e->played && e->hooks.rx_end)
		e->hooks.rx_end(e->ctx);
	e->played = false;
	view_call(e);
}

static void call_lsf(m17_engine_t *e, const uint8_t lsf[M17_LSF_BYTES], bool late)
{
	m17_lsf_t l;

	if (!m17_lsf_unpack(lsf, &l))
		return;
	memcpy(e->lsf, lsf, M17_LSF_BYTES);
	if (e->call.have_lsf) {
		meta_take(e, &l);	// a later superframe's LSF: its META (the next text block)
		return;
	}
	e->call.have_lsf = true;
	e->call.late = late;
	e->call.type = l.type;
	m17_addr_decode(l.src, e->call.src);
	m17_addr_decode(l.dst, e->call.dst);
#if CONFIG_M17_PACKET
	// A packet LSF (heard as such, not rebuilt: packets have no LICH) of data in the clear and our CAN opens a packet
	bool pkt = !late && !(l.type & M17_TYPE_STREAM) && M17_TYPE_DT(l.type) == M17_DT_DATA && M17_TYPE_ENC(l.type) == 0 &&
		   (e->cfg.rx_can == M17_CAN_ANY || M17_TYPE_CAN(l.type) == e->cfg.rx_can);
	if (pkt)
		m17_pkt_rx_open(&e->prx, e->prx_buf);
	else
		e->prx.on = false;
#else
	bool pkt = false;
#endif
	view_begin(e);
	if (late)
		e->view.lsf_late++;
	else
		e->view.lsf_ok++;
	if (!wanted(e) && !pkt)
		e->view.rx_rejects++;
	view_end(e);
	judge(e);
	meta_take(e, &l);
}

static uint16_t rx_head(const air_frame_t *f, void *ctx)
{
	m17_engine_t *e = ctx;
	uint8_t id = (f->flags & AIR_FRAME_NO_SYNC) ? SYNC_STREAM : f->sync_id;

#if CONFIG_M17_PACKET
	if (e->prx.on && ((f->flags & AIR_FRAME_NO_SYNC) || id == SYNC_STREAM))
		id = SYNC_PACKET;	// inside a packet a frame whose sync burst was missed, or the stream sync burst (the
					// specification's packet section names 0xFF5D for packet frames), is a packet frame
#endif
	e->kind = 0;
	if (id == SYNC_EOT || ((f->flags & AIR_FRAME_NO_SYNC) && !e->locked))
		return 0;
#if CONFIG_M17_PACKET
	if (id == SYNC_PACKET) {
		if (!e->prx.on || m17_packet_decode(f->hard, f->soft, &e->work, e->pkt_frame) > M17_PKT_ERRS_MAX)
			return 0;
		e->kind = SYNC_PACKET + 1;
		e->locked = true;
		return M17_FRAME_SYMS;
	}
#endif
	if (id == SYNC_LSF) {
		if (m17_lsf_decode(f->hard, f->soft, &e->work, e->acc) < 0) {
			view_begin(e);
			e->view.lsf_bad++;
			view_end(e);
			return 0;
		}
		e->kind = SYNC_LSF + 1;
	} else {
		m17_stream_decode(f->hard, f->soft, &e->work, &e->st);
		if (!e->st.lich_ok && !(e->locked && e->st.errs <= M17_ERRS_MAX))
			return 0;
		e->kind = SYNC_STREAM + 1;
	}
	e->locked = true;
	return M17_FRAME_SYMS;
}

static void rx_frame(const air_frame_t *f, void *ctx)
{
	m17_engine_t *e = ctx;

	(void)f;
	if (e->kind == SYNC_LSF + 1) {
		// A new transmission: whatever was in hand has ended
		call_end(e);
		call_begin(e);
		call_lsf(e, e->acc, false);
		e->acc_mask = 0x3F;	// nothing more to rebuild
		return;
	}
#if CONFIG_M17_PACKET
	if (e->kind == SYNC_PACKET + 1) {
		uint8_t r = m17_pkt_rx_frame(&e->prx, e->pkt_frame);

		if (r == M17_PKT_DONE || r == M17_PKT_BAD) {
			view_begin(e);
			if (r == M17_PKT_DONE)
				e->view.pkt_ok++;
			else
				e->view.pkt_bad++;
			view_end(e);
			if (r == M17_PKT_DONE && e->hooks.rx_packet)
				e->hooks.rx_packet(&e->call, e->prx.buf, (uint16_t)(e->prx.len - 2u), e->ctx);
			call_end(e);
		}
		return;
	}
#endif
	if (e->kind != SYNC_STREAM + 1)
		return;
	if (!e->in_call)
		call_begin(e);
	view_begin(e);
	e->view.rx_frames++;
	view_end(e);
	if (e->st.lich_ok && (CONFIG_M17_META_TEXT || e->acc_mask != 0x3F)) {
		// Late entry: the LSF rebuilt from the six LICH chunks. N2UGS: with META text each superframe's LSF is
		// rebuilt (its META may be the next text block): its chunks only, from LICH_CNT 0
		uint8_t cnt = (uint8_t)(e->st.lich[5] >> 5);

		if (CONFIG_M17_META_TEXT && cnt == 0)
			e->acc_mask = 0;
		memcpy(e->acc + 5 * cnt, e->st.lich, 5);
		e->acc_mask |= (uint8_t)(1u << cnt);
		if (e->acc_mask == 0x3F) {
			bool ok = m17_crc(e->acc, M17_LSF_BYTES) == 0;

			if (ok)
				call_lsf(e, e->acc, true);
			// taken: nothing more to rebuild (META text: wait for the next superframe); a chunk was wrong:
			// collect them again
			e->acc_mask = CONFIG_M17_META_TEXT ? 0x40 : ok ? 0x3F : 0;
		}
	}
	if (e->recheck) {
		e->recheck = false;
		judge(e);
	}
	e->call.frames++;
	if (e->played && e->hooks.rx_voice)
		e->hooks.rx_voice(e->st.data, e->ctx);
	if (e->st.fn & 0x8000u)
		call_end(e);	// the last frame of the stream
}

static void rx_lost(void *ctx)
{
	m17_engine_t *e = ctx;

	e->locked = false;
#if CONFIG_M17_PACKET
	if (e->prx.on) {
		e->prx.on = false;	// the packet's frames stopped before its last
		view_begin(e);
		e->view.pkt_bad++;
		view_end(e);
	}
#endif
	call_end(e);
}

// ── Transmit ──
// Symbols to the session while its queue has room: the preamble, the LSF, stream frames, the EoT marker. Stream
// contents the encoder has not made yet are waited for as long as the air can spare, then silence goes instead
static void tx_fill(void *ctx)
{
	m17_engine_t *e = ctx;
	const hal_air_t *air = e->session.air;
	uint16_t lead = (uint16_t)(((uint32_t)air->tx_lead_ms * m17_air_mode.profile.sym_rate) / 1000 + air->tx_chunk_syms);

	for (;;) {
		if (e->tx_pos >= M17_FRAME_SYMS) {
			uint8_t data[M17_STREAM_BYTES];
			bool last;

			switch (e->tx_phase) {
			case TX_PRE:
				// N2UGS: a longer preamble (M17_TX_PRE_FRAMES) gives a receiver still settling after its squelch
				// opened time to lock before the LSF: a packet, having no LICH, is lost with its LSF
				memset(e->tx_syms, M17_PREAMBLE_BYTE, M17_FRAME_BYTES);
				if (e->tx_rep > 1u) {
					e->tx_rep--;
				} else {
					e->tx_rep = 0;
					e->tx_phase = TX_LSF;
				}
				break;
			case TX_LSF:
				m17_lsf_frame(e->tx_lsf, e->tx_syms);
				e->tx_phase = TX_STREAM;
				break;
			case TX_STREAM:
#if CONFIG_M17_PACKET
				if (e->tx_pkt) {
					uint8_t f[M17_PKT_FRAME_BYTES];

					if (!m17_pkt_tx_frame(e->tx_pkt_buf, e->tx_pkt_len, e->tx_pkt_k++, f))
						e->tx_phase = TX_EOT;	// that was the last
					m17_packet_frame(f, e->tx_syms);
					break;
				}
#endif
#if CONFIG_M17_META_TEXT
				// N2UGS: each superframe's LICH carries the LSF with the text's next block
				if (e->tx_meta_n > 1 && e->tx_fn % 6u == 0 && e->tx_fn != 0) {
					m17_meta_text_block(e->cfg.meta_text, e->tx_meta_n,
							    (uint8_t)((e->tx_fn / 6u) % e->tx_meta_n), e->tx_l.meta);
					m17_lsf_pack(&e->tx_l, e->tx_lsf);
				}
#endif
				last = e->tx_stop;
				if (e->hooks.tx_voice && e->hooks.tx_voice(data, e->ctx)) {
					// (voice ready)
				} else if (!e->hooks.tx_voice || last ||
					   (air_session_tx_state(&e->session) != AIR_TX_PRIMING &&
					    air_session_tx_queued(&e->session) < lead)) {
					static const uint8_t quiet[M17_STREAM_BYTES] = M17_C2_SILENCE;

					if (e->hooks.tx_voice)
						e->view.tx_filler++;
					memcpy(data, quiet, sizeof(data));
				} else {
					return;
				}
				m17_stream_frame(e->tx_lsf, (uint8_t)(e->tx_fn % 6u), (uint16_t)(e->tx_fn | (last ? 0x8000u : 0)),
						 data, e->tx_syms);
				e->tx_fn = (uint16_t)((e->tx_fn + 1u) & 0x7FFFu);
				if (last)
					e->tx_phase = TX_EOT;
				break;
			case TX_EOT:
				// N2UGS: the EoT repeated (M17_TX_EOT_FRAMES): the transmitter drops as the queue drains, so the
				// last frame and the EoT are on the air whole before it does (a one-frame packet was cut)
				m17_eot_frame(e->tx_syms);
				if (e->tx_rep == 0u)
					e->tx_rep = M17_TX_EOT_FRAMES;
				if (--e->tx_rep == 0u)
					e->tx_phase = TX_END;
				break;
			default:
				air_session_tx_finish(&e->session);
				return;
			}
			e->tx_pos = 0;
		}
		uint16_t n = air_session_tx_space(&e->session);

		if (!n)
			return;
		if (n > M17_FRAME_SYMS - e->tx_pos)
			n = (uint16_t)(M17_FRAME_SYMS - e->tx_pos);
		if (!air_session_tx(&e->session, e->tx_syms, e->tx_pos, n))
			return;
		e->tx_pos = (uint16_t)(e->tx_pos + n);
	}
}

static const air_session_ops_t ops = { .tx_fill = tx_fill };	// tx_done, rx_chunk: none

bool m17_engine_begin(m17_engine_t *e, const hal_air_t *air, const m17_engine_cfg_t *cfg,
		      const m17_engine_hooks_t *hooks, void *ctx)
{
	memset(e, 0, sizeof *e);
	e->cfg = *cfg;
	e->hooks = *hooks;
	e->ctx = ctx;
	return air_session_open(&e->session, air, &m17_air_mode, e, e->frame, e->soft, M17_FRAME_SYMS, &ops, e);
}

void m17_engine_end(m17_engine_t *e)
{
	air_session_close(&e->session);
}

void m17_engine_retuned(m17_engine_t *e)
{
	air_session_retuned(&e->session);
}

void m17_engine_set(m17_engine_t *e, const m17_engine_cfg_t *cfg)
{
	e->cfg = *cfg;
	e->recheck = true;
}

bool m17_engine_tx_prepare(m17_engine_t *e)
{
	if (!air_session_is_open(&e->session) || !(e->session.fit & AIR_FIT_TX))
		return false;
	if (air_session_tx_state(&e->session) == AIR_TX_IDLE) {
		m17_lsf_t l = { .dst = e->cfg.dst, .src = e->cfg.src, .type = M17_TYPE_VOICE(e->cfg.tx_can) };
#if CONFIG_M17_PACKET
		if (e->tx_pkt) {
			l.dst = e->tx_pkt_dst;
			l.type = M17_TYPE_PACKET(e->cfg.tx_can);
			e->tx_pkt_k = 0;
		}
#endif
#if CONFIG_M17_META_TEXT
		// N2UGS: the text's block 0 in the LSF frame (and the first superframe); the later ones in turn (tx_fill)
		e->tx_meta_n = 0;
#if CONFIG_M17_PACKET
		if (!e->tx_pkt)
#endif
			e->tx_meta_n = m17_meta_text_blocks(e->cfg.meta_text);
		if (e->tx_meta_n)
			m17_meta_text_block(e->cfg.meta_text, e->tx_meta_n, 0, l.meta);
		e->tx_l = l;
#endif

		m17_lsf_pack(&l, e->tx_lsf);
		e->tx_stop = false;
		e->tx_phase = TX_PRE;
		e->tx_rep = M17_TX_PRE_FRAMES;
		e->tx_pos = M17_FRAME_SYMS;
		e->tx_fn = 0;
	}
	return air_session_tx_prime(&e->session);
}

bool m17_engine_tx_go(m17_engine_t *e)
{
	if (!air_session_tx_go(&e->session))
		return false;
	e->view.tx_calls++;
	return true;
}

void m17_engine_tx_stop(m17_engine_t *e)
{
	e->tx_stop = true;
}

void m17_engine_tx_abort(m17_engine_t *e)
{
	air_session_tx_abort(&e->session);
#if CONFIG_M17_PACKET
	e->tx_pkt = false;	// a refused or cut packet is dropped: PTT never sends it later
#endif
}

#if CONFIG_M17_PACKET
bool m17_engine_tx_packet(m17_engine_t *e, uint64_t dst, const uint8_t *data, uint16_t n)
{
	if (air_session_tx_state(&e->session) != AIR_TX_IDLE || n == 0 || n > M17_PKT_MAX - 2u)
		return false;
	memcpy(e->tx_pkt_buf, data, n);
	e->tx_pkt_len = m17_pkt_seal(e->tx_pkt_buf, n);
	e->tx_pkt_dst = dst;
	e->tx_pkt = e->tx_pkt_len != 0;
	return e->tx_pkt;
}

bool m17_engine_tx_is_packet(const m17_engine_t *e)
{
	return e->tx_pkt;
}
#endif

air_tx_state_t m17_engine_tx_state(const m17_engine_t *e)
{
	return air_session_tx_state(&e->session);
}

void m17_engine_tx_clear(m17_engine_t *e)
{
	air_session_tx_clear(&e->session);
#if CONFIG_M17_PACKET
	e->tx_pkt = false;	// sent (or cut): the next transmission is voice again
#endif
}

void m17_engine_view(const m17_engine_t *e, m17_engine_view_t *out)
{
	uint8_t seq;

	do {
		seq = e->seq;
		*out = e->view;
	} while ((seq & 1) || seq != e->seq);
	out->tx = (uint8_t)air_session_tx_state(&e->session);
}
