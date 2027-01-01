// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Patches: after RadioFoundry d290b8a5 and sm00Z's GPL-3.0-or-later version of it (sm00Z/firmware)
// The P25 trunking follower (p25_follow.h, docs/spec/p25-trunking.md 4) and its transmit side (5).
#include "../config.h"
#if CONFIG_P25_TRUNK	// the whole file
#include "p25_follow.h"

#include <string.h>

// It sits in memory the caller places, with the engine; the tightest radio lends both from its vocoder
// (its three pointers and their padding are wider on a 64-bit host)
_Static_assert(sizeof(p25_follow_t) <= 504 + 4 * (sizeof(void *) - 4), "the trunking follower grew past its budget");

#define IDEN_VALID	0x01
#define IDEN_PROG	0x02	// programmed: never replaced off air
#define IDEN_TDMA	0x04
#define IDEN_OFF	0x08	// the transmit offset is known
#define IDEN_OFF_STEP	0x10	// ... in channel spacings, else in 250 kHz units

#define NO_OP		0xFF	// acc.pend: nothing waiting

enum { PH_DWELL, PH_NID, PH_IDENT, PH_BACKOFF, PH_LCCH_RETURN };
// Why a voice channel is left
enum { LEAVE_TERM, LEAVE_ENC, LEAVE_OTHER, LEAVE_PROBE };	// LEAVE_PROBE: W2WFP, a look found no reply

static bool elapsed(uint32_t now, uint32_t since, uint32_t ms)
{
	return (uint32_t)(now - since) >= ms;
}

static void count(uint16_t *c)
{
	if (*c != UINT16_MAX)
		(*c)++;
}

static void count8(uint8_t *c)
{
	if (*c != UINT8_MAX)
		(*c)++;
}

static void tune(p25_follow_t *f, uint32_t hz, uint8_t what, uint32_t id)
{
	f->tuning = true;
	f->acc.heard = false;
	if (f->hooks->tune)
		f->hooks->tune(hz, what, id, f->ctx);
}

// ── Identifiers and channels ──
static uint32_t chan_hz(const p25_follow_t *f, uint16_t ch)
{
	const p25_follow_iden_e *i = &f->iden[ch >> 12];

	if (!(i->flags & IDEN_VALID))
		return 0;
	return p25_chan_hz(ch, i->base_hz, i->spacing5, i->slots);
}

// The subscriber's transmit frequency for a channel whose receive frequency is rx: 0 when the offset is not known
static uint32_t chan_tx_hz(const p25_follow_t *f, uint16_t ch, uint32_t rx)
{
	const p25_follow_iden_e *i = &f->iden[ch >> 12];
	uint32_t mag = (uint32_t)(i->tx_off < 0 ? -(int32_t)i->tx_off : i->tx_off);
	uint32_t unit = (i->flags & IDEN_OFF_STEP) ? i->spacing5 * 5u : 250000u;

	if (!rx || !(i->flags & IDEN_VALID) || !(i->flags & IDEN_OFF) || !unit || mag > UINT32_MAX / unit)
		return 0;
	mag *= unit;
	if (i->tx_off < 0)
		return mag < rx ? rx - mag : 0;
	return mag <= UINT32_MAX - rx ? rx + mag : 0;
}

static void iden_learn(p25_follow_t *f, const p25_iden_air_t *a)
{
	p25_follow_iden_e *i = &f->iden[a->id & 15];
	uint32_t spacing5 = (uint32_t)a->spacing * 25u;

	if (f->cfg->flags & P25_FOLLOW_PLAN_ONLY)
		return;
	if (i->flags & IDEN_PROG) {
		// A programmed identifier without a transmit offset takes the one off air (only that)
		if (!(i->flags & IDEN_OFF)) {
			i->tx_off = a->tx_off;
			i->flags |= (uint8_t)(IDEN_OFF | (a->form == P25_OP_IDEN_UP ? 0 : IDEN_OFF_STEP));
		}
		return;
	}
	// The base is in 5 Hz steps: one past 32 bits of Hz, or none, is not a channel plan
	if (!a->base || a->base > UINT32_MAX / 5 || !spacing5)
		return;
	i->base_hz = a->base * 5u;
	i->spacing5 = (uint16_t)spacing5;
	i->slots = a->slots ? a->slots : 1;
	// The transmit offset: the general form's unit is 250 kHz, the VHF/UHF and TDMA forms' the channel spacing
	// (unconfirmed, docs/spec/p25-trunking.md 9)
	i->tx_off = a->tx_off;
	i->flags = (uint8_t)(IDEN_VALID | IDEN_OFF | (a->form == P25_OP_IDEN_UP ? 0 : IDEN_OFF_STEP) |
			     (a->tdma ? IDEN_TDMA : 0));
	f->view.idens |= (uint16_t)(1u << (a->id & 15));
}

// ── The control channel list: the programmed ones, then the ones learned off air ──
static uint8_t cc_count(const p25_follow_t *f)
{
	return (uint8_t)(f->cfg->ncc + f->nlearn);
}

static uint32_t cc_hz(const p25_follow_t *f, uint8_t i)
{
	if (i < f->cfg->ncc) {
		const p25_follow_cc_t *c = &f->cfg->cc[i];

		return c->hz ? c->hz : c->chan ? chan_hz(f, c->chan) : 0;
	}
	return chan_hz(f, f->learn[i - f->cfg->ncc]);
}

// The inbound frequency of control channel i: programmed, else its receive frequency plus its identifier's offset (its
// channel number programmed, learned, or the one its own broadcasts give)
static uint32_t cc_tx_hz(const p25_follow_t *f, uint8_t i)
{
	uint16_t ch = 0;

	if (i < f->cfg->ncc) {
		if (f->cfg->cc[i].tx_hz)
			return f->cfg->cc[i].tx_hz;
		ch = f->cfg->cc[i].chan;
	} else if (i < cc_count(f)) {
		ch = f->learn[i - f->cfg->ncc];
	}
	if (f->view.cc_pair_known || !ch)
		ch = f->acc.cc_chan;
	if (!f->view.cc_pair_known && !ch)
		return 0;
	if (!f->view.cc_tdma && !f->view.cc_pair_known)
		return chan_tx_hz(f, ch, cc_hz(f, i));
	uint32_t rx = chan_hz(f, ch);
	if (!rx || rx != f->view.cc_hz)
		return 0;
	if (f->view.cc_pair_known && f->acc.cc_in_chan != UINT16_MAX)
		return chan_hz(f, f->acc.cc_in_chan);
	return chan_tx_hz(f, ch, rx);
}

static void cc_learn(p25_follow_t *f, uint16_t ch)
{
	if (!ch)
		return;
	for (uint8_t i = 0; i < f->cfg->ncc; i++)
		if (f->cfg->cc[i].chan == ch)
			return;
	for (uint8_t i = 0; i < f->nlearn; i++)
		if (f->learn[i] == ch)
			return;
	if (f->nlearn < P25_FOLLOW_LEARN) {
		f->learn[f->nlearn++] = ch;
		f->view.learned = f->nlearn;
	}
}

// ── Hunt ──
static void hunt_try(p25_follow_t *f, uint32_t now);

static void hunt_next(p25_follow_t *f, uint32_t now)
{
	uint8_t n = cc_count(f);

	f->tried++;
	if (!n)
		return;
	f->view.cc = (uint8_t)(f->view.cc + 1 >= n ? 0 : f->view.cc + 1);
	hunt_try(f, now);
}

