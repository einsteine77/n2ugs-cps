/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 N2UGS */
// The radio core around a Phase 2 stretch: who holds the modem, the audio and the vocoder, what PTT does, and what an
// encrypted call lets through. Included by test_tdma_receive.inc, whose site and tap it uses

#define P2R_SYSID	0x3A5u
#define P2R_TG		1234u
#define P2R_OFFSET	5000000		// the identifiers' transmit offset
static int16_t p2r_call_pcm[P2TA_PCM_MAX], p2r_cc_pcm[P2TA_PCM_MAX];

static bool had_codec;	// codec_present as the tests around these had it

// Channel 3: a system with a Phase 1 control channel, identifier 1 FDMA (0x100A) and 3 TDMA (0x3014), the same carrier.
// tx: its transmit side on; channel 5: P25 conventional
static void p2r_setup(bool tx, uint8_t options)
{
	setup_codeplug_p25();
	add(3, "P25T sys", TS_CC1, RADIO_MODE_DMR, !tx, 2);
	chans[3].kind = CODEPLUG_KIND_P25_TRUNK;
	add(5, "P25 simp", 446100000, RADIO_MODE_P25, false, 2);
	memset(&stored_trunk, 0, sizeof stored_trunk);
	stored_trunk.sys = (p25_tsys_t){ .wacn = TS_WACN, .sysid = P2R_SYSID, .cc_nac = P25_NAC_ANY, .options = options };
	stored_trunk.unit_id = 4321;
	stored_trunk.talk_group = P2R_TG;
	stored_trunk.ctl_count = 1;
	stored_trunk.ctl[0] = (p25_ctl_t){ .chan = 0x1001, .rx_hz = TS_CC1 };
	stored_trunk.iden_set = 1u << 1 | 1u << 3;
	stored_trunk.iden[1] = (p25_iden_t){ .base_hz = TS_BASE, .spacing_hz = 12500, .tx_offset_hz = P2R_OFFSET,
					     .type = P25_IDEN_FDMA };
	stored_trunk.iden[3] = (p25_iden_t){ .base_hz = TS_BASE, .spacing_hz = 12500, .tx_offset_hz = P2R_OFFSET,
					     .type = P25_IDEN_TDMA, .slots = 2 };
	stored_trunk.listen_only = !tx;
	stored_trunk.follow_all = true;
	memset(&site, 0, sizeof site);
	site.cc_hz = TS_CC1;
	site.cc_in_hz = TS_CC1 + P2R_OFFSET;
	site.voice_hz = TS_VOICE;
	site.sysid = P2R_SYSID;
	site.on = true;
	memset(p2_test_play, 0, sizeof p2_test_play);
	p2_test_open_fails = 0;
	start();
	aud.feed = true;
	had_codec = codec_present;
	codec_present = true;
	sm.codec = true;
	req(RREQ_ZONE_POS, 2);
	run(1500);
	CHECK(sm.view.p25.trunk == RADIO_P25_TRUNK_CONTROL && !sm.view.p25.phase2 && fair[0].open && !p2_test_receiving);
}

static void p2r_end(void)
{
	req(RREQ_ZONE_POS, 0);
	site.on = false;
	site.sysid = 0;
	memset(p2_test_play, 0, sizeof p2_test_play);
	far_stop();
	CHECK(!p2_test_receiving && p2_test_starts == p2_test_stops && p2_test_conflicts == 0);
	codec_present = had_codec;
}

// What the voice channel carries (p2ta_call's enc), heard from its start each time the tap starts
static void p2r_signal(unsigned sfs, unsigned enc)
{
	p2ta_call(0, TS_WACN, P2R_SYSID, TS_NAC, P2R_TG, 4321, sfs, enc);
	p2_test_play[0].n = p2ta_render(p2r_call_pcm);
	p2_test_play[0].pcm = p2r_call_pcm;
	p2_test_play[0].hz = TS_VOICE;
}

// The grant, until the radio is on the voice channel with the tap running
static void p2r_grant(void)
{
	site.grant_tg = P2R_TG;
	site.grant_ch = 0x3014;
	for (unsigned i = 0; i < 100 && !p2_test_receiving; i++)
		run(5);
	site.grant_tg = 0;
	CHECK(p2_test_receiving && hw.rx_hz == TS_VOICE && !fair[0].open);
	CHECK(sm.view.p25.trunk == RADIO_P25_TRUNK_VOICE && sm.view.p25.phase2 && sm.view.p25.tuned_hz == TS_VOICE);
}

