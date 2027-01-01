// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA direct mode (core/tetra: tetra_burst.c, tetra_dmo.c, and their use in tetra_rx.c): made-up calls, each radio with
// its own carrier offset and the channel silent in between, through an FM discriminator and back
#include <stdio.h>
#include "tetra/tetra_rx.h"
#include "tetraSignal.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define SLOTS	400
#define GROUP	1234567u
#define ALICE	7654321u
#define BOB	7654322u
#define MNI	(901u << 14 | 9999u)
#define REPEATER	677u

enum { DIRECT, VIA_REPEATER };
enum { SETUP = 8, SETUP_PRES = 9, OCCUPIED = 13, RELEASE = 14, TX_CEASED = 15 };

static uint8_t bits[SLOTS * 510];
static float amp[SLOTS * 255], hz[SLOTS * 255];
static unsigned at;			// the timeslot being written: 1 of frame 1 at 0
static uint8_t spoken[SLOTS][432];	// each traffic timeslot, in order
static unsigned n_spoken;
static int16_t pcm[SLOTS * 454];

typedef struct {
	unsigned comm, aie, msg;
	uint32_t dst, src;
	bool group, e2e;
	float hz;
} who_t;

static void clear(void)
{
	memset(bits, 0, sizeof bits);
	memset(amp, 0, sizeof amp);
	memset(hz, 0, sizeof hz);
	at = 0;
	n_spoken = 0;
}

static uint32_t call_code(const who_t *w)
{
	uint32_t key = w->comm == DIRECT ? MNI : REPEATER;

	return ((key & 63u) << 24 | w->src) << 2 | 3u;
}

// A burst on the air in the timeslot k
static uint8_t *key(unsigned k, float off)
{
	for (unsigned i = 0; i < 235; i++) {
		amp[k * 255 + 17 + i] = 1;
		hz[k * 255 + 17 + i] = off;
	}
	for (unsigned i = 0; i < 12; i++)
		bits[k * 510 + 34 + i] = rnd() & 1u;
	return bits + k * 510 + 34;
}

// Addresses and the message, from bit p on
static unsigned message(uint8_t *d, unsigned p, const who_t *w)
{
	p = bits_put(d, p, 0, 2);
	p = bits_put(d, p, w->dst, 24);
	p = bits_put(d, p, 0, 2);
	p = bits_put(d, p, w->src, 24);
	p = bits_put(d, p, MNI, 24);
	p = bits_put(d, p, w->msg, 5);
	p += 21;
	if (w->aie == 0) {
		p = bits_put(d, p, w->e2e, 1);
		p = bits_put(d, p, w->group, 1);
	}
	return p + 1;
}

// Synchronization burst in timeslot k, which a repeater's slave link numbers three less
static void sync(unsigned k, const who_t *w, bool slave)
{
	uint8_t s[60] = { 0 }, h[124] = { 0 }, *b = key(k, w->hz);
	unsigned n = slave ? k - 3 : k;

	bits_put(s, 0, 13, 4);
	bits_put(s, 6, w->comm, 2);
	bits_put(s, 8, w->comm == VIA_REPEATER && !slave, 1);
	bits_put(s, 12, n % 4, 2);
	bits_put(s, 14, n / 4 % 18 + 1, 5);
	bits_put(s, 19, w->aie, 2);
	if (w->comm)
		bits_put(h, 0, REPEATER, 10);
	message(h, 14, w);
	for (unsigned i = 0; i < 80; i++)
		b[14 + i] = i < 8 || i >= 72;
	encode(s, 120, 11, 3, b + 94);
	train(b + 214, 0x30673A7067ull, 38);
	encode(h, 216, 101, 3, b + 252);
}

static void traffic(unsigned k, const who_t *w, const uint8_t *speech)
{
	uint8_t c[432], *b = key(k, w->hz);

	memcpy(c, speech, 432);
	scramble(c, 432, call_code(w));
	memcpy(b + 14, c, 216);
	train(b + 230, 0x343A74u, 22);
	memcpy(b + 252, c + 216, 216);
}

// Both half timeslots signaling
static void stolen(unsigned k, const who_t *w)
{
	uint8_t d[124] = { 0 }, *b = key(k, w->hz);

	bits_put(d, 3, 1, 1);			// the second half too
	bits_put(d, 8, w->aie, 2);
	message(d, 10, w);
	encode(d, 216, 101, call_code(w), b + 14);
	train(b + 230, 0x1E90DEu, 22);
	encode(d, 216, 101, call_code(w), b + 252);
}

