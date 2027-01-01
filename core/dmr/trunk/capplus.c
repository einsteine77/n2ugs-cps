// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Motorola Capacity Plus, listen only (capplus.h). Ported from W2WFP's radioworks (core/dmr/trunk/cp_ms.c, MIT) and
// changed for the N2UGS fork: capplus.h says what
#include <string.h>
#include "dmr/trunk/capplus.h"
#include "dmr/trunk/xpt.h"

#define CSBKO_NEIGHBORS		0x3B
#define CSBKO_PREAMBLE		0x3D
#define CSBKO_SITE_STATUS	0x3E
#define SLCO_REST		0x0F
#define SEG_LAST		1u	// a status block's segment bits
#define SEG_FIRST		2u
#define ID_ALL			0xFFFFFFu
#define MASK_TG			0xFFu
#define MASK_RADIO		0xFFFFu

static bool since(uint32_t now, uint32_t t, uint32_t ms)
{
	return (uint32_t)(now - t) >= ms;
}

static uint8_t lsn_rep(uint8_t lsn) { return (uint8_t)((lsn + 1u) / 2u); }
static uint8_t lsn_slot(uint8_t lsn) { return (lsn & 1u) != 0 ? 1 : 2; }

static bool have_rep(const cap_ms_t *ms, uint8_t rep)
{
	return rep >= 1 && rep <= CAP_REP_MAX && (ms->cfg.have & (1u << (rep - 1u))) != 0;
}

// ---- Parsers ----

bool cap_lc_parse(const uint8_t lc[9], cap_lc_t *out)
{
	uint8_t flco = lc[0] & 0x3Fu;
	if (lc[1] != CAP_FID) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	switch (flco) {
	case 4:		// a group call's grant: an 8-bit talkgroup, a 16-bit radio
	case 7:		// a private call's
		out->group = flco == 4;
		out->dst = out->group ? lc[5] : ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
		out->rest = lc[6] & 0x1Fu;
		out->src = ((uint32_t)lc[7] << 8) | lc[8];
		break;
	case 0:		// the call going on, laid out as ETSI's
	case 32:
	case 3:
	case 35:
		out->group = (flco & 0x1Fu) == 0;
		out->dst = ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
		out->src = ((uint32_t)lc[7] << 8) | lc[8];
		break;
	default:
		return false;
	}
	if (out->group) {
		out->dst &= MASK_TG;
	} else if (out->dst != ID_ALL) {
		out->dst &= MASK_RADIO;
	}
	return true;
}

void cap_lc_std(uint8_t lc[9])
{
	cap_lc_t l;
	if (!cap_lc_parse(lc, &l)) {
		return;
	}
	lc[0] = l.group ? 0 : 3;
	lc[3] = (uint8_t)(l.dst >> 16);
	lc[4] = (uint8_t)(l.dst >> 8);
	lc[5] = (uint8_t)l.dst;
	lc[6] = 0;
	lc[7] = (uint8_t)(l.src >> 8);
	lc[8] = (uint8_t)l.src;
}

uint8_t cap_slc_rest(uint32_t slc)
{
	uint8_t lsn = (uint8_t)((slc >> 8) & 0x1Fu);
	if (((slc >> 24) & 0x0Fu) != SLCO_REST || ((slc >> 16) & 0xFFu) != CAP_FID || lsn > CAP_LSN_MAX) {
		return 0;
	}
	return lsn;
}

typedef struct {
	uint16_t voice, radio;	// bit n - 1: a group or private call on LSN n
	uint16_t dst[CAP_LSN_MAX];
	uint16_t rid[CAP_LSN_MAX];
} activity_t;

// One bank of 8 LSNs: a flag octet, then for each flagged one its talkgroup (1 octet) or radio (2)
static bool bank(const uint8_t *d, uint8_t len, uint8_t *at, uint8_t first, uint8_t size, uint16_t *map, uint16_t *ids)
{
	if (*at >= len) {
		return false;
	}
	uint8_t flags = d[(*at)++];
	for (uint8_t i = 0; i < 8; i++) {
		if (!(flags & (0x80u >> i))) {
			continue;
		}
		if ((unsigned)*at + size > len) {
			return false;
		}
		uint16_t v = d[(*at)++];
		if (size == 2) {
			v = (uint16_t)((v << 8) | d[(*at)++]);
		}
		ids[first + i] = v;
		*map |= (uint16_t)(1u << (first + i));
	}
	return true;
}