static void p2r_play(void)	// ... and the clear call plays
{
	const radio_p25_view_t *v = &sm.view.p25;

	p2r_grant();
	for (unsigned i = 0; i < 280 && !(v->flags & RADIO_P25_PLAYED); i++)
		run(5);
	run(100);
	CHECK((v->flags & (RADIO_P25_RX | RADIO_P25_PLAYED | RADIO_P25_ENC)) == (RADIO_P25_RX | RADIO_P25_PLAYED));
	CHECK(sm.view.state == RS_RX && v->dst == P2R_TG && v->src == 4321 && v->nac == TS_NAC && aud.started && aud.pcm);
	CHECK(ambeVoiceStreaming() && !p25VoiceStreaming());
}

static void p2r_phase1_call(void)
{
	const radio_p25_view_t *v = &sm.view.p25;
	p25_voice_stats_t a, b;

	p25VoiceGetStats(&a);
	far_begin(TS_NAC, 1001, false, 77);
	site.grant_tg = 77;
	site.grant_ch = 0x100A;
	CHECK(p25_engine_tx_prepare(&far_eng) && p25_engine_tx_go(&far_eng));
	far_tx = true;
	run(900);
	site.grant_tg = 0;
	CHECK(hw.rx_hz == TS_VOICE && v->trunk == RADIO_P25_TRUNK_VOICE && !v->phase2 && !p2_test_receiving && fair[0].open);
	CHECK((v->flags & RADIO_P25_PLAYED) && v->dst == 77 && v->src == 1001 && p25VoiceStreaming() && !ambeVoiceStreaming());
	p25_engine_tx_stop(&far_eng);
	run(2300);
	p25VoiceGetStats(&b);
	CHECK(!far_tx && b.rx_frames > a.rx_frames && b.rx_calls == a.rx_calls + 1);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && hw.rx_hz == TS_CC1 && sm.view.state == RS_IDLE);
}

// Phase 1 control, a Phase 2 call, and back, the engine's open failing the first times: tried again until it opens,
// before the follower gives the control channel up; then both kinds of call work
static void test_p25_tdma_reopen(void)
{
	const radio_p25_view_t *v = &sm.view.p25;
	radio_p25_stats_t st;

	p2r_setup(false, 0);
	p2r_signal(4, 0);
	for (unsigned fails = 0; fails <= 12; fails += 6) {
		p2r_play();
		p2_test_open_fails = fails;
		p2_test_opens_failed = 0;
		radio_p25_reset_stats();
		for (unsigned i = 0; i < 600 && hw.rx_hz != TS_CC1; i++)
			run(5);
		CHECK(hw.rx_hz == TS_CC1 && !p2_test_receiving && !aud.pcm && !ambeVoiceStreaming());
		run(400);
		CHECK(p2_test_opens_failed == fails && p2_test_open_fails == 0 && fair[0].open);
		CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && !v->phase2 && sm.view.state == RS_IDLE && v->heard_nac == TS_NAC);
		run(1500);
		radio_p25_stats(&st);
		CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && st.trunk_retunes == 1);	// the control channel never lost
		p2r_phase1_call();
	}
	// It never opens: the follower hunts, nothing breaks, and it is back once it can
	p2r_play();
	p2_test_open_fails = 100000;
	run(4000);
	CHECK(v->trunk != RADIO_P25_TRUNK_VOICE && !fair[0].open && sm.view.state == RS_IDLE);
	p2_test_open_fails = 0;
	run(6000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && fair[0].open);
	p2r_phase1_call();
	p2r_end();
}

