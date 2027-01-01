// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// NXDN conventional on a channel, the radio core's side (radio_nxdn.h)
#include "config.h"
#if CONFIG_NXDN	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "radio/radio_nxdn.h"
#include "codeplug/codeplug_kv.h"
#include "radio/radio_bands.h"
#include "nxdn/nxdn_engine.h"
#include "nxdn/nxdn_codeplug.h"
#include "nxdn/nxdn_trunk.h"
#include "hal_time.h"
#include "codeplug/codeplug_modes.h"
#include "dmr/ambe/ambeVoice.h"
#include "dmr/call/dmr_call.h"
#if CONFIG_NXDN_SCRAMBLER
#include "codeplug/codeplug_kv.h"
#endif
#if CONFIG_AIR_AES
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_records.h"
#include "crypto/air_nonce.h"
#include "nxdn/nxdn_aes.h"
#include "hal_time.h"
#endif

// The 72-bit voice frame NXDN carries is the one the DMR side's voice path takes and gives (nxdn.md 5): the
// standard's second FEC test frame (7.2.1) is the DMR side's AMBE+2 silence frame
_Static_assert(NXDN_EHR_BYTES == DMR_AMBE_FRAME_BYTES, "one voice frame size");

#if RADIO_P25_LENDS
// P25's memory is idle while NXDN runs (one air mode at a time): no copy of our own
#define NXDN_MEM_SHARED	1
#else
#define NXDN_MEM_SHARED	0
static nxdn_engine_t own_mem __attribute__((aligned(8)));	// N2UGS: YSF's too while NXDN is idle (radio_nxdn_idle_mem)
#endif
#if CONFIG_YSF && RADIO_NXDN_LENDS
#include "radio/radio_ysf.h"
#endif

static const radio_nxdn_settings_t defaults = {
	.rate9600 = true, .rx_ran = NXDN_RAN_ANY, .tx_ran = 1, .rx_gid = 0, .unit_id = 0, .unit_call = false,
	.tx_dst = 1, .emergency = false, .trunk = RADIO_NXDN_TRUNK_OFF,
};
static radio_nxdn_settings_t set;
static radio_nxdn_settings_t quick;
static uint8_t quick_mask;
static nxdn_engine_t *eng;		// while running
#if CONFIG_NXDN_SCRAMBLER
// Published by the radio task; the provider reads one seed without accessing flash.
static struct {
	uint16_t seed[NXDN_CP_KID_MAX + 1u];
	uint8_t serial;
} scramble_keys[2];
static volatile uint8_t scramble_slot;
#endif
static radio_nxdn_stats_t stats;
static nxdn_call_stats_t call_base;	// the call layer's counters already counted (they restart with the engine)
static air_session_stats_t air_base;
static uint32_t rx_calls_base, tx_calls_base, filler_base, rejects_base;

// A Type-C trunked channel (docs/spec/nxdn-trunking.md): the follower runs in the radio task; the provider's task hands
// it the control channel's messages through a queue it alone writes (head) and the radio task alone reads (tail)
#define CAC_QUEUE	8	// a CAC every 40 or 80 ms, the radio task's tick far faster
static bool trunked;
static nxdn_trunk_t trunk;
static uint8_t cac_q[CAC_QUEUE][NXDN_CAC_MSG_BYTES];
static volatile uint8_t cac_head, cac_tail;
static uint32_t cac_dropped;
// The inbound burst the follower asked last (its send hook): want moves past done until radio_sm sends or drops it
static uint8_t burst_want, burst_done;
static uint32_t burst_hz;
static uint8_t burst_msg[NXDN_LCAC_MSG_BYTES];

void radio_nxdn_init(void)
{
	set = defaults;
	quick_mask = 0;
	eng = NULL;
}

void radio_nxdn_settings(radio_nxdn_settings_t *out)
{
	*out = set;
	if (out->unit_id == 0)
		out->unit_id = nxdn_radio_unit_id();
}

void radio_nxdn_set_settings(const radio_nxdn_settings_t *s)
{
	set = *s;
	if (set.rx_ran > RADIO_NXDN_RAN_MAX)
		set.rx_ran = NXDN_RAN_ANY;
	if (set.tx_ran > RADIO_NXDN_RAN_MAX)
		set.tx_ran = 1;
	if (set.unit_id > RADIO_NXDN_UNIT_MAX)
		set.unit_id = 0;
	if (set.trunk > RADIO_NXDN_TRUNK_ALL)
		set.trunk = RADIO_NXDN_TRUNK_OFF;
}