static bool activity(const uint8_t *d, uint8_t len, activity_t *a)
{
	uint8_t at = 0;
	memset(a, 0, sizeof(*a));
	if (!bank(d, len, &at, 0, 1, &a->voice, a->dst) || !bank(d, len, &at, 8, 1, &a->voice, a->dst)) {
		return false;
	}
	// The octet after them: bit 7 set, the private calls' banks follow. Cut short, the group calls still stand
	if (at < len && (d[at++] & 0x80u) != 0) {
		if (!bank(d, len, &at, 0, 2, &a->radio, a->rid) || !bank(d, len, &at, 8, 2, &a->radio, a->rid)) {
			a->radio = 0;
		}
	}
	return true;
}

// ---- The engine ----

static void go(cap_ms_t *ms, uint32_t now, uint8_t rep, uint8_t slot)
{
	if (ms->tuned == rep && ms->tuned_slot == slot) {
		return;
	}
	if (ms->tuned != rep) {
		// Another frequency: nothing heard until it settles, and a status begun on the old one is over
		ms->tuned_ms = now;
		ms->seg[0].open = ms->seg[1].open = false;
	}
	ms->tuned = rep;
	ms->tuned_slot = slot;
	ms->retune = true;
}

static void hunt(cap_ms_t *ms)
{
	ms->state = CAP_HUNT;
	ms->hunting_on = false;
	ms->hunts++;
}

static void to_rest(cap_ms_t *ms, uint32_t now)
{
	if (have_rep(ms, lsn_rep(ms->rest))) {
		ms->state = CAP_REST;
		ms->last_ms = now;
		go(ms, now, lsn_rep(ms->rest), 0);
	} else {
		hunt(ms);
	}
}

static void leave(cap_ms_t *ms, uint32_t now, bool user)
{
	ms->left = ms->call;
	ms->left_ms = now;
	ms->left_user = user;
	ms->returns++;
	to_rest(ms, now);
}

// Heard on the channel tuned to, settled, in its color code
static bool heard(const cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc)
{
	return ms->tuned != 0 && slot >= 1 && slot <= 2 && since(now, ms->tuned_ms, CAP_SETTLE_MS) &&
	       cc == ms->cfg.cc[ms->tuned - 1u];
}

// The rest channel's LSN heard: noted. False: none, or it is on a repeater the codeplug doesn't have
static bool rest_note(cap_ms_t *ms, uint32_t now, uint8_t lsn)
{
	if (lsn == 0 || lsn > CAP_LSN_MAX) {
		return false;
	}
	ms->msgs++;
	if (!have_rep(ms, lsn_rep(lsn))) {
		ms->unmapped++;
		return false;
	}
	ms->last_ms = now;
	ms->rest = lsn;
	return true;
}

// ... and moved to, unless a call is followed
static void rest_seen(cap_ms_t *ms, uint32_t now, uint8_t lsn)
{
	if (rest_note(ms, now, lsn) && ms->state != CAP_CALL) {
		ms->state = CAP_REST;
		go(ms, now, lsn_rep(lsn), 0);
	}
}

static bool is_xpt(const cap_ms_t *ms) { return (ms->cfg.opts & CAP_OPT_XPT) != 0; }

// XPT: a message of the site, naming its free repeater (0: none, or none named). The radio waits there; with none free
// it stays where it hears the site, every repeater listing all the calls
static void free_seen(cap_ms_t *ms, uint32_t now, uint8_t rep)
{
	if (rep != 0 && have_rep(ms, rep)) {
		rest_seen(ms, now, (uint8_t)(2u * rep - 1u));
		return;
	}
	ms->msgs++;
	ms->unmapped += rep != 0;
	if (ms->state != CAP_CALL) {
		ms->rest = (uint8_t)(2u * ms->tuned - 1u);
		ms->state = CAP_REST;
		ms->last_ms = now;
	}
}

