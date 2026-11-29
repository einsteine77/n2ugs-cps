// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Connect Plus listen-only following on the Tier III engine (T3_OPT_CONNECT_PLUS, core/dmr/trunk/cp_pdu): the PDU
// layouts, the hunt and camp without an Aloha, voice channel user grants through the talkgroup filter and the site's
// channel table, the voice-driven hang and return, and the camp kept by an idle control channel.
//
//   make -C tests/host t3CpTest && (cd tests/host && ./t3CpTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/t3_ms.h"
#include "dmr/trunk/cp_pdu.h"

static int failures;
static int checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

#define CC		1
#define TG_FIRE		500129u		// in the channel's RX group list
#define TG_AMR		512702u		// in the list too
#define TG_TRUCKS	506501u		// not in the list
#define SRC		1234567u

static uint32_t T;
static t3_act_t last;
static int ntune;

// A Seneca One-like site: seven carriers, the first three control capable
static const t3_chan_t site[] = {
	{ 2, T3_CC_ANY, 424425000u, 424425000u },
	{ 3, T3_CC_ANY, 424625000u, 424625000u },
	{ 4, T3_CC_ANY, 424712500u, 424712500u },
	{ 5, T3_CC_ANY, 424900000u, 424900000u },
	{ 6, T3_CC_ANY, 424662500u, 424662500u },
	{ 7, T3_CC_ANY, 424575000u, 424575000u },
	{ 10, T3_CC_ANY, 424675000u, 424675000u },
};

static t3_cfg_t cfg;

static void poll_all(t3_ms_t *ms)
{
	t3_act_t a;
	while (t3_ms_poll(ms, T, &a)) {
		last = a;
		if (a.type == T3_ACT_TUNE) {
			ntune++;
		}
		CHECK(a.type != T3_ACT_SEND, "a Connect Plus site never gets a transmission");
	}
}

static void adv(t3_ms_t *ms, uint32_t ms_)
{
	for (uint32_t t = 0; t < ms_; t += 10) {
		T += 10;
		poll_all(ms);
	}
}

static void csbk(t3_ms_t *ms, uint8_t slot, uint8_t cc, uint8_t d[T3_CSBK_BYTES])
{
	t3_crc_append(d, T3_CRC_MASK_CSBK);
	t3_ms_rx(ms, T, slot, T3_DT_CSBK, cc, d);
	poll_all(ms);
}

static void neighbor(t3_ms_t *ms, uint8_t cc)
{
	uint8_t d[T3_CSBK_BYTES];
	cp_csbk_build(CP_OP_NEIGHBOR, d);
	csbk(ms, 1, cc, d);
}

static void voice_user(t3_ms_t *ms, uint32_t tg, uint8_t lsn)
{
	uint8_t d[T3_CSBK_BYTES];
	cp_voice_user_build(SRC, tg, lsn, d);
	csbk(ms, 1, CC, d);
}

static void bursts(t3_ms_t *ms, uint8_t slot, uint8_t cls, uint32_t dur)
{
	for (uint32_t t = 0; t < dur; t += 60) {
		adv(ms, 60);
		t3_ms_cp_burst(ms, T, slot, CC, cls);
		poll_all(ms);
	}
}

static void setup(void)
{
	memset(&cfg, 0, sizeof(cfg));
	cfg.own_id = 3100001u;
	cfg.auth.net = 171;
	cfg.plan.table = site;
	cfg.plan.ntable = sizeof(site) / sizeof(site[0]);
	for (uint8_t i = 0; i < 3; i++) {
		cfg.ctrl[i] = site[i];
		cfg.ctrl[i].cc = CC;
	}
	cfg.nctrl = 3;
	cfg.tg[0] = (t3_tg_t){ TG_FIRE, T3_TG_LISTEN };
	cfg.tg[1] = (t3_tg_t){ TG_AMR, T3_TG_LISTEN };
	cfg.ntg = 2;
	cfg.opts = T3_OPT_CONNECT_PLUS | T3_OPT_LISTEN_ONLY | T3_OPT_NO_ROAM;
	T = 1000;
	ntune = 0;
	memset(&last, 0, sizeof(last));
}

// The first control-capable carrier is silent, the second is the control channel
static void camp(t3_ms_t *ms)
{
	t3_ms_start(ms, &cfg, T);
	poll_all(ms);
	CHECK(last.chan.rx_hz == 424425000u && last.slot == 0, "first candidate, got %u", last.chan.rx_hz);
	adv(ms, T3_DWELL_MS + 20);
	CHECK(last.chan.rx_hz == 424625000u, "second candidate, got %u", last.chan.rx_hz);
	adv(ms, 100);
	neighbor(ms, CC);
	CHECK(ms->state == T3_HUNT, "one CSBK isn't enough to camp");
	adv(ms, 60);
	neighbor(ms, CC);
	CHECK(ms->state == T3_CAMPED && ms->confirmed, "camped on the control channel, state %d", ms->state);
	CHECK(ms->tscc.rx_hz == 424625000u && ms->tscc.cc == CC, "the control channel kept");
}