void radio_nxdn_set_quick(const radio_nxdn_settings_t *s, uint8_t mask, bool vfo)
{
	radio_nxdn_settings_t *to = vfo ? &set : &quick;
	if (mask & RADIO_NXDN_QUICK_RAN) {
		to->rx_ran = s->rx_ran <= RADIO_NXDN_RAN_MAX ? s->rx_ran : NXDN_RAN_ANY;
		to->tx_ran = s->tx_ran <= RADIO_NXDN_RAN_MAX ? s->tx_ran : 1;
	}
	if (mask & RADIO_NXDN_QUICK_TG) {
		to->unit_call = false;
		to->tx_dst = s->tx_dst;
	}
	if ((mask & RADIO_NXDN_QUICK_TRUNK) && vfo)
		set.trunk = s->trunk <= RADIO_NXDN_TRUNK_ALL ? s->trunk : RADIO_NXDN_TRUNK_OFF;	// the VFO's alone
	mask &= (uint8_t)~RADIO_NXDN_QUICK_TRUNK;
	quick_mask = vfo ? 0 : (uint8_t)(quick_mask | mask);
}

uint8_t radio_nxdn_quick_settings(radio_nxdn_settings_t *out)
{
	*out = quick;
	return quick_mask;
}

void radio_nxdn_clear_quick(void)
{
	quick_mask = 0;
}

uint32_t radio_nxdn_fit(bool rate9600)
{
	return board.air != NULL ? nxdn_engine_fit(board.air, rate9600) : 0;
}

bool radio_nxdn_fits(void)
{
	return ((radio_nxdn_fit(false) | radio_nxdn_fit(true)) & (AIR_FIT_RX | AIR_FIT_TX)) != 0;
}

bool radio_dpmr_fits(void)
{
	return (air_session_fit(board.air, &dpmr_rx_mode) & AIR_FIT_RX) != 0;
}

bool radio_nxdn_take(channel_t *ch)
{
	if ((!nxdn_cp_kind(ch->kind) && ch->kind != CODEPLUG_KIND_DPMR) || !codeplug_kind_built(ch->kind) || radio_listen_band(ch->rx_hz))
		return false;
	if (ch->kind == CODEPLUG_KIND_DPMR)
		ch->rx_only = true;
	ch->mode = RADIO_MODE_NXDN;
	ch->bw = RADIO_BW_12K5;
	return true;
}

bool radio_nxdn_receives(const channel_t *ch, uint16_t number)
{
	if (ch->kind == CODEPLUG_KIND_DPMR)
		return (air_session_fit(board.air, &dpmr_rx_mode) & AIR_FIT_RX) != 0;
	uint32_t slow = radio_nxdn_fit(false) & AIR_FIT_RX, fast = radio_nxdn_fit(true) & AIR_FIT_RX;
	nxdn_conv_cfg_t cc;

	if (slow == fast)
		return slow != 0;	// the rate doesn't matter: no channel record to read
	uint8_t variant = ch->vfo_digital & VFO_DIG_NXDN_MASK;
	bool rate = number != 0 && nxdn_conv_load(number, ch, &cc) ? cc.conv.rate9600 :
		number == 0 && variant != 0 ? variant == VFO_VARIANT_SECOND : set.rate9600;
	return rate ? fast != 0 : slow != 0;
}

// The engine's configuration for channel ch at number (0: the VFO): the one place NXDN parameters come from. A live
// stored NXDN channel's tag and record give them (docs/spec/nxdn-codeplug.md 2), else the settings
static bool monitor;		// digital monitor: radio_nxdn_monitor

void radio_nxdn_monitor(bool on)
{
	monitor = on;
}

static void params_channel(const channel_t *ch, uint16_t number, nxdn_engine_cfg_t *c);

// The follower's set-up from a trunked channel (nxdn-trunking.md 3): its RX frequency is the control channel, its
// talk group the one followed, every group with the block's flag or digital monitor. False: a conventional channel
static uint8_t trunk_mode;	// RADIO_NXDN_TRUNK_* of the channel running (before digital monitor)

static bool trunk_tx_ok(const channel_t *ch, uint16_t unit, bool rate9600)
{
	return !ch->rx_only && ch->tx_hz != 0 && unit != 0 &&
		board_in_band(ch->tx_hz, true) && !radio_listen_band(ch->tx_hz) &&
		(radio_nxdn_fit(rate9600) & AIR_FIT_TX) != 0;
}

// The VFO's: its RX frequency is the control channel, DFA only (no plan), the settings' group and unit ID
static bool trunk_cfg_vfo(const channel_t *ch, nxdn_trunk_cfg_t *t)
{
	uint8_t variant = ch->vfo_digital & VFO_DIG_NXDN_MASK;
	bool rate = variant != 0 ? variant == VFO_VARIANT_SECOND : set.rate9600;
	uint16_t unit = set.unit_id ? set.unit_id : nxdn_radio_unit_id();

	if (set.trunk == RADIO_NXDN_TRUNK_OFF)
		return false;
	memset(t, 0, sizeof *t);
	t->cc_hz = ch->rx_hz;
	t->cc_tx_hz = ch->tx_hz;
	t->group = set.unit_call ? 0 : set.tx_dst;
	t->unit_id = unit;
	t->all_groups = set.trunk == RADIO_NXDN_TRUNK_ALL || monitor;
	t->tx = trunk_tx_ok(ch, unit, rate);
	t->talk_dst = set.tx_dst;
	t->talk_unit = set.unit_call;
	t->rate9600 = rate;
	trunk_mode = set.trunk;
	return true;
}