// Tune the candidate view.cc; one with no frequency yet is passed over. A whole pass without an answer: wait on
// the last good one (or the first) a while, longer each pass, then try them all again
// The candidate's frequency as a Phase 1 or a Phase 2 control channel. A Phase 2 one is descrambled with the identity it
// broadcasts, so a try starts with none; what Phase 1 had learned is back when the try is over (registration names it)
static void hunt_tune(p25_follow_t *f, bool tdma)
{
	if (tdma && !f->view.cc_tdma) {
		f->kept_wacn = f->view.wacn;
		f->kept_sysid = f->view.sysid;
	}
	if (tdma) {
		f->view.wacn = UINT32_MAX;
		f->view.sysid = UINT16_MAX;
	} else if (f->view.cc_tdma) {
		f->view.wacn = f->kept_wacn;
		f->view.sysid = f->kept_sysid;
	}
	f->view.cc_tdma = tdma;
	tune(f, f->view.cc_hz, tdma ? P25_FOLLOW_TUNE_LCCH : P25_FOLLOW_TUNE_CONTROL, 0);
}

static void hunt_try(p25_follow_t *f, uint32_t now)
{
	uint8_t n = cc_count(f);
	bool tdma = f->cfg->tdma_cc && f->last_tdma;

	f->have_id = false;
	f->other = false;
	f->view.cc_pair_known = false;
	f->t_state = now;
	while (f->tried < n) {
		uint32_t hz = cc_hz(f, f->view.cc);

		if (hz) {
			f->phase = PH_DWELL;
			f->view.cc_hz = hz;
			hunt_tune(f, tdma);
			return;
		}
		f->tried++;
		f->view.cc = (uint8_t)(f->view.cc + 1 >= n ? 0 : f->view.cc + 1);
	}
	f->phase = PH_BACKOFF;
	f->tried = 0;
	f->view.cc = f->good < n ? f->good : 0;
	f->view.cc_hz = n ? cc_hz(f, f->view.cc) : 0;
	if (f->view.cc_hz)
		hunt_tune(f, tdma);
}

static void acc_lost(p25_follow_t *f);

// ── Patches and simulselects (TIA-102.AABH), receive only ──
#define PATCH_TICK_MS	256u
#define PATCH_SIMUL	0x80	// opts: a simulselect: its members keep their own calls

// A talk group the channel names itself ("every talk group" names none)
static bool group_listed(const p25_follow_cfg_t *c, uint16_t tg)
{
	if (!tg)
		return false;
	if (tg == c->talk_group)
		return true;
	for (uint8_t i = 0; i < c->ngroups; i++)
		if (c->groups[i] == tg)
			return true;
	return false;
}

// Supergroup sg's patch of one kind (Motorola's has no opts), or NULL
static p25_follow_patch_t *patch_find(p25_follow_t *f, uint16_t sg, bool opts)
{
	for (uint8_t i = 0; sg && i < P25_FOLLOW_PATCHES; i++)
		if (f->patch[i].sg == sg && (f->patch[i].opts != 0) == opts)
			return &f->patch[i];
	return NULL;
}

// The member supergroup sg is followed for, 0: no patch of ours
static uint16_t patch_member(const p25_follow_t *f, uint16_t sg)
{
	for (uint8_t i = 0; sg && i < P25_FOLLOW_PATCHES; i++)
		if (f->patch[i].sg == sg)
			return f->patch[i].member;
	return 0;
}

static void patch_drop(p25_follow_t *f, p25_follow_patch_t *p)
{
	if (f->hold_tg == p->sg)
		f->hold_tg = 0;
	memset(p, 0, sizeof *p);
}

// Announced: kept or renewed; with every place taken the oldest goes
static void patch_set(p25_follow_t *f, uint16_t sg, uint16_t member, uint8_t opts, uint32_t now)
{
	uint16_t t = (uint16_t)(now / PATCH_TICK_MS);
	p25_follow_patch_t *p = patch_find(f, sg, opts != 0);

	for (uint8_t i = 0; i < P25_FOLLOW_PATCHES && !p; i++)
		if (!f->patch[i].sg)
			p = &f->patch[i];
	if (!p) {
		p = &f->patch[0];
		for (uint8_t i = 1; i < P25_FOLLOW_PATCHES; i++)
			if ((uint16_t)(t - f->patch[i].t) > (uint16_t)(t - p->t))
				p = &f->patch[i];
		patch_drop(f, p);
	}
	*p = (p25_follow_patch_t){ .sg = sg, .member = member, .t = t, .opts = opts };
}

// On the control channel a patch not renewed runs out. Elsewhere its announcements can't be heard: it doesn't age
static void patch_age(p25_follow_t *f, bool hears, uint32_t now)
{
	uint16_t t = (uint16_t)(now / PATCH_TICK_MS);

	for (uint8_t i = 0; i < P25_FOLLOW_PATCHES; i++) {
		p25_follow_patch_t *p = &f->patch[i];

		if (!p->sg)
			continue;
		if (!hears)
			p->t = t;
		else if ((uint16_t)(t - p->t) >= P25_FOLLOW_REGROUP_MS / PATCH_TICK_MS)
			patch_drop(f, p);
	}
}

static void hunt_start(p25_follow_t *f, uint32_t now)
{
	memset(f->patch, 0, sizeof f->patch);	// the next control channel may be another system's
	acc_lost(f);
	f->view.state = P25_FOLLOW_HUNT;
	count(&f->view.hunts);
	f->t_nocc = now;
	f->tried = 0;
	f->backoff = P25_FOLLOW_BACKOFF_MS;
	f->view.cc = f->good < cc_count(f) ? f->good : 0;
	hunt_try(f, now);
}

static void accept(p25_follow_t *f, uint16_t nac, uint32_t now)
{
	f->view.state = P25_FOLLOW_CONTROL;
	f->view.nac = nac;
	f->view.fallback = false;
	f->good = f->view.cc;
	f->last_tdma = f->view.cc_tdma;
	f->t_good = now;
	f->t_state = now;
	f->acc.heard = true;
	if (f->view.reg == P25_REG_NO_TX || (f->view.cc_tdma && f->view.reg == P25_REG_READY && !f->acc.lcch_addr))
		f->view.reg = P25_REG_IDLE;	// this one may have an inbound frequency
}

static bool any_wacn(const p25_follow_cfg_t *c) { return c->wacn == 0 || c->wacn > 0xFFFFFu; } // 0 hears any
static bool any_sysid(const p25_follow_cfg_t *c) { return c->sysid == 0 || c->sysid > 0xFFFu; } // 0 hears any

// ── Following ──
static bool group_wanted(const p25_follow_t *f, uint16_t tg, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;

	if (!tg)
		return false;
	uint16_t member = patch_member(f, tg);
	if (f->hold_tg && c->hold_ms && !elapsed(now, f->t_hold, c->hold_ms))
		return tg == f->hold_tg || member == f->hold_tg || patch_member(f, f->hold_tg) == tg;
	return (c->flags & P25_FOLLOW_ALL_GROUPS) || member || group_listed(c, tg);
}

static void refuse(p25_follow_t *f, uint8_t why, uint16_t tg)
{
	f->view.refused = why;
	f->view.refused_tg = tg;
}

static bool tdma_channel_ready(const p25_follow_t *f, const p25_follow_iden_e *i)
{
	return f->cfg->tdma_rx && i->slots == 2 &&
	       f->view.wacn <= 0xFFFFFu && f->view.sysid <= 0xFFFu && f->view.nac <= 0xFFFu;
}