// The channel changed in the middle of a Phase 2 call: the tap, the audio and the vocoder are free for an FM channel, a
// DMR one and a P25 one (whose voice path runs in the vocoder's memory), and for the trunked one again
static void test_p25_tdma_leave(void)
{
	ambe_voice_stats_t a, b;

	p2r_setup(false, 0);
	p2r_signal(8, 0);
	for (unsigned to = 0; to < 3; to++) {
		static const uint8_t pos[3] = { 0, 3, 4 };
		p2r_play();
		uint32_t lent = lends;
		req(RREQ_ZONE_POS, pos[to]);
		CHECK(!p2_test_receiving && p2_test_starts == p2_test_stops && !aud.pcm && !ambeVoiceStreaming());
		CHECK(!sm.view.p25.phase2 && !(sm.view.p25.flags & (RADIO_P25_RX | RADIO_P25_PLAYED)) && sm.view.state == RS_IDLE);
		run(100);
		if (to == 0) {
			CHECK(sm.view.ch.mode == RADIO_MODE_FM && hw_mode == RADIO_MODE_FM && !radio_p25_running() && !aud.started);
			rx_signal(20, true);
			run(200);
			CHECK(sm.view.state == RS_RX);
			rx_signal(120, true);
			run(500);
		} else if (to == 1) {
			CHECK(sm.view.ch.mode == RADIO_MODE_DMR && sm.dmr_running && !radio_p25_running());
			ambeVoiceGetStats(&a);
			hear_call(true, 201, 9995555, 2, 2, true);
			run(300);
			ambeVoiceGetStats(&b);
			CHECK(b.rx_calls == a.rx_calls + 1 && b.rx_frames >= a.rx_frames + 30 && !aud.pcm);
		} else {
			site.on = false;
			CHECK(sm.view.ch.mode == RADIO_MODE_P25 && radio_p25_running() && !radio_p25_trunked() && lends == lent + LENDS);
			far_begin(P25_NAC_DEFAULT, 1001, false, 5);
			CHECK(p25_engine_tx_prepare(&far_eng) && p25_engine_tx_go(&far_eng));
			far_tx = true;
			run(800);
			CHECK((sm.view.p25.flags & RADIO_P25_PLAYED) && sm.view.p25.dst == 5 && p25VoiceStreaming());
			p25_engine_tx_stop(&far_eng);
			run(900);
			site.on = true;
		}
		uint32_t lent2 = lends;
		req(RREQ_ZONE_POS, 2);
		run(1500);
		CHECK(sm.view.p25.trunk == RADIO_P25_TRUNK_CONTROL && lends == lent2);	// its own memory: the vocoder keeps its own
	}
	// The engine's end itself (dmr_end's path when something else takes the modem), then the same channel again
	p2r_play();
	radio_p25_end();
	CHECK(!p2_test_receiving && p2_test_starts == p2_test_stops && !radio_p25_running() && !aud.pcm && !ambeVoiceStreaming());
	radio_p25_end();
	radio_p25_retuned();
	CHECK(!radio_p25_tx_prepare() && !radio_p25_trunk_tx());
	req(RREQ_ZONE_POS, 0);
	// Left with the tap not yet started (the modem busy): nothing starts it later
	req(RREQ_ZONE_POS, 2);
	run(1500);
	p2_test_busy = 100;
	site.grant_tg = P2R_TG;
	site.grant_ch = 0x3014;
	for (unsigned i = 0; i < 100 && hw.rx_hz != TS_VOICE; i++)
		run(5);
	site.grant_tg = 0;
	run(10);
	CHECK(hw.rx_hz == TS_VOICE && !p2_test_receiving);
	req(RREQ_ZONE_POS, 0);
	p2_test_busy = 0;
	run(500);
	CHECK(!p2_test_receiving && hw_mode == RADIO_MODE_FM);
	p2r_end();
}

static bool p2r_ptt(void)	// PTT held a while: true when nothing keyed and it was denied
{
	int keyed = hw.tx_calls;
	uint32_t begins = fair[0].begins;
	req(RREQ_PTT, 1);
	bool denied = sm.view.state == RS_TX_DENIED && !hw.keyed;
	run(300);
	CHECK(!hw.keyed && !radio_p25_tx_prepare() && !radio_p25_tx_go());
	req(RREQ_PTT, 0);
	return denied && hw.tx_calls == keyed && fair[0].begins == begins && !hw.keyed;
}

