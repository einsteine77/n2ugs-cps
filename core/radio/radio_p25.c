// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// P25 conventional on a channel, the radio core's side (radio_p25.h)
#include "config.h"
#if CONFIG_P25	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "radio/radio_p25.h"
#include "p25/p25_codeplug.h"
#include "codeplug/codeplug_modes.h"
#include "radio/radio_bands.h"
#if CONFIG_AIR_AES
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_records.h"
#include "crypto/air_nonce.h"
#include "hal_time.h"
#endif
#if CONFIG_IMBE
#include "p25/p25Voice.h"
#endif
#if CONFIG_P25_TRUNK
#include "hal_time.h"
#include "p25/p25_follow.h"
#if CONFIG_P25_PHASE2
#include "p25p2/p2_pcm.h"
#include "dmr/ambe/ambeVoice.h"
#endif

// A trunked channel's follower (docs/spec/p25-trunking.md 7) and what it runs on. The provider's task hands it units
// and calls, the radio task ticks it and carries out its retunes; the two never run it at once (enter_* below)
typedef struct {
	p25_follow_t f;
	p25_follow_cfg_t cfg;
	p25_follow_cc_t cc[P25_CP_CTL_MAX];
	p25_follow_iden_t iden[P25_FOLLOW_IDENS];
	// W2WFP (w2wfp.md 26): the talk groups followed besides the channel's own: its RX group list's (nbase), then the
	// scan's (the zone's or scan list's talk group channels of this system) while it runs
	uint16_t groups[RADIO_P25_TRUNK_GROUPS];
	uint8_t nbase;
	// The last retune the follower asked (its tune hook, from either task): want moves past done until the radio
	// task has carried it out
	volatile uint8_t want, done;
	uint8_t what;
	uint32_t hz, id;
	bool owed;			// the receiver is on the new frequency, the follower not told yet
	volatile uint8_t in_prov, in_radio;	// which task is inside the follower
	// The inbound burst the follower asked last (its send hook, from either task), as want / done above
	volatile uint8_t burst_want, burst_done;
	uint32_t burst_hz;
	uint8_t burst[P25_TSBK_BYTES];
	// PTT and the end of our transmission, for the follower at the radio task's next turn inside it
	bool ptt, talk_end;
	uint8_t ptt_seq, ptt_done;
} p25_trunk_t;
_Static_assert(P25_CP_IDEN_MAX == P25_FOLLOW_IDENS, "one identifier plan size");
_Static_assert(RADIO_P25_TRUNK_HUNT == P25_FOLLOW_HUNT && RADIO_P25_TRUNK_CONTROL == P25_FOLLOW_CONTROL &&
	       RADIO_P25_TRUNK_VOICE == P25_FOLLOW_VOICE, "the view's trunking states are the follower's");
#endif

#if CONFIG_P25_TRUNK && CONFIG_AIR_AES
_Static_assert(P25_CP_ALG_AES == P25_ALGID_AES256 && P25_CP_ALG_DES == P25_ALGID_DES_OFB && P25_CP_ALG_ADP == P25_ALGID_ADP,
	       "the codeplug's algorithms are the air's");
// The keyring's P25 keys while a trunked system that plays encrypted calls is on (air-encryption.md 2.7). The receive
// task chooses among them, and it can't read the codeplug
static struct {
	p25_key_t key[RADIO_P25_TRUNK_KEYS];
	uint8_t n;
} tkeys;
#endif

// What runs while P25 is on: the engine and, with the decoder, the voice path's queue and decoder memory. On a
// trunked channel the follower too, and its set-up as the codeplug gives it, read before the voice path starts
typedef struct {
	p25_engine_t eng;
#if CONFIG_AIR_AES
	uint8_t enc_key[AES256_KEY_BYTES];	// the channel's key (the engine's cfg.enc_key points here)
#endif
#if CONFIG_P25_TRUNK
	p25_trunk_t trunk;
	union {
#if CONFIG_IMBE
		p25_voice_mem_t voice;
#endif
		p25_trunk_cfg_t load;
	};
#elif CONFIG_IMBE
	p25_voice_mem_t voice;
#endif
} p25_mem_t;

#ifdef HAL_VOCODER_LEND_BYTES
// The platform's DMR vocoder lends its memory while P25 runs (hal_vocoder_t.lend): no copy here
_Static_assert(sizeof(p25_mem_t) <= HAL_VOCODER_LEND_BYTES, "P25 does not fit the memory the vocoder lends");
#endif
#if RADIO_P25_LENDS
// A trunked channel that can follow Phase 2 calls keeps its own: the DMR vocoder decodes those, so it lends nothing
_Alignas(8) static p25_mem_t own_mem;
// What runs in it while P25 doesn't (radio_p25_idle_mem)
#if CONFIG_NXDN
#include "nxdn/nxdn_engine.h"
_Static_assert(sizeof(nxdn_engine_t) <= sizeof(p25_mem_t), "NXDN does not fit P25's memory");
#endif
#if CONFIG_YSF
#include "ysf/ysf_engine.h"
_Static_assert(sizeof(ysf_engine_t) <= sizeof(p25_mem_t), "YSF does not fit P25's memory");
#endif
#endif

#if CONFIG_IMBE
#define SILENCE		imbe_silence
#else
// No decoder in the build: the silence frame (pitch code 216) for what the engine sends
static const uint8_t silence_frame[P25_IMBE_BYTES] = { 0xD8 };
#define SILENCE		silence_frame
#endif

static const radio_p25_settings_t defaults = {
	.rx_nac = P25_NAC_DEFAULT, .tx_nac = P25_NAC_DEFAULT, .rx_tgid = 0, .talkaround = RADIO_P25_TA_AUTO,
	.unit_call = false, .tx_dst = 1, .unit_id = 0,
};
static radio_p25_settings_t set;
// Quick's channel-only fields. A mask, not a whole replacement block: saving one field never rewrites the others.
static radio_p25_settings_t quick;
static uint8_t quick_mask;
static p25_mem_t *mem;			// while running
static radio_p25_stats_t stats;
static p25_call_stats_t call_base;	// the call layer's counters when the engine started (they restart with it)
static air_session_stats_t air_base;
static uint32_t rx_calls_base, tx_calls_base, filler_base;
#if CONFIG_P25_TRUNK
static bool trunk;			// the engine runs a trunked channel
static radio_p25_trunk_view_t tview;	// the radio task's copy, for any task
static uint8_t twhy;			// RADIO_P25T_WHY_* of the last PTT refused or request failed
static bool ttx;			// the follower's transmit side is on
#endif

