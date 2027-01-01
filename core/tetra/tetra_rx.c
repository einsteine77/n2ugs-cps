// SPDX-License-Identifier: GPL-3.0-or-later
// The TETRA receiver as one piece (tetra_rx.h)
#include <stddef.h>
#include <string.h>
#include "tetra_rx.h"
#include "tetra_speech.h"

#define QUALITY_MS	1000u
#define VOICE_GAP_MS	1000u		// a call silent this long starts afresh
#define SHOWN_MS	2000u		// a network, or signaling encrypted whole, shows this long after it was last heard

static tetra_heard_t *entry(tetra_rx_t *m, uint32_t ssi)
{
	tetra_heard_t *old = NULL;

	for (unsigned i = 0; i < TETRA_HEARD_MAX; i++) {
		tetra_heard_t *h = &m->heard[i];

		if (h->ssi == ssi)
			return h;
		// Room for a new one: a free entry, else the unmarked one quiet for longest
		if (!h->mark && (!old || (old->ssi && (!h->ssi || (int32_t)(h->ms - old->ms) < 0))))
			old = h;
	}
	if (old) {
		memset(old, 0, sizeof *old);
		old->ssi = ssi;
	}
	return old;
}

static void on_res(void *ctx, const tetra_res_t *r)
{
	tetra_rx_t *m = ctx;

	tetra_follow_res(&m->follow, r);
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++) {	// as the follower read it
		const tetra_call_t *c = &m->follow.call[i];
		tetra_heard_t *h;

		if (!c->um || c->ssi != r->ssi || !c->ssi || c->individual || c->data)
			continue;
		h = entry(m, c->ssi);
		if (!h)
			return;
		h->heard = true;
		h->ms = m->now;
		h->enc = c->enc;
		if (c->party)
			h->party = c->party;
		return;
	}
}

// The two speech frames of a traffic timeslot
static void speak(tetra_rx_t *m, uint8_t um, const uint8_t slot[54], bool stolen, uint16_t *surv)
{
	uint8_t frame[2][TETRA_FRAME_BYTES];
	bool bad[2];

	if (um != m->voice_um || m->now - m->voice_ms > VOICE_GAP_MS)
		tetra_acelp_reset(&m->acelp, m->acelp.tab);
	m->voice_um = um;
	m->voice_ms = m->now;
	tetra_speech_decode(slot, stolen, surv, frame, bad);
	for (unsigned i = 0; i < 2; i++) {
		tetra_acelp_decode(&m->acelp, frame[i], bad[i], m->pcm);
		m->on_pcm(m->pcm_ctx, m->pcm);
	}
}

// A network's traffic timeslot
static void on_slot(void *ctx, uint8_t um, const uint8_t slot[54], bool stolen)
{
	tetra_rx_t *m = ctx;

	if (m->follow.play_um && um == m->follow.play_um)
		speak(m, um, slot, stolen, m->dl.surv);
}

// The direct mode call as one of a network's, for the filter
static tetra_call_t direct_call(const tetra_rx_t *m)
{
	const tetra_dmo_t *d = &m->d.dmo;

	return (tetra_call_t){ .ssi = d->dst, .party = d->talker, .um = 1, .enc = d->enc, .individual = !d->group };
}

static void on_direct_slot(void *ctx, uint8_t um, const uint8_t slot[54], bool stolen)
{
	tetra_rx_t *m = ctx;
	tetra_call_t c = direct_call(m);

	if (m->on_pcm && tetra_follow_wants(&m->follow, &c))
		speak(m, um, slot, stolen, m->d.dmo.surv);
}

