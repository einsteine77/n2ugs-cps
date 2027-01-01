// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA system follower (tetra_follow.h)
#include <stddef.h>
#include <string.h>
#include "tetra_follow.h"

#define SHOWN_MS	400u		// traffic bursts of a call come every 57 ms: gone from this carrier
#define CALL_MS		3000u		// a call is over this long after its marker last showed
#define FOLLOW_MAX_MS	900000u		// back to the control carrier now and then, whatever the call does
#define LEFT_MS		8000u		// a call just left is not followed again at once
#define SETUP_MS	30000u		// a private call rings this long before it has a channel
#define TRY_MS		3000u		// a cell sends a BSCH at least every second
#define LOST_MS		6000u		// no bursts: the cell is gone
#define MEASURE_MS	100u		// the receiver's settling and a level
#define WINDOW_MS	1000u		// the blocks' error share is judged over this
#define WEAK_MIN	6u		// about three bad windows
#define WEAK_MAX	12u
#define SCAN_WEAK_MS	20000u		// between two measurements: weak, poor, and in a good cell
#define SCAN_POOR_MS	10000u
#define SCAN_GOOD_MS	180000u

static void go(tetra_follow_t *f, uint32_t hz, tetra_follow_state_t state, bool same_cell)
{
	f->hz = hz;
	f->state = state;
	f->since = f->now;
	f->play_um = 0;
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++)
		f->call[i].live = false;
	tetra_dl_retune(f->dl, same_cell);
	f->bursts = f->dl->bursts;
	f->good = f->dl->crc_good;
	f->bad = f->dl->crc_bad;
	f->burst_ms = f->win_ms = f->now;
	f->weak = 0;
	f->poor = false;
	f->tune(f->ctx, hz);
}

void tetra_follow_init(tetra_follow_t *f, tetra_dl_t *dl, void (*tune)(void *ctx, uint32_t hz), void *ctx)
{
	memset(f, 0, sizeof *f);
	f->dl = dl;
	f->tune = tune;
	f->ctx = ctx;
	f->state = TETRA_LOST;
	f->roam = true;
}

void tetra_follow_stop(tetra_follow_t *f)
{
	f->state = TETRA_LOST;
	f->play_um = f->follow_um = 0;
	memset(f->call, 0, sizeof f->call);
}

void tetra_follow_start(tetra_follow_t *f, uint32_t hz, uint32_t now_ms)
{
	f->now = f->scan_ms = now_ms;
	f->cell_hz = hz;
	f->bad_main = f->left_ssi = 0;
	memset(f->call, 0, sizeof f->call);
	f->cand[0] = hz;
	f->cand_n = 1;
	f->cand_at = 0;
	go(f, hz, TETRA_TRYING, false);
}

static bool wanted(const tetra_follow_t *f, uint32_t ssi)
{
	for (unsigned i = 0; i < f->groups_n; i++)
		if (f->groups[i] == ssi)
			return true;
	return f->groups_n == 0;
}

static bool member(const tetra_follow_t *f, uint32_t ssi)
{
	for (unsigned i = 0; ssi && i < TETRA_MEMBERS_MAX; i++)
		if (f->member[i] == ssi)
			return true;
	return false;
}

// Who talks in a group to hear: kept only to tell a private call between the groups' radios
void tetra_follow_learn(tetra_follow_t *f, const tetra_call_t *c)
{
	if (!f->groups_n || c->individual || c->data || !c->party || !wanted(f, c->ssi) || member(f, c->party))
		return;
	f->member[f->member_at] = c->party;
	f->member_at = (uint8_t)((f->member_at + 1u) % TETRA_MEMBERS_MAX);
}

// Basic service (14.8.2): encryption, then the communication type
static void service(tetra_call_t *c, uint8_t s)
{
	c->enc = (s & 0x10u) != 0;
	c->individual = (s & 0x0Cu) == 0;
	c->data = (s >> 5) != 0;
}

static tetra_call_t *call_of(tetra_follow_t *f, uint8_t um)
{
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++)
		if (f->call[i].um == um)
			return &f->call[i];
	return NULL;
}