void radio_p25_init(const hal_audio_t *audio)
{
	set = defaults;
	quick_mask = 0;
	mem = NULL;
#if CONFIG_IMBE
	p25VoiceInit(audio);
#else
	(void)audio;
#endif
}

void radio_p25_settings(radio_p25_settings_t *out)
{
	*out = set;
}

static void settings_clean(radio_p25_settings_t *s)
{
	s->rx_nac &= 0xFFFu;
	s->tx_nac &= 0xFFFu;
	s->unit_id &= 0xFFFFFFu;
	s->tx_dst &= s->unit_call ? 0xFFFFFFu : 0xFFFFu;
	if (s->talkaround > RADIO_P25_TA_OFF)
		s->talkaround = RADIO_P25_TA_AUTO;
}

void radio_p25_set_settings(const radio_p25_settings_t *s)
{
	set = *s;
	settings_clean(&set);
}

void radio_p25_set_quick(const radio_p25_settings_t *s, uint8_t mask, bool vfo)
{
	radio_p25_settings_t *to = vfo ? &set : &quick;
	if (mask & RADIO_P25_QUICK_NAC) {
		to->rx_nac = s->rx_nac;
		to->tx_nac = s->tx_nac;
	}
	if (mask & RADIO_P25_QUICK_TG) {
		to->unit_call = false;
		to->tx_dst = s->tx_dst;
	}
	settings_clean(to);
	quick_mask = vfo ? 0 : (uint8_t)(quick_mask | mask);
}

uint8_t radio_p25_quick_settings(radio_p25_settings_t *out)
{
	*out = quick;
	return quick_mask;
}

void radio_p25_clear_quick(void)
{
	quick_mask = 0;
}

// What PTT calls: talk group or unit dst
static void talk_lc(p25_lc_t *lc, bool unit, uint32_t dst)
{
	lc->lcf = unit ? P25_LCF_UNIT : P25_LCF_GROUP;
	if (unit)
		lc->dst = dst & 0xFFFFFFu;
	else
		lc->tgid = (uint16_t)dst;
}

static bool monitor;		// digital monitor: radio_p25_monitor

#if CONFIG_P25_ALIAS
static char tx_name[P25_LSD_NAME_MAX + 1];	// radio_p25_set_name

void radio_p25_set_name(const char *name)
{
	strncpy(tx_name, name, P25_LSD_NAME_MAX);	// (the last byte stays 0)
}
#endif

void radio_p25_monitor(bool on)
{
	monitor = on;
}

// Digital monitor takes the receive squelch off: any NAC, every talk group and unit call. What is sent stays
static void params_monitor(p25_engine_cfg_t *cfg)
{
	if (monitor) {
		cfg->rx_nac = P25_NAC_ANY;
		cfg->rx_tgid = 0;
	}
}

static void params_channel(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg);

void radio_p25_params(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg)
{
	params_channel(ch, number, own_id, cfg);
	params_monitor(cfg);
}

static void params_quick(p25_engine_cfg_t *cfg)
{
	if (quick_mask & RADIO_P25_QUICK_NAC) {
		cfg->rx_nac = quick.rx_nac;
		cfg->tx_nac = quick.tx_nac;
	}
	if (quick_mask & RADIO_P25_QUICK_TG)
		talk_lc(&cfg->tx_lc, false, quick.tx_dst);	// Talk to a group; the RX filter/list stays as it was
}

static void params_channel(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg)
{
	p25_conv_cfg_t cc;

	memset(cfg, 0, sizeof(*cfg));
	cfg->silence = SILENCE;
	if (number != 0 && p25_conv_load(number, ch, &cc)) {
		// A stored P25 channel (docs/spec/p25-codeplug.md 2). Selective: its talk group, everyone and unit calls to
		// us; a channel that calls a unit or everyone keeps only the last two
		cfg->rx_nac = cc.conv.rx_nac;
		cfg->tx_nac = cc.conv.tx_nac;
		cfg->enc_tx = cc.conv.aes || cc.conv.des || cc.conv.adp;
#if CONFIG_AIR_AES
		cfg->enc_alg = cc.conv.adp ? P25_ALGID_ADP : cc.conv.des ? P25_ALGID_DES_OFB : P25_ALGID_AES256;
		cfg->enc_kid = cc.conv.kid;
#endif
		if (cc.conv.squelch == P25_SQUELCH_SELECTIVE)
			cfg->rx_tgid = cc.target_unit ? (uint16_t)P25_TGID_EVERYONE : (uint16_t)cc.target;
		cfg->unit_id = (ch->dmr_id == 0 && set.unit_id != 0 ? set.unit_id : cc.unit_id) & 0xFFFFFFu;
		talk_lc(&cfg->tx_lc, cc.target_unit, cc.target);
		cfg->talkaround = cc.talkaround;
#if CONFIG_P25_ALIAS
		// Our name in the low speed data where the channel's talker alias bit asks (the codeplug's for timeslot 1:
		// P25 has one field)
		if (ch->alias_tx & CODEPLUG_ALIAS_TS1_TEXT)
			memcpy(cfg->tx_name, tx_name, sizeof tx_name);
#endif
		params_quick(cfg);
		return;
	}
	cfg->enc_tx = number == 0 && (ch->vfo_digital & VFO_DIG_P25_AES) != 0;
#if CONFIG_AIR_AES
	cfg->enc_alg = P25_ALGID_AES256;
	cfg->enc_kid = ch->vfo_p25_kid;
#endif
	cfg->rx_nac = set.rx_nac;
	cfg->tx_nac = set.tx_nac;
	cfg->rx_tgid = set.rx_tgid;
	cfg->unit_id = (set.unit_id != 0 ? set.unit_id : p25_radio_unit_id(own_id)) & 0xFFFFFFu;
	talk_lc(&cfg->tx_lc, set.unit_call, set.tx_dst);
	cfg->talkaround = set.talkaround == RADIO_P25_TA_ON ||
			  (set.talkaround == RADIO_P25_TA_AUTO && (ch->tx_hz == ch->rx_hz || ch->tx_hz == 0));
	params_quick(cfg);
}