static bool trunk_cfg(const channel_t *ch, uint16_t number, nxdn_trunk_cfg_t *t)
{
	nxdn_conv_cfg_t cc;

#if CONFIG_MONITOR_SCAN
	if (ch->kind == CODEPLUG_KIND_AUTO && ch->rx_only) {
		*t = (nxdn_trunk_cfg_t){ .cc_hz = ch->rx_hz, .all_groups = true,
			.rate9600 = (ch->vfo_digital & VFO_DIG_NXDN_MASK) == VFO_VARIANT_SECOND };
		trunk_mode = RADIO_NXDN_TRUNK_ALL;
		return true;
	}
	if (ch->vfo_digital & CODEPLUG_MONITOR_PROBE)
		return false;
#endif
	if (number == 0)
		return trunk_cfg_vfo(ch, t);
	if (!nxdn_conv_load(number, ch, &cc) || !cc.conv.trunk)
		return false;
	memset(t, 0, sizeof *t);
	trunk_mode = cc.conv.trunk_all ? RADIO_NXDN_TRUNK_ALL : RADIO_NXDN_TRUNK_GROUP;
	t->cc_hz = ch->rx_hz;
	t->base_hz = cc.conv.plan_base_hz;
	t->spacing_hz = cc.conv.plan_spacing_hz;
	t->group = cc.target_unit ? 0 : cc.target;
	t->unit_id = cc.unit_id;
	t->all_groups = cc.conv.trunk_all || monitor;
	// The transmit side: the channel allows it (its tag), it has an inbound frequency and we have a unit ID
	t->cc_tx_hz = ch->tx_hz;
	t->tx = trunk_tx_ok(ch, cc.unit_id, cc.conv.rate9600);
	t->talk_dst = cc.target;
	t->talk_unit = cc.target_unit;
	t->rate9600 = cc.conv.rate9600;
	return true;
}

static void params(const channel_t *ch, uint16_t number, nxdn_engine_cfg_t *c)
{
	params_channel(ch, number, c);
	if (trunked) {
		c->rx_gid = 0;		// on a voice channel the follower chose: every call there plays
		c->trunk = true;	// and what we send there is RTCH
	}
	if (monitor) {
		c->rx_ran = NXDN_RAN_ANY;	// every RAN, every group and unit call; what is sent stays
		c->rx_gid = 0;
	}
}

static void params_quick(nxdn_engine_cfg_t *c)
{
	if (quick_mask & RADIO_NXDN_QUICK_RAN) {
		c->rx_ran = quick.rx_ran;
		c->tx_ran = quick.tx_ran;
	}
	if (quick_mask & RADIO_NXDN_QUICK_TG) {
		c->tx_call_type = NXDN_CALL_GROUP;
		c->tx_dst = quick.tx_dst;
	}
}

static void params_channel(const channel_t *ch, uint16_t number, nxdn_engine_cfg_t *c)
{
	nxdn_conv_cfg_t cc;

	memset(c, 0, sizeof(*c));
	if (ch->kind == CODEPLUG_KIND_DPMR) {
		c->dpmr_rx = true;
		return;
	}
	c->silence = dmr_ambe_silence;
	// W2WFP (w2wfp.md 23): the radio's alias, sent with every clear call
	int n = codeplug_kv_get(CODEPLUG_KEY_W2_NXDN_ALIAS, c->alias, sizeof c->alias);
	c->alias_len = n <= 0 ? 0u : n > (int)sizeof c->alias ? (uint8_t)sizeof c->alias : (uint8_t)n;
#if CONFIG_NXDN_SCRAMBLER
	c->scramble_tx = ch->kind == CODEPLUG_KIND_NXDN_SCRAMBLER;
	c->scramble_kid = UINT8_MAX;
#endif
	if (number != 0 && nxdn_conv_load(number, ch, &cc)) {
		// Selective: the channel's group, all and unit calls to us; a channel that calls a unit or all keeps the
		// last two
		c->rate9600 = cc.conv.rate9600;
		c->rx_ran = cc.conv.rx_ran;
		c->tx_ran = cc.conv.tx_ran;
#if CONFIG_NXDN_SCRAMBLER
		if (c->scramble_tx)
			c->scramble_kid = cc.conv.kid;
#endif
#if CONFIG_AIR_AES
		c->aes_tx = cc.conv.aes;
		c->aes_kid = cc.conv.kid;
#endif
		if (cc.conv.squelch == NXDN_SQUELCH_SELECTIVE)
			c->rx_gid = cc.target_unit ? (uint16_t)NXDN_ID_ALL : cc.target;
		c->unit_id = cc.unit_id;
		c->tx_call_type = cc.target_unit ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP;
		c->tx_dst = cc.target;
		c->repeater = cc.conv.rtch;	// W2WFP: the channel's frame type (w2wfp.md 12)
		c->split = ch->tx_hz != 0 && ch->tx_hz != ch->rx_hz;	// W2WFP (w2wfp.md 13)
		params_quick(c);
		return;
	}
	uint8_t variant = ch->vfo_digital & VFO_DIG_NXDN_MASK;
	c->rate9600 = number == 0 && variant != 0 ? variant == VFO_VARIANT_SECOND : set.rate9600;
#if CONFIG_AIR_AES
	c->aes_tx = number == 0 && ch->vfo_nxdn_key != 0;
	c->aes_kid = ch->vfo_nxdn_key > 0 ? ch->vfo_nxdn_key - 1u : 0;
#endif
	c->rx_ran = set.rx_ran;
	c->tx_ran = set.tx_ran;
	c->rx_gid = set.rx_gid;
	c->unit_id = set.unit_id ? set.unit_id : nxdn_radio_unit_id();
	c->tx_call_type = set.unit_call ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP;
	c->tx_dst = set.tx_dst;
	c->emergency = set.emergency;
	params_quick(c);
}

