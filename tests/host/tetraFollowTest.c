// SPDX-License-Identifier: GPL-3.0-or-later
// The TETRA follower (core/tetra/tetra_follow.c) against made-up cells: what tetra_dl would report is written here
#include <stdio.h>
#include <string.h>
#include "tetra/tetra_follow.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define BAND	400000000u
#define HZ(c)	(BAND + (c) * 25000u)
enum { A = 3000, A2 = 3010, B = 3100, C = 3200 };	// two cells with a traffic carrier, and a third

static tetra_dl_t dl;
static tetra_follow_t f;
static uint32_t now, tuned, tunes;
static int16_t level[4000];		// by carrier number, 0: nothing there
static unsigned bad_share;		// of the serving cell's blocks, percent
static uint64_t on_air[4000];		// usage markers on a carrier

static void tune(void *ctx, uint32_t hz)
{
	(void)ctx;
	tuned = hz;
	tunes++;
}

static void run(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 20) {
		unsigned c = (tuned - BAND) / 25000u;
		bool main_c = c == A || c == B || c == C;

		now += 20;
		if (level[c] && now - f.since > 60) {
			dl.bursts++;
			dl.um_seen[0] |= (uint32_t)on_air[c];
			dl.um_seen[1] |= (uint32_t)(on_air[c] >> 32);
			if (now / 20 * 37 % 100 < bad_share)	// spread evenly
				dl.crc_bad++;
			else
				dl.crc_good++;
			if (now - f.since > 600) {
				dl.valid = true;
				dl.band = 4;
				dl.main_hz = main_c ? tuned : HZ(A);
				dl.sysinfo = true;
				dl.nb_n = 2;
				dl.nb[0].carrier = c == A || c == A2 ? B : A;
				dl.nb[1].carrier = c == C ? B : C;
			}
		}
		tetra_follow_tick(&f, now, level[c] ? level[c] : -125);
	}
}

static void call(uint32_t ssi, uint8_t um, uint16_t carrier, uint8_t pdu, uint8_t service, uint32_t party)
{
	tetra_res_t r = { .ssi = ssi, .usage_marker = um, .addr_type = 6, .alloc = carrier != 0, .carrier = carrier,
			  .timeslots = 4, .pdu = pdu, .service = service, .party = party };

	tetra_follow_res(&f, &r);
}

#define GROUP_VOICE	0x04	// point to multipoint speech, clear

static void start(void)
{
	memset(level, 0, sizeof level);
	memset(on_air, 0, sizeof on_air);
	bad_share = 0;
	level[A] = -80;
	level[A2] = -80;
	tetra_follow_init(&f, &dl, tune, NULL);
	tetra_dl_init(&dl, tetra_follow_res, &f);
	tetra_follow_start(&f, HZ(A), now);
	run(2000);
	CHECK(f.state == TETRA_CAMPED && f.cell_hz == HZ(A), "state %d", f.state);
}

static void testGroups(void)
{
	static const uint32_t two[2] = { 100, 200 };

	start();
	call(300, 10, A, TETRA_D_SETUP, GROUP_VOICE, 9);
	on_air[A] = 1ull << 10;
	run(200);
	CHECK(f.play_um == 10 && tetra_follow_playing(&f)->ssi == 300 && tetra_follow_playing(&f)->party == 9, "no filter: hears it");
	tetra_follow_groups(&f, two, 2);
	run(100);
	CHECK(f.play_um == 0, "not one of the groups");
	call(200, 40, A, TETRA_D_SETUP, GROUP_VOICE, 8);
	on_air[A] |= 1ull << 40;
	run(100);
	CHECK(f.play_um == 40, "its group plays: %u", f.play_um);
	call(100, 11, A, TETRA_D_SETUP, GROUP_VOICE, 7);
	on_air[A] |= 1ull << 11;
	run(1000);
	CHECK(f.play_um == 40, "a call being heard is not cut by another");
	on_air[A] &= ~(1ull << 40);
	run(1000);
	CHECK(f.play_um == 11, "then the other");
	// The marker goes to a group that isn't wanted
	call(300, 11, A, TETRA_D_SETUP, GROUP_VOICE, 7);
	run(40);
	CHECK(f.play_um == 0, "a marker given again");
	tetra_follow_groups(&f, NULL, 0);
	on_air[A] = 1ull << 12 | 1ull << 13 | 1ull << 14;
	call(500, 12, A, TETRA_D_SETUP, GROUP_VOICE | 0x10, 1);
	call(501, 13, A, TETRA_D_SETUP, 0x00, 1);
	call(502, 14, A, TETRA_D_SETUP, GROUP_VOICE | 0x20, 1);
	run(4000);
	CHECK(f.play_um == 0, "encrypted, individual and data calls aren't played: %u", f.play_um);
}