// Set-up on two frames, then frames of speech with the call's synchronization in 6, 12 and 18, then msg
static void call(who_t w, unsigned frames, unsigned last)
{
	bool rep = w.comm == VIA_REPEATER;

	at = (at + 3) / 4 * 4;
	for (unsigned i = 0; i < 8; i++)
		sync(at + i, &w, false);
	at += 8;
	if (rep) {
		for (unsigned i = 0; i < 8; i++)
			sync(at + i, &w, true);
		at += 8;
	}
	w.msg = OCCUPIED;
	for (unsigned f = 0; f < frames; f++, at += 4) {
		unsigned fn = at / 4 % 18 + 1;

		if (fn == 18) {
			sync(at, &w, false);
		} else {
			uint8_t *s = spoken[n_spoken++];

			for (unsigned i = 0; i < 432; i++)
				s[i] = rnd() & 1u;
			traffic(at, &w, s);
			if (rep)
				traffic(at + 3, &w, s);
		}
		if (fn % 6 == 0)
			sync(at + 2, &w, false);
	}
	w.msg = last;
	stolen(at, &w);
	if (rep)
		stolen(at + 3, &w);
	stolen(at + 4, &w);
	at += 8;
}

// ---- The bursts and the calls in them ----

static tetra_burst_rx_t rx;
static tetra_dmo_t dmo;
static struct {
	uint32_t last;
	bool any;
	unsigned slots, wrong, talkers, worst_hz;
	uint32_t from[8];
	uint32_t overs;
} got;

static void on_slot(void *ctx, uint8_t um, const uint8_t slot[54], bool half)
{
	unsigned errs = 0;

	(void)ctx;
	if (um != 1 || half || got.slots >= n_spoken) {
		got.wrong++;
		return;
	}
	for (unsigned i = 0; i < 432; i++)
		errs += tetra_get(slot, i) != spoken[got.slots][i];
	got.slots++;
	got.wrong += errs > 8;
}

static void on_burst(void *ctx, const tetra_burst_t *b)
{
	(void)ctx;
	tetra_dmo_rx(&dmo, b, got.any ? tetra_burst_slots(&rx, got.last, b->at) : 0);
	got.any = true;
	got.last = b->at;
	if (dmo.overs != got.overs && got.talkers < 8) {
		got.overs = dmo.overs;
		got.from[got.talkers++] = dmo.talker;
	}
}

static void receive(double off, double hiss)
{
	unsigned n;

	at += 12;
	n = modulate(bits, at * 510, amp, hz, hiss, pcm, 500, off, 0);
	memset(&got, 0, sizeof got);
	CHECK(tetra_burst_open(&rx, 32000, 500, NULL, 0, on_burst, NULL), "open");
	tetra_dmo_init(&dmo, on_slot, NULL);
	for (unsigned i = 0; i < n; i += 100)
		tetra_burst_rx(&rx, pcm + i, (uint16_t)(n - i < 100 ? n - i : 100));
}

static const who_t alice = { .msg = SETUP, .dst = GROUP, .src = ALICE, .group = true, .hz = 700 };
static const who_t bob = { .msg = SETUP, .dst = GROUP, .src = BOB, .group = true, .hz = -900 };

static void testCalls(void)
{
	static const double off[] = { 0, 1800, -1800, 3000 };

	clear();
	at = 5;					// not where the receiver starts
	call(alice, 30, TX_CEASED);
	at += 9;
	call(bob, 22, RELEASE);
	for (unsigned i = 0; i < 4; i++) {
		receive(off[i], 0.1);
		CHECK(got.slots == n_spoken && !got.wrong, "%.0f Hz: %u of %u slots, %u wrong", off[i], got.slots, n_spoken,
		      got.wrong);
		CHECK(got.talkers == 2 && got.from[0] == ALICE && got.from[1] == BOB, "%u talkers, %u %u", got.talkers,
		      got.from[0], got.from[1]);
		CHECK(dmo.crc_bad == 0 && dmo.syncs > 16, "%u good %u bad", dmo.crc_good, dmo.crc_bad);
		CHECK(dmo.mcc == 901 && dmo.mnc == 9999 && dmo.group && !dmo.enc && dmo.dst == GROUP, "the call");
		CHECK(!dmo.in_call && !dmo.talking && !dmo.comm, "over");
	}
}