// ── Voice: the DMR side's voice path (ambeVoice.h), its sink on receive and its source on transmit. The hooks run in
// the provider's task, which is the only one feeding that path while NXDN runs (the DMR stack is stopped); the
// audio stream is started and stopped by the radio task (begin, end) ──
#if CONFIG_DMR_REPLAY
#define nxdn_voice_sink ambeVoiceNxdnSink

static bool v_replay_eligible(const nxdn_call_t *c)
{
	return c->have_vcall && !c->late && !c->iv && c->vcall.cipher == NXDN_CIPHER_NONE &&
	       c->vcall.call_type == NXDN_CALL_GROUP && c->vcall.src != NXDN_ID_NULL;
}

static void v_update(const nxdn_call_t *c, void *ctx)
{
	(void)ctx;
	if (!v_replay_eligible(c))
		ambeVoiceReplayNxdnReject();
}
#else
#define nxdn_voice_sink ambeVoiceSink
#endif

static void v_start(const nxdn_call_t *c, void *ctx)
{
	const dmr_voice_sink_t *s = nxdn_voice_sink();

	(void)c;
	(void)ctx;
	s->begin(NULL, s->ctx);
#if CONFIG_DMR_REPLAY
	ambeVoiceReplayNxdnBegin(v_replay_eligible(c));
#endif
}

static void v_voice(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	const dmr_voice_sink_t *s = nxdn_voice_sink();

	(void)ctx;
	s->frame(ehr, s->ctx);
}

static void v_end(void *ctx)
{
	const dmr_voice_sink_t *s = nxdn_voice_sink();

	(void)ctx;
	s->end(s->ctx);
}

static bool v_tx(uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	const dmr_voice_source_t *s = ambeVoiceSource();

	(void)ctx;
	return s->next(ehr, s->ctx);
}

#if CONFIG_NXDN_SCRAMBLER
static void scramble_refresh(void)
{
	uint8_t slot = (uint8_t)(scramble_slot ^ 1u);
	uint8_t serial = codeplug_kv_serial();
	nxdn_scrambler_keyring(scramble_keys[slot].seed);
	if (serial == codeplug_kv_serial()) {
		scramble_keys[slot].serial = serial;
		__atomic_signal_fence(__ATOMIC_RELEASE);
		scramble_slot = slot;
	}
}

static uint16_t v_key(uint8_t id, void *ctx)
{
	(void)ctx;
	uint8_t slot = scramble_slot;
	__atomic_signal_fence(__ATOMIC_ACQUIRE);
	uint8_t serial = scramble_keys[slot].serial;
	uint16_t seed = id <= NXDN_CP_KID_MAX ? scramble_keys[slot].seed[id] : 0u;
	return serial == codeplug_kv_serial() && slot == scramble_slot ? seed : 0u;
}
#endif

static const nxdn_engine_hooks_t voice_hooks = {
	.rx_start = v_start, .rx_voice = v_voice, .rx_end = v_end, .tx_voice = v_tx,
#if CONFIG_DMR_REPLAY
	.rx_update = v_update,
#endif
#if CONFIG_NXDN_SCRAMBLER
	.scramble_key = v_key,
#endif
};

#if CONFIG_AIR_AES
// The channel's AES-256 key from the keyring (system 0xFF, algorithm NXDN_CIPHER_AES, the channel's key id) into the
// engine's own room. Not in the keyring: the engine gets none, so calls with that key id stay silent and, when the
// channel sends encrypted, PTT is refused. Radio task (it reads the codeplug)
static void load_key(nxdn_engine_t *e, nxdn_engine_cfg_t *cfg)
{
	cfg->aes_key = NULL;
	if (!cfg->aes_tx)
		return;
	if (codeplug_traffic_key(CODEPLUG_SYSTEM_NONE, NXDN_CIPHER_AES, cfg->aes_kid, e->aes_key, AES256_KEY_BYTES) ==
	    (int)AES256_KEY_BYTES)
		cfg->aes_key = e->aes_key;
}

