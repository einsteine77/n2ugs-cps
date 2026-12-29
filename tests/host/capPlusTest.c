// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Capacity Plus listen-only following (core/dmr/trunk/capplus.{h,c}) through the Tier III engine that holds it
// (T3_OPT_CAPACITY_PLUS): the PDU layouts, the hunt for the rest channel, moving with it, joining a call from its
// header and from the site status, what is played, and coming back.
//
//   make -C tests/host capPlusTest && (cd tests/host && ./capPlusTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/t3_ms.h"

static int failures;
static int checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define CC	5
#define TG_A	10u		// in the channel's list
#define TG_B	20u		// in the list too
#define TG_X	30u		// not
#define OWN	1201u
#define SRC	4660u

static uint32_t T;
static t3_act_t last;
static int ntune;
static t3_cfg_t cfg;
static t3_ms_t ms;

// Repeaters 1, 2 and 4 (LSNs 1-4, 7, 8); the last entry's LCN is no repeater's
static const t3_chan_t site[] = {
	{ 1, CC, 461000000u, 466000000u },
	{ 2, CC, 462000000u, 467000000u },
	{ 4, CC, 464000000u, 469000000u },
	{ 40, CC, 465000000u, 470000000u },
};

static void poll_all(void)
{
	t3_act_t a;
	while (t3_ms_poll(&ms, T, &a)) {
		CHECK(a.type == T3_ACT_TUNE);		// never a transmission
		last = a;
		ntune++;
	}
}

static void adv(uint32_t d)
{
	for (uint32_t t = 0; t < d; t += 10) {
		T += 10;
		poll_all();
	}
}

static bool at(uint8_t rep, uint8_t slot) { return last.chan.lcn == rep && last.slot == slot; }

static void start(uint16_t opts)
{
	memset(&cfg, 0, sizeof(cfg));
	cfg.own_id = OWN;
	cfg.plan.table = site;
	cfg.plan.ntable = 4;
	cfg.ctrl[0] = site[0];
	cfg.nctrl = 1;
	cfg.tg[0] = (t3_tg_t){ TG_A, T3_TG_LISTEN };
	cfg.tg[1] = (t3_tg_t){ TG_B, T3_TG_LISTEN };
	cfg.ntg = 2;
	cfg.opts = (uint16_t)(T3_OPT_CAPACITY_PLUS | T3_OPT_LISTEN_ONLY | T3_OPT_NO_ROAM | opts);
	T = 1000;
	ntune = 0;
	memset(&last, 0, sizeof(last));
	t3_ms_start(&ms, &cfg, T);
	poll_all();
}

static void slc_rest(uint8_t lsn)
{
	t3_ms_slc(&ms, T, 0x0F100000u | ((uint32_t)lsn << 8) | 0x08u);
	poll_all();
}

static void csbk(uint8_t slot, uint8_t cc, uint8_t *d)
{
	t3_crc_append(d, T3_CRC_MASK_CSBK);
	t3_ms_rx(&ms, T, slot, T3_DT_CSBK, cc, d);
	poll_all();
}

// One block of a site status: segment bits (2 first, 1 last), slot, rest LSN, 7 activity octets
static void status_block(uint8_t seg, uint8_t slot, uint8_t rest, const uint8_t *act)
{
	uint8_t d[T3_CSBK_BYTES] = { 0xBE, 0x10, (uint8_t)((seg << 6) | ((slot - 1u) << 5) | rest) };
	memcpy(&d[3], act, 7);
	csbk(slot, CC, d);
}

static void mk_grant(uint8_t lc[9], uint8_t flco, uint32_t dst, uint32_t src, uint8_t rest)
{
	uint8_t v[9] = { flco, 0x10, 0, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, rest,
			 (uint8_t)(src >> 8), (uint8_t)src };
	memcpy(lc, v, 9);
}

static void mk_voice(uint8_t lc[9], uint8_t flco, uint32_t dst, uint32_t src)
{
	uint8_t v[9] = { flco, 0x10, 0, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, (uint8_t)(src >> 16),
			 (uint8_t)(src >> 8), (uint8_t)src };
	memcpy(lc, v, 9);
}

