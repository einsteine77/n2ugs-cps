// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Hytera XPT listen-only following (core/dmr/trunk/xpt.{h,c}, capplus.{h,c}) through the Tier III engine that holds it
// (T3_OPT_XPT): the message layouts, the hunt, waiting on the free repeater, joining a call from the site status, its
// setup and its header, what is played, and coming back.
//
//   make -C tests/host xptTest && (cd tests/host && ./xptTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/t3_ms.h"
#include "dmr/trunk/xpt.h"

static int failures;
static int checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define TG_A	10u		// in the channel's list
#define TG_X	30u		// not
#define OWN	1201u
#define SRC	4660u

static uint32_t T;
static t3_act_t last;
static int ntune;
static t3_cfg_t cfg;
static t3_ms_t ms;

// Repeaters 1, 2 and 4, each with its own color code
static const t3_chan_t site[] = {
	{ 1, 5, 461000000u, 466000000u },
	{ 2, 6, 462000000u, 467000000u },
	{ 4, 7, 464000000u, 469000000u },
};
static uint8_t cc_of(uint8_t rep) { return rep == 1 ? 5 : rep == 2 ? 6 : 7; }
static uint8_t cc(void) { return cc_of((uint8_t)last.chan.lcn); }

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
	cfg.plan.ntable = 3;
	cfg.ctrl[0] = site[0];
	cfg.nctrl = 1;
	cfg.tg[0] = (t3_tg_t){ TG_A, T3_TG_LISTEN };
	cfg.ntg = 1;
	cfg.opts = (uint16_t)(T3_OPT_XPT | T3_OPT_LISTEN_ONLY | T3_OPT_NO_ROAM | opts);
	T = 1000;
	ntune = 0;
	memset(&last, 0, sizeof(last));
	t3_ms_start(&ms, &cfg, T);
	poll_all();
	adv(100);
}

static void csbk_cc(uint8_t slot, uint8_t c, uint8_t *d)
{
	t3_crc_append(d, T3_CRC_MASK_CSBK);
	t3_ms_rx(&ms, T, slot, T3_DT_CSBK, c, d);
	poll_all();
}

// A status block: which = 1-6 the timeslot of the bank with a call (0: none), its state and ID
static void status(uint8_t bank, uint8_t free, uint8_t which, uint8_t state, uint8_t id)
{
	uint8_t d[T3_CSBK_BYTES] = { (uint8_t)((bank << 6) | 0x0A), 0x68, (uint8_t)(free << 4) };
	if (which != 0) {
		uint16_t st = (uint16_t)(state << (12u - 2u * which));
		d[2] |= (uint8_t)(st >> 8);
		d[3] = (uint8_t)st;
		d[3 + which] = id;
	}
	csbk_cc(1, cc(), d);
}

static void slc(uint8_t free)
{
	t3_ms_slc(&ms, T, 0x08680000u | ((uint32_t)free << 12) | 0x034u);
	poll_all();
}

static void mk_voice(uint8_t lc[9], uint8_t flco, uint32_t dst, uint32_t src)
{
	// The octets above the IDs carry something else
	uint8_t v[9] = { flco, 0x68, 0, 0x21, (uint8_t)(dst >> 8), (uint8_t)dst, 0x43, (uint8_t)(src >> 8), (uint8_t)src };
	memcpy(lc, v, 9);
}

static void mk_setup(uint8_t lc[9], uint8_t rep, uint8_t slot, bool group, uint8_t free, uint32_t dst)
{
	uint8_t v[9] = { (uint8_t)(0x09 | (slot == 2 ? 0x80 : 0) | (group ? 0x40 : 0)), 0x68, (uint8_t)(rep << 4),
			 (uint8_t)(free << 4), (uint8_t)(dst >> 8), (uint8_t)dst, 0, (uint8_t)(SRC >> 8), (uint8_t)SRC };
	memcpy(lc, v, 9);
}

static bool burst(uint8_t slot, const uint8_t *lc, bool sure, bool end)
{
	bool play = t3_ms_cap_burst(&ms, T, slot, cc(), lc, sure, end);
	poll_all();
	return play;
}

static void talk(uint8_t slot, uint32_t dur)
{
	for (uint32_t t = 0; t < dur; t += 60) {
		adv(60);
		CHECK(burst(slot, NULL, false, false));
	}
}

static void camp(uint16_t opts, uint8_t rep)
{
	start(opts);
	status(0, rep, 0, 0, 0);
	adv(100);
	CHECK(ms.state == T3_CAMPED && at(rep, 0));
}