// An IV for an encrypted transmission that no other has had with this key (air_nonce.h)
static bool tx_iv(uint8_t iv[NXDN_IV_BYTES], void *ctx)
{
	uint8_t n[AES_BLOCK_BYTES];

	(void)ctx;
	if (eng == NULL || eng->cfg.aes_key == NULL)
		return false;
	air_nonce(eng->cfg.aes_key, hal_millis(), n);
	memcpy(iv, n, NXDN_IV_BYTES);
	return true;
}
#endif

// The encoder runs from the header on, so the first voice frames are ready when the engine asks
static void voice_tx(bool on)
{
	const dmr_voice_source_t *s = ambeVoiceSource();

	if (on)
		s->begin(s->ctx);
	else
		s->end(s->ctx);
}

static nxdn_engine_t *mem_get(void)
{
#if NXDN_MEM_SHARED
	size_t len = 0;
	void *m = radio_p25_idle_mem(&len);

	if (m == NULL || len < sizeof(nxdn_engine_t) || ((uintptr_t)m & 7u) != 0)
		return NULL;
	return m;
#else
#if CONFIG_YSF && RADIO_NXDN_LENDS
	if (radio_ysf_running())
		return NULL;	// YSF runs in it (never at once: one air mode at a time)
#endif
	return &own_mem;
#endif
}

#if RADIO_NXDN_LENDS
void *radio_nxdn_idle_mem(size_t *len)
{
	*len = sizeof(own_mem);
	return eng == NULL ? &own_mem : NULL;
}
#endif

// The engine's CAC hook (provider's task): into the queue; a full queue drops the message (the site repeats them)
static void cac_in(const uint8_t *msg, void *ctx)
{
	uint8_t h = cac_head;

	(void)ctx;
	if ((uint8_t)(h - cac_tail) >= CAC_QUEUE) {
		cac_dropped++;
		return;
	}
	memcpy(cac_q[h % CAC_QUEUE], msg, NXDN_CAC_MSG_BYTES);
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	cac_head = (uint8_t)(h + 1);
}

// Leave the engine on the control channel when a voice assignment cannot be tuned.
static bool trunk_tune(uint32_t hz, void *ctx)
{
	static const subtone_t no_tone = { TONE_NONE, 0 };

	(void)ctx;
	if (hz == 0 || !board_in_band(hz, false) || radio_listen_band(hz) ||
	    !board.radio->rx(hz, RADIO_BW_12K5, &no_tone))
		return false;
	cac_tail = cac_head;	// what is queued is of the channel left
	if (eng != NULL)
		nxdn_engine_retuned(eng);
	return true;
}

// The follower's send hook (radio task): radio_sm keys the burst at its next tick. One not sent yet is replaced
static bool trunk_send(uint32_t hz, const uint8_t *msg, void *ctx)
{
	(void)ctx;
	memcpy(burst_msg, msg, NXDN_LCAC_MSG_BYTES);
	burst_hz = hz;
	burst_want++;
	return true;
}

// Radio task, every poll: the queued control channel messages, then the follower's timers
static void trunk_service(bool rx_active)
{
	uint32_t now = hal_millis();

	while (cac_tail != cac_head) {
		uint8_t t = cac_tail;

		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		nxdn_trunk_msg(&trunk, cac_q[t % CAC_QUEUE], now);
		if (cac_tail != t)
			break;		// the message retuned (and emptied the queue)
		cac_tail = (uint8_t)(t + 1);
	}
	nxdn_trunk_tick(&trunk, rx_active, now);
}