static bool header(uint8_t slot, const uint8_t lc[9])
{
	bool play = t3_ms_cap_burst(&ms, T, slot, CC, lc, true, false);
	poll_all();
	return play;
}

static bool voice(uint8_t slot, uint8_t cc, const uint8_t *lc)
{
	bool play = t3_ms_cap_burst(&ms, T, slot, cc, lc, false, false);
	poll_all();
	return play;
}

static void talk(uint8_t slot, uint32_t dur)
{
	for (uint32_t t = 0; t < dur; t += 60) {
		adv(60);
		voice(slot, CC, NULL);
	}
}

// Camped with the rest channel on this LSN
static void camp(uint16_t opts, uint8_t lsn)
{
	start(opts);
	adv(100);
	slc_rest(lsn);
	adv(100);
	CHECK(ms.state == T3_CAMPED && at((uint8_t)((lsn + 1) / 2), 0));
}

static void test_parsers(void)
{
	cap_lc_t l;
	uint8_t lc[9];
	mk_grant(lc, 4, 0x123400u | TG_A, SRC, 7);	// the octets before the talkgroup mean something else
	CHECK(cap_lc_parse(lc, &l) && l.group && l.dst == TG_A && l.src == SRC && l.rest == 7);
	cap_lc_std(lc);
	uint8_t want[9];
	mk_voice(want, 0, TG_A, SRC);
	CHECK(memcmp(lc, want, 9) == 0);
	mk_grant(lc, 7, OWN, SRC, 3);
	CHECK(cap_lc_parse(lc, &l) && !l.group && l.dst == OWN && l.src == SRC && l.rest == 3);
	cap_lc_std(lc);
	mk_voice(want, 3, OWN, SRC);
	CHECK(memcmp(lc, want, 9) == 0);
	mk_voice(lc, 32, TG_B, SRC);			// a restricted access site's
	CHECK(cap_lc_parse(lc, &l) && l.group && l.dst == TG_B && l.src == SRC && l.rest == 0);
	mk_voice(lc, 35, OWN, SRC);
	CHECK(cap_lc_parse(lc, &l) && !l.group && l.dst == OWN);
	// Encryption parameters, another maker's, an ETSI talker alias header (FLCO 4 too): left alone
	mk_voice(lc, 33, 1, 2);
	CHECK(!cap_lc_parse(lc, &l));
	mk_voice(lc, 4, 1, 2);
	lc[1] = 0;
	memcpy(want, lc, 9);
	cap_lc_std(lc);
	CHECK(!cap_lc_parse(lc, &l) && memcmp(lc, want, 9) == 0);

	CHECK(cap_slc_rest(0x0F100708u) == 7);
	CHECK(cap_slc_rest(0x0F101108u) == 0 && cap_slc_rest(0x0F060708u) == 0 && cap_slc_rest(0x02100708u) == 0);
}

static void test_hunt(void)
{
	start(0);
	CHECK(ms.state == T3_HUNT && at(1, 0) && ntune == 1);
	adv(2400);
	CHECK(ntune == 1);			// longer than the beacon's 2 s
	adv(300);
	CHECK(at(2, 0) && ntune == 2);
	adv(2700);
	CHECK(at(4, 0));			// 3 isn't in the codeplug, LCN 40 is no repeater
	adv(2700);
	CHECK(at(1, 0));
	// A short LC still from the channel before the retune
	adv(2550);
	slc_rest(7);
	CHECK(at(4, 0) && ms.state == T3_CAMPED);
	start(0);
	adv(20);
	slc_rest(7);
	CHECK(ms.state == T3_HUNT && at(1, 0));
	// A rest channel on a repeater not programmed: noted, the hunt goes on
	adv(100);
	slc_rest(5);
	CHECK(ms.state == T3_HUNT && ms.st.unmapped == 1);
	// Nothing registers, nothing is asked for
	CHECK(!t3_ms_can_talk(&ms));
}