static void test_parsers(void)
{
	// SDRTrunk's example of a group setup: talkgroup 52, radio 11001, repeater 5
	static const uint8_t ex[9] = { 0x49, 0x68, 0x50, 0x10, 0x00, 0x34, 0x00, 0x2A, 0xF9 };
	xpt_lc_t l;
	CHECK(xpt_lc_parse(ex, &l) && l.setup && l.group && l.dst == 52 && l.src == 11001 && l.rep == 5 && l.slot == 1 &&
	      l.free == 1);
	uint8_t lc[9], want[9];
	mk_voice(lc, 0, TG_A, SRC);
	CHECK(xpt_lc_parse(lc, &l) && l.group && !l.setup && l.dst == TG_A && l.src == SRC);
	xpt_lc_std(lc);
	mk_voice(want, 0, TG_A, SRC);
	want[3] = want[6] = 0;
	CHECK(memcmp(lc, want, 9) == 0);
	mk_voice(lc, 3, OWN, SRC);
	lc[1] = 0;				// a site may send the standard's FID
	CHECK(xpt_lc_parse(lc, &l) && !l.group && l.dst == OWN);
	static const uint8_t all[9] = { 0, 0, 0, 0xFF, 0xFF, 0xFF, 0, 0, 9 };
	CHECK(xpt_lc_parse(all, &l) && l.dst == XPT_GROUP_ALL);
	// Another maker's, an alias block, a setup: left alone
	mk_voice(lc, 0, TG_A, SRC);
	lc[1] = 0x10;
	memcpy(want, lc, 9);
	xpt_lc_std(lc);
	CHECK(!xpt_lc_parse(lc, &l) && memcmp(lc, want, 9) == 0);
	mk_voice(lc, 4, 1, 2);
	CHECK(!xpt_lc_parse(lc, &l));
	memcpy(lc, ex, 9);
	xpt_lc_std(lc);
	CHECK(memcmp(lc, ex, 9) == 0);

	uint8_t d[12] = { 0x4A, 0x68, 0x3C, 0x0B, 1, 2, 3, 4, 5, 6 };	// bank 1, free 3, states 3 0 0 0 2 3
	xpt_status_t s;
	CHECK(xpt_status(d, &s) && s.bank == 1 && s.free == 3 && s.state[0] == XPT_SLOT_GROUP && s.state[1] == 0 &&
	      s.state[4] == XPT_SLOT_PRIVATE && s.state[5] == XPT_SLOT_GROUP && s.id[0] == 1 && s.id[5] == 6);
	d[2] = 0xF0;
	CHECK(xpt_status(d, &s) && s.free == 0);
	d[0] = 0xCA;
	CHECK(!xpt_status(d, &s));		// no fourth bank
	d[0] = 0x0B;
	CHECK(!xpt_status(d, &s));

	uint8_t f = 9;
	CHECK(xpt_slc(0x08684123u, &f) && f == 4);
	CHECK(xpt_slc(0x0868F000u, &f) && f == 0);
	CHECK(!xpt_slc(0x08104000u, &f) && !xpt_slc(0x0F684000u, &f));
}

static void test_hunt(void)
{
	start(0);
	CHECK(t3_ms_is_cap(&ms) && t3_ms_is_xpt(&ms) && ms.state == T3_HUNT && at(1, 0));
	adv(2600);
	CHECK(at(2, 0));
	adv(2600);
	CHECK(at(4, 0));
	adv(2600);
	CHECK(at(1, 0) && ms.state == T3_HUNT);
	adv(100);
	uint8_t d[T3_CSBK_BYTES] = { 0x0A, 0x68, 0x20 };
	csbk_cc(1, 9, d);			// another color code
	CHECK(ms.state == T3_HUNT);
	uint8_t m[T3_CSBK_BYTES] = { 0xBE, 0x10, 0xC0 | 3 };
	csbk_cc(1, 5, m);			// a Capacity Plus site's
	t3_ms_slc(&ms, T, 0x0F100308u);
	poll_all();
	CHECK(ms.state == T3_HUNT && at(1, 0));
	// Each repeater has its own color code
	status(0, 2, 0, 0, 0);
	CHECK(ms.state == T3_CAMPED && at(2, 0) && last.chan.cc == 6);
	adv(100);
	slc(4);
	CHECK(ms.state == T3_CAMPED && at(4, 0));
}