// One grant (a group's or a unit to unit call's) on channel ch: followed if wanted and playable. True if followed
static bool consider(p25_follow_t *f, uint8_t op, bool unit, uint16_t ch, uint16_t tg, uint32_t dst, uint32_t src,
		     bool has_svc, uint8_t svc, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;
	const p25_follow_iden_e *i = &f->iden[ch >> 12];
	bool update = op != P25_OP_GRP_V_GRANT && op != P25_OP_UU_V_GRANT;
	uint32_t hz;

	if (unit) {
		if ((c->flags & P25_FOLLOW_NO_UNIT) || !c->unit_id || (dst != c->unit_id && src != c->unit_id))
			return false;
	} else if (!group_wanted(f, tg, now)) {
		return false;
	} else if (src && src == p25_follow_source(f)) {
		// A group call that names us as its talker is not one to listen to: the site repeating the grant of a call
		// we don't hold (its answer to our request is acc_grant's), or another unit with our identity
		return false;
	}
	// The call just left on its terminator: its updates go on a little while, and so do the grants of our own call
	// (we talked, the site repeats them). An encrypted call skipped: its grants repeated and its updates (which carry
	// no service options) are skipped for as long as they come
	// W2WFP (w2wfp.md 29): a clear call's update is the reply's too, when the site gives the reply the same channel and
	// the radio, back on the control channel late, missed its grant. Such an update gets a short look at the channel
	// (probe) instead of being skipped: voice there keeps it, nothing brings it back, the next look a little later
	bool look = false;
	if ((update || f->left_enc || (src && src == c->unit_id)) && ch == f->left_ch && tg == f->left_tg && !elapsed(now, f->t_left, P25_FOLLOW_REJOIN_MS)) {
		if (f->left_enc)
			f->t_left = now;
		// A Phase 2 channel takes longer to lock than a look lasts: its updates are skipped for this while
		if ((i->flags & IDEN_TDMA) || f->left_enc || !update || (src && src == c->unit_id) || (f->probed && !elapsed(now, f->t_left, P25_FOLLOW_PROBE_GAP_MS)))
			return false;
		look = true;
	}
	if (has_svc && (svc & P25_SVC_PROTECTED) && (c->flags & P25_FOLLOW_SKIP_ENC) &&
	    (!(c->flags & P25_FOLLOW_KEYS) || (i->flags & IDEN_TDMA))) {
		count(&f->view.enc_skip);
		refuse(f, P25_REFUSE_ENC, tg);
		f->left_ch = ch;
		f->left_tg = tg;
		f->left_enc = true;
		f->t_left = now;
		return false;
	}
	if (!(i->flags & IDEN_VALID) || !(hz = chan_hz(f, ch))) {
		count(&f->view.no_iden);
		f->view.refused_channel = ch;
		refuse(f, P25_REFUSE_NO_IDEN, tg);
		return false;
	}
	bool tdma = (i->flags & IDEN_TDMA) != 0;
	if (tdma && (unit || !tdma_channel_ready(f, i))) {
		count(&f->view.tdma);
		refuse(f, P25_REFUSE_TDMA, tg);
		return false;
	}
	f->view.state = P25_FOLLOW_VOICE;
	f->view.voice_hz = hz;
	f->view.voice_tdma = tdma;
	f->view.voice_slot = (uint8_t)(ch & 1u);
	f->view.unit_call = unit;
	f->view.enc = has_svc && (svc & P25_SVC_PROTECTED);
	f->view.tg = unit ? 0 : tg;
	f->view.dst = unit ? dst : 0;
	// A patch's call may name its member, a member's during a simulselect the supergroup
	f->view.patch_tg = f->view.alias = unit ? 0 : patch_member(f, tg);
	for (uint8_t n = 0; !unit && n < P25_FOLLOW_PATCHES && !f->view.alias; n++)
		if (f->patch[n].sg && (f->patch[n].opts & PATCH_SIMUL) && f->patch[n].member == tg)
			f->view.alias = f->patch[n].sg;
	f->view.src = src;
	f->left_ch = ch;
	f->tdu_wait = false;
	f->probe = look;
	f->tdma_heard = false;
	f->t_call = f->t_good = now;
	count(&f->view.follows);
	tune(f, hz, unit ? P25_FOLLOW_TUNE_UNIT : P25_FOLLOW_TUNE_GROUP, unit ? dst : tg);
	return true;
}

// Back to the control channel held. why: LEAVE_*; a call that ended on its terminator, or was found encrypted, is
// not joined again on its updates
static void leave(p25_follow_t *f, uint8_t why, uint32_t now)
{
	bool keep = why == LEAVE_TERM || why == LEAVE_ENC || why == LEAVE_PROBE;

	f->tdu_wait = false;
	f->probe = false;
	f->probed = why == LEAVE_PROBE;

	if (!f->view.unit_call && f->cfg->hold_ms && why != LEAVE_ENC) {
		f->hold_tg = f->view.tg;
		f->t_hold = now;
	}
	f->left_tg = keep ? f->view.tg : 0;
	f->left_ch = keep ? f->left_ch : 0;
	f->left_enc = why == LEAVE_ENC;
	f->t_left = now;
	f->view.cc = f->good;
	f->view.cc_hz = cc_hz(f, f->good);
	if (!f->view.cc_hz) {
		// Held without knowing its frequency (taken while waiting on a candidate that had none): look again
		hunt_start(f, now);
		return;
	}
	f->view.state = P25_FOLLOW_CONTROL;
	f->t_good = now;	// the control channel gets its full time to show up again
	tune(f, f->view.cc_hz, f->view.cc_tdma ? P25_FOLLOW_TUNE_LCCH : P25_FOLLOW_TUNE_CONTROL, 0);
}


// ── The transmit side: registration, affiliation, voice requests (docs/spec/p25-trunking.md 5) ──
static bool tx_on(const p25_follow_t *f)
{
	return !f->view.cc_tdma && (f->cfg->flags & P25_FOLLOW_TX) && f->cfg->unit_id;
}

static uint32_t acc_rand(p25_follow_t *f, uint32_t span)
{
	uint32_t r = f->acc.rng;

	r ^= r << 13;
	r ^= r >> 17;
	r ^= r << 5;
	f->acc.rng = r;
	return span ? r % span : 0;
}

static void acc_queue(p25_follow_t *f, uint8_t op, uint32_t now, uint32_t wait)
{
	f->acc.pend = op;
	f->acc.tries = 0;
	f->acc.sent = false;
	f->acc.voice_sent = false;
	f->acc.t_next = now + wait;
}

static void acc_drop(p25_follow_t *f)
{
	f->acc.pend = NO_OP;
	f->acc.sent = false;
	f->acc.voice_sent = false;
}

static void denied(p25_follow_t *f, uint8_t svc, uint8_t reason)
{
	f->view.deny_svc = svc;
	f->view.deny_reason = reason;
	count8(&f->view.denials);
}

static void reg_start(p25_follow_t *f, uint32_t now)
{
	p25_follow_acc_t *a = &f->acc;

	if (f->view.req == P25_REQ_WAIT || f->view.req == P25_REQ_QUEUED)
		f->view.req = P25_REQ_TIMEOUT;	// (registration takes the inbound side: a request in hand is dropped)
	a->lcch_addr = 0;
	f->view.reg = P25_REG_WAIT;
	f->view.aff_tg = 0;
	a->reg_sysid = f->view.sysid;
	a->reg_rfss = f->view.rfss;
	a->reg_site = f->view.site;
	acc_queue(f, P25_ISP_U_REG_REQ, now, acc_rand(f, 2 * P25_ACC_GAP_MS));
}