static bool wants(const cap_ms_t *ms, const cap_lc_t *l)
{
	if (l->group) {
		return ms->cfg.wants != NULL && ms->cfg.wants(ms->cfg.ctx, l->dst);
	}
	return (ms->cfg.opts & CAP_OPT_PRIVATE) != 0 && ms->cfg.own_id != 0 &&
	       (l->dst == ms->cfg.own_id || l->dst == ID_ALL);
}

static bool same(const cap_call_t *c, const cap_lc_t *l)
{
	return c->group == l->group && c->dst == l->dst;
}

static void set_call(cap_ms_t *ms, uint8_t lsn, const cap_lc_t *l)
{
	ms->call.lsn = lsn;
	ms->call.slot = lsn_slot(lsn);
	ms->call.group = l->group;
	ms->call.dst = l->dst;
	ms->call.src = l->src;
}

static void follow(cap_ms_t *ms, uint32_t now, uint8_t lsn, const cap_lc_t *l)
{
	if (!have_rep(ms, lsn_rep(lsn))) {
		ms->unmapped++;
		return;
	}
	set_call(ms, lsn, l);
	ms->state = CAP_CALL;
	ms->call_ms = now;
	ms->voice_ms = now;
	ms->end_ms = 0;
	ms->others = 0;
	ms->left.lsn = 0;
	ms->calls++;
	go(ms, now, lsn_rep(lsn), lsn_slot(lsn));
}

void cap_ms_start(cap_ms_t *ms, const cap_cfg_t *cfg, uint32_t now)
{
	memset(ms, 0, sizeof(*ms));
	ms->cfg = *cfg;
	ms->last_ms = now;
	hunt(ms);
}

void cap_ms_slc(cap_ms_t *ms, uint32_t now, uint32_t slc)
{
	uint8_t rep;
	if (ms->tuned == 0 || !since(now, ms->tuned_ms, CAP_SETTLE_MS)) {
		return;
	}
	if (!is_xpt(ms)) {
		rest_seen(ms, now, cap_slc_rest(slc));
	} else if (xpt_slc(slc, &rep)) {
		free_seen(ms, now, rep);
	}
}

// Join a wanted call the status lists. all: the LSNs it tells of (bit n - 1: LSN n)
static void late_entry(cap_ms_t *ms, uint32_t now, const activity_t *a, uint16_t all)
{
	if (ms->left.lsn != 0 && (all & (1u << (ms->left.lsn - 1u))) != 0) {
		uint16_t bit = (uint16_t)(1u << (ms->left.lsn - 1u));
		uint16_t on = ms->left.group ? a->voice & bit : a->radio & bit;
		uint16_t id = ms->left.group ? a->dst[ms->left.lsn - 1u] : a->rid[ms->left.lsn - 1u];
		bool listed = on != 0 && id == (uint16_t)ms->left.dst;
		if (!listed || (!ms->left_user && since(now, ms->left_ms, CAP_REGRANT_MS))) {
			ms->left.lsn = 0;	// over, or time to join it again
		}
	}
	for (uint8_t k = 0; k < 2u * CAP_LSN_MAX; k++) {
		uint8_t i = k % CAP_LSN_MAX;
		bool group = k < CAP_LSN_MAX;
		if (!((group ? a->voice : a->radio) & (1u << i))) {
			continue;
		}
		cap_lc_t l = { .dst = group ? a->dst[i] : a->rid[i], .group = group };
		if (ms->left.lsn == i + 1u && same(&ms->left, &l)) {
			continue;
		}
		if (wants(ms, &l) && have_rep(ms, lsn_rep((uint8_t)(i + 1u)))) {
			follow(ms, now, (uint8_t)(i + 1u), &l);
			return;
		}
	}
}

// An XPT site's: each status block stands by itself, for six timeslots. A private call's target is a hash there, so only
// its LC can tell whose it is
static void xpt_csbk(cap_ms_t *ms, uint32_t now, const uint8_t d[12])
{
	xpt_status_t st;
	if (!xpt_status(d, &st)) {
		free_seen(ms, now, 0);
		return;
	}
	activity_t a;
	uint16_t all = 0;
	memset(&a, 0, sizeof(a));
	for (uint8_t i = 0; i < XPT_BANK; i++) {
		uint8_t n = (uint8_t)(st.bank * XPT_BANK + i);
		if (n >= CAP_LSN_MAX) {
			break;
		}
		all |= (uint16_t)(1u << n);
		if (st.state[i] == XPT_SLOT_GROUP && st.id[i] != 0) {
			a.voice |= (uint16_t)(1u << n);
			a.dst[n] = st.id[i];
		}
	}
	free_seen(ms, now, st.free);
	if (ms->state == CAP_REST) {
		late_entry(ms, now, &a, all);
	}
}