bool radio_nxdn_begin(const channel_t *ch, uint16_t number)
{
	nxdn_engine_cfg_t cfg;
	nxdn_trunk_cfg_t tcfg;

	radio_nxdn_end();
	stats.begins++;
	trunked = ch->kind != CODEPLUG_KIND_DPMR && trunk_cfg(ch, number, &tcfg);
	params(ch, number, &cfg);
	eng = mem_get();
	if (eng == NULL || board.air == NULL || nxdn_engine_fit(board.air, cfg.rate9600) == 0) {
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_NXDN_SCRAMBLER
	scramble_refresh();
#endif
	ambeVoiceStart();	// before the engine: its first call may come at once
#if CONFIG_AIR_AES
	nxdn_engine_hooks_t hooks = voice_hooks;

	hooks.tx_iv = tx_iv;
#else
	nxdn_engine_hooks_t hooks = voice_hooks;
#endif
	cac_head = cac_tail = 0;
	cac_dropped = 0;
	if (trunked)
		hooks.rx_cac = cac_in;
#define VOICE_HOOKS	hooks
	if (!nxdn_engine_begin(eng, board.air, &cfg, &VOICE_HOOKS, NULL)) {
		ambeVoiceStop();
		eng = NULL;
		trunked = false;
		stats.begin_fails++;
		return false;
	}
#undef VOICE_HOOKS
#if CONFIG_AIR_AES
	// (the engine's memory is cleared at its begin: the key goes in after, with the settings that point at it)
	load_key(eng, &cfg);
	nxdn_engine_set(eng, &cfg);
#endif
	memset(&call_base, 0, sizeof(call_base));
	memset(&air_base, 0, sizeof(air_base));
	rx_calls_base = tx_calls_base = filler_base = rejects_base = 0;
	burst_want = burst_done = 0;
	if (trunked)
		nxdn_trunk_begin(&trunk, &tcfg, trunk_tune, trunk_send, NULL, hal_millis());
	return true;
}

void radio_nxdn_end(void)
{
	if (eng == NULL)
		return;
	nxdn_engine_end(eng);	// the provider closed: no hook runs after this
	ambeVoiceStop();
	eng = NULL;
	if (trunked)
		nxdn_trunk_end(&trunk);
	trunked = false;
}

bool radio_nxdn_running(void)
{
	return eng != NULL;
}

void radio_nxdn_retuned(void)
{
	if (eng != NULL)
		nxdn_engine_retuned(eng);
}

void radio_nxdn_apply(const channel_t *ch, uint16_t number)
{
	nxdn_engine_cfg_t cfg;

	if (eng == NULL || nxdn_engine_tx_state(eng) != AIR_TX_IDLE)
		return;
	nxdn_trunk_cfg_t tcfg;
	bool want = ch->kind != CODEPLUG_KIND_DPMR && trunk_cfg(ch, number, &tcfg);

	if (want != trunked || (want && tcfg.cc_hz != trunk.cfg.cc_hz)) {
		radio_nxdn_begin(ch, number);	// trunked now or no longer, or another site: start over
		return;
	}
	if (trunked)
		trunk.cfg = tcfg;	// the group, the plan, digital monitor, what PTT calls
	params(ch, number, &cfg);
	if (cfg.rate9600 != eng->cfg.rate9600 || cfg.dpmr_rx != eng->cfg.dpmr_rx) {
		radio_nxdn_begin(ch, number);	// the mode is the session's: a new rate is a new session
		return;
	}
#if CONFIG_AIR_AES
	load_key(eng, &cfg);
#endif
	nxdn_engine_set(eng, &cfg);
}

// The engine's counters into ours; they restart with each engine, so ours add what moved since the last look
static void count(const nxdn_engine_view_t *ev)
{
	const nxdn_call_stats_t *c = &eng->rx.stats;
	const air_session_stats_t *a = &eng->session.stats;

	stats.rx_calls += ev->rx_calls - rx_calls_base;
	stats.tx_calls += ev->tx_calls - tx_calls_base;
	stats.tx_filler += ev->tx_filler - filler_base;
	rx_calls_base = ev->rx_calls;
	tx_calls_base = ev->tx_calls;
	filler_base = ev->tx_filler;
	stats.frames += c->frames - call_base.frames;
	stats.lich_fail += c->lich_fail - call_base.lich_fail;
	stats.sacch_fail += c->sacch_fail - call_base.sacch_fail;
	stats.facch_fail += c->facch_fail - call_base.facch_fail;
	stats.voice += c->voice - call_base.voice;
	stats.voice_held += c->voice_held - call_base.voice_held;
	stats.fec_bits += c->fec_bits - call_base.fec_bits;
	call_base = *c;
	stats.ran_rejects += eng->rx.rx.ran_rejects - rejects_base;
	rejects_base = eng->rx.rx.ran_rejects;
	stats.rx_chunks += a->rx_chunks - air_base.rx_chunks;
	stats.tx_underruns += a->tx_underruns - air_base.tx_underruns;
	stats.tx_syms += a->tx_syms - air_base.tx_syms;
	air_base = *a;
}

// The engine's configuration as settings: what the screen, the view and the debug link show
static void cfg_settings(const nxdn_engine_cfg_t *c, radio_nxdn_settings_t *out)
{
	out->rate9600 = c->rate9600;
	out->rx_ran = c->rx_ran;
	out->tx_ran = c->tx_ran;
	out->rx_gid = c->rx_gid;
	out->unit_id = c->unit_id;
	out->unit_call = c->tx_call_type == NXDN_CALL_INDIVIDUAL;
	out->tx_dst = c->tx_dst;
	out->emergency = c->emergency;
}

bool radio_nxdn_in_force(radio_nxdn_settings_t *out)
{
	nxdn_engine_t *e = eng;

	if (e == NULL)
		return false;
	cfg_settings(&e->cfg, out);
	return true;
}

// What the screen shows of the parameters: the RANs, the rate and what PTT calls. Those in force while the engine runs
// (a stored channel's own), else the settings
static void settings_view(radio_nxdn_view_t *n)
{
	radio_nxdn_settings_t s = set;

	if (eng != NULL)
		cfg_settings(&eng->cfg, &s);
	n->rx_ran = s.rx_ran;
	n->tx_ran = s.tx_ran;
#if CONFIG_AIR_AES
	n->tx_aes_ready = eng != NULL && eng->cfg.aes_tx && eng->cfg.aes_key != NULL;
#endif
#if CONFIG_NXDN_SCRAMBLER
	n->tx_scramble_ready = eng != NULL && eng->cfg.scramble_tx && !eng->cfg.trunk && v_key(eng->cfg.scramble_kid, NULL) != 0;
#endif
	n->talk = s.tx_dst;
	n->unit_id = s.unit_id;
	n->fit = (uint16_t)radio_nxdn_fit(s.rate9600);
	n->trunk = eng != NULL ? (trunked ? trunk_mode : RADIO_NXDN_TRUNK_OFF) : set.trunk;
	n->tstate = !trunked || eng == NULL ? RADIO_NXDN_TS_OFF :
		trunk.req == NXDN_REQ_TALK ? RADIO_NXDN_TS_TALK :
		trunk.state == NXDN_TRUNK_VOICE ? RADIO_NXDN_TS_VOICE :
		trunk.reg != NXDN_REG_OFF && trunk.reg != NXDN_REG_READY ? RADIO_NXDN_TS_UNREG : RADIO_NXDN_TS_CONTROL;
	n->voice_hz = trunked && eng != NULL && trunk.state == NXDN_TRUNK_VOICE ? trunk.voice_hz : 0;
	if (s.unit_call)
		n->flags |= RADIO_NXDN_TALK_UNIT;
	if (s.rate9600)
		n->flags |= RADIO_NXDN_9600;
}

bool radio_nxdn_poll(radio_nxdn_view_t *v)
{
	nxdn_engine_view_t ev;
	radio_nxdn_view_t n;

	if (eng == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.tx = AIR_TX_IDLE;
	} else {
#if CONFIG_NXDN_SCRAMBLER
		if (scramble_keys[scramble_slot].serial != codeplug_kv_serial()) {
			scramble_refresh();
			eng->rx.scramble_recheck = true;
		}
#endif
		nxdn_engine_view(eng, &ev);
		count(&ev);
		if (trunked)
			trunk_service(ev.rx_active);
		memset(&n, 0, sizeof(n));
		n.flags = RADIO_NXDN_ON;
		if (ev.rx_active) {
			n.flags |= RADIO_NXDN_RX;
			if (ev.rx_played)
				n.flags |= RADIO_NXDN_PLAYED;
		}
		if (ev.rx.iv || (ev.rx.have_vcall && ev.rx.vcall.cipher != NXDN_CIPHER_NONE))
			n.flags |= RADIO_NXDN_ENC;
		n.enc_scramble = ev.rx.have_vcall && ev.rx.vcall.cipher == NXDN_CIPHER_SCRAMBLE;
		if (ev.rx.late)
			n.flags |= RADIO_NXDN_LATE;
		if (ev.rx.have_vcall && ev.rx.vcall.call_type == NXDN_CALL_INDIVIDUAL)
			n.flags |= RADIO_NXDN_UNIT;
		n.tx = ev.tx;
		n.ran = ev.rx.ran;
		n.src = ev.rx.have_vcall ? ev.rx.vcall.src : 0;
		n.dst = ev.rx.have_vcall ? ev.rx.vcall.dst : 0;
		n.emergency = ev.rx_active && ev.rx.have_vcall && (ev.rx.vcall.cc_opt & NXDN_CC_EMERGENCY) != 0;
		n.rejects = (uint16_t)eng->rx.rx.ran_rejects;
		n.rej_ran = eng->rx.rx.rej_ran;
		n.odd = (uint16_t)eng->rx.rx.odd_lich;
		n.odd_lich = eng->rx.rx.odd_val >= 0 ? (uint8_t)eng->rx.rx.odd_val : 0xFFu;
		n.rtch_mask = eng->rx.rx.rtch_mask;
		n.rel_src = eng->rx.rel_src;
		n.rel_seq = (uint8_t)eng->rx.rel_count;
	}
	settings_view(&n);
	bool changed = memcmp(&n, v, sizeof(n)) != 0;
	*v = n;
	return changed;
}

// A trunked channel transmits only with its follower's transmit side (nxdn-trunking.md 4)
static bool nxdn_no_tx(void)
{
	return eng != NULL && (eng->cfg.dpmr_rx || (eng->session.fit & AIR_FIT_TX) == 0 || (trunked && !trunk.cfg.tx));
}

bool radio_nxdn_trunked(void)
{
	return eng != NULL && trunked;
}

bool radio_nxdn_trunk_tx(void)
{
	return radio_nxdn_trunked() && trunk.cfg.tx;
}

uint8_t radio_nxdn_trunk_ptt(bool down)
{
	static const uint8_t WHY[] = { RADIO_NXDNT_WHY_NONE, RADIO_NXDNT_WHY_OFF, RADIO_NXDNT_WHY_NO_CC,
				       RADIO_NXDNT_WHY_NOT_REG };

	if (!radio_nxdn_trunked())
		return RADIO_NXDNT_WHY_OFF;
	if (down) {
		uint8_t why = WHY[nxdn_trunk_can_talk(&trunk)];
		if (why != RADIO_NXDNT_WHY_NONE)
			return why;
	}
	nxdn_trunk_ptt(&trunk, down, hal_millis());
	return RADIO_NXDNT_WHY_NONE;
}

uint8_t radio_nxdn_trunk_talk(uint32_t *hz)
{
	if (!radio_nxdn_trunked())
		return RADIO_NXDNT_FAIL;
	switch (trunk.req) {
	case NXDN_REQ_WAIT:
	case NXDN_REQ_QUEUED:
		return RADIO_NXDNT_WAIT;
	case NXDN_REQ_TALK:
		*hz = trunk.talk_hz;	// (the tune hook retuned the receiver at once)
		return RADIO_NXDNT_GO;
	default:
		return RADIO_NXDNT_FAIL;
	}
}

void radio_nxdn_trunk_talk_end(void)
{
	if (radio_nxdn_trunked())
		nxdn_trunk_talk_end(&trunk, hal_millis());
}

uint32_t radio_nxdn_trunk_burst_hz(void)
{
	return radio_nxdn_trunked() && burst_done != burst_want ? burst_hz : 0;
}

bool radio_nxdn_trunk_burst_start(void)
{
	if (!radio_nxdn_trunked())
		return false;
	burst_done = burst_want;
	return nxdn_engine_tx_burst(eng, burst_msg);
}

void radio_nxdn_trunk_burst_drop(void)
{
	burst_done = burst_want;
}

static bool nxdn_tx_prepare(void)
{
	if (eng == NULL)
		return false;
	air_session_tx_preamble(&eng->session, 0x5F, 200);
	if (!nxdn_engine_tx_prepare(eng))
		return false;
	ambeVoiceStop();
	return true;
}

static bool nxdn_tx_go(void)
{
	if (eng == NULL || !nxdn_engine_tx_go(eng))
		return false;
	voice_tx(true);
	if (board.audio != NULL && !ambeVoiceStreaming()) {
		voice_tx(false);
		nxdn_engine_tx_abort(eng);
		return false;
	}
	return true;
}

static void nxdn_tx_stop(void)
{
	if (eng != NULL) {
		voice_tx(false);	// the engine fills the frame on air with silence
		nxdn_engine_tx_stop(eng);
	}
}

static void nxdn_tx_abort(void)
{
	if (eng != NULL) {
		voice_tx(false);
		nxdn_engine_tx_abort(eng);
	}
}

static uint8_t nxdn_tx_state(void)
{
	return eng != NULL ? (uint8_t)nxdn_engine_tx_state(eng) : (uint8_t)AIR_TX_IDLE;
}

static void nxdn_tx_clear(void)
{
	if (eng != NULL) {
		voice_tx(false);
		nxdn_engine_tx_clear(eng);
	}
}

const radio_air_ops_t radio_nxdn_air = {
	radio_nxdn_running, nxdn_no_tx, nxdn_tx_prepare, nxdn_tx_go, nxdn_tx_stop, nxdn_tx_abort, nxdn_tx_state,
	nxdn_tx_clear, NULL,
};

bool radio_nxdn_trunk_diag(radio_nxdn_trunk_diag_t *d)
{
	if (!radio_nxdn_trunked())
		return false;
	*d = (radio_nxdn_trunk_diag_t){
		.cac_ok = eng->rx.rx.cac_ok, .cac_fail = eng->rx.rx.cac_fail, .cac_dropped = cac_dropped,
		.control_hz = trunk.cfg.cc_hz,
		.listen_hz = trunk.state == NXDN_TRUNK_VOICE ? trunk.voice_hz : trunk.cfg.cc_hz,
		.location = trunk.location, .site_known = trunk.site_known, .dfa = trunk.dfa,
		.base = trunk.base, .step = trunk.step, .assigns = trunk.assigns, .follows = trunk.follows,
		.refusals = trunk.refusals, .reason = trunk.refused, .assigned_chan = trunk.assigned_chan,
		.assigned_hz = trunk.assigned_hz, .tx_enabled = trunk.cfg.tx,
	};
	return true;
}

void radio_nxdn_stats(radio_nxdn_stats_t *out)
{
	*out = stats;
}

void radio_nxdn_reset_stats(void)
{
	memset(&stats, 0, sizeof(stats));
}

#endif	// CONFIG_NXDN