static void test_pdu(void)
{
	uint8_t d[T3_CSBK_BYTES];
	cp_csbk_t c;
	for (uint8_t lsn = 1; lsn <= 20; lsn++) {
		cp_voice_user_build(SRC, TG_FIRE, lsn, d);
		CHECK(cp_csbk_parse(d, &c) && c.op == CP_OP_VOICE_USER, "parse lsn %u", lsn);
		CHECK(c.lsn == lsn && c.lcn == (lsn - 1u) / 2u + 1u && c.slot == (lsn - 1u) % 2u + 1u,
		      "lsn %u -> lcn %u slot %u", lsn, c.lcn, c.slot);
		CHECK(c.src == SRC && c.dst == TG_FIRE, "addresses");
	}
	// LSN 9: LCN 5 slot 1; LSN 20: LCN 10 slot 2
	cp_voice_user_build(SRC, TG_FIRE, 9, d);
	cp_csbk_parse(d, &c);
	CHECK(c.lcn == 5 && c.slot == 1, "lsn 9");
	d[1] = 0x10;	// Capacity Plus FID: not ours
	CHECK(!cp_csbk_parse(d, &c), "another FID");
	// Two Voice Channel User CSBKs captured on the air (as published in DSD-FME's dmr_csbk.c), CRC included
	static const uint8_t group_call[12] = { 0x83, 0x06, 0x01, 0xB9, 0xDA, 0x00, 0x04, 0xC0, 0x28, 0x02, 0xAA, 0xFF };
	static const uint8_t private_call[12] = { 0x83, 0x06, 0x02, 0x4D, 0xE7, 0x01, 0xD0, 0x77, 0x10, 0x03, 0xC2, 0xCA };
	CHECK(t3_crc_ok(group_call, T3_CRC_MASK_CSBK), "a real Connect Plus CSBK passes the standard CSBK CRC");
	CHECK(t3_crc_ok(private_call, T3_CRC_MASK_CSBK), "and the other");
	CHECK(cp_csbk_parse(group_call, &c) && c.src == 113114u && c.dst == 1216u && c.lcn == 2 && c.slot == 2 &&
	      c.opt == CP_CALL_GROUP, "group: src %u tg %u lcn %u slot %u", c.src, c.dst, c.lcn, c.slot);
	CHECK(cp_csbk_parse(private_call, &c) && c.src == 151015u && c.dst == 118903u && c.lcn == 1 && c.slot == 1 &&
	      c.opt == CP_CALL_PRIVATE, "private: lcn %u slot %u", c.lcn, c.slot);
	cp_slc_t s;
	uint32_t slc = (uint32_t)CP_SLCO_CONTROL << 24 | 171u << 12 | 1u << 4;
	CHECK(cp_slc_parse(slc, &s) && s.control && s.network == 171 && s.site == 1, "control short LC");
	CHECK(!cp_slc_parse(2u << 24, &s), "a Tier III short LC");
}

static void test_hunt_and_follow(void)
{
	setup();
	t3_ms_t ms;
	camp(&ms);

	// Another site's color code on the hunted channel: not ours
	voice_user(&ms, TG_TRUCKS, 9);
	CHECK(ms.state == T3_CAMPED, "a talkgroup not in the list isn't followed");
	CHECK(ms.st.cp_grants == 1, "grant counted");

	// A listed talkgroup on LSN 9 = LCN 5 slot 1 (424.900)
	int before = ntune;
	voice_user(&ms, TG_FIRE, 9);
	CHECK(ms.state == T3_FOLLOW && ntune == before + 1, "followed");
	CHECK(last.chan.rx_hz == 424900000u && last.slot == 1 && last.payload && last.chan.cc == CC,
	      "LCN 5 slot 1, got %u slot %u cc %u", last.chan.rx_hz, last.slot, last.chan.cc);

	// Voice holds the call; idle bursts don't
	bursts(&ms, 1, T3_CPB_VOICE, 3000);
	CHECK(ms.state == T3_FOLLOW, "voice keeps the call");
	bursts(&ms, 2, T3_CPB_VOICE, 600);
	CHECK(ms.state == T3_FOLLOW, "the other slot is ignored, the gap not yet run out");
	// The terminator; the reply comes inside the hang
	adv(&ms, 60);
	t3_ms_cp_burst(&ms, T, 1, CC, T3_CPB_END);
	bursts(&ms, 1, T3_CPB_OTHER, T3_CP_HANG_MS - 500);
	CHECK(ms.state == T3_FOLLOW, "waiting for the reply");
	bursts(&ms, 1, T3_CPB_VOICE, 1200);
	CHECK(ms.state == T3_FOLLOW, "the reply on the same channel");
	// End: idle bursts in the hang don't hold it
	adv(&ms, 60);
	t3_ms_cp_burst(&ms, T, 1, CC, T3_CPB_END);
	bursts(&ms, 1, T3_CPB_OTHER, T3_CP_HANG_MS + 120);
	CHECK(ms.state == T3_CAMPED, "back after the hang, state %d", ms.state);
	CHECK(last.chan.rx_hz == 424625000u && last.slot == 0 && !last.payload, "back on the control channel");

	// The control channel still repeats the call's grant for a moment: not followed again at once
	adv(&ms, 100);
	voice_user(&ms, TG_FIRE, 9);
	CHECK(ms.state == T3_CAMPED, "the call just left isn't followed again at once");
	adv(&ms, T3_CP_REGRANT_MS);
	voice_user(&ms, TG_FIRE, 9);
	CHECK(ms.state == T3_FOLLOW, "a new call on the same channel later is");

	// Voice that stops without a terminator (a fade) returns after the gap
	bursts(&ms, 1, T3_CPB_VOICE, 600);
	adv(&ms, T3_CP_VOICE_GAP_MS + 20);
	CHECK(ms.state == T3_CAMPED, "the gap returns, state %d", ms.state);

	// A grant into nothing (tuned too late): back after the gap from the tune
	adv(&ms, T3_CP_REGRANT_MS + 100);
	voice_user(&ms, TG_AMR, 20);
	CHECK(ms.state == T3_FOLLOW && last.chan.rx_hz == 424675000u && last.slot == 2, "LCN 10 slot 2");
	adv(&ms, T3_CP_VOICE_GAP_MS + 20);
	CHECK(ms.state == T3_CAMPED, "nothing heard: back");

	// A grant to a logical channel the table lacks
	adv(&ms, 100);
	voice_user(&ms, TG_FIRE, 17);	// LCN 9: not programmed
	CHECK(ms.state == T3_CAMPED && ms.st.unmapped == 1 && ms.st.last_unmapped == 9, "unmapped LCN 9 counted");
}