bool tetra_follow_wants(const tetra_follow_t *f, const tetra_call_t *c)
{
	if (c == NULL || !c->ssi || c->enc || c->data)
		return false;
	if (c->individual)
		return f->private_calls && (f->groups_n == 0 || member(f, c->ssi) || member(f, c->party));
	return wanted(f, c->ssi);
}

bool tetra_follow_shows(const tetra_follow_t *f, const tetra_call_t *c)
{
	return c->um && c->live && f->now - c->ms <= SHOWN_MS;
}

static bool same_hz(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) <= 3000u; }

static void follow_end(tetra_follow_t *f)
{
	const tetra_call_t *c = call_of(f, f->follow_um);

	f->left_ssi = c ? c->ssi : 0;
	f->left_ms = f->now;
	f->follow_um = 0;
	go(f, f->cell_hz, TETRA_CAMPED, true);
}

// What to hear changed: a call that is no longer wanted ends
static void changed(tetra_follow_t *f)
{
	f->left_ssi = 0;
	if (f->play_um && !tetra_follow_wants(f, call_of(f, f->play_um)))
		f->play_um = 0;
	if (f->state == TETRA_FOLLOWING && !tetra_follow_wants(f, call_of(f, f->follow_um)))
		follow_end(f);
}

void tetra_follow_groups(tetra_follow_t *f, const uint32_t *ssi, uint8_t n)
{
	f->groups_n = n < TETRA_GROUPS_MAX ? n : TETRA_GROUPS_MAX;
	if (f->groups_n)
		memcpy(f->groups, ssi, f->groups_n * sizeof *ssi);
	f->member_at = 0;
	memset(f->member, 0, sizeof f->member);
	changed(f);
}

void tetra_follow_private(tetra_follow_t *f, bool on)
{
	f->private_calls = on;
	changed(f);
}

void tetra_follow_res(void *follow, const tetra_res_t *r)
{
	tetra_follow_t *f = follow;
	tetra_call_t *c;
	uint32_t hz;
	bool fresh;

	if (f->state != TETRA_CAMPED && f->state != TETRA_FOLLOWING)
		return;
	if (r->addr_type != 6 || r->usage_marker < 4) {
		// A later PDU of a call names the group without its marker: who talks now
		for (unsigned i = 0; i < TETRA_CALLS_MAX && r->party && r->ssi; i++)
			if (f->call[i].um && f->call[i].ssi == r->ssi && !f->call[i].individual) {
				f->call[i].party = r->party;
				tetra_follow_learn(f, &f->call[i]);
			}
		if (r->pdu == TETRA_D_SETUP && r->ssi) {
			unsigned i = 0;

			while (i < TETRA_SETUPS_MAX && f->setup[i].ssi != r->ssi)
				i++;
			if (i == TETRA_SETUPS_MAX) {
				i = f->setup_at;
				f->setup_at = (uint8_t)((i + 1u) % TETRA_SETUPS_MAX);
			}
			f->setup[i].ssi = r->ssi;
			f->setup[i].party = r->party;
			f->setup[i].service = r->service;
			f->setup[i].ms = f->now;
		}
		return;
	}
	c = call_of(f, r->usage_marker);
	fresh = !c || c->ssi != r->ssi;
	if (!c) {
		c = &f->call[0];		// a free entry, else the one quiet for longest
		for (unsigned i = 0; i < TETRA_CALLS_MAX && c->um; i++)
			if (!f->call[i].um || (int32_t)(f->call[i].ms - c->ms) < 0)
				c = &f->call[i];
		memset(c, 0, sizeof *c);
	} else if (c->ssi != r->ssi) {
		memset(c, 0, sizeof *c);	// the marker is another call's now
	}
	c->um = r->usage_marker;
	c->ssi = r->ssi;
	c->ms = f->now;
	for (unsigned i = 0; fresh && i < TETRA_SETUPS_MAX; i++)
		if (f->setup[i].ssi == r->ssi && f->now - f->setup[i].ms < SETUP_MS) {
			service(c, f->setup[i].service);	// what the announcement said of it
			c->party = f->setup[i].party;
		}
	if (r->party)
		c->party = r->party;
	if (r->enc)
		c->enc = true;
	if (r->pdu == TETRA_D_SETUP) {
		service(c, r->service);
	} else if (r->pdu == TETRA_D_CONNECT) {
		c->individual = true;		// only the caller of an individual call is sent one with a traffic channel
	}
	tetra_follow_learn(f, c);
	if (f->state != TETRA_CAMPED || !r->alloc || !tetra_follow_wants(f, c))
		return;
	hz = tetra_dl_hz(f->dl, r->carrier, 0, 0);
	if (!hz || same_hz(hz, f->hz) || f->play_um)
		return;				// on this carrier: pick hears it
	if (c->ssi == f->left_ssi && f->now - f->left_ms < LEFT_MS)
		return;
	f->follow_um = c->um;
	f->alive = f->now;
	go(f, hz, TETRA_FOLLOWING, true);
}