void cap_ms_csbk(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, const uint8_t d[12])
{
	if (d[1] != (is_xpt(ms) ? XPT_FID : CAP_FID) || !heard(ms, now, slot, cc)) {
		return;
	}
	if (is_xpt(ms)) {
		xpt_csbk(ms, now, d);
		return;
	}
	switch (d[0] & 0x3Fu) {
	case CSBKO_PREAMBLE:
		rest_seen(ms, now, d[7] & 0x1Fu);
		return;
	case CSBKO_NEIGHBORS:
		rest_seen(ms, now, d[2] & 0x1Fu);
		return;
	case CSBKO_SITE_STATUS:
		break;
	default:
		return;
	}
	uint8_t part = d[2] >> 6, rest = d[2] & 0x1Fu, i = (d[2] >> 5) & 1u;
	bool ready = false;
	activity_t a;
	if (part & SEG_FIRST) {
		ms->seg[i].len = 0;
		ms->seg[i].rest = rest;
		ms->seg[i].open = true;
	} else if (ms->seg[i].open && (ms->seg[i].rest != rest || since(now, ms->seg[i].ms, CAP_STATUS_GAP_MS))) {
		ms->seg[i].open = false;
	}
	if (ms->seg[i].open && ms->seg[i].len + CAP_SEG_OCTETS <= CAP_SEG_MAX) {
		memcpy(&ms->seg[i].d[ms->seg[i].len], &d[3], CAP_SEG_OCTETS);
		ms->seg[i].len = (uint8_t)(ms->seg[i].len + CAP_SEG_OCTETS);
		ms->seg[i].ms = now;
		if (part & SEG_LAST) {
			ms->seg[i].open = false;
			ready = activity(ms->seg[i].d, ms->seg[i].len, &a);
		}
	} else {
		ms->seg[i].open = false;
	}
	rest_seen(ms, now, rest);	// may retune: the status is read before it
	if (ready && ms->state == CAP_REST) {
		late_entry(ms, now, &a, 0xFFFFu);
	}
}

bool cap_ms_setup(const cap_ms_t *ms, const uint8_t lc[9])
{
	xpt_lc_t x;
	return is_xpt(ms) && xpt_lc_parse(lc, &x) && x.setup;
}

// An XPT call's setup names the call's timeslot, on this repeater or another
static void xpt_setup(cap_ms_t *ms, uint32_t now, const xpt_lc_t *x)
{
	cap_lc_t l = { .dst = x->dst, .src = x->src, .group = x->group };
	uint8_t lsn = (uint8_t)(2u * (x->rep - 1u) + x->slot);
	if (ms->state == CAP_CALL) {
		// The call followed goes on elsewhere: only once its last over has ended
		if (same(&ms->call, &l) && lsn != ms->call.lsn && ms->end_ms != 0) {
			follow(ms, now, lsn, &l);
		}
	} else if (wants(ms, &l) && have_rep(ms, x->rep)) {
		follow(ms, now, lsn, &l);
		if (x->free != 0) {
			rest_note(ms, now, (uint8_t)(2u * x->free - 1u));
		}
	} else {
		free_seen(ms, now, x->free);
	}
}

static bool lc_parse(const cap_ms_t *ms, const uint8_t lc[9], cap_lc_t *l)
{
	xpt_lc_t x;
	if (!is_xpt(ms)) {
		return cap_lc_parse(lc, l);
	}
	if (!xpt_lc_parse(lc, &x) || x.setup) {
		return false;
	}
	*l = (cap_lc_t){ .dst = x.dst, .src = x.src, .group = x.group };
	return true;
}