static void on_burst(void *ctx, const tetra_burst_t *b)
{
	tetra_rx_t *m = ctx;
	tetra_dmo_t *d = &m->d.dmo;

	tetra_dmo_rx(d, b, m->d.burst_at ? tetra_burst_slots(&m->d.burst, m->d.burst_at, b->at) : 0);
	m->d.burst_at = b->at ? b->at : 1;
	m->d.off_hz = b->off_hz;
	if (d->overs != m->d.overs) {		// someone else talks
		tetra_call_t c = direct_call(m);
		tetra_heard_t *h;

		m->d.overs = d->overs;
		m->voice_um = 0;
		m->d.mcc = d->mcc;
		m->d.mnc = d->mnc;
		tetra_follow_learn(&m->follow, &c);
		h = d->group ? entry(m, d->dst) : NULL;
		if (h) {
			h->heard = true;
			h->ms = m->now;
			h->enc = d->enc;
			h->party = d->talker;
		}
	}
}

bool tetra_rx_voice(tetra_rx_t *m, const tetra_tables_t *t, tetra_pcm_fn on_pcm, void *ctx)
{
	if (!t || !on_pcm || !tetra_tables_ok(t))
		return false;
	tetra_acelp_reset(&m->acelp, t);
	m->on_pcm = on_pcm;
	m->pcm_ctx = ctx;
	if (!m->direct)
		m->dl.on_slot = on_slot;
	return true;
}

bool tetra_rx_open(tetra_rx_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
		   void (*tune)(void *ctx, uint32_t hz), void *ctx)
{
	memset(m, 0, sizeof *m);
	m->quality = 0xFF;
	m->rate_hz = rate_hz;
	m->counts_per_khz = counts_per_khz;
	m->eq = eq;
	m->eq_n = eq_n;
	if (!tetra_fm_open(&m->fm, rate_hz, counts_per_khz, eq, eq_n))
		return false;
	tetra_dl_init(&m->dl, on_res, m);
	tetra_follow_init(&m->follow, &m->dl, tune, ctx);
	return true;
}

static void start(tetra_rx_t *m, uint32_t now_ms)
{
	m->now = m->win_ms = now_ms;
	m->good = m->bad = 0;
	m->quality = 0xFF;
	m->ssi = 0;
	m->voice_um = 0;
}

void tetra_rx_start(tetra_rx_t *m, uint32_t hz, uint32_t now_ms)
{
	start(m, now_ms);
	// A new TMO carrier needs fresh timing and frequency acquisition even after another TMO cell.
	tetra_fm_open(&m->fm, m->rate_hz, m->counts_per_khz, m->eq, m->eq_n);
	if (m->direct) {
		m->direct = false;
		tetra_dl_init(&m->dl, on_res, m);
		if (m->on_pcm)
			m->dl.on_slot = on_slot;
	}
	tetra_follow_start(&m->follow, hz, now_ms);
}

bool tetra_rx_start_direct(tetra_rx_t *m, uint32_t hz, uint32_t now_ms)
{
	if (m->rate_hz > TETRA_BURST_RATE_MAX)
		return false;
	start(m, now_ms);
	tetra_follow_stop(&m->follow);
	m->direct = true;
	memset(&m->d, 0, sizeof m->d);
	tetra_burst_open(&m->d.burst, m->rate_hz, m->counts_per_khz, m->eq, m->eq_n, on_burst, m);
	tetra_dmo_init(&m->d.dmo, on_direct_slot, m);
	m->d.hz = hz;
	m->follow.tune(m->follow.ctx, hz);
	return true;
}

void tetra_rx_samples(tetra_rx_t *m, const int16_t *x, uint16_t n)
{
	uint8_t d[64];

	if (m->direct) {
		tetra_burst_rx(&m->d.burst, x, n);
		if (m->d.locked && !m->d.burst.locked)
			tetra_dmo_quiet(&m->d.dmo);
		m->d.locked = m->d.burst.locked;
		return;
	}
	while (n) {
		uint16_t k = n < 64 ? n : 64, s;

		s = tetra_fm_rx(&m->fm, x, k, d);	// at 24 kHz and up, fewer symbols than samples
		for (uint16_t i = 0; i < s; i++)
			tetra_dl_rx(&m->dl, d[i]);
		x += k;
		n = (uint16_t)(n - k);
	}
}