static void aff_start(p25_follow_t *f, uint32_t now)
{
	if (!f->cfg->talk_group) {
		f->view.reg = P25_REG_READY;	// nothing to affiliate to
		acc_drop(f);
		return;
	}
	f->view.reg = P25_REG_AFF;
	acc_queue(f, P25_ISP_GRP_AFF_REQ, now, acc_rand(f, P25_ACC_GAP_MS));
}

// The control channel was lost: what waited for it ends. A registration that was accepted stands; one under way
// starts again on the next control channel
static void acc_lost(p25_follow_t *f)
{
	p25_follow_acc_t *a = &f->acc;

	a->site_heard = false;
	a->lcch_addr = 0;
	a->cc_chan = 0;
	f->view.rfss = f->view.site = 0xFF;
	if (f->view.req == P25_REQ_WAIT || f->view.req == P25_REQ_QUEUED)
		f->view.req = P25_REQ_TIMEOUT;
	if (f->view.reg == P25_REG_WAIT || f->view.reg == P25_REG_AFF ||
	    (f->view.cc_tdma && f->view.reg == P25_REG_READY))
		f->view.reg = P25_REG_IDLE;
	acc_drop(f);
}

// The site's identity heard: registered elsewhere, register here
static void acc_site(p25_follow_t *f)
{
	p25_follow_acc_t *a = &f->acc;
	uint8_t r = f->view.reg;

	a->site_heard = true;
	if (r == P25_REG_OFF || r == P25_REG_IDLE || r == P25_REG_NO_TX)
		return;
	if (a->reg_site == 0xFF) {
		// Registration began before the site was heard: it is this one
		a->reg_sysid = f->view.sysid;
		a->reg_rfss = f->view.rfss;
		a->reg_site = f->view.site;
		return;
	}
	if (a->reg_sysid != f->view.sysid || a->reg_rfss != f->view.rfss || a->reg_site != f->view.site) {
		f->view.reg = P25_REG_IDLE;
		acc_drop(f);
	}
}

// The block in hand goes now: on the control channel's inbound frequency, through the caller
static void acc_send(p25_follow_t *f, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;
	p25_follow_acc_t *a = &f->acc;
	uint32_t hz = cc_tx_hz(f, f->view.cc);
	uint8_t blk[P25_TSBK_BYTES];
	p25_isp_t m;

	if (!hz) {
		if (a->pend == P25_ISP_GRP_V_REQ)
			f->view.req = P25_REQ_NO_CHAN;
		f->view.reg = P25_REG_NO_TX;
		acc_drop(f);
		return;
	}
	memset(&m, 0, sizeof m);
	m.opcode = a->pend;
	m.src = c->unit_id;
	m.tg = c->talk_group;
	m.wacn = f->view.wacn <= 0xFFFFFu ? f->view.wacn : any_wacn(c) ? 0 : c->wacn;
	m.sysid = f->view.sysid <= 0xFFFu ? f->view.sysid : any_sysid(c) ? 0 : c->sysid;
	p25_isp_make(&m, blk);
	if (!f->hooks->send || !f->hooks->send(hz, blk, f->ctx))
		count8(&f->view.send_fail);	// (as a block without an answer: sent again)
	else if (a->pend == P25_ISP_U_REG_REQ)
		count8(&f->view.reg_tx);
	else if (a->pend == P25_ISP_GRP_AFF_REQ)
		count8(&f->view.aff_tx);
	else {
		a->voice_sent = true;
		count8(&f->view.req_tx);
	}
	a->sent = true;
	a->t_sent = now;
}

// The block in hand got no answer after its last send
static void acc_no_answer(p25_follow_t *f, uint32_t now)
{
	uint8_t op = f->acc.pend;

	acc_drop(f);
	count8(&f->view.timeouts);
	if (op == P25_ISP_GRP_V_REQ) {
		f->view.req = P25_REQ_TIMEOUT;
	} else {
		f->view.reg = P25_REG_RETRY;
		f->acc.t_sent = now;
	}
}

static void acc_registration_tick(p25_follow_t *f, uint32_t now)
{
	p25_follow_acc_t *a = &f->acc;

	if (!(f->cfg->flags & P25_FOLLOW_NO_REG)) {
		if (f->view.reg == P25_REG_IDLE && (a->site_heard || elapsed(now, f->t_state, P25_ACC_SITE_MS))) {
			reg_start(f, now);
		} else if (f->view.reg == P25_REG_RETRY && elapsed(now, a->t_sent, a->backoff)) {
			a->backoff = a->backoff * 2 > P25_ACC_RETRY_MAX ? P25_ACC_RETRY_MAX : a->backoff * 2;
			reg_start(f, now);
		}
	}
}

// On the control channel held, every tick: registration when due, the block in hand sent, resent or given up
static void acc_tick(p25_follow_t *f, uint32_t now)
{
	p25_follow_acc_t *a = &f->acc;

	if (!tx_on(f))
		return;
	if (f->view.reg == P25_REG_NO_TX && f->view.cc_pair_known && cc_tx_hz(f, f->view.cc))
		f->view.reg = (f->cfg->flags & P25_FOLLOW_NO_REG) ? P25_REG_OFF : P25_REG_IDLE;
	acc_registration_tick(f, now);
	if (a->pend == NO_OP)
		return;
	if (a->sent) {
		bool queued = f->view.req == P25_REQ_QUEUED;

		if (!elapsed(now, a->t_sent, queued ? P25_ACC_QUEUE_MS : P25_ACC_ANSWER_MS))
			return;
		if (queued || ++a->tries >= P25_ACC_TRIES) {
			acc_no_answer(f, now);
			return;
		}
		a->sent = false;
		a->t_next = now + P25_ACC_GAP_MS + acc_rand(f, 3 * P25_ACC_GAP_MS);
		return;
	}
	// Sent only after a block of this channel was heard since the tune, so its status symbols are known
	if ((int32_t)(now - a->t_next) < 0 || !a->heard)
		return;
	if (a->busy) {
		count8(&f->view.inb_busy);
		a->t_next = now + P25_ACC_BUSY_MS + acc_rand(f, 3 * P25_ACC_BUSY_MS);
		return;
	}
	acc_send(f, now);
}

// The request in hand is this one and went out at least once. An answer heard before that is not ours: a site that
// repeats its answers to a unit, or to one with our identity, must not register us without a word on the air
static bool acc_asked(const p25_follow_t *f, uint8_t op)
{
	return f->acc.pend == op && (f->acc.sent || f->acc.tries != 0);
}