static void testRepeater(void)
{
	who_t a = alice;

	a.comm = VIA_REPEATER;
	clear();
	call(a, 20, TX_CEASED);
	a.msg = OCCUPIED;			// the repeater still says so just after
	sync(at - 1, &a, true);
	receive(0, 0.1);
	CHECK(got.slots == n_spoken && !got.wrong, "once each: %u of %u, %u wrong", got.slots, n_spoken, got.wrong);
	CHECK(dmo.comm == 1 && dmo.relay == REPEATER, "relay %u", dmo.relay);
	CHECK(got.talkers == 1 && dmo.in_call && !dmo.talking, "%u talkers, kept but quiet", got.talkers);
}

static void testLateAndLost(void)
{
	// The set-up not heard: the call's synchronization in a frame 6 gives who it is, and the speech from there on
	clear();
	call(alice, 30, TX_CEASED);
	for (unsigned i = 0; i < 16 * 255; i++)
		amp[i] = 0;
	receive(0, 0.1);
	CHECK(dmo.traffic > 15 && got.talkers == 1 && got.from[0] == ALICE, "%u slots late", dmo.traffic);

	// Cut off in the middle: over after 4 s of nothing
	clear();
	call(alice, 10, TX_CEASED);
	for (unsigned i = (at - 12) * 255; i < at * 255; i++)
		amp[i] = 0;
	receive(0, 0.1);
	CHECK(dmo.talking && rx.locked, "still there");
	at += 300;
	receive(0, 0.1);
	CHECK(!rx.locked, "let go");
	tetra_dmo_quiet(&dmo);
	CHECK(!dmo.in_call && !dmo.talking && !dmo.talker, "and over");
}

static void testNothing(void)
{
	uint8_t s[60] = { 0 }, *b;

	// Static alone
	clear();
	at = SLOTS - 12;
	receive(0, 1);
	CHECK(rx.bursts == 0 && dmo.syncs == 0, "%u bursts in static", rx.bursts);

	// A network's synchronization burst: its system code starts with 0
	clear();
	for (unsigned k = 4; k < 44; k += 8) {
		b = key(k, 0);
		for (unsigned i = 0; i < 80; i++)
			b[14 + i] = i < 8 || i >= 72;
		encode(s, 120, 11, 3, b + 94);
		train(b + 214, 0x30673A7067ull, 38);
		at = k;
	}
	receive(0, 0.1);
	CHECK(dmo.networks == 5 && !dmo.syncs && !dmo.in_call, "%u of a network", dmo.networks);

	// Blocks of noise with a right CRC: the parser stays in its bounds
	tetra_dmo_init(&dmo, NULL, NULL);
	for (unsigned k = 0; k < 20000; k++) {
		uint8_t d[268], c[510] = { 0 };
		tetra_burst_t t = { .type = (uint8_t)(rnd() % 3) };
		uint32_t code = 3;

		for (unsigned i = 0; i < sizeof d; i++)
			d[i] = rnd() & 1u;
		if (t.type == TETRA_BURST_SYNC) {
			d[0] = 1;
			d[4] = d[19] = 0;
			d[5] = k % 16 == 0;
			encode(d, 120, 11, code, c + 34 + 94);
			encode(d + 60, 216, 101, code, c + 34 + 252);
		} else {
			for (unsigned i = 0; i < 432; i++)	// with the call's own scrambling
				c[34 + (i < 216 ? 14 + i : 36 + i)] = tetra_get(dmo.seq, i);
			d[0] = d[8] = 0;
			if (t.type == TETRA_BURST_FULL) {
				uint8_t e[432];

				encode(d, 432, 103, 0, e);
				for (unsigned i = 0; i < 432; i++)
					c[34 + (i < 216 ? 14 + i : 36 + i)] ^= e[i];
			} else {
				uint8_t e[216];

				encode(d, 216, 101, 0, e);
				for (unsigned i = 0; i < 216; i++)
					c[34 + 14 + i] ^= e[i];
			}
		}
		for (unsigned i = 0; i < 510; i++)
			tetra_put(t.bits, i, c[i]);
		tetra_dmo_rx(&dmo, &t, (int32_t)(k % 4));
	}
	CHECK(dmo.crc_good > 8000 && dmo.overs > 100, "%u blocks, %u overs", dmo.crc_good, dmo.overs);
}

// ---- As part of the receiver: what is played, and the view ----