// A count that moved since the last look: shown for a while
static bool lately(uint32_t count, uint32_t *seen, uint32_t *ms, uint32_t now, bool was)
{
	if (count != *seen) {
		*seen = count;
		*ms = now;
		return true;
	}
	return was && now - *ms < SHOWN_MS;
}

void tetra_rx_tick(tetra_rx_t *m, uint32_t now_ms, int16_t rssi_dbm)
{
	const tetra_call_t *c = NULL;
	tetra_call_t direct;
	uint32_t good, bad;

	m->now = now_ms;
	m->rssi = rssi_dbm;
	if (m->direct) {
		good = m->d.dmo.crc_good;
		bad = m->d.dmo.crc_bad;
		m->d.network = lately(m->d.dmo.networks, &m->d.networks, &m->d.network_ms, now_ms, m->d.network);
		m->d.cloaked = lately(m->d.dmo.hidden, &m->d.hidden, &m->d.hidden_ms, now_ms, m->d.cloaked);
		direct = direct_call(m);
		if (m->d.dmo.talking && tetra_follow_wants(&m->follow, &direct))
			c = &direct;
	} else {
		tetra_follow_tick(&m->follow, now_ms, rssi_dbm);
		good = m->dl.crc_good;
		bad = m->dl.crc_bad;
		c = tetra_follow_playing(&m->follow);
	}
	if (now_ms - m->win_ms >= QUALITY_MS) {
		// The counters start again with a new cell
		uint32_t g = good - (good >= m->good ? m->good : 0), b = bad - (bad >= m->bad ? m->bad : 0);

		m->quality = g + b ? (uint8_t)(g * 100 / (g + b)) : 0xFF;
		m->good = good;
		m->bad = bad;
		m->win_ms = now_ms;
	}
	if (m->ssi && (!c || c->ssi != m->ssi)) {
		if (!m->individual) {
			m->last_ssi = m->ssi;
			m->last_party = m->party;
			m->last_ms = now_ms;
		}
		m->ssi = 0;
	}
	if (c) {
		if (!m->ssi)
			m->call_ms = now_ms;
		m->ssi = c->ssi;
		m->party = c->party;
		m->individual = c->individual;
	}
}

static void view_direct(const tetra_rx_t *m, tetra_view_t *v)
{
	const tetra_dmo_t *d = &m->d.dmo;

	v->direct = true;
	v->network = m->d.network;
	v->state = TETRA_CAMPED;
	v->hz = m->d.hz;
	v->off_hz = m->d.off_hz;
	v->mcc = m->d.mcc;
	v->mnc = m->d.mnc;
	v->cell = v->mcc != 0;
	v->comm = d->comm;
	v->relay = d->relay;
	v->calls = d->in_call;
	if (d->in_call && !m->ssi) {		// not heard: why
		v->individual = !d->group;
		v->ssi = d->group ? d->dst : 0;
		v->party = d->group ? d->talker : 0;
		v->enc = d->enc;
		v->held = !d->talking;
		v->call_ms = m->now;
	} else if (m->d.cloaked) {
		v->enc = true;
	}
}

static void view_network(const tetra_rx_t *m, tetra_view_t *v)
{
	const tetra_follow_t *f = &m->follow;
	const tetra_dl_t *d = &m->dl;

	v->state = (uint8_t)f->state;
	v->cell = d->valid;
	v->sysinfo = d->sysinfo;
	v->air_enc = (d->services & 2u) != 0;		// BS service details (18.5.2), air interface encryption
	v->follow = f->state == TETRA_FOLLOWING;
	v->cc = d->cc;
	v->mcc = d->mcc;
	v->mnc = d->mnc;
	v->la = d->la;
	v->hz = f->hz;
	v->main_hz = d->main_hz;
	v->off_hz = tetra_fm_off_hz(&m->fm);
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++) {
		const tetra_call_t *c = &f->call[i];

		if (!c->um || !c->live)
			continue;
		v->calls++;
		// Not heard, and why. One to hear that is quiet between two talkers isn't "not marked"
		if (!m->ssi && !v->ssi && !v->individual && (tetra_follow_shows(f, c) || tetra_follow_wants(f, c))) {
			v->ssi = c->individual ? 0 : c->ssi;
			v->party = c->individual ? 0 : c->party;
			v->enc = c->enc;
			v->individual = c->individual;
			v->data = c->data;
			v->held = tetra_follow_wants(f, c);
			v->call_ms = m->now;
		}
	}
	for (unsigned i = 0; i < d->nb_n && i < TETRA_NB_MAX; i++) {
		v->nb_hz[v->nb_n] = tetra_dl_hz(d, d->nb[i].carrier, d->nb[i].band, d->nb[i].offset);
		v->nb_la[v->nb_n] = d->nb[i].la;
		if (v->nb_hz[v->nb_n])
			v->nb_n++;
	}
}