// Answers addressed to us
static void acc_block(p25_follow_t *f, const p25_tsbk_t *m, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;
	p25_follow_acc_t *a = &f->acc;

	switch (m->kind) {
	case P25_TSBK_REG_RSP:
		if (m->u.reg.id != c->unit_id || f->view.reg != P25_REG_WAIT || !acc_asked(f, P25_ISP_U_REG_REQ) ||
		    (f->view.cc_tdma && (m->u.reg.sysid != f->view.sysid ||
		     (m->u.reg.rv == P25_RV_ACCEPT && !m->u.reg.addr))))
			return;
		if (m->u.reg.rv == P25_RV_ACCEPT) {
			count8(&f->view.reg_ok);
			if (f->view.cc_tdma)
				a->lcch_addr = m->u.reg.addr;
			a->backoff = P25_ACC_RETRY_MS;
			aff_start(f, now);
		} else if (m->u.reg.rv == P25_RV_FAIL) {
			acc_drop(f);
			f->view.reg = P25_REG_RETRY;
			a->t_sent = now;
		} else {
			acc_drop(f);
			f->view.reg = P25_REG_DENIED;
			denied(f, P25_ISP_U_REG_REQ, m->u.reg.rv);
		}
		break;
	case P25_TSBK_AFF_RSP:
		if (m->u.aff.dst != p25_follow_source(f) || f->view.reg != P25_REG_AFF || m->u.aff.tg != c->talk_group ||
		    !acc_asked(f, P25_ISP_GRP_AFF_REQ))
			return;
		acc_drop(f);
		if (m->u.aff.gav == P25_RV_ACCEPT) {
			count8(&f->view.aff_ok);
			f->view.reg = P25_REG_READY;
			f->view.aff_tg = m->u.aff.tg;
		} else if (m->u.aff.gav == P25_RV_FAIL) {
			f->view.reg = P25_REG_RETRY;
			a->t_sent = now;
		} else {
			f->view.reg = P25_REG_DENIED;
			denied(f, P25_ISP_GRP_AFF_REQ, m->u.aff.gav);
		}
		break;
	case P25_TSBK_DENY:
	case P25_TSBK_QUEUED:
		// The answer names the request by its opcode
		if (m->u.rsp.dst != p25_follow_source(f) || a->pend == NO_OP || !acc_asked(f, m->u.rsp.svc))
			return;
		if (m->kind == P25_TSBK_QUEUED) {
			if (a->pend == P25_ISP_GRP_V_REQ) {
				count8(&f->view.queued);
				f->view.req = P25_REQ_QUEUED;
				a->sent = true;
				a->t_sent = now;
			}
			return;
		}
		denied(f, m->u.rsp.svc, m->u.rsp.reason);
		if (a->pend == P25_ISP_GRP_V_REQ)
			f->view.req = P25_REQ_DENIED;
		else
			f->view.reg = P25_REG_DENIED;
		acc_drop(f);
		break;
	default:
		break;
	}
}

// A grant: true when it is ours (the answer to our voice request), which tunes our voice channel
static bool acc_grant(p25_follow_t *f, uint8_t op, const p25_grant_t *g, int32_t inbound, uint16_t nac, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;
	uint32_t rx, tx;

	if ((f->view.req != P25_REQ_WAIT && f->view.req != P25_REQ_QUEUED) || op != P25_OP_GRP_V_GRANT ||
	    g->src != p25_follow_source(f) || g->tg != c->talk_group || !acc_asked(f, P25_ISP_GRP_V_REQ))
		return false;
	const p25_follow_iden_e *i = &f->iden[g->ch >> 12];
	bool tdma = (i->flags & IDEN_TDMA) != 0;
	if (tdma && c->tdma_rx && (nac != f->view.nac || !f->acc.voice_sent))
		return false;
	acc_drop(f);
	count8(&f->view.req_grant);
	rx = chan_hz(f, g->ch);
	if (inbound >= 0 && inbound != UINT16_MAX) {
		uint16_t in = (uint16_t)inbound;
		const p25_follow_iden_e *j = &f->iden[in >> 12];
		// BBAC defines one logical channel for both directions of this duplex resource.
		tx = !tdma || ((j->flags & IDEN_TDMA) && j->slots == 2 && !((in ^ g->ch) & 1u))
			? chan_hz(f, in) : 0;
	} else {
		tx = chan_tx_hz(f, g->ch, rx);
	}
	if (!rx || !tx || tdma) {
		f->view.req = P25_REQ_NO_CHAN;
		return true;
	}
	f->view.req = P25_REQ_TALK;
	f->view.state = P25_FOLLOW_VOICE;
	f->view.voice_hz = rx;
	f->view.talk_hz = tx;
	f->view.voice_tdma = tdma;
	f->view.voice_slot = tdma ? (uint8_t)(g->ch & 1u) : 0;
	f->acc.talk_taken = false;
	f->view.unit_call = false;
	f->view.enc = false;
	f->view.tg = g->tg;
	f->view.src = p25_follow_source(f);
	f->view.dst = 0;
	f->left_ch = f->acc.talk_ch = g->ch;
	f->t_call = f->t_good = now;
	tune(f, rx, P25_FOLLOW_TUNE_TALK, g->tg);
	return true;
}

// ── Blocks ──
_Static_assert(P25_ACC_RETRY_MAX <= UINT16_MAX, "registration delay fits");
static void cc_own_channel(p25_follow_t *f, uint16_t ch, int32_t inbound)
{
	if (inbound >= 0) {
		f->acc.cc_in_chan = (uint16_t)inbound;
		f->view.cc_pair_known = true;
	} else if (!f->view.cc_pair_known || f->acc.cc_chan != ch) {
		f->acc.cc_in_chan = UINT16_MAX;
		f->view.cc_pair_known = f->view.cc_tdma;
	}
	f->acc.cc_chan = ch;
}

// Supergroup calls the control channel grants (Motorola's messages). True if followed
static bool regroup_grant(p25_follow_t *f, uint8_t op, uint16_t ch, uint16_t sg, uint32_t src, bool has_svc, uint8_t svc,
			  uint32_t now)
{
	count(&f->view.grants);
	// Our own request waits: nothing else is followed
	if (f->view.req == P25_REQ_WAIT || f->view.req == P25_REQ_QUEUED)
		return false;
	return consider(f, op, false, ch, sg, 0, src, has_svc, svc, now);
}

// Motorola's patch add and delete: n members at p, high byte first. One we follow is enough
static void regroup_members(p25_follow_t *f, bool add, uint16_t sg, const uint8_t *p, unsigned n, uint32_t now)
{
	p25_follow_patch_t *have = patch_find(f, sg, false);

	for (unsigned i = 0; sg && i < n; i++, p += 2) {
		uint16_t tg = (uint16_t)(p[0] << 8 | p[1]);

		if (add && tg != sg && group_listed(f->cfg, tg)) {
			// A patch in several blocks: the member first taken stays
			patch_set(f, sg, have ? have->member : tg, 0, now);
			return;
		}
		if (!add && have && tg && (tg == have->member || tg == sg)) {
			patch_drop(f, have);
			return;
		}
	}
}