static void test_free(void)
{
	// None free, or a free repeater the codeplug lacks: it stays where it hears the site
	start(0);
	status(0, 0, 0, 0, 0);
	CHECK(ms.state == T3_CAMPED && at(1, 0));
	int n = ntune;
	status(0, 3, 0, 0, 0);
	slc(15);
	uint8_t p[T3_CSBK_BYTES] = { 0xBD, 0x68, 0x80, 0x12, 0xF0, 0x02, 0x08, 0, 0, 0x10 };	// a preamble, as recorded
	csbk_cc(1, 5, p);
	uint8_t nb[T3_CSBK_BYTES] = { 0x0B, 0x68, 0x10, 0x20, 0x18, 0x40 };	// other sites' free repeaters aren't ours
	csbk_cc(1, 5, nb);
	CHECK(ms.state == T3_CAMPED && at(1, 0) && ntune == n && ms.st.unmapped == 1);
	// An idle repeater's beacon may come every 18 s
	adv(18500);
	CHECK(ms.state == T3_CAMPED);
	status(0, 1, 0, 0, 0);
	adv(19900);
	CHECK(ms.state == T3_CAMPED);
	adv(200);
	CHECK(ms.state == T3_HUNT);
}

static void test_status_call(void)
{
	camp(0, 2);
	status(0, 2, 1, XPT_SLOT_GROUP, TG_X);		// not ours
	status(0, 2, 1, XPT_SLOT_PRIVATE, TG_A);	// a hash, not a talkgroup
	status(0, 2, 1, XPT_SLOT_UNKNOWN, TG_A);
	status(0, 2, 5, XPT_SLOT_GROUP, TG_A);		// LSN 5: repeater 3 isn't in the codeplug
	status(0, 2, 3, XPT_SLOT_GROUP, 0);		// a repeater not on the air
	CHECK(ms.state == T3_CAMPED && at(2, 0));
	status(1, 2, 2, XPT_SLOT_GROUP, TG_A);		// bank 1: LSN 8 is repeater 4, slot 2
	CHECK(ms.state == T3_FOLLOW && at(4, 2) && ms.call.group && ms.call.dst == TG_A && ms.call.src == 0);
	adv(100);
	uint8_t v[9];
	mk_voice(v, 0, TG_A, SRC);
	CHECK(burst(2, v, false, false) && ms.call.src == SRC);
	talk(2, 1200);
	CHECK(!burst(1, NULL, false, false));		// the other slot isn't the call's
	status(0, 1, 0, 0, 0);				// the free repeater is noted meanwhile
	CHECK(ms.state == T3_FOLLOW && at(4, 2));
	CHECK(burst(2, v, true, true));
	adv(3800);
	CHECK(ms.state == T3_FOLLOW);			// a reply's time
	adv(300);
	CHECK(ms.state == T3_CAMPED && at(1, 0));
	// The bank of another six timeslots doesn't tell that the call left is over
	adv(100);
	status(0, 1, 0, 0, 0);
	status(1, 1, 2, XPT_SLOT_GROUP, TG_A);
	CHECK(ms.state == T3_CAMPED);
	adv(2000);
	status(1, 1, 2, XPT_SLOT_GROUP, TG_A);
	CHECK(ms.state == T3_FOLLOW && at(4, 2));
	// Listed, but nothing heard there: back
	adv(2600);
	CHECK(ms.state == T3_CAMPED && at(1, 0));
	// Bank 2's timeslots above repeater 8, and any after it, are no array's
	status(2, 1, 6, XPT_SLOT_GROUP, TG_A);
	CHECK(ms.state == T3_CAMPED);
}

static void test_setup(void)
{
	uint8_t lc[9], v[9];
	camp(0, 1);
	mk_setup(lc, 4, 2, true, 2, TG_X);
	CHECK(!burst(1, lc, true, true));		// another's: the free repeater moves, and so do we
	CHECK(ms.state == T3_CAMPED && at(2, 0));
	adv(100);
	mk_setup(lc, 4, 1, true, 1, TG_A);
	CHECK(!burst(1, lc, false, true) && ms.state == T3_CAMPED);	// unchecked: not acted on
	CHECK(!burst(1, lc, true, true));
	CHECK(ms.state == T3_FOLLOW && at(4, 1) && ms.call.dst == TG_A && ms.call.src == SRC);
	adv(100);
	mk_voice(v, 0, TG_A, SRC);
	CHECK(burst(1, v, true, false));
	talk(1, 600);
	// A setup in a terminator's burst on the call's slot isn't the call's end, and isn't for the call stack
	CHECK(!burst(1, lc, true, true));
	talk(1, 4500);
	CHECK(ms.state == T3_FOLLOW && at(4, 1));
	// The next over on another repeater: only once this one has ended
	mk_setup(lc, 2, 2, true, 1, TG_A);
	burst(1, lc, true, true);
	CHECK(at(4, 1));
	CHECK(burst(1, v, true, true));
	adv(200);
	burst(1, lc, true, true);
	CHECK(ms.state == T3_FOLLOW && at(2, 2));
	adv(2600);
	CHECK(ms.state == T3_CAMPED && at(1, 0));
}