// PTT on a system whose transmit side is on: never keyed during a Phase 2 call, nor for a Phase 2 voice channel
// granted to us; Phase 1 signaling goes on
static void test_p25_tdma_ptt_refused(void)
{
	const radio_p25_view_t *v = &sm.view.p25;

	p2r_setup(true, 0);
	run(3000);
	CHECK(v->treg == P25_REG_READY && site.reg_rx >= 1 && site.aff_rx == 1 && radio_p25_trunk_tx());
	p2r_signal(8, 0);
	p2r_play();
	CHECK(!radio_p25_trunk_tx() && p2r_ptt());
	CHECK(p2_test_receiving && hw.rx_hz == TS_VOICE);	// ... and the call goes on
	run(300);
	CHECK(v->flags & RADIO_P25_PLAYED);
	// PTT right as the call ends and the engine is not open yet
	p2_test_open_fails = 40;
	for (unsigned i = 0; i < 1000 && hw.rx_hz != TS_CC1; i++)
		run(5);
	CHECK(!fair[0].open && p2r_ptt());
	p2_test_open_fails = 0;
	run(1000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && fair[0].open && radio_p25_trunk_tx());

	// A request, and the site grants us a Phase 2 channel: only the request itself was sent
	site.req_ch = 0x3014;
	int keyed = hw.tx_calls;
	uint16_t asked = site.req_rx;
	req(RREQ_PTT, 1);
	run(1500);
	CHECK(site.req_rx == asked + 1 && hw.tx_calls == keyed + 1 && hw.tx_hz == site.cc_in_hz && !hw.keyed);
	CHECK(sm.view.state == RS_TX_DENIED && !(v->tx == AIR_TX_ON));
	req(RREQ_PTT, 0);
	site.req_ch = 0;
	run(2500);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && hw.tx_calls == keyed + 1 && fair[0].keyed_violations == 0);
	p2r_end();
}

// A Phase 2 grant heard just before a signaling burst was keyed: the burst ends and the transmitter goes off before
// the engine is closed for the call
static void test_p25_tdma_tx_race(void)
{
	const radio_p25_view_t *v = &sm.view.p25;

	p2r_setup(true, 0);
	req(RREQ_ZONE_POS, 0);
	p2r_signal(4, 0);
	site.grant_at_key = true;	// (its grant: none on the control channel itself, which would be followed first)
	site.ans_reg = SITE_ANS_NONE;
	int keyed = hw.tx_calls;
	req(RREQ_ZONE_POS, 2);
	for (unsigned i = 0; i < 1000 && site.grant_at_key; i++)
		run(5);
	CHECK(!site.grant_at_key && hw.tx_calls == keyed + 1);
	run(300);
	CHECK(!hw.keyed && !sm.air_tx && p2_test_receiving && v->trunk == RADIO_P25_TRUNK_VOICE);
	run(700);
	CHECK((v->flags & RADIO_P25_PLAYED) && sm.view.state == RS_RX);
	run(3000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && fair[0].open && fair[0].keyed_violations == 0);
	p2r_end();
}

// Encrypted Phase 2 calls: nothing into the voice path, the speaker route never on; held they show as encrypted, and a
// system that skips them leaves
static void test_p25_tdma_encrypted(void)
{
	static const unsigned encs[] = { P2TA_ENC_ALL, P2TA_ENC_ALL | P2TA_NO_PTT, P2TA_ENC_ESS | P2TA_NO_PTT };
	const radio_p25_view_t *v = &sm.view.p25;
	ambe_voice_stats_t a, b;

	for (unsigned skip = 0; skip < 2; skip++) {
		p2r_setup(false, skip ? P25_TSYS_SKIP_ENC : 0);
		for (unsigned i = 0; i < sizeof encs / sizeof *encs; i++) {
			p2r_signal(6, encs[i]);
			ambeVoiceGetStats(&a);
			p2r_grant();
			bool pcm = false, played = false, shown = false;
			for (unsigned t = 0; t < 1400; t += 10) {
				run(10);
				pcm |= aud.pcm;
				played |= (v->flags & RADIO_P25_PLAYED) != 0;
				shown |= (v->flags & RADIO_P25_ENC) != 0;
			}
			if (!skip) {
			CHECK(p2_test_receiving && v->trunk == RADIO_P25_TRUNK_VOICE);
				CHECK((v->flags & RADIO_P25_RX) && (v->flags & RADIO_P25_ENC) && v->enc_alg == 0x84);
				CHECK(v->src == 4321 && v->dst == P2R_TG && sm.view.state == RS_RX && !hw.led[LED_GREEN]);
			} else {
				CHECK(!p2_test_receiving && v->trunk == RADIO_P25_TRUNK_CONTROL && hw.rx_hz == TS_CC1);
			}
			ambeVoiceGetStats(&b);
			CHECK(b.rx_in == a.rx_in && b.rx_frames == a.rx_frames && !pcm && !played && (skip || shown));
			run(4500);
			CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && sm.view.state == RS_IDLE && !(v->flags & RADIO_P25_RX));
			// A clear call after it plays, with nothing of the last one's marks
			p2r_signal(4, 0);
			p2r_play();
			run(3500);
			CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL);
		}