// The call to hear: the one being heard while it shows, else the first wanted one that does
static void pick(tetra_follow_t *f)
{
	const tetra_call_t *c = call_of(f, f->play_um);

	if (f->play_um && tetra_follow_wants(f, c) && f->now - c->ms <= SHOWN_MS)
		return;
	f->play_um = 0;
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++) {
		c = &f->call[i];
		if (c->um && c->live && tetra_follow_wants(f, c) && f->now - c->ms <= SHOWN_MS) {
			f->play_um = c->um;
			return;
		}
	}
}

// The neighbors to measure or try, in the order the network gives them
static void neighbors(tetra_follow_t *f)
{
	f->cand_n = 0;
	f->cand_at = 0;
	if (f->lock_cell)
		return;
	for (unsigned i = 0; i < f->dl->nb_n && i < TETRA_NB_MAX; i++) {
		uint32_t hz = tetra_dl_hz(f->dl, f->dl->nb[i].carrier, f->dl->nb[i].band, f->dl->nb[i].offset);

		if (hz && !same_hz(hz, f->cell_hz))
			f->cand[f->cand_n++] = hz;
	}
}

static void next_candidate(tetra_follow_t *f)
{
	if (++f->cand_at < f->cand_n) {
		go(f, f->cand[f->cand_at], TETRA_TRYING, false);
		return;
	}
	f->state = TETRA_LOST;
	f->play_um = 0;
	memset(f->call, 0, sizeof f->call);
}

static void lost(tetra_follow_t *f)
{
	neighbors(f);
	f->cand[f->cand_n++] = f->cell_hz;	// it may be back
	go(f, f->cand[0], TETRA_TRYING, false);
}

static void measured(tetra_follow_t *f)
{
	unsigned best = 0, db = 6;
	uint32_t to;

	for (unsigned i = 1; i < f->cand_n; i++)
		if (f->cand_dbm[i] > f->cand_dbm[best])
			best = i;
	// The network's own hysteresis, 2 dB a step: the fast reselection's when this cell is weak
	if (f->dl->resel) {
		db = 2u * (f->weak >= WEAK_MIN ? f->dl->resel & 15u : (f->dl->resel >> 4) & 15u);
		if (db < 2)
			db = 2;
	}
	if (f->cand_dbm[best] < f->cell_dbm + (int)db) {
		go(f, f->cell_hz, TETRA_CAMPED, true);
		return;
	}
	to = f->cand[best];
	f->cand[0] = to;
	f->cand[1] = f->cell_hz;
	f->cand_n = 2;
	f->cand_at = 0;
	go(f, to, TETRA_TRYING, false);
}