static void test_header(void)
{
	uint8_t v[9], x[9];
	camp(0, 1);
	mk_voice(x, 0, TG_X, 77);
	CHECK(!burst(2, x, true, false) && ms.state == T3_CAMPED);
	mk_voice(v, 0, TG_A, SRC);
	CHECK(!burst(2, v, false, false) && ms.state == T3_CAMPED);	// an embedded LC's check is weak
	CHECK(burst(2, v, true, false) || ms.state == T3_FOLLOW);
	CHECK(at(1, 2) && ms.call.dst == TG_A && ms.call.src == SRC);
	talk(2, 300);
	// Another talkgroup takes the slot
	burst(2, x, false, false);
	CHECK(ms.state == T3_FOLLOW);
	CHECK(!burst(2, x, false, false) && ms.state == T3_CAMPED);
	// All-call 255, by its option
	adv(2500);
	mk_voice(v, 0, XPT_GROUP_ALL, SRC);
	burst(1, v, true, false);
	CHECK(ms.state == T3_CAMPED);
	camp(T3_OPT_ALLCALL, 1);
	burst(1, v, true, false);
	CHECK(ms.state == T3_FOLLOW);
	// Every talkgroup
	camp(T3_OPT_MONITOR, 1);
	burst(1, x, true, false);
	CHECK(ms.state == T3_FOLLOW && ms.call.dst == TG_X);
}

static void test_private(void)
{
	uint8_t lc[9];
	mk_setup(lc, 2, 1, false, 1, OWN);
	camp(0, 1);
	burst(1, lc, true, true);
	CHECK(ms.state == T3_CAMPED);
	camp(T3_OPT_PRIVATE, 1);
	mk_setup(lc, 2, 1, false, 1, OWN + 1);
	burst(1, lc, true, true);
	CHECK(ms.state == T3_CAMPED);
	mk_setup(lc, 2, 1, false, 1, OWN);
	burst(1, lc, true, true);
	CHECK(ms.state == T3_FOLLOW && at(2, 1) && !ms.call.group && ms.call.dst == OWN);
}

static void test_options(void)
{
	// Several switches: Connect Plus, then Capacity Plus, then XPT
	start(T3_OPT_CAPACITY_PLUS);
	CHECK(t3_ms_is_cap(&ms) && !t3_ms_is_xpt(&ms));
	start(T3_OPT_CONNECT_PLUS);
	CHECK(!t3_ms_is_cap(&ms) && !t3_ms_is_xpt(&ms));
}

static void test_noise(void)
{
	uint32_t r = 1;
	start(T3_OPT_MONITOR | T3_OPT_PRIVATE | T3_OPT_ALLCALL);
	for (int n = 0; n < 200000; n++) {
		uint8_t d[12];
		for (unsigned i = 0; i < sizeof(d); i++) {
			r = r * 1103515245u + 12345u;
			d[i] = (uint8_t)(r >> 16);
		}
		d[1] = 0x68;
		uint8_t slot = (uint8_t)(1u + (d[11] & 1u));
		if (d[10] & 1u) {
			static const uint8_t ops[] = { 0x0A, 0x4A, 0x8A, 0x0B };
			d[0] = ops[d[10] >> 6];
			csbk_cc(slot, cc(), d);
		} else {
			d[0] &= 0xCBu;
			burst(slot, d, (d[10] & 2u) != 0, (d[10] & 0x70u) == 0);
			slc(d[9] & 15u);
		}
		adv(10);
		CHECK(last.chan.lcn == 1 || last.chan.lcn == 2 || last.chan.lcn == 4);
	}
	t3_ms_stop(&ms);
	ntune = 0;
	adv(25000);
	CHECK(ntune == 0 && ms.state == T3_OFF);
}

int main(void)
{
	test_parsers();
	test_hunt();
	test_free();
	test_status_call();
	test_setup();
	test_header();
	test_private();
	test_options();
	test_noise();
	printf("xptTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