static void test_monitor(void)
{
	setup();
	cfg.opts |= T3_OPT_MONITOR;
	t3_ms_t ms;
	camp(&ms);
	voice_user(&ms, TG_TRUCKS, 11);
	CHECK(ms.state == T3_FOLLOW && last.chan.rx_hz == 424662500u, "monitor follows any talkgroup (LCN 6)");
}

static void test_camp_kept(void)
{
	setup();
	t3_ms_t ms;
	camp(&ms);
	// An idle control channel: idle bursts in our color code, no CSBK, well past T_Nosig
	bursts(&ms, 1, T3_CPB_OTHER, T3_NOSIG_MS * 3);
	CHECK(ms.state == T3_CAMPED, "idle bursts keep the camp");
	// The control channel moved: the carrier now carries voice only. That doesn't hold the camp
	bursts(&ms, 1, T3_CPB_VOICE, T3_NOSIG_MS + 200);
	CHECK(ms.state == T3_HUNT, "voice alone doesn't: hunting again, state %d", ms.state);
	CHECK(last.chan.rx_hz == 424625000u, "the lost control channel tried first");
}

static void test_private_not_followed(void)
{
	setup();
	cfg.opts |= T3_OPT_MONITOR;
	t3_ms_t ms;
	camp(&ms);
	uint8_t d[T3_CSBK_BYTES];
	cp_voice_user_build(SRC, TG_FIRE, 9, d);
	d[9] = CP_CALL_PRIVATE;
	csbk(&ms, 1, CC, d);
	CHECK(ms.state == T3_CAMPED, "a private call isn't followed, even in monitor");
}

static void test_wrong_site(void)
{
	setup();
	t3_ms_t ms;
	t3_ms_start(&ms, &cfg, T);
	poll_all(&ms);
	adv(&ms, 100);
	// A neighbor site on the same frequency in another color code, and a Tier III CSBK: never a camp
	for (int i = 0; i < 6; i++) {
		neighbor(&ms, 7);
		adv(&ms, 60);
	}
	uint8_t d[T3_CSBK_BYTES] = { 0x80u | 25u, 0 };
	csbk(&ms, 1, CC, d);
	adv(&ms, 60);
	csbk(&ms, 1, CC, d);
	CHECK(ms.state == T3_HUNT, "another color code or FID 0 doesn't camp");
	// A corrupted CSBK in our color code
	uint8_t bad[T3_CSBK_BYTES];
	cp_csbk_build(CP_OP_NEIGHBOR, bad);
	t3_crc_append(bad, T3_CRC_MASK_CSBK);
	bad[4] ^= 0x10;
	for (int i = 0; i < 3; i++) {
		t3_ms_rx(&ms, T, 1, T3_DT_CSBK, CC, bad);
		adv(&ms, 60);
	}
	CHECK(ms.state == T3_HUNT && ms.st.crc_bad == 3, "bad CRC ignored");
}

int main(void)
{
	test_pdu();
	test_hunt_and_follow();
	test_monitor();
	test_camp_kept();
	test_private_not_followed();
	test_wrong_site();
	printf("t3CpTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