static void test_rest(void)
{
	camp(0, 3);
	CHECK(ms.tscc.lcn == 2);
	uint8_t pre[T3_CSBK_BYTES] = { 0xBD, 0x10, 0, 0, 0, 0, 0, 7 };
	uint8_t nei[T3_CSBK_BYTES] = { 0xBB, 0x10, 1 };
	csbk(1, 9, pre);			// another color code: another site
	CHECK(at(2, 0));
	csbk(1, CC, pre);
	CHECK(at(4, 0));
	csbk(1, CC, nei);			// sooner than the retune settles
	CHECK(at(4, 0));
	adv(100);
	uint8_t bad[T3_CSBK_BYTES];
	memcpy(bad, nei, sizeof(bad));
	t3_crc_append(bad, T3_CRC_MASK_CSBK);
	bad[5] ^= 1;
	t3_ms_rx(&ms, T, 1, T3_DT_CSBK, CC, bad);
	poll_all();
	CHECK(at(4, 0) && ms.st.crc_bad == 1);
	csbk(1, CC, nei);
	CHECK(at(1, 0));
	// Lost: a hunt that begins where the rest channel was
	adv(4900);
	CHECK(ms.state == T3_CAMPED);
	adv(300);
	CHECK(ms.state == T3_HUNT && at(1, 0));
	adv(2700);
	CHECK(at(2, 0));
	// Idle bursts in its color code hold the camp (a modem may report an unchanged short LC once); another's don't
	camp(0, 3);
	for (int i = 0; i < 100; i++) {
		adv(100);
		t3_ms_cap_alive(&ms, T, 1, CC);
	}
	CHECK(ms.state == T3_CAMPED && at(2, 0));
	for (int i = 0; i < 52; i++) {
		adv(100);
		t3_ms_cap_alive(&ms, T, 1, 9);
	}
	CHECK(ms.state == T3_HUNT && at(2, 0));
	// Hunting, they bring it back only on the last rest channel's repeater
	adv(2700);
	CHECK(at(4, 0));
	adv(100);
	t3_ms_cap_alive(&ms, T, 1, CC);
	CHECK(ms.state == T3_HUNT);
	adv(5400);
	CHECK(at(2, 0) && ms.state == T3_HUNT);
	t3_ms_cap_alive(&ms, T, 1, CC);
	CHECK(ms.state == T3_CAMPED);
}

static void test_call(void)
{
	uint8_t lc[9];
	camp(0, 3);
	// A wanted call starts on the rest channel, and its header names the next one: heard at once, no retune to
	// another frequency
	mk_grant(lc, 4, TG_A, SRC, 7);
	CHECK(header(1, lc));
	CHECK(ms.state == T3_FOLLOW && at(2, 1) && ms.call.dst == TG_A && ms.call.src == SRC && ms.call.group &&
	      ms.call.slot == 1 && ms.call.chan.lcn == 2);
	CHECK(header(1, lc));
	adv(60);
	CHECK(voice(1, CC, NULL));
	CHECK(!voice(2, CC, NULL) && !voice(1, 9, NULL));	// the other slot, another color code
	talk(1, 3000);
	CHECK(ms.state == T3_FOLLOW);
	// Its continuation LC, laid out as ETSI's
	mk_voice(lc, 0, TG_A, SRC + 1);
	voice(1, CC, lc);
	CHECK(ms.state == T3_FOLLOW && ms.call.src == SRC + 1);
	// The terminator, repeated through the hang time: the reply's time runs from the first
	for (int i = 0; i < 40; i++) {
		CHECK(t3_ms_cap_burst(&ms, T, 1, CC, NULL, false, true));
		adv(60);
	}
	CHECK(ms.state == T3_FOLLOW);
	adv(1700);
	CHECK(ms.state == T3_CAMPED && at(4, 0) && ms.st.returns == 1);	// where the rest channel went

	// The slot is the one the call is heard on, whatever the rest LSN was
	camp(0, 3);
	mk_grant(lc, 4, TG_A, SRC, 7);
	CHECK(header(2, lc) && at(2, 2) && ms.call.slot == 2);
	// Voice gone without a terminator
	talk(2, 600);
	adv(2400);
	CHECK(ms.state == T3_FOLLOW);
	adv(200);
	CHECK(ms.state == T3_CAMPED);

	// Another talkgroup's call isn't played, and its header moves us to the new rest channel
	camp(0, 3);
	mk_grant(lc, 4, TG_X, SRC, 7);
	CHECK(!header(1, lc) && ms.state == T3_CAMPED && at(4, 0));
	// The user's monitor (every talkgroup)
	camp(T3_OPT_MONITOR, 3);
	CHECK(header(1, lc) && ms.state == T3_FOLLOW);
	// No talkgroup at all is none, not every one
	camp(0, 3);
	cfg.ntg = 0;
	mk_grant(lc, 4, TG_A, SRC, 7);
	CHECK(!header(1, lc) && ms.state == T3_CAMPED);
	// The all-call, 255 in its 8 bits
	camp(0, 3);
	mk_grant(lc, 4, 255, SRC, 7);
	CHECK(!header(1, lc));
	camp(T3_OPT_ALLCALL, 3);
	CHECK(header(1, lc));
	// While hunting, a call heard is as good
	start(0);
	adv(100);
	mk_voice(lc, 0, TG_B, SRC);
	CHECK(header(2, lc) && ms.state == T3_FOLLOW && at(1, 2));
}