static void testFollow(void)
{
	static const uint32_t one[1] = { 100 };

	start();
	tetra_follow_groups(&f, one, 1);
	on_air[A2] = 1ull << 20 | 1ull << 21;
	call(300, 21, A2, TETRA_D_SETUP, GROUP_VOICE, 9);
	run(100);
	CHECK(tuned == HZ(A), "stays for another group");
	call(100, 20, A2, TETRA_D_SETUP, GROUP_VOICE, 9);
	CHECK(tuned == HZ(A2) && f.state == TETRA_FOLLOWING, "goes to the call's carrier");
	run(400);
	CHECK(f.play_um == 20, "plays it before the time is known");
	run(20000);
	CHECK(f.state == TETRA_FOLLOWING, "stays");
	on_air[A2] = 1ull << 21;
	run(3500);
	CHECK(f.state == TETRA_CAMPED && tuned == HZ(A) && f.play_um == 0, "back when it ends");
	call(100, 20, A2, TETRA_D_SETUP, GROUP_VOICE, 9);
	CHECK(tuned == HZ(A), "not again at once");
	run(8000);
	on_air[A2] |= 1ull << 20;
	call(100, 20, A2, TETRA_D_SETUP, GROUP_VOICE, 9);
	CHECK(tuned == HZ(A2), "later, yes");
	run(400);
	tetra_follow_groups(&f, (const uint32_t[]){ 777 }, 1);
	CHECK(tuned == HZ(A), "the filter changed: back");
	// Encrypted over the air: no allocation to read, nothing to follow
	tetra_follow_groups(&f, NULL, 0);
	{
		tetra_res_t r = { .ssi = 100, .usage_marker = 22, .addr_type = 6, .enc = 2, .pdu = TETRA_PDU_NONE };

		on_air[A] = 1ull << 22;
		tetra_follow_res(&f, &r);
		run(400);
		CHECK(f.play_um == 0 && tuned == HZ(A), "air interface encryption: shown only");
	}
}

static void testRoam(void)
{
	uint32_t t;

	start();
	f.lock_cell = true;
	level[C] = -70;
	level[A] = 0;
	run(16000);
	CHECK(f.cell_hz == HZ(A) && tuned == HZ(A) && f.state == TETRA_TRYING, "locked cell retries after fade");
	level[A] = -85;
	run(4000);
	CHECK(f.state == TETRA_CAMPED && tuned == HZ(A), "recovered the original cell");
	start();
	level[B] = -84;
	level[C] = -70;
	t = tunes;
	run(60000);
	CHECK(tunes == t && f.cell_hz == HZ(A), "a good cell is left alone");
	run(130000);
	CHECK(f.cell_hz == HZ(C), "a clearly better one is found in time");
	// Back to A, now weak; B only a little better: stays
	level[C] = 0;
	level[A] = -100;
	level[B] = -97;
	run(12000);
	CHECK(f.state == TETRA_CAMPED && f.cell_hz != HZ(C), "the cell is gone: a neighbor");
	start();
	level[B] = -78;
	bad_share = 20;
	run(40000);
	CHECK(f.cell_hz == HZ(A), "2 dB better: stays");
	level[B] = -70;
	run(25000);
	CHECK(f.cell_hz == HZ(B), "weak and 10 dB better: moves");
	// The network asks for more
	start();
	level[B] = -70;
	bad_share = 20;
	dl.resel = 0x0007;
	run(40000);
	CHECK(f.cell_hz == HZ(A), "14 dB of hysteresis from the network");
	dl.resel = 0x0004;
	run(25000);
	CHECK(f.cell_hz == HZ(B), "8 dB");
	// A call in a cell that still decodes isn't interrupted
	start();
	level[B] = -60;
	on_air[A] = 1ull << 10;
	call(100, 10, A, TETRA_D_SETUP, GROUP_VOICE, 9);
	bad_share = 20;
	t = tunes;
	run(60000);
	CHECK(tunes == t && f.play_um == 10, "measured during a call");
	f.roam = false;
	on_air[A] = 0;
	run(200000);
	CHECK(tunes == t, "roaming off");
}