void cap_ms_lc(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool sure)
{
	cap_lc_t l;
	xpt_lc_t x;
	if (!heard(ms, now, slot, cc)) {
		return;
	}
	if (is_xpt(ms) && sure && xpt_lc_parse(lc, &x) && x.setup) {
		xpt_setup(ms, now, &x);
		return;
	}
	if (!lc_parse(ms, lc, &l)) {
		return;
	}
	// The call is where it is heard, whatever the rest channel was
	uint8_t lsn = (uint8_t)(2u * (ms->tuned - 1u) + slot);
	bool rest = sure && rest_note(ms, now, l.rest);
	if (ms->state == CAP_CALL) {
		if (slot != ms->call.slot) {
			return;
		}
		if (same(&ms->call, &l)) {
			ms->others = 0;
			if (l.src != 0) {
				ms->call.src = l.src;
			}
			return;
		}
		// Another call has the slot. An embedded LC's check is weak: two in a row
		ms->others = (uint8_t)(ms->others + (sure ? 2u : 1u));
		if (ms->others < 2u) {
			return;
		}
		if (wants(ms, &l)) {
			follow(ms, now, lsn, &l);
		} else {
			leave(ms, now, false);
		}
		return;
	}
	if (sure && wants(ms, &l) && !(ms->left_user && ms->left.lsn == lsn && same(&ms->left, &l) && l.rest == 0)) {
		follow(ms, now, lsn, &l);
	} else if (rest) {
		rest_seen(ms, now, l.rest);	// another's call: the rest channel has moved, and so do we
	}
}

void cap_ms_voice(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc, bool end)
{
	if (!cap_ms_plays(ms, now, slot, cc)) {
		return;
	}
	if (!end) {
		ms->voice_ms = now;
		ms->end_ms = 0;
	} else if (ms->end_ms == 0) {
		ms->end_ms = now != 0 ? now : 1u;	// the first of several: the site repeats them through its hang time
	}
}

void cap_ms_alive(cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc)
{
	if (ms->state == CAP_CALL || ms->rest == 0 || ms->tuned != lsn_rep(ms->rest) || !heard(ms, now, slot, cc)) {
		return;
	}
	// On the last rest channel known: there still, or back. Had it moved, the short LC and the CSBKs would say so
	ms->state = CAP_REST;
	ms->last_ms = now;
}

bool cap_ms_plays(const cap_ms_t *ms, uint32_t now, uint8_t slot, uint8_t cc)
{
	return ms->state == CAP_CALL && slot == ms->call.slot && heard(ms, now, slot, cc);
}

void cap_ms_leave(cap_ms_t *ms, uint32_t now)
{
	if (ms->state == CAP_CALL) {
		leave(ms, now, true);
	}
}

bool cap_ms_poll(cap_ms_t *ms, uint32_t now, uint8_t *rep, uint8_t *slot)
{
	if (ms->state == CAP_REST && since(now, ms->last_ms, is_xpt(ms) ? CAP_XPT_NOSIG_MS : CAP_NOSIG_MS)) {
		hunt(ms);
	} else if (ms->state == CAP_CALL &&
		   ((ms->end_ms != 0 && since(now, ms->end_ms, CAP_HANG_MS)) ||
		    (ms->end_ms == 0 && since(now, ms->voice_ms, CAP_GAP_MS)) || since(now, ms->call_ms, CAP_CALL_MAX_MS))) {
		leave(ms, now, false);
	}
	if (ms->state == CAP_HUNT && ms->cfg.have != 0 && (!ms->hunting_on || since(now, ms->tuned_ms, CAP_DWELL_MS))) {
		// The next repeater; a hunt begins with the last rest channel's, a fade being likelier than a move
		uint8_t r = ms->tuned;
		if (!ms->hunting_on && have_rep(ms, lsn_rep(ms->rest))) {
			r = (uint8_t)(lsn_rep(ms->rest) - 1u);
		}
		do {
			r = (uint8_t)(r % CAP_REP_MAX + 1u);
		} while (!have_rep(ms, r));
		ms->hunting_on = true;
		go(ms, now, r, 0);
		ms->tuned_ms = now;	// the only repeater: its dwell starts over
	}
	if (!ms->retune) {
		return false;
	}
	ms->retune = false;
	*rep = ms->tuned;
	*slot = ms->tuned_slot;
	return true;
}