#if CONFIG_AIR_AES
		// An encrypted Phase 1 call before a clear Phase 2 one: its marks are not that one's (p2r_play looks)
		static const uint8_t key[32] = { 1, 2, 3 };
		far_key = key;
		far_begin(TS_NAC, 1001, false, 77);
		site.grant_tg = 77;
		site.grant_ch = 0x100A;
		CHECK(p25_engine_tx_prepare(&far_eng) && p25_engine_tx_go(&far_eng));
		far_tx = true;
		bool enc = false;
		for (unsigned i = 0; i < 180; i++) {
			run(5);
			enc |= (v->flags & RADIO_P25_ENC) != 0;
		}
		CHECK(enc);
		site.grant_tg = 0;
		p25_engine_tx_stop(&far_eng);
		run(2300);
		far_key = NULL;
		CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL);
		p2r_play();
#endif
		p2r_end();
	}
}

static void p2r_lcch(uint8_t pdu[P2_LCCH_BYTES], uint8_t op, const p25_tsbk_t *m)
{
	uint8_t b[P25_TSBK_BYTES];

	memset(pdu, 0, P2_LCCH_BYTES);
	pdu[0] = 0x1C;
	pdu[19] = TS_NAC >> 4;
	pdu[20] = (TS_NAC & 15u) << 4;
	p25_tsbk_make(m, b);
	pdu[1] = op;
	memcpy(pdu + 2, b + 2, 8);
}

// A Phase 2 control channel, the transmit side configured: found, held, PTT refused without keying, nothing ever sent;
// a grant on it is followed and the receiver comes back to it. Then the site turns to Phase 1: found again
static void test_p25_tdma_control(void)
{
	const radio_p25_view_t *v = &sm.view.p25;
	uint8_t pdu[3][P2_LCCH_BYTES];
	p25_tsbk_t net = { .kind = P25_TSBK_NET, .u.net = { .lra = 1, .wacn = TS_WACN, .sysid = P2R_SYSID, .ch = 0x1001 } };
	p25_tsbk_t grant = { .kind = P25_TSBK_GRANT, .opcode = P25_OP_GRP_V_GRANT,
			     .u.grant = { .ch = 0x3014, .tg = P2R_TG, .src = 1001 } };

	p2r_setup(true, 0);
	req(RREQ_ZONE_POS, 0);
	p2r_signal(4, 0);
	p2r_lcch(pdu[0], 0x7B, &net);
	p2r_lcch(pdu[1], 0x40, &grant);
	p2ta_control(pdu, 1, 4);
	p2_test_play[1].n = p2ta_render(p2r_cc_pcm);
	p2_test_play[1].pcm = p2r_cc_pcm;
	p2_test_play[1].hz = TS_CC1;
	site.cc_hz = 1;			// nothing in Phase 1 there: noise
	int keyed = hw.tx_calls;
	req(RREQ_ZONE_POS, 2);
	run(3000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && v->phase2 && p2_test_receiving && !fair[0].open && hw.rx_hz == TS_CC1);
	CHECK(v->heard_nac == TS_NAC && sm.view.state == RS_IDLE && !(v->flags & RADIO_P25_TRUNK_TX));
	CHECK(!radio_p25_trunk_tx() && radio_p25_trunk_burst_hz() == 0 && p2r_ptt());
	run(5000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && v->phase2 && hw.tx_calls == keyed && fair[0].begins == 0);
	// A grant: to the voice channel and back
	p2ta_control(pdu, 2, 4);
	(void)p2ta_render(p2r_cc_pcm);
	for (unsigned i = 0; i < 200 && hw.rx_hz != TS_VOICE; i++)
		run(5);
	p2ta_control(pdu, 1, 4);
	(void)p2ta_render(p2r_cc_pcm);
	run(900);
	CHECK(hw.rx_hz == TS_VOICE && v->trunk == RADIO_P25_TRUNK_VOICE && (v->flags & RADIO_P25_PLAYED) && sm.view.state == RS_RX);
	CHECK(p2r_ptt());
	run(3000);
	CHECK(hw.rx_hz == TS_CC1 && v->trunk == RADIO_P25_TRUNK_CONTROL && v->phase2 && !(v->flags & RADIO_P25_RX));
	CHECK(hw.tx_calls == keyed);
	// The same carrier, Phase 1 from now on
	p2_test_play[1].pcm = NULL;
	site.cc_hz = TS_CC1;
	run(4000);
	CHECK(v->trunk == RADIO_P25_TRUNK_CONTROL && !v->phase2 && fair[0].open && !p2_test_receiving);
	p2r_end();
}