static void testLost(void)
{
	start();
	memset(level, 0, sizeof level);
	run(30000);
	CHECK(f.state == TETRA_LOST && f.play_um == 0, "nothing left: state %d", f.state);
	// Started on a traffic carrier: the main one is where the calls are
	level[A] = level[A2] = -80;
	tetra_follow_start(&f, HZ(A2), now);
	run(3000);
	CHECK(f.state == TETRA_CAMPED && f.cell_hz == HZ(A), "to the main carrier");
	level[A] = 0;
	tetra_follow_start(&f, HZ(A2), now);
	run(20000);
	CHECK(f.state == TETRA_CAMPED && f.cell_hz == HZ(A2), "the main one can't be heard: stays");
}

static void setup(uint32_t ssi, uint8_t service, uint32_t party)	// an announcement, no channel yet
{
	tetra_res_t r = { .ssi = ssi, .addr_type = 1, .pdu = TETRA_D_SETUP, .service = service, .party = party };

	tetra_follow_res(&f, &r);
}

static bool hears(uint32_t ssi, uint8_t um, uint8_t pdu, uint8_t service, uint32_t party)
{
	call(ssi, um, 0, pdu, service, party);
	on_air[A] = 1ull << um;
	run(200);
	const tetra_call_t *c = tetra_follow_playing(&f);
	bool yes = c && c->ssi == ssi;

	on_air[A] = 0;
	run(4000);
	return yes;
}

static void testPrivate(void)
{
	const uint32_t group = 100;

	start();
	run(1000);
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0, 5002), "private: off at first");
	setup(5001, 0, 5002);
	CHECK(!hears(5001, 21, 0, 0, 0), "announced as private, then a channel: not taken for a group");
	setup(100, GROUP_VOICE | 0x10, 5002);
	CHECK(!hears(100, 21, 0, 0, 0), "announced as encrypted");
	tetra_follow_private(&f, true);
	CHECK(hears(5001, 20, TETRA_D_SETUP, 0, 5002), "every group: every private call");
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0x10, 5002), "never an encrypted one");
	tetra_follow_groups(&f, &group, 1);
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0, 5002), "with groups: not of strangers");
	hears(200, 22, TETRA_D_SETUP, GROUP_VOICE, 5001);
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0, 5002), "who talked in another group is a stranger");
	CHECK(hears(100, 22, TETRA_D_SETUP, GROUP_VOICE, 5002), "the group");
	CHECK(hears(5001, 20, TETRA_D_SETUP, 0, 5002), "its member calls");
	CHECK(hears(5002, 20, TETRA_D_SETUP, 0, 5003), "its member is called");
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0, 5003), "the other one didn't become one");
	tetra_follow_private(&f, false);
	CHECK(!hears(5001, 20, TETRA_D_SETUP, 0, 5002), "off again");
}

int main(void)
{
	testPrivate();
	testGroups();
	testFollow();
	testRoam();
	testLost();
	printf("tetraFollowTest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