static void camped(tetra_follow_t *f, int16_t rssi)
{
	const tetra_dl_t *d = f->dl;
	bool busy = f->play_um != 0;
	uint32_t quiet = f->now - f->scan_ms;

	if (f->now - f->burst_ms > LOST_MS) {
		lost(f);
		return;
	}
	// On one of the cell's other carriers: the calls are announced on the main one
	if (!f->lock_cell && d->sysinfo && d->main_hz && !same_hz(d->main_hz, f->hz) && d->main_hz != f->bad_main && !busy) {
		f->cand[0] = d->main_hz;
		f->cand[1] = f->hz;
		f->cand_n = 2;
		f->cand_at = 0;
		f->bad_main = d->main_hz;	// cleared when it answers
		go(f, d->main_hz, TETRA_TRYING, false);
		return;
	}
	if (f->now - f->win_ms >= WINDOW_MS) {
		uint32_t g = d->crc_good - f->good, b = d->crc_bad - f->bad;

		f->win_ms = f->now;
		f->good = d->crc_good;
		f->bad = d->crc_bad;
		f->poor = g + b == 0 || b * 3 > g + b;
		// Fading comes and goes: a good window takes back one bad one, not all
		if (f->poor || b * 10 > g + b)
			f->weak = (uint8_t)(f->weak < WEAK_MAX ? f->weak + 2u : WEAK_MAX);
		else if (f->weak)
			f->weak--;
	}
	if (!f->roam || !d->nb_n || (busy && !f->poor))
		return;
	if (quiet > SCAN_GOOD_MS || (f->weak >= WEAK_MIN && quiet > (f->poor ? SCAN_POOR_MS : SCAN_WEAK_MS))) {
		uint8_t weak = f->weak;

		f->scan_ms = f->now;
		f->cell_dbm = rssi;
		neighbors(f);
		if (f->cand_n) {
			go(f, f->cand[0], TETRA_MEASURING, true);
			f->weak = weak;
		}
	}
}

void tetra_follow_tick(tetra_follow_t *f, uint32_t now_ms, int16_t rssi_dbm)
{
	tetra_dl_t *d = f->dl;

	f->now = now_ms;
	if (d->bursts != f->bursts) {
		f->bursts = d->bursts;
		f->burst_ms = now_ms;
	}
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++) {
		tetra_call_t *c = &f->call[i];

		if (!c->um)
			continue;
		if (d->um_seen[c->um >> 5] & (1u << (c->um & 31u))) {
			c->ms = now_ms;
			c->live = true;
		} else if (now_ms - c->ms > CALL_MS && c->um != f->follow_um)
			c->um = 0;
	}
	if (f->state == TETRA_FOLLOWING && (d->um_seen[f->follow_um >> 5] & (1u << (f->follow_um & 31u))))
		f->alive = now_ms;
	d->um_seen[0] = d->um_seen[1] = 0;

	switch (f->state) {
	case TETRA_CAMPED:
		pick(f);
		camped(f, rssi_dbm);
		break;
	case TETRA_FOLLOWING:
		pick(f);
		if (now_ms - f->alive > CALL_MS || now_ms - f->since > FOLLOW_MAX_MS)
			follow_end(f);
		break;
	case TETRA_MEASURING:
		if (now_ms - f->since < MEASURE_MS)
			break;
		f->cand_dbm[f->cand_at] = rssi_dbm;
		if (++f->cand_at < f->cand_n) {
			uint8_t weak = f->weak;

			go(f, f->cand[f->cand_at], TETRA_MEASURING, true);
			f->weak = weak;
		} else {
			measured(f);
		}
		break;
	case TETRA_TRYING:
		if (d->valid) {
			if (f->cell_hz != f->hz)
				memset(f->call, 0, sizeof f->call);
			f->cell_hz = f->hz;
			if (f->bad_main == f->hz)
				f->bad_main = 0;
			f->state = TETRA_CAMPED;
			f->scan_ms = f->since = now_ms;
		} else if (now_ms - f->since > TRY_MS) {
			if (f->lock_cell)
				go(f, f->cell_hz, TETRA_TRYING, false);
			else
				next_candidate(f);
		}
		break;
	case TETRA_LOST:
		break;
	}
}

const tetra_call_t *tetra_follow_playing(const tetra_follow_t *f)
{
	for (unsigned i = 0; i < TETRA_CALLS_MAX; i++)
		if (f->play_um && f->call[i].um == f->play_um)
			return &f->call[i];
	return NULL;
}