static tetra_rx_t m;
static uint32_t tuned;

static void tune(void *ctx, uint32_t f)
{
	(void)ctx;
	tuned = f;
}

// The signal through the receiver; the view about where the timeslot look is
static void listen(unsigned look, tetra_view_t *v)
{
	unsigned n;

	at += 12;
	n = modulate(bits, at * 510, amp, hz, 0.1, pcm, 500, 0, 0);
	for (unsigned i = 0, now = 1000; i + 640 <= n; i += 640) {
		tetra_rx_samples(&m, pcm + i, 640);
		tetra_rx_tick(&m, now += 20, -90);
		if (i <= look * 453u)
			tetra_rx_view(&m, v);
	}
}

static void testReceiver(void)
{
	who_t w = alice;
	tetra_view_t v;
	tetra_heard_t g;

	CHECK(tetra_rx_open(&m, 48000, 500, NULL, 0, tune, NULL) && !tetra_rx_start_direct(&m, 1, 0), "48 kHz: no direct mode");
	CHECK(tetra_rx_open(&m, 32000, 500, NULL, 0, tune, NULL), "open");
	CHECK(tetra_rx_start_direct(&m, 390500000, 1000) && tuned == 390500000, "tuned %u", tuned);
	clear();
	call(w, 20, TX_CEASED);
	listen(75, &v);
	CHECK(v.direct && !v.network && v.hz == 390500000 && v.mcc == 901 && v.mnc == 9999, "a direct channel");
	CHECK(v.playing && v.ssi == GROUP && v.party == ALICE && !v.held, "heard: %u from %u", v.ssi, v.party);
	CHECK(v.quality == 100 && abs(v.off_hz - 700) < 90, "%u %%, %d Hz", v.quality, v.off_hz);
	tetra_rx_view(&m, &v);
	CHECK(!v.playing && v.held && v.ssi == GROUP && v.last_ssi == GROUP && v.last_party == ALICE, "then kept");
	CHECK(tetra_rx_group(&m, 0, &g) && g.ssi == GROUP && g.party == ALICE && !g.enc, "in the list");

	// Another group marked: shown, not heard. Then this one
	tetra_rx_mark(&m, 5, true);
	tetra_rx_filter(&m, true);
	tetra_rx_start_direct(&m, 390500000, 1000);
	clear();
	call(w, 20, TX_CEASED);
	listen(60, &v);
	CHECK(v.filter && !v.playing && v.ssi == GROUP && !v.enc && !v.held, "not marked");
	tetra_rx_mark(&m, GROUP, true);
	tetra_rx_start_direct(&m, 390500000, 1000);
	at -= 12;
	listen(60, &v);
	CHECK(v.playing && v.ssi == GROUP, "marked");

	// A private call from one who talked in a marked group
	w.group = false;
	w.dst = 42;
	clear();
	call(w, 20, RELEASE);
	listen(60, &v);
	CHECK(v.individual && !v.playing && !v.ssi && !v.party, "a private call: no numbers");
	tetra_rx_private(&m, true);
	at -= 12;
	listen(60, &v);
	CHECK(v.individual && v.playing && v.ssi == 42 && v.party == ALICE, "heard when asked");
	w.src = 43;
	clear();
	call(w, 20, RELEASE);
	listen(60, &v);
	CHECK(v.individual && !v.playing && !v.ssi, "strangers': not");

	// Encrypted end to end, and whole
	tetra_rx_filter(&m, false);
	w = alice;
	w.e2e = true;
	clear();
	call(w, 20, RELEASE);
	listen(60, &v);
	CHECK(v.enc && !v.playing && v.ssi == GROUP, "encrypted");
	w.aie = 1;
	clear();
	call(w, 20, RELEASE);
	listen(40, &v);
	CHECK(v.enc && !v.playing && !v.ssi, "all of it: no group");

	// Back to the network: its receiver starts clean
	tetra_rx_start(&m, 391012500, 5000);
	tetra_rx_view(&m, &v);
	CHECK(!v.direct && tuned == 391012500 && v.hz == 391012500 && !v.cell && m.dl.on_res && !m.dl.bursts, "the network");
	CHECK(v.filter == false && v.marks == 2 && v.private_calls, "the marks stay");
}

int main(void)
{
	testCalls();
	testRepeater();
	testLateAndLost();
	testNothing();
	testReceiver();
	printf("tetraDmoTest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