// The engine's configuration as settings: what the screen, the view and the debug link show
static void cfg_settings(const p25_engine_cfg_t *c, radio_p25_settings_t *out)
{
	out->rx_nac = c->rx_nac;
	out->tx_nac = c->tx_nac;
	out->rx_tgid = c->rx_tgid;
	out->talkaround = c->talkaround ? RADIO_P25_TA_ON : RADIO_P25_TA_OFF;
	out->unit_call = c->tx_lc.lcf == P25_LCF_UNIT;
	out->tx_dst = out->unit_call ? c->tx_lc.dst : c->tx_lc.tgid;
	out->unit_id = c->unit_id;
}

bool radio_p25_in_force(radio_p25_settings_t *out)
{
	p25_mem_t *m = mem;

	if (m == NULL)
		return false;
	cfg_settings(&m->eng.cfg, out);
	return true;
}

bool radio_p25_fits(void)
{
	return board.air != NULL && (p25_engine_fit(board.air) & AIR_FIT_RX) != 0;
}

bool radio_p25_take(channel_t *ch)
{
	bool kind = ch->kind == CODEPLUG_KIND_P25;
#if CONFIG_P25_TRUNK
	kind = kind || ch->kind == CODEPLUG_KIND_P25_TRUNK;
#endif
	if (!kind || !radio_p25_fits() || radio_listen_band(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_P25;
	ch->bw = RADIO_BW_12K5;
	return true;
}

static p25_mem_t *mem_get(bool tdma)
{
#if CONFIG_P25_PHASE2
	if (tdma)
		return &own_mem;
#else
	(void)tdma;
#endif
#ifdef HAL_VOCODER_LEND_BYTES
	size_t len = 0;
	void *m = board.vocoder != NULL && board.vocoder->lend != NULL ? board.vocoder->lend(&len) : NULL;
	if (m == NULL || len < sizeof(p25_mem_t) || ((uintptr_t)m & 7u) != 0) {
		return NULL;
	}
	stats.mem_lent++;
	return m;
#else
	return &own_mem;
#endif
}

#if CONFIG_P25_TRUNK
// One task at a time inside the follower, without a lock: each says it is in, then looks for the other. The task that
// finds the other in leaves again: the provider's drops that unit (the follower takes the next), the radio task's tick
// waits for its next. On one core, whichever runs second sees the other's flag
static bool enter(volatile uint8_t *mine, const volatile uint8_t *other)
{
	*mine = 1;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	if (*other) {
		*mine = 0;
		return false;
	}
	return true;
}

static void leave(volatile uint8_t *mine)
{
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	*mine = 0;
}

// Engine hooks (provider's task): every unit and every call's fields to the follower
static void trunk_unit(const p25_rx_unit_t *u, void *ctx)
{
	p25_mem_t *m = mem;

	(void)ctx;
	if (m == NULL || !enter(&m->trunk.in_prov, &m->trunk.in_radio)) {
		stats.trunk_skips++;
		return;
	}
	p25_follow_unit(&m->trunk.f, u, hal_millis());
	leave(&m->trunk.in_prov);
}

static void trunk_call(const p25_call_t *c, void *ctx)
{
	p25_mem_t *m = mem;

	(void)ctx;
	if (m == NULL || !enter(&m->trunk.in_prov, &m->trunk.in_radio)) {
		stats.trunk_skips++;
		return;
	}
	p25_follow_call(&m->trunk.f, c, hal_millis());
	leave(&m->trunk.in_prov);
}

// The follower's tune hook (inside it, from either task): the request for the radio task, the frequency first
static void trunk_tune(uint32_t hz, uint8_t what, uint32_t id, void *ctx)
{
	p25_trunk_t *t = ctx;

	t->hz = hz;
	t->what = what;
	t->id = id;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	t->want++;
}

// The follower's send hook (inside it, from either task): the burst for the radio task, the block first. A burst not
// yet sent is replaced (the follower sends one block at a time)
static bool trunk_send(uint32_t hz, const uint8_t blk[P25_TSBK_BYTES], void *ctx)
{
	p25_trunk_t *t = ctx;

	memcpy(t->burst, blk, P25_TSBK_BYTES);
	t->burst_hz = hz;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	t->burst_want++;
	return true;
}

static const p25_follow_hooks_t follow_hooks = { trunk_tune, NULL, trunk_send };	// no fallback yet (p25-trunking.md 7)

// One contact of the channel's RX group list (codeplug_listen_list_each): a group's talk group (P25's are 16 bits)
static bool trunk_group_add(uint16_t idx, void *ctx)
{
	p25_trunk_t *t = ctx;
	contact_t k;
	if (t->nbase >= RADIO_P25_TRUNK_GROUPS)
		return false;
	if (codeplug_contact(idx, &k) && k.type != CONTACT_PRIVATE && k.id != 0 && k.id <= 0xFFFFu)
		t->groups[t->nbase++] = (uint16_t)k.id;
	return true;
}

#if CONFIG_AIR_AES
static bool trunk_key_add(uint8_t alg, uint16_t kid, const uint8_t *key, uint16_t len, void *ctx)
{
	p25_key_t *k = &tkeys.key[tkeys.n];

	(void)ctx;
	if (len == 0 || len != p25_cipher_key_bytes(alg))
		return true;
	k->alg = alg;
	k->kid = kid;
	memcpy(k->key, key, len);
	return ++tkeys.n < RADIO_P25_TRUNK_KEYS;
}
#endif

// The follower's configuration from the codeplug's (p25-trunking.md 6), and the engine's: the system's NAC, our unit
// ID, trunking signaling on, what PTT calls. tx: the channel allows transmitting (its tag); the system's listen only
// and a missing unit ID or talk group keep the transmit side off. rx_list: the channel's RX group list (W2WFP)
static void trunk_params(p25_trunk_t *t, const p25_trunk_cfg_t *l, bool tx, uint16_t rx_list, p25_engine_cfg_t *cfg)
{
	p25_follow_cfg_t *c = &t->cfg;

	memset(c, 0, sizeof(*c));
	// W2WFP (w2wfp.md 26): the channel's RX group list, its group contacts' talk groups (P25's are 16 bits)
	t->nbase = 0;
	if (rx_list != 0)
		(void)codeplug_listen_list_each(rx_list, trunk_group_add, t);	// N2UGS: the whole chain
	c->groups = t->groups;
	c->ngroups = t->nbase;
	c->wacn = l->sys.wacn;		// the codeplug's "any" values are the follower's
	c->sysid = l->sys.sysid;
	c->nac = l->sys.cc_nac;
	if (l->sys.options & P25_TSYS_SKIP_ENC)
		c->flags |= P25_FOLLOW_SKIP_ENC;
	if (l->sys.options & P25_TSYS_PLAN_ONLY)
		c->flags |= P25_FOLLOW_PLAN_ONLY;
	if (l->follow_all)
		c->flags |= P25_FOLLOW_ALL_GROUPS;
	c->unit_id = (set.unit_id != 0 ? set.unit_id : l->unit_id) & 0xFFFFFFu;
	c->talk_group = l->talk_group;
	// Where encrypted calls play it is listen only: PTT would answer them in the clear
	if (tx && !l->listen_only && !(l->sys.options & P25_TSYS_KEYS) && l->key_alg == 0 && c->unit_id != 0 && c->talk_group != 0)
		c->flags |= P25_FOLLOW_TX;
	if (l->sys.options & P25_TSYS_NO_REG)
		c->flags |= P25_FOLLOW_NO_REG;
	c->ncc = l->ctl_count;
	for (uint8_t i = 0; i < l->ctl_count; i++)
		t->cc[i] = (p25_follow_cc_t){ .hz = l->ctl[i].rx_hz, .tx_hz = l->ctl[i].tx_hz, .chan = l->ctl[i].chan,
					      .site = l->ctl_site[i] };
	c->cc = t->cc;
	c->iden_set = l->iden_set;
	for (uint8_t i = 0; i < P25_FOLLOW_IDENS; i++)
		t->iden[i] = (p25_follow_iden_t){ .base_hz = l->iden[i].base_hz, .spacing_hz = l->iden[i].spacing_hz,
						  .tx_off_hz = l->iden[i].tx_offset_hz, .slots = l->iden[i].slots,
						  .tdma = l->iden[i].type == P25_IDEN_TDMA };
	c->iden = t->iden;
	c->hold_ms = (uint32_t)l->sys.hold_s * 1000u;	// 0: no hold

	memset(cfg, 0, sizeof(*cfg));
	cfg->silence = SILENCE;
	cfg->rx_nac = cfg->tx_nac = l->sys.cc_nac;
	cfg->unit_id = c->unit_id;
	talk_lc(&cfg->tx_lc, false, l->talk_group);
	cfg->trunk = true;
#if CONFIG_AIR_AES
	memset(&tkeys, 0, sizeof tkeys);
	if (l->key_alg != 0) {	// the channel's own key, and no other
		uint8_t key[AES256_KEY_BYTES];
		int len = codeplug_traffic_key(CODEPLUG_SYSTEM_NONE, l->key_alg, l->key_id, key, sizeof key);

		if (len > 0)
			(void)trunk_key_add(l->key_alg, l->key_id, key, (uint16_t)len, NULL);
		memset(key, 0, sizeof key);
	} else if (l->sys.options & P25_TSYS_KEYS) {
		codeplug_traffic_keys(CODEPLUG_SYSTEM_NONE, trunk_key_add, NULL);
	}
	cfg->rx_keys = tkeys.key;
	cfg->rx_nkeys = tkeys.n;
	if (tkeys.n)
		c->flags |= P25_FOLLOW_KEYS;
#endif
}

#if CONFIG_P25_PHASE2
#include "phase2_radio.inc"
static bool engine_down;	// the Phase 1 engine did not open after a Phase 2 stretch: trunk_service tries again

// The last retune asked goes to a Phase 2 control or voice channel
static bool trunk_wants_tdma(const p25_trunk_t *t)
{
	return t->what == P25_FOLLOW_TUNE_LCCH || (t->what == P25_FOLLOW_TUNE_GROUP && t->f.view.voice_tdma);
}

// Phase 2 has the receiver, or the Phase 1 engine is not back from it yet: there is nothing to transmit with
static bool phase2_holds(void) { return phase2.active || engine_down; }
#endif

// Radio task: a retune the follower asked is carried out (the receiver, the engine's squelch for a group call, the
// engine told), then the follower is told and ticked. From begin and every tick
static void trunk_service(p25_mem_t *m)
{
	static const subtone_t no_tone = { TONE_NONE, 0 };
	p25_trunk_t *t = &m->trunk;

	bool go = t->done != t->want;
#if CONFIG_P25_PHASE2
	// A retune to Phase 2 closes the engine: not under a burst on the air (the grant came as it was keyed), whose end
	// would then never be reported and the transmitter never switched off. It lasts one block
	if (go && !phase2.active && trunk_wants_tdma(t) && p25_engine_tx_state(&m->eng) != AIR_TX_IDLE)
		return;
#endif
	if (go) {
		uint8_t want = t->want;

		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		uint32_t hz = t->hz;
		p25_engine_cfg_t c = m->eng.cfg;

		c.rx_tgid = t->what == P25_FOLLOW_TUNE_GROUP || t->what == P25_FOLLOW_TUNE_TALK ? (uint16_t)t->id : 0u;
		c.rx_alias = t->what == P25_FOLLOW_TUNE_GROUP ? t->f.view.alias : 0u;
		t->done = want;
#if CONFIG_P25_PHASE2
		bool was_tdma = phase2.active;
		bool control_tdma = t->what == P25_FOLLOW_TUNE_LCCH;
		bool want_tdma = trunk_wants_tdma(t);
		phase2_stop();
		if (want_tdma && !was_tdma) {
			p25_engine_retuned(&m->eng);	// a call in hand ends: closing alone leaves the view receiving it
			p25_engine_end(&m->eng);
#if CONFIG_IMBE
			p25VoiceEnd();
#endif
		}
#endif
		// A frequency the radio can't receive stays untuned: the follower hears nothing there and moves on
		bool tuned = hz != 0 && board_in_band(hz, false) && !radio_listen_band(hz);
		if (tuned) {
			board.radio->rx(hz, RADIO_BW_12K5, &no_tone);
		} else {
			stats.trunk_untuned++;
		}
		stats.trunk_retunes++;
#if CONFIG_P25_PHASE2
		if (want_tdma) {
			if (tuned)
				phase2_start(&t->f, control_tdma);
			else
				phase2.active = true;	// nothing to hear: the follower's timer moves on
		} else if (was_tdma) {
			p25_engine_hooks_t hooks = m->eng.hooks;
#if CONFIG_IMBE
			p25VoiceBegin(&m->voice, P25_VOICE_PRIME);
#endif
			// The modem can still be busy on this turn: tried again below until it opens
			engine_down = !p25_engine_begin(&m->eng, board.air, &c, &hooks, NULL);
			memset(&call_base, 0, sizeof call_base);
			memset(&air_base, 0, sizeof air_base);
			rx_calls_base = tx_calls_base = filler_base = 0;
		} else
#endif
		{
			p25_engine_set(&m->eng, &c);
			p25_engine_retuned(&m->eng);
		}
		t->owed = true;
	}
#if CONFIG_P25_PHASE2
	else if (engine_down && !phase2.active) {
		p25_engine_cfg_t c = m->eng.cfg;
		p25_engine_hooks_t hooks = m->eng.hooks;
		engine_down = !p25_engine_begin(&m->eng, board.air, &c, &hooks, NULL);
	}
#endif
	if (!enter(&t->in_radio, &t->in_prov))
		return;
	uint32_t now = hal_millis();
	if (t->owed) {
		t->owed = false;
		p25_follow_retuned(&t->f, now);
	}
	if (t->talk_end) {
		t->talk_end = false;
		p25_follow_talk_end(&t->f, now);
	}
	if (t->ptt_done != t->ptt_seq) {
		t->ptt_done = t->ptt_seq;
		p25_follow_ptt(&t->f, t->ptt, now);
	}
	p25_follow_tick(&t->f, now);
	leave(&t->in_radio);
	// The copy other tasks read (radio_p25_trunk_view); the provider's task may be writing the follower's view, which
	// p25_follow_view waits out
	tview.seq++;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	p25_follow_view(&t->f, &tview.v);
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	tview.seq++;
}

#if CONFIG_P25_PHASE2
// Radio task, before trunk_service: what the tap holds, decoded. Its messages and frames refresh the follower's timers
// before it is ticked. Kept out of trunk_service, which radio_p25_begin calls from deep in the scan's stack
static __attribute__((noinline)) void phase2_service(p25_mem_t *m)
{
	p25_trunk_t *t = &m->trunk;

	if (!phase2.active || t->done != t->want || t->owed || !enter(&t->in_radio, &t->in_prov))
		return;
	phase2_poll();
	leave(&t->in_radio);
}
#endif

void radio_p25_trunk_view(radio_p25_trunk_view_t *out)
{
	uint8_t seq;

	do {
		seq = tview.seq;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		out->v = tview.v;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
	} while ((seq & 1u) || seq != tview.seq);
	out->seq = seq;
	out->on = trunk;
	out->retunes = stats.trunk_retunes;
	out->untuned = stats.trunk_untuned;
	out->skips = stats.trunk_skips;
	out->tx = trunk && ttx && !out->v.cc_tdma;
	out->bursts = stats.trunk_bursts;
	out->burst_refused = stats.trunk_burst_refused;
}

bool radio_p25_trunk_tx(void)
{
	if (!radio_p25_trunked() || !ttx)
		return false;
#if CONFIG_P25_PHASE2
	if (phase2_holds())	// Phase 2 is only listened to
		return false;
#endif
	return !tview.v.cc_tdma;
}

uint8_t radio_p25_trunk_ptt(bool down)
{
	static const uint8_t WHY[] = { RADIO_P25T_WHY_NONE, RADIO_P25T_WHY_OFF, RADIO_P25T_WHY_NO_CC, RADIO_P25T_WHY_NOT_REG };
	p25_trunk_t *t;
	uint8_t why = RADIO_P25T_WHY_OFF;

	if (!radio_p25_trunked())
		return why;
	t = &mem->trunk;
	if (down) {
		why = WHY[p25_follow_can_talk(&tview.v, t->cfg.flags)];
		twhy = why;
		if (why != RADIO_P25T_WHY_NONE)
			return why;
	}
	// The follower takes it at the radio task's next turn inside it (trunk_service)
	t->ptt = down;
	t->ptt_seq++;
	return RADIO_P25T_WHY_NONE;
}

uint8_t radio_p25_trunk_talk(uint32_t *hz)
{
	p25_trunk_t *t;

	if (!radio_p25_trunked())
		return RADIO_P25T_FAIL;
	t = &mem->trunk;
	if (t->ptt_done != t->ptt_seq)
		return RADIO_P25T_WAIT;		// PTT not yet with the follower
	switch (tview.v.req) {
	case P25_REQ_WAIT:
	case P25_REQ_QUEUED:
		return RADIO_P25T_WAIT;
	case P25_REQ_TALK:
		if (t->done != t->want || t->owed)
			return RADIO_P25T_WAIT;	// the receiver not yet on the voice channel
		*hz = tview.v.talk_hz;
		return RADIO_P25T_GO;
	case P25_REQ_DENIED:
		twhy = RADIO_P25T_WHY_DENIED;
		break;
	case P25_REQ_NO_CHAN:
		twhy = RADIO_P25T_WHY_NO_CHAN;
		break;
	case P25_REQ_TIMEOUT:
		twhy = RADIO_P25T_WHY_NO_ANSWER;
		break;
	default:
		// Not taken (the follower lost the control channel or the registration meanwhile)
		twhy = tview.v.state == P25_FOLLOW_HUNT ? RADIO_P25T_WHY_NO_CC : RADIO_P25T_WHY_NOT_REG;
		break;
	}
	return RADIO_P25T_FAIL;
}

void radio_p25_trunk_talk_end(void)
{
	if (radio_p25_trunked())
		mem->trunk.talk_end = true;
}

uint32_t radio_p25_trunk_burst_hz(void)
{
	p25_trunk_t *t;

	if (!radio_p25_trunked())
		return 0;
	t = &mem->trunk;
	return t->burst_done != t->burst_want ? t->burst_hz : 0;
}

// The NAC we send: the system's, or the one the control channel was heard on where the system's is any
static void trunk_tx_nac(p25_mem_t *m)
{
	if (m->eng.cfg.tx_nac == P25_NAC_ANY && tview.v.nac != 0 && tview.v.nac != P25_NAC_ANY) {
		p25_engine_cfg_t c = m->eng.cfg;

		c.tx_nac = tview.v.nac;
		p25_engine_set(&m->eng, &c);
	}
}

bool radio_p25_trunk_burst_start(void)
{
	p25_trunk_t *t;
	uint8_t want;

	if (!radio_p25_trunked())
		return false;
	t = &mem->trunk;
	want = t->burst_want;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
#if CONFIG_P25_PHASE2
	if (phase2_holds()) {	// asked on the control channel just left: the follower sends it again if it still wants it
		t->burst_done = want;
		stats.trunk_burst_refused++;
		return false;
	}
#endif
	trunk_tx_nac(mem);
	bool ok = p25_engine_tx_burst(&mem->eng, t->burst);
	t->burst_done = want;
	if (ok)
		stats.trunk_bursts++;
	else
		stats.trunk_burst_refused++;
	return ok;
}

void radio_p25_trunk_burst_drop(void)
{
	if (radio_p25_trunked()) {
		mem->trunk.burst_done = mem->trunk.burst_want;
		stats.trunk_burst_refused++;
	}
}
#endif

#if CONFIG_AIR_AES
// A traffic key must match the configured algorithm, key id and size. If it is unavailable,
// the engine mutes the call on receive and refuses encrypted PTT.
static void load_key(p25_mem_t *m, p25_engine_cfg_t *cfg)
{
	uint8_t bytes = p25_cipher_key_bytes(cfg->enc_alg);

	cfg->enc_key = NULL;
	memset(m->enc_key, 0, sizeof m->enc_key);	// the nonce generator reads a full AES-sized seed
	if (cfg->enc_tx && bytes &&
	    codeplug_traffic_key(CODEPLUG_SYSTEM_NONE, cfg->enc_alg, cfg->enc_kid, m->enc_key, bytes) == bytes)
		cfg->enc_key = m->enc_key;
}

// A message indicator for an encrypted transmission that no other has had with this key (air_nonce.h)
static bool tx_mi(uint8_t mi[P25_MI_CIPHER_BYTES], void *ctx)
{
	p25_mem_t *m = mem;
	uint8_t n[AES_BLOCK_BYTES];

	(void)ctx;
	if (m == NULL || m->eng.cfg.enc_key == NULL)
		return false;
	air_nonce(m->eng.cfg.enc_key, hal_millis(), n);
	memcpy(mi, n, P25_MI_CIPHER_BYTES);
	return p25_aes_mi_valid(mi);
}
#endif

bool radio_p25_begin(const channel_t *ch, uint16_t number, uint32_t own_id)
{
	p25_engine_cfg_t cfg;
#if CONFIG_AIR_AES
	p25_engine_hooks_t ah;
#endif
	static const p25_engine_hooks_t no_voice;
	const p25_engine_hooks_t *hooks = &no_voice;

	radio_p25_end();
	stats.begins++;
	bool tdma = false;
#if CONFIG_P25_PHASE2
	const hal_baseband_t *bb = board.baseband;
	tdma = ch->kind == CODEPLUG_KIND_P25_TRUNK && bb != NULL && bb->rx_start != NULL && bb->rx_read != NULL && bb->rx_stop != NULL &&
	       bb->rx_time_us != NULL && bb->rx_channels == 1 && bb->rx_rate_hz == 8000;
#endif
	mem = mem_get(tdma);
	if (mem == NULL || board.air == NULL || p25_engine_fit(board.air) == 0) {
		mem = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_P25_TRUNK
	p25_engine_hooks_t th;

	bool discover = ch->kind == CODEPLUG_KIND_AUTO && ch->rx_only;
	trunk = discover || ch->kind == CODEPLUG_KIND_P25_TRUNK;
	if (trunk) {
		// The codeplug's set-up goes where the voice path's memory will be: read and turned into the follower's
		// before that starts
		if (discover) {
			p25_trunk_discover(ch->rx_hz, &mem->load);
		} else if (!p25_trunk_load(number, ch, &mem->load)) {
			trunk = false;
			mem = NULL;
			stats.begin_fails++;
			return false;
		}
		trunk_params(&mem->trunk, &mem->load, !ch->rx_only, ch->listen_list, &cfg);
		mem->trunk.cfg.tdma_rx = mem->trunk.cfg.tdma_cc = tdma;
		ttx = (mem->trunk.cfg.flags & P25_FOLLOW_TX) != 0;
	} else
#endif
		radio_p25_params(ch, number, own_id, &cfg);
#if CONFIG_AIR_AES
	load_key(mem, &cfg);
#endif
#if CONFIG_IMBE
	p25VoiceBegin(&mem->voice, P25_VOICE_PRIME);
	hooks = p25VoiceHooks();
#endif
#if CONFIG_AIR_AES
	ah = *hooks;
	ah.tx_mi = tx_mi;
	hooks = &ah;
#endif
#if CONFIG_P25_TRUNK
	if (trunk) {
		p25_trunk_t *t = &mem->trunk;

		th = *hooks;
		th.rx_unit = trunk_unit;
		th.rx_call = trunk_call;
		hooks = &th;
		t->want = t->done = 0;
		t->burst_want = t->burst_done = 0;
		t->ptt = t->talk_end = false;
		t->ptt_seq = t->ptt_done = 0;
		twhy = RADIO_P25T_WHY_NONE;
		t->owed = false;
		t->in_prov = t->in_radio = 0;
		memset(&tview, 0, sizeof(tview));
		// Before the engine: its first unit may come at once. Its first tune is carried out below
		p25_follow_begin(&t->f, &t->cfg, &follow_hooks, t, hal_millis());
	}
#endif
	if (!p25_engine_begin(&mem->eng, board.air, &cfg, hooks, NULL)) {
#if CONFIG_P25_TRUNK
		if (trunk)
			p25_follow_end(&mem->trunk.f);
		trunk = false;
#endif
#if CONFIG_IMBE
		p25VoiceEnd();
#endif
		mem = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_P25_TRUNK
	if (trunk)
		trunk_service(mem);
#endif
	memset(&call_base, 0, sizeof(call_base));
	memset(&air_base, 0, sizeof(air_base));
	rx_calls_base = tx_calls_base = filler_base = 0;
	return true;
}

// The engine's counters into ours; they restart with each engine, so ours add what moved since the last look
static void count(const p25_engine_view_t *ev)
{
	const p25_call_stats_t *c = &mem->eng.rx.stats;
	const air_session_stats_t *a = &mem->eng.session.stats;

	stats.rx_calls += ev->rx_calls - rx_calls_base;
	stats.tx_calls += ev->tx_calls - tx_calls_base;
	stats.tx_filler += ev->tx_filler - filler_base;
	rx_calls_base = ev->rx_calls;
	tx_calls_base = ev->tx_calls;
	filler_base = ev->tx_filler;

	stats.units += c->units - call_base.units;
	stats.voice += c->voice - call_base.voice;
	stats.voice_bad += c->voice_bad - call_base.voice_bad;
	stats.voice_bits += c->voice_bits - call_base.voice_bits;
	stats.lc_fail += c->lc_fail - call_base.lc_fail;
	stats.es_fail += c->es_fail - call_base.es_fail;
	stats.rx_chunks += a->rx_chunks - air_base.rx_chunks;
	stats.tx_underruns += a->tx_underruns - air_base.tx_underruns;
	stats.tx_syms += a->tx_syms - air_base.tx_syms;
	call_base = *c;
	air_base = *a;
}

void radio_p25_end(void)
{
	p25_engine_view_t ev;

	if (mem == NULL) {
		return;
	}
#if CONFIG_P25_PHASE2
	phase2_stop();
	engine_down = false;
#endif
	p25_engine_end(&mem->eng);	// the provider calls nothing after its close
	p25_engine_view(&mem->eng, &ev);
	count(&ev);
#if CONFIG_P25_TRUNK
	if (trunk) {
		p25_follow_end(&mem->trunk.f);
		trunk = false;
		tview.seq++;
		tview.v.state = P25_FOLLOW_OFF;
		tview.seq++;
	}
#endif
#if CONFIG_IMBE
	p25VoiceEnd();
#endif
#if CONFIG_P25_TRUNK && CONFIG_AIR_AES
	memset(&tkeys, 0, sizeof tkeys);
#endif
	mem = NULL;			// the memory goes back (a lending vocoder rebuilds its state at its next call)
}

bool radio_p25_running(void)
{
	return mem != NULL;
}

void radio_p25_retuned(void)
{
#if CONFIG_P25_PHASE2
	if (mem != NULL && phase2.active) {
		phase2_mute();		// the tap's receiver starts over; the Phase 1 engine is closed
		p2_pcm_reset(&phase2.pcm);
		phase2.have_time = false;
		return;
	}
#endif
	if (mem != NULL) {
		p25_engine_retuned(&mem->eng);
	}
}

void radio_p25_apply(const channel_t *ch, uint16_t number, uint32_t own_id)
{
	p25_engine_cfg_t cfg;

	if (mem == NULL || p25_engine_tx_state(&mem->eng) != AIR_TX_IDLE || radio_p25_trunked()) {
		return;		// (a trunked channel's parameters are its system's, and the follower sets the squelch)
	}
	radio_p25_params(ch, number, own_id, &cfg);
#if CONFIG_AIR_AES
	load_key(mem, &cfg);
#endif
	p25_engine_set(&mem->eng, &cfg);
}

// What the screen shows of the parameters: the NACs and what PTT calls. Those in force while the engine runs (a
// stored channel's own), else the settings
static void settings_view(radio_p25_view_t *n)
{
	radio_p25_settings_t s = set;

	if (mem != NULL)
		cfg_settings(&mem->eng.cfg, &s);
	n->rx_nac = s.rx_nac;
	n->tx_nac = s.tx_nac;
#if CONFIG_AIR_AES
	n->tx_encrypted_ready = mem != NULL && mem->eng.cfg.enc_tx && mem->eng.cfg.enc_key != NULL;
#endif
	n->talk = s.tx_dst;
	if (s.unit_call)
		n->flags |= RADIO_P25_TALK_UNIT;
}

bool radio_p25_poll(radio_p25_view_t *v)
{
	p25_engine_view_t ev;
	radio_p25_view_t n;

	if (mem == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.tx = AIR_TX_IDLE;
		n.trunk = RADIO_P25_TRUNK_OFF;
		n.heard_nac = P25_NAC_ANY;	// the next channel's NAC is its own
		n.tuned_hz = 0;
#if CONFIG_P25_PHASE2
		n.phase2 = false;
#endif
		settings_view(&n);
		bool changed = memcmp(&n, v, sizeof(n)) != 0;
		*v = n;
		return changed;
	}
#if CONFIG_P25_TRUNK
	if (trunk) {
#if CONFIG_P25_PHASE2
		phase2_service(mem);
#endif
		trunk_service(mem);
	}
#endif
#if CONFIG_IMBE
	p25VoicePoll();
#endif
	p25_engine_view(&mem->eng, &ev);
	count(&ev);
	memset(&n, 0, sizeof(n));
	n.flags = RADIO_P25_ON;
	if (ev.rx_active) {
		n.flags |= RADIO_P25_RX;
		if (ev.rx_played)
			n.flags |= RADIO_P25_PLAYED;
	}
	if ((ev.rx.have_alg || ev.rx_active) && ev.rx.algid != P25_ALGID_CLEAR) {
		n.flags |= RADIO_P25_ENC;
		n.enc_alg = ev.rx.algid;
	}
	if (ev.rx.late)
		n.flags |= RADIO_P25_LATE;
	bool unit = ev.rx.have_lc && ev.rx.lc.lcf == P25_LCF_UNIT;
	if (unit)
		n.flags |= RADIO_P25_UNIT;
	n.tx = ev.tx;
	n.nac = ev.rx.nac;
	// The engine starts each channel afresh: a call counted since is one heard on this channel
	n.heard_nac = ev.rx_active || ev.rx_calls != 0 ? ev.rx.nac : P25_NAC_ANY;
	n.src = ev.rx.have_lc ? ev.rx.lc.src : 0;
	n.dst = unit ? ev.rx.lc.dst : ev.rx.lc.tgid;
#if CONFIG_P25_ALIAS
	if (ev.rx.have_lc)	// (the name says no unit: it waits for the call's own word)
		memcpy(n.alias, ev.rx.alias, sizeof n.alias);
#endif
#if CONFIG_P25_TRUNK
	if (trunk) {
		n.trunk = tview.v.state;
#if CONFIG_P25_PHASE2
		n.phase2 = (n.trunk == RADIO_P25_TRUNK_CONTROL && tview.v.cc_tdma) ||
			   (n.trunk == RADIO_P25_TRUNK_VOICE && tview.v.voice_tdma);
		if (phase2.active) {
			// The Phase 1 engine is closed: its last call's encryption, kind and caller are not this channel's
			n.flags &= (uint8_t)~(RADIO_P25_RX | RADIO_P25_PLAYED | RADIO_P25_ENC | RADIO_P25_LATE | RADIO_P25_UNIT);
			n.enc_alg = 0;
#if CONFIG_P25_ALIAS
			memset(n.alias, 0, sizeof n.alias);
#endif
			if (n.trunk == RADIO_P25_TRUNK_VOICE) {
				n.nac = tview.v.nac;
				n.src = phase2.source != 0 ? phase2.source : tview.v.src;
				n.dst = tview.v.tg;
			}
			if (phase2.playing) {
				n.flags |= RADIO_P25_RX | RADIO_P25_PLAYED;
			} else if (phase2.enc) {	// held, muted: shown as a Phase 1 one is
				n.flags |= RADIO_P25_RX | RADIO_P25_ENC;
				n.enc_alg = phase2.alg;
			}
		}
#endif
		if (ttx && !tview.v.cc_tdma)	// a Phase 2 control channel is only listened to
			n.flags |= RADIO_P25_TRUNK_TX;
		n.treg = tview.v.reg;
		n.treq = tview.v.req;
		n.twhy = twhy;
		// Where the follower has the receiver, and the NAC: a call's on the voice channel, else the control channel's
		n.tuned_hz = n.trunk == RADIO_P25_TRUNK_VOICE ? tview.v.voice_hz : tview.v.cc_hz;
		if (n.trunk != RADIO_P25_TRUNK_VOICE || !ev.rx_active)
			n.heard_nac = n.trunk == RADIO_P25_TRUNK_HUNT || tview.v.nac == 0 ? P25_NAC_ANY : tview.v.nac;
		// On the voice channel before the call's fields are in: the grant's
		if (n.trunk == RADIO_P25_TRUNK_VOICE && !ev.rx_active) {
			n.dst = tview.v.unit_call ? tview.v.dst : tview.v.tg;
			if (tview.v.unit_call)
				n.flags |= RADIO_P25_UNIT;
		}
		// A patch's call shows as the talk group it is followed for, the one the user knows
		if (n.trunk == RADIO_P25_TRUNK_VOICE && tview.v.patch_tg != 0 && !(n.flags & RADIO_P25_UNIT) &&
		    n.dst == tview.v.tg)
			n.dst = tview.v.patch_tg;
	}
#endif
	settings_view(&n);
	bool changed = memcmp(&n, v, sizeof(n)) != 0;
	*v = n;
	return changed;
}

// The voice path encodes the mic from the header on, so the first voice frames are ready when the engine asks
static void voice_tx(bool on)
{
#if CONFIG_IMBE
	p25VoiceTx(on);
#else
	(void)on;
#endif
}

// W2WFP (w2wfp.md 26): the scan's talk groups, followed with the channel's own and its RX group list's; n 0 ends the
// scan. Radio task. The provider's task reads the list at a grant: the new entries go in before the count that shows them
void radio_p25_trunk_scan(const uint16_t *ids, uint8_t n)
{
#if CONFIG_P25_TRUNK
	if (mem == NULL || !trunk)
		return;
	p25_trunk_t *t = &mem->trunk;
	uint8_t k = t->nbase;
	t->cfg.ngroups = k;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	for (uint8_t i = 0; i < n && k < RADIO_P25_TRUNK_GROUPS; i++) {
		bool have = ids[i] == 0 || ids[i] == t->cfg.talk_group;
		for (uint8_t j = 0; j < k && !have; j++)
			have = t->groups[j] == ids[i];
		if (!have)
			t->groups[k++] = ids[i];
	}
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	t->cfg.ngroups = k;
#else
	(void)ids;
	(void)n;
#endif
}

bool radio_p25_trunked(void)
{
#if CONFIG_P25_TRUNK
	return mem != NULL && trunk;
#else
	return false;
#endif
}

bool radio_p25_tx_prepare(void)
{
	if (mem == NULL) {
		return false;
	}
#if CONFIG_P25_TRUNK
	// On a trunked channel only on the voice channel granted to us
	if (trunk) {
#if CONFIG_P25_PHASE2
		if (phase2_holds())
			return false;
#endif
		if (tview.v.req != P25_REQ_TALK) {
			return false;
		}
		trunk_tx_nac(mem);
	}
#endif
	if (!radio_p25_trunked())
		air_session_tx_preamble(&mem->eng.session, 0x77, 200);
	if (!p25_engine_tx_prepare(&mem->eng)) {
		return false;
	}
#if CONFIG_IMBE
	p25VoicePause();
#endif
	return true;
}

bool radio_p25_tx_go(void)
{
	if (mem == NULL || !p25_engine_tx_go(&mem->eng))
		return false;
	if (!mem->eng.tx_ended) {	// a trunking signalling burst has no microphone stream
		voice_tx(true);
#if CONFIG_IMBE
		if (board.audio != NULL && !p25VoiceStreaming()) {
			radio_p25_tx_abort();
			return false;
		}
#endif
	}
	return true;
}

void radio_p25_tx_stop(void)
{
	if (mem != NULL) {
		voice_tx(false);	// the engine fills the LDU on air with silence
		p25_engine_tx_stop(&mem->eng);
	}
}

void radio_p25_tx_abort(void)
{
	if (mem != NULL) {
		voice_tx(false);
		p25_engine_tx_abort(&mem->eng);
	}
}

uint8_t radio_p25_tx_state(void)
{
	return mem != NULL ? (uint8_t)p25_engine_tx_state(&mem->eng) : (uint8_t)AIR_TX_IDLE;
}

void radio_p25_tx_clear(void)
{
	if (mem != NULL) {
		voice_tx(false);
		p25_engine_tx_clear(&mem->eng);
	}
}

const radio_air_ops_t radio_p25_air = {
	radio_p25_running, NULL, radio_p25_tx_prepare, radio_p25_tx_go, radio_p25_tx_stop, radio_p25_tx_abort,
	radio_p25_tx_state, radio_p25_tx_clear, NULL,
};

#if RADIO_P25_LENDS
void *radio_p25_idle_mem(size_t *len)
{
	*len = sizeof(own_mem);
	return mem == NULL ? &own_mem : NULL;
}
#endif

void radio_p25_stats(radio_p25_stats_t *out)
{
	*out = stats;
}

void radio_p25_reset_stats(void)
{
	memset(&stats, 0, sizeof(stats));
}

#endif	// CONFIG_P25