static void test_takeover(void)
{
	uint8_t a[9], b[9], x[9];
	mk_grant(a, 4, TG_A, SRC, 7);
	mk_grant(b, 4, TG_B, SRC + 9, 7);
	mk_voice(x, 0, TG_X, SRC + 5);
	// Another talkgroup of ours takes the slot: followed as itself
	camp(0, 3);
	header(1, a);
	CHECK(header(1, b) && ms.state == T3_FOLLOW && ms.call.dst == TG_B && ms.call.src == SRC + 9);
	// One that isn't: its header ends the following, and isn't played
	mk_grant(b, 4, TG_X, SRC, 7);
	CHECK(!header(1, b) && ms.state == T3_CAMPED);
	// By late entry it takes two LCs in a row, an embedded one's check being weak
	camp(0, 3);
	header(1, a);
	adv(60);
	CHECK(voice(1, CC, x) && ms.state == T3_FOLLOW);
	CHECK(!voice(1, CC, x) && ms.state == T3_CAMPED);
	// A new call right after one isn't held off
	camp(0, 3);
	header(1, a);
	talk(1, 600);
	adv(2600);
	CHECK(ms.state == T3_CAMPED && at(4, 0));
	adv(100);
	mk_grant(a, 4, TG_A, SRC, 1);
	CHECK(header(1, a) && ms.state == T3_FOLLOW && at(4, 1));
}

static void test_private(void)
{
	uint8_t lc[9];
	mk_grant(lc, 7, OWN, SRC, 7);
	camp(0, 3);
	CHECK(!header(1, lc) && ms.state == T3_CAMPED);
	camp(T3_OPT_PRIVATE, 3);
	CHECK(header(1, lc) && ms.state == T3_FOLLOW && !ms.call.group && ms.call.dst == OWN);
	camp(T3_OPT_PRIVATE, 3);
	mk_grant(lc, 7, OWN + 1, SRC, 7);
	CHECK(!header(1, lc) && ms.state == T3_CAMPED);
}