void tetra_rx_view(const tetra_rx_t *m, tetra_view_t *v)
{
	memset(v, 0, sizeof *v);
	if (m->direct)
		view_direct(m, v);
	else
		view_network(m, v);
	v->voice = m->on_pcm != NULL;
	v->filter = m->filter;
	v->private_calls = m->follow.private_calls;
	v->quality = m->quality;
	v->rssi_dbm = m->rssi;
	for (unsigned i = 0; i < TETRA_HEARD_MAX; i++)
		v->marks = (uint8_t)(v->marks + m->heard[i].mark);
	if (m->ssi) {
		v->playing = true;
		v->ssi = m->ssi;
		v->party = m->party;
		v->call_ms = m->call_ms;
		v->enc = false;
		v->individual = m->individual;
	}
	v->last_ssi = m->last_ssi;
	v->last_party = m->last_party;
	v->last_ms = m->last_ms;
}

// a goes above b: marked first, then heard, then the latest; the number breaks a tie
static bool above(const tetra_heard_t *a, const tetra_heard_t *b)
{
	if (a->mark != b->mark)
		return a->mark;
	if (!a->mark && a->heard && b->heard && a->ms != b->ms)
		return (int32_t)(a->ms - b->ms) > 0;
	return a->ssi < b->ssi;		// marked ones by number: they stay where they are
}

bool tetra_rx_group(const tetra_rx_t *m, uint8_t i, tetra_heard_t *g)
{
	for (unsigned k = 0; k < TETRA_HEARD_MAX; k++) {
		unsigned rank = 0;

		if (!m->heard[k].ssi)
			continue;
		for (unsigned j = 0; j < TETRA_HEARD_MAX; j++)
			rank += m->heard[j].ssi && above(&m->heard[j], &m->heard[k]);
		if (rank == i) {
			*g = m->heard[k];
			return true;
		}
	}
	return false;
}

static void apply(tetra_rx_t *m)
{
	uint32_t ssi[TETRA_GROUPS_MAX];
	uint8_t n = 0;

	if (m->filter)
		for (unsigned i = 0; i < TETRA_HEARD_MAX && n < TETRA_GROUPS_MAX; i++)
			if (m->heard[i].mark)
				ssi[n++] = m->heard[i].ssi;
	if (!n)
		m->filter = false;		// nothing marked: hearing nothing at all helps nobody
	tetra_follow_groups(&m->follow, ssi, n);
}

bool tetra_rx_mark(tetra_rx_t *m, uint32_t ssi, bool on)
{
	tetra_heard_t *h = ssi ? entry(m, ssi) : NULL;

	if (!h)
		return false;
	h->mark = on;
	if (!on && !h->heard && !h->before)
		memset(h, 0, sizeof *h);	// typed, never heard
	apply(m);
	return true;
}

void tetra_rx_remember(tetra_rx_t *m, uint32_t ssi, bool enc)
{
	tetra_heard_t *h = ssi ? entry(m, ssi) : NULL;

	if (h) {
		h->before = true;
		h->enc = enc;
	}
}

void tetra_rx_filter(tetra_rx_t *m, bool on)
{
	m->filter = on;
	apply(m);
}

void tetra_rx_private(tetra_rx_t *m, bool on) { tetra_follow_private(&m->follow, on); }