static uint16_t group_word(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

// A manufacturer's block of the control channel held: MFID 90 opcodes 0-3 (patch add, delete, grant, grant update),
// MFID A4 opcode 0x30 (regroup command: patch or simulselect)
static void regroup_block(p25_follow_t *f, const uint8_t b[P25_TSBK_BYTES], uint32_t now)
{
	uint8_t op = b[0] & 0x3F;

	if (b[0] & P25_TSBK_P)
		return;		// its arguments are encrypted
	if (b[1] == 0xA4 && op == 0x30) {
		// Options: simulselect 0x80, a group's (not a unit's) 0x40, active 0x20, sequence 0x1F
		uint8_t opts = b[2];
		uint16_t sg = group_word(b + 3), tg = group_word(b + 8);
		p25_follow_patch_t *have = patch_find(f, sg, true);
		bool seq = have && !((opts ^ have->opts) & 0x1F);

		if (!(opts & 0x20)) {
			if (seq && (!(opts & 0x40) || tg == have->member))
				patch_drop(f, have);
			return;
		}
		if (have && !seq)
			patch_drop(f, have);	// a new sequence replaces the old membership
		if (sg && (opts & 0x40) && group_listed(f->cfg, tg))
			patch_set(f, sg, tg, opts, now);
		return;
	}
	if (b[1] != 0x90)
		return;
	switch (op) {
	case 0:
	case 1:
		regroup_members(f, op == 0, group_word(b + 2), b + 4, 3, now);
		break;
	case 2:
		regroup_grant(f, P25_OP_GRP_V_GRANT, group_word(b + 3), group_word(b + 5),
			      (uint32_t)b[7] << 16 | (uint32_t)b[8] << 8 | b[9], true, b[2], now);
		break;
	case 3:
		if (!regroup_grant(f, P25_OP_GRP_V_UPDT, group_word(b + 2), group_word(b + 4), 0, false, 0, now) &&
		    group_word(b + 6))
			regroup_grant(f, P25_OP_GRP_V_UPDT, group_word(b + 6), group_word(b + 8), 0, false, 0, now);
		break;
	default:
		break;
	}
}

static void on_block(p25_follow_t *f, const uint8_t blk[P25_TSBK_BYTES], int32_t inbound, uint16_t nac, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;
	uint8_t st = f->view.state;
	p25_tsbk_t m;
	bool known = p25_tsbk_parse(blk, &m);

	if (st != P25_FOLLOW_HUNT && st != P25_FOLLOW_CONTROL)
		return;
	if (c->nac != P25_NAC_ANY && nac != c->nac) {
		// Another system on the frequency
		count(&f->view.wrong_sys);
		if (st == P25_FOLLOW_HUNT && f->phase != PH_BACKOFF)
			hunt_next(f, now);
		return;
	}
	if (m.kind == P25_TSBK_MFR) {
		count(&f->view.mfr);
	} else if (f->view.op[m.opcode] != UINT8_MAX) {
		f->view.op[m.opcode]++;
	}
	if (st == P25_FOLLOW_HUNT) {
		bool need = !any_wacn(c) || !any_sysid(c);

		// A system identity: it decides the candidate
		if (known && (m.kind == P25_TSBK_NET || (m.kind == P25_TSBK_RFSS && any_wacn(c)))) {
			uint16_t sysid = m.kind == P25_TSBK_NET ? m.u.net.sysid : m.u.site.sysid;
			bool ok = (any_sysid(c) || sysid == c->sysid) && (m.kind != P25_TSBK_NET || any_wacn(c) || m.u.net.wacn == c->wacn);

			if (!ok) {
				count(&f->view.wrong_sys);
				if (f->phase != PH_BACKOFF)
					hunt_next(f, now);
				return;
			}
			f->have_id = true;
		}
		if (need && !f->have_id) {
			if (f->phase == PH_DWELL || f->phase == PH_NID) {
				f->phase = PH_IDENT;
				f->t_state = now;
			}
			return;
		}
		accept(f, nac, now);
	}
	f->t_good = now;
	f->acc.heard = true;
	if (m.kind == P25_TSBK_MFR)
		regroup_block(f, blk, now);
	if (!known)
		return;
	switch (m.kind) {
	case P25_TSBK_IDEN:
		iden_learn(f, &m.u.iden);
		break;
	case P25_TSBK_NET:
		if ((!any_wacn(c) && m.u.net.wacn != c->wacn) || (!any_sysid(c) && m.u.net.sysid != c->sysid)) {
			// The channel held now speaks for another system
			count(&f->view.wrong_sys);
			f->good = (uint8_t)(f->view.cc + 1 >= cc_count(f) ? 0 : f->view.cc + 1);
			hunt_start(f, now);
			return;
		}
		f->view.wacn = m.u.net.wacn;
		f->view.sysid = m.u.net.sysid;
		cc_own_channel(f, m.u.net.ch, inbound);
		break;
	case P25_TSBK_RFSS:
		if ((f->view.cc_tdma || f->view.cc_pair_known || inbound >= 0) &&
		    f->view.sysid <= 0xFFFu && m.u.site.sysid != f->view.sysid)
			break;
		f->view.sysid = m.u.site.sysid;
		f->view.rfss = m.u.site.rfss;
		f->view.site = m.u.site.site;
		cc_own_channel(f, m.u.site.ch, inbound);
		acc_site(f);
		break;
	case P25_TSBK_ADJ:
		if (any_sysid(c) || m.u.site.sysid == c->sysid)
			cc_learn(f, m.u.site.ch);
		break;
	case P25_TSBK_SCCB:
		cc_learn(f, m.u.sccb.ch[0]);
		cc_learn(f, m.u.sccb.ch[1]);
		break;
	case P25_TSBK_GRANT: {
		const p25_grant_t *g = &m.u.grant;

		count(&f->view.grants);
		// A member granted its own call again: its patch is over (a simulselect's members keep theirs)
		for (uint8_t i = 0; i < P25_FOLLOW_PATCHES && !g->unit; i++) {
			p25_follow_patch_t *p = &f->patch[i];

			if (p->sg && !(p->opts & PATCH_SIMUL) && (g->tg == p->member || (g->ch2 && g->tg2 == p->member)))
				patch_drop(f, p);
		}
		// While we ask for a channel, nothing else is followed
		if (acc_grant(f, m.opcode, g, inbound, nac, now) || f->view.req == P25_REQ_WAIT || f->view.req == P25_REQ_QUEUED)
			break;
		if (!consider(f, m.opcode, g->unit, g->ch, g->tg, g->dst, g->src, g->has_svc, g->svc, now) && g->ch2 &&
		    m.opcode == P25_OP_GRP_V_UPDT)
			consider(f, m.opcode, false, g->ch2, g->tg2, 0, 0, false, 0, now);
		break;
	}
	case P25_TSBK_REG_RSP:
	case P25_TSBK_AFF_RSP:
	case P25_TSBK_DENY:
	case P25_TSBK_QUEUED:
		if (tx_on(f))
			acc_block(f, &m, now);
		break;
	default:
		break;
	}
}

// ── Entry points ──
static void view_begin(p25_follow_t *f) { f->seq++; }
static void view_end(p25_follow_t *f) { f->seq++; }

void p25_follow_begin(p25_follow_t *f, const p25_follow_cfg_t *cfg, const p25_follow_hooks_t *hooks, void *ctx,
		      uint32_t now)
{
	memset(f, 0, sizeof *f);
	f->cfg = cfg;
	f->hooks = hooks;
	f->ctx = ctx;
	f->good = 0xFF;
	f->view.wacn = UINT32_MAX;
	f->view.sysid = UINT16_MAX;
	f->view.rfss = f->view.site = 0xFF;
	for (uint8_t n = 0; cfg->iden && n < P25_FOLLOW_IDENS; n++) {
		const p25_follow_iden_t *p = &cfg->iden[n];
		p25_follow_iden_e *i = &f->iden[n];

		if (!(cfg->iden_set & (1u << n)) || !p->base_hz || p->spacing_hz % 5 || !p->spacing_hz ||
		    p->spacing_hz / 5 > UINT16_MAX)
			continue;
		i->base_hz = p->base_hz;
		i->spacing5 = (uint16_t)(p->spacing_hz / 5);
		i->slots = p->slots > 1 ? p->slots : 1;
		i->flags = (uint8_t)(IDEN_VALID | IDEN_PROG | (p->tdma ? IDEN_TDMA : 0));
		// The transmit offset in 250 kHz units where it is a multiple of them, else in spacings; 0 is not known
		if (p->tx_off_hz && p->tx_off_hz % 250000 == 0 && p->tx_off_hz / 250000 <= INT16_MAX &&
		    p->tx_off_hz / 250000 >= -INT16_MAX) {
			i->tx_off = (int16_t)(p->tx_off_hz / 250000);
			i->flags |= IDEN_OFF;
		} else if (p->tx_off_hz && p->tx_off_hz % (int32_t)p->spacing_hz == 0 &&
			   p->tx_off_hz / (int32_t)p->spacing_hz <= INT16_MAX && p->tx_off_hz / (int32_t)p->spacing_hz >= -INT16_MAX) {
			i->tx_off = (int16_t)(p->tx_off_hz / (int32_t)p->spacing_hz);
			i->flags |= IDEN_OFF | IDEN_OFF_STEP;
		}
		f->view.idens |= (uint16_t)(1u << n);
	}
	f->acc.pend = NO_OP;
	f->acc.backoff = P25_ACC_RETRY_MS;
	f->acc.rng = (cfg->unit_id * 2654435761u) ^ now ^ 0x5A5A5A5Au;
	if (!f->acc.rng)
		f->acc.rng = 1;
	f->view.reg = !tx_on(f) || (cfg->flags & P25_FOLLOW_NO_REG) ? P25_REG_OFF : P25_REG_IDLE;
	f->view.deny_svc = 0xFF;
	f->seq = 1;
	hunt_start(f, now);
	f->seq = 2;
}

void p25_follow_end(p25_follow_t *f)
{
	view_begin(f);
	f->view.state = P25_FOLLOW_OFF;
	view_end(f);
}

void p25_follow_retuned(p25_follow_t *f, uint32_t now)
{
	view_begin(f);
	f->tuning = false;
	// Hunt timing starts when the receiver reaches the candidate.
	if (f->view.state == P25_FOLLOW_HUNT)
		f->t_state = now;
	if (f->view.state == P25_FOLLOW_VOICE)
		f->t_call = f->t_good = now;
	else if (f->view.state == P25_FOLLOW_CONTROL) {
		f->t_good = now;
		// The TDMA tap starts from scratch after a voice call. Its first
		// LCCH can take longer than the steady-state loss timer.
		if (f->view.cc_tdma)
			f->phase = PH_LCCH_RETURN;
	}
	view_end(f);
}

void p25_follow_tsbk(p25_follow_t *f, const uint8_t blk[P25_TSBK_BYTES], uint16_t nac, uint32_t now)
{
	if (f->tuning || f->view.state == P25_FOLLOW_OFF)
		return;
	view_begin(f);
	f->view.blocks++;
	on_block(f, blk, -1, nac, now);
	view_end(f);
}

#include "p25_lcch_follow.inc"
#include "p25_mbt_follow.inc"

void p25_follow_unit(p25_follow_t *f, const p25_rx_unit_t *u, uint32_t now)
{
	uint8_t blk[P25_TSBK_BYTES];

	if (f->tuning || f->view.state == P25_FOLLOW_OFF)
		return;
	view_begin(f);
	switch (u->duid) {
	case P25_DUID_TSDU: {
		uint8_t n = u->nsyms <= p25_blocks_syms(1) ? 1 : u->nsyms <= p25_blocks_syms(2) ? 2 : 3;
		uint16_t nss = (uint16_t)(u->nsyms / 36);

		// A valid trunking NID merits one extra dwell if all blocks fail CRC.
		// Never claim a NAC or restart the deadline just from a header or RSSI.
		// Only when Phase 2 control channels are tried too: without them the hunt keeps its one dwell
		if (f->cfg->tdma_cc && f->view.state == P25_FOLLOW_HUNT && f->phase == PH_DWELL && !f->view.cc_tdma &&
		    u->nid_errs >= 0 && (f->cfg->nac == P25_NAC_ANY || f->cfg->nac == u->nac))
			f->phase = PH_NID;

		// The site's status symbols say whether its inbound channel is busy: the last one of the unit counts
		if (nss)
			f->acc.busy = p25_status_get(u->air, (uint16_t)(nss - 1)) == P25_SS_BUSY;

		for (uint8_t k = 0; k < n && !f->tuning; k++) {
			if (p25_block_get(u->air, k, blk) < 0) {
				f->view.crc_fail++;
				continue;
			}
			f->view.blocks++;
			on_block(f, blk, -1, u->nac, now);
		}
		break;
	}
	case P25_DUID_PDU: {
		p25_mbt_t h;

		if (f->view.state == P25_FOLLOW_VOICE || u->nsyms < p25_block_end_sym(0))
			break;
		if (p25_block_get(u->air, 0, blk) < 0) {
			f->view.crc_fail++;
		} else if (p25_mbt_parse(blk, &h)) {
			count(&f->view.mbt);
			f->view.mbt_op = h.opcode;
			follow_mbt(f, &h, u, blk, now);
		} else {
			count(&f->view.pdu_other);
		}
		break;
	}
	case P25_DUID_HDU:
	case P25_DUID_LDU1:
	case P25_DUID_LDU2:
		if (f->view.state == P25_FOLLOW_VOICE) {
			f->t_good = now;
			f->tdu_wait = false;	// W2WFP: the reply, on the channel we waited on
			f->probe = false;	// ... or looked at
		}
		break;
	case P25_DUID_TDU:
		// W2WFP (w2wfp.md 27): a talker let go. A site that keeps the channel for the group (message trunking, hang
		// time) answers the reply there, its grant only updated on the control channel, which the rejoin rule above
		// skips: stay for the reply until the site releases the channel (TDULC) or nothing comes
		if (f->view.state == P25_FOLLOW_VOICE && f->view.req != P25_REQ_TALK && !f->view.unit_call) {
			if (!f->tdu_wait) {
				f->tdu_wait = true;
				f->t_left = now;	// (not left yet: the wait's start)
			}
			break;
		}
		/* fall through */
	case P25_DUID_TDULC:
		// (on our own voice channel the caller ends it: p25_follow_talk_end)
		if (f->view.state == P25_FOLLOW_VOICE && f->view.req != P25_REQ_TALK)
			leave(f, f->probe ? LEAVE_PROBE : LEAVE_TERM, now);
		break;
	default:
		break;
	}
	view_end(f);
}

void p25_follow_call(p25_follow_t *f, const p25_call_t *c, uint32_t now)
{
	if (f->tuning || f->view.state != P25_FOLLOW_VOICE || f->view.req == P25_REQ_TALK)
		return;
	view_begin(f);
	if (c->have_lc && c->lc.lcf == P25_LCF_GROUP && !f->view.unit_call && c->lc.tgid != f->view.tg &&
	    (!c->lc.tgid || c->lc.tgid != f->view.alias)) {
		// Not the call granted (the channel was given to another one meanwhile)
		count(&f->view.wrong_call);
		leave(f, f->probe ? LEAVE_PROBE : LEAVE_OTHER, now);
	} else if ((c->have_alg && c->algid != P25_ALGID_CLEAR) || (c->have_lc && c->lc.regroup_enc)) {
		f->view.enc = true;
		// With keys, a call is left once it has named one we lack; one we hold is a call like any other
		bool lacks = !(f->cfg->flags & P25_FOLLOW_KEYS) || (c->have_alg && !c->have_key);

		if (c->have_key && c->have_lc && !f->view.src)
			f->view.src = c->lc.src;
		if (lacks && (f->cfg->flags & P25_FOLLOW_SKIP_ENC)) {
			count(&f->view.enc_skip);
			refuse(f, P25_REFUSE_ENC, f->view.tg);
			leave(f, LEAVE_ENC, now);
		}
	} else if (c->have_lc && !f->view.src) {
		f->view.src = c->lc.src;
	}
	view_end(f);
}

void p25_follow_tdma_voice(p25_follow_t *f, uint32_t src, uint32_t now)
{
	if (f->tuning || f->view.state != P25_FOLLOW_VOICE || !f->view.voice_tdma || f->view.req == P25_REQ_TALK)
		return;
	view_begin(f);
	f->tdma_heard = true;
	f->t_good = now;
	if (src)	// not known yet: the grant's stands
		f->view.src = src;
	view_end(f);
}

// The Phase 2 call followed is encrypted (a checked MAC message or its encryption sync says so): left when the system
// skips those, else held, muted, as a Phase 1 one is
void p25_follow_tdma_encrypted(p25_follow_t *f, uint32_t now)
{
	if (f->tuning || f->view.state != P25_FOLLOW_VOICE || !f->view.voice_tdma || f->view.req == P25_REQ_TALK)
		return;
	view_begin(f);
	f->view.enc = true;
	f->tdma_heard = true;	// held: its terminator ends it as a clear call's does
	f->t_good = now;
	if (f->cfg->flags & P25_FOLLOW_SKIP_ENC) {
		count(&f->view.enc_skip);
		refuse(f, P25_REFUSE_ENC, f->view.tg);
		leave(f, LEAVE_ENC, now);
	}
	view_end(f);
}

void p25_follow_tdma_end(p25_follow_t *f, uint32_t now)
{
	if (f->tuning || f->view.state != P25_FOLLOW_VOICE || !f->view.voice_tdma || f->view.req == P25_REQ_TALK || !f->tdma_heard)
		return;
	view_begin(f);
	leave(f, LEAVE_TERM, now);
	view_end(f);
}

void p25_follow_tick(p25_follow_t *f, uint32_t now)
{
	const p25_follow_cfg_t *c = f->cfg;

	if (f->tuning || f->view.state == P25_FOLLOW_OFF)
		return;
	view_begin(f);
	patch_age(f, f->view.state == P25_FOLLOW_CONTROL, now);
	switch (f->view.state) {
	case P25_FOLLOW_HUNT:
		if (c->fallback_ms && !f->view.fallback && elapsed(now, f->t_nocc, c->fallback_ms)) {
			f->view.fallback = true;
			if (f->hooks->fallback)
				f->hooks->fallback(f->ctx);
		}
		if ((f->phase == PH_DWELL && elapsed(now, f->t_state, P25_FOLLOW_DWELL_MS)) ||
		    (f->phase == PH_NID && elapsed(now, f->t_state, 2u * P25_FOLLOW_DWELL_MS))) {
			if (c->tdma_cc && !f->other) {
				// The same frequency as the other kind of control channel
				f->other = true;
				f->phase = PH_DWELL;
				f->have_id = false;
				f->t_state = now;
				hunt_tune(f, !f->view.cc_tdma);
			} else {
				hunt_next(f, now);
			}
		} else if (f->phase == PH_IDENT && elapsed(now, f->t_state, P25_FOLLOW_ID_MS)) {
			hunt_next(f, now);
		} else if (f->phase == PH_BACKOFF && elapsed(now, f->t_state, f->backoff)) {
			f->backoff = f->backoff * 2 > P25_FOLLOW_BACKOFF_MAX ? P25_FOLLOW_BACKOFF_MAX : f->backoff * 2;
			f->tried = 0;
			hunt_try(f, now);
		}
		break;
	case P25_FOLLOW_CONTROL:
		if (elapsed(now, f->t_good, f->view.cc_tdma ?
			    (f->phase == PH_LCCH_RETURN ? P25_FOLLOW_DWELL_MS : 240u) : P25_FOLLOW_CC_LOST_MS)) {
			count(&f->view.cc_lost);
			hunt_start(f, now);
		} else {
			acc_tick(f, now);
		}
		break;
	case P25_FOLLOW_VOICE:
		if (f->view.req == P25_REQ_TALK) {
			// We transmit there and hear nothing: only the end the caller reports, or a limit, brings us back
			if (elapsed(now, f->t_call, P25_ACC_TALK_MAX_MS)) {
				f->view.req = P25_REQ_IDLE;
				leave(f, LEAVE_OTHER, now);
			}
		} else if (f->probe) {
			// W2WFP (w2wfp.md 29): the look found no voice: the update was the call that ended
			if (elapsed(now, f->t_call, P25_FOLLOW_PROBE_MS))
				leave(f, LEAVE_PROBE, now);
		} else if (f->tdu_wait) {
			// W2WFP (w2wfp.md 27): no reply and no release: the call is over
			if (elapsed(now, f->t_left, P25_FOLLOW_REPLY_HANG_MS))
				leave(f, LEAVE_TERM, now);
		} else if (elapsed(now, f->t_good, c->voice_lost_ms ? c->voice_lost_ms : P25_FOLLOW_VOICE_LOST_MS)) {
			count(&f->view.voice_lost);
			leave(f, LEAVE_OTHER, now);
		} else if (elapsed(now, f->t_call, c->call_max_ms ? c->call_max_ms : P25_FOLLOW_CALL_MAX_MS)) {
			leave(f, LEAVE_OTHER, now);
		}
		break;
	default:
		break;
	}
	view_end(f);
}

void p25_follow_view(const p25_follow_t *f, p25_follow_view_t *out)
{
	uint8_t seq;

	do {
		seq = f->seq;
		*out = f->view;
	} while ((seq & 1) || seq != f->seq);
}

uint8_t p25_follow_can_talk(const p25_follow_view_t *v, uint8_t flags)
{
	if (!(flags & P25_FOLLOW_TX) || v->reg == P25_REG_NO_TX ||
	    v->cc_tdma)	// a Phase 2 control channel is only listened to
		return P25_TALK_OFF;
	if (v->state != P25_FOLLOW_CONTROL && v->state != P25_FOLLOW_VOICE)
		return P25_TALK_NO_CC;
	if (!(flags & P25_FOLLOW_NO_REG) && v->reg != P25_REG_READY)
		return P25_TALK_NOT_REG;
	return P25_TALK_OK;
}

void p25_follow_ptt(p25_follow_t *f, bool down, uint32_t now)
{
	if (f->view.state == P25_FOLLOW_OFF)
		return;
	view_begin(f);
	f->acc.ptt = down;
	if (!down) {
		// Released before the grant: the request is dropped (a grant that comes later is not taken)
		if (f->view.req != P25_REQ_TALK) {
			if (f->acc.pend == P25_ISP_GRP_V_REQ)
				acc_drop(f);
			f->view.req = P25_REQ_IDLE;
		}
	} else if (tx_on(f) && f->view.req != P25_REQ_TALK && f->view.req != P25_REQ_WAIT &&
		   f->view.req != P25_REQ_QUEUED && p25_follow_can_talk(&f->view, f->cfg->flags) == P25_TALK_OK) {
		f->view.req = P25_REQ_WAIT;
		f->view.deny_svc = 0xFF;
		acc_queue(f, P25_ISP_GRP_V_REQ, now, f->view.cc_tdma ? 0 : acc_rand(f, P25_ACC_GAP_MS));
		// Following a call (our group's in its hang time too): back to the control channel to ask there
		if (f->view.state == P25_FOLLOW_VOICE)
			leave(f, LEAVE_TERM, now);
	}
	view_end(f);
}

void p25_follow_talk_end(p25_follow_t *f, uint32_t now)
{
	if (f->view.req != P25_REQ_TALK)
		return;
	view_begin(f);
	f->view.req = P25_REQ_IDLE;
	if (f->view.state == P25_FOLLOW_VOICE)
		leave(f, LEAVE_TERM, now);
	view_end(f);
}

#endif