static void test_status(void)
{
	// LSN 3 (TG_X) and LSN 7 (TG_A) busy, no private calls: 22 00 ... flags MSB = LSN 1
	uint8_t act[14] = { 0x22, TG_X, TG_A, 0x00, 0x00 };
	camp(0, 1);
	status_block(3, 1, 1, act);
	CHECK(ms.state == T3_FOLLOW && at(4, 1) && ms.call.dst == TG_A && ms.call.src == 0);
	adv(100);
	talk(1, 600);
	// Left by silence, still listed: not joined again within 2 s, then it is
	adv(2600);
	CHECK(ms.state == T3_CAMPED && at(1, 0));
	adv(100);
	status_block(3, 1, 1, act);
	CHECK(ms.state == T3_CAMPED);
	adv(2000);
	status_block(3, 1, 1, act);
	CHECK(ms.state == T3_FOLLOW);
	// Left by the user: not joined while the site lists it. Once it doesn't, the next one is
	t3_ms_end_call(&ms, T);
	poll_all();
	CHECK(ms.state == T3_CAMPED && at(1, 0));
	for (int i = 0; i < 3; i++) {
		adv(2000);
		status_block(3, 1, 1, act);
		CHECK(ms.state == T3_CAMPED);
	}
	uint8_t idle[7] = { 0 };
	status_block(3, 1, 1, idle);
	adv(2000);
	status_block(3, 1, 1, act);
	CHECK(ms.state == T3_FOLLOW);

	// In two blocks, one per slot interleaved: each slot's is put together by itself
	uint8_t two[14] = { 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	uint8_t big[14] = { 0xFF, TG_X, TG_X, TG_X, TG_X, TG_X, TG_X, /* second block */ TG_A, TG_X, 0x00, 0x00, 0, 0, 0 };
	camp(0, 1);
	status_block(2, 1, 1, &big[0]);
	status_block(2, 2, 1, &two[0]);
	status_block(1, 1, 1, &big[7]);
	CHECK(ms.state == T3_FOLLOW && ms.call.dst == TG_A && ms.call.chan.lcn == 4 && ms.call.slot == 1);
	// A second block that comes too late, or names another rest channel, belongs to another status
	camp(0, 1);
	status_block(2, 1, 1, &big[0]);
	adv(700);
	status_block(1, 1, 1, &big[7]);
	CHECK(ms.state == T3_CAMPED);
	camp(0, 1);
	status_block(2, 1, 1, &big[0]);
	status_block(1, 1, 2, &big[7]);
	CHECK(ms.state == T3_CAMPED);
	// More octets flagged than sent: nothing followed
	uint8_t cut[7] = { 0xFF, TG_A, TG_A, TG_A, TG_A, TG_A, TG_A };
	camp(0, 1);
	status_block(3, 1, 1, cut);
	CHECK(ms.state == T3_CAMPED);
	// Middle blocks without end don't run over
	camp(0, 1);
	status_block(2, 1, 1, cut);
	for (int i = 0; i < 40; i++) {
		status_block(0, 1, 1, cut);
	}
	status_block(1, 1, 1, cut);
	CHECK(ms.state == T3_CAMPED);
	// A private call to us, on LSN 2: its bank follows the group ones and the octet with bit 7 set
	uint8_t priv[7] = { 0x00, 0x00, 0x80, 0x40, (uint8_t)(OWN >> 8), (uint8_t)OWN, 0x00 };
	camp(0, 1);
	status_block(3, 1, 1, priv);
	CHECK(ms.state == T3_CAMPED);
	camp(T3_OPT_PRIVATE, 1);
	status_block(3, 1, 1, priv);
	CHECK(ms.state == T3_FOLLOW && !ms.call.group && at(1, 2));
	// A wanted call on a repeater the codeplug doesn't have
	uint8_t un[7] = { 0x08, TG_A, 0x00, 0x00 };
	camp(0, 1);
	status_block(3, 1, 1, un);
	CHECK(ms.state == T3_CAMPED);
}

// Whatever comes, it neither runs over nor transmits, and tunes only to a repeater of the codeplug
static void test_noise(void)
{
	uint32_t r = 12345;
	start(T3_OPT_MONITOR | T3_OPT_PRIVATE | T3_OPT_ALLCALL);
	for (int i = 0; i < 200000; i++) {
		uint8_t d[T3_CSBK_BYTES];
		for (unsigned k = 0; k < sizeof(d); k++) {
			r = r * 1103515245u + 12345u;
			d[k] = (uint8_t)(r >> 16);
		}
		uint8_t slot = (uint8_t)(1u + (d[11] & 1u));
		d[1] = 0x10;
		if (d[10] & 1u) {
			static const uint8_t ops[] = { 0x3B, 0x3D, 0x3E, 0x3E };
			d[0] = ops[d[10] >> 6];
			csbk(slot, CC, d);
		} else {
			voice(slot, CC, d);
			t3_ms_cap_burst(&ms, T, slot, CC, d, (d[10] & 2u) != 0, (d[10] & 0x70u) == 0);
		}
		adv(10);
		CHECK(last.chan.lcn == 1 || last.chan.lcn == 2 || last.chan.lcn == 4);
	}
	t3_ms_stop(&ms);
	CHECK(!t3_ms_cap_burst(&ms, T, 1, CC, NULL, false, false));
	ntune = 0;
	adv(6000);
	CHECK(ntune == 0 && ms.state == T3_OFF);
}

int main(void)
{
	test_parsers();
	test_hunt();
	test_rest();
	test_call();
	test_takeover();
	test_private();
	test_status();
	test_noise();
	printf("capPlusTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