// A Phase 1 call on the frequency when the hunt turns to look for a Phase 2 control channel there: the reception ends
// with its engine, the view doesn't keep it
static void test_p25_tdma_stale_call(void)
{
	const radio_p25_view_t *v = &sm.view.p25;

	p2r_setup(false, 0);
	req(RREQ_ZONE_POS, 0);
	site.cc_hz = 1;
	site.voice_hz = TS_CC1;		// the far radio's voice on the control channel's frequency
	p2_test_play[1].pcm = p2r_cc_pcm;	// (nothing of it is heard: another frequency)
	p2_test_play[1].n = 8;
	p2_test_play[1].hz = 1;
	far_begin(TS_NAC, 1001, false, 77);
	CHECK(p25_engine_tx_prepare(&far_eng) && p25_engine_tx_go(&far_eng));
	far_tx = true;
	req(RREQ_ZONE_POS, 2);
	bool heard = false;
	for (unsigned i = 0; i < 1000 && !p2_test_receiving; i++) {
		run(5);
		heard |= (v->flags & RADIO_P25_RX) != 0;
	}
	CHECK(heard && p2_test_receiving);
	run(50);
	CHECK(p2_test_receiving && !(v->flags & (RADIO_P25_RX | RADIO_P25_PLAYED)) && sm.view.state == RS_IDLE);
	CHECK(!hw.led[LED_GREEN] && !aud.started);
	p25_engine_tx_stop(&far_eng);
	p2r_end();
}

// The voice at a real call's pace: 4 frames every 60 ms, then none for 120 ms, wherever its cycle starts in the
// superframe, and samples that come 32 ms at a time. The voice queue holds them all; only the end is cut a little
static void test_p25_tdma_pace(void)
{
	ambe_voice_stats_t a, b;

	p2r_setup(false, 0);
	for (unsigned k = 0; k < 10; k++) {
		p2_test_halves = k >= 5;
		p2ta_first = 2 * (k % 5);
		p2r_signal(6, 0);
		run(5 * (k % 4));
		ambeVoiceGetStats(&a);
		p2r_play();
		for (unsigned i = 0; i < 800 && hw.rx_hz != TS_CC1; i++)
			run(5);
		run(500);
		ambeVoiceGetStats(&b);
		CHECK(b.rx_in - a.rx_in >= 96 && b.rx_overflows == a.rx_overflows && b.rx_underruns - a.rx_underruns <= 3);
		CHECK((b.rx_in - a.rx_in) - (b.rx_frames - a.rx_frames) <= 3);
		run(1500);
	}
	p2_test_halves = false;
	p2ta_first = 0;
	p2r_end();
}

static void test_p25_tdma_radio(void)
{
	// The read that gives the time with the samples is the one used where the board has it
	p2_test_plain_reads = p2_test_timed_reads = 0;
	test_p25_tdma_receive_case(0, 0, 70);
	CHECK(p2_test_plain_reads != 0 && p2_test_timed_reads == 0);
	p2_test_plain_reads = 0;
	p2_test_tap.rx_read_timed = p2_test_read_timed;
	test_p25_tdma_receive_case(0, 0, 70);
	test_p25_tdma_receive_case(479, 120, 5);
	CHECK(p2_test_plain_reads == 0 && p2_test_timed_reads != 0);
	p2_test_offset_ms = p2_test_delay_ms = 0;
	far_stop();

	// (the rest as on the DM-32UV, with it)
	test_p25_tdma_reopen();
	test_p25_tdma_leave();
	test_p25_tdma_pace();
	test_p25_tdma_ptt_refused();
	test_p25_tdma_tx_race();
	test_p25_tdma_encrypted();
	test_p25_tdma_control();
	test_p25_tdma_stale_call();
	p2_test_tap.rx_read_timed = NULL;
}
