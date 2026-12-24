// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// YSF conventional on a channel, the radio core's side (radio_ysf.h)
#include "config.h"
#if CONFIG_YSF	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "radio/radio_ysf.h"
#include "radio/radio_bands.h"
#include "ysf/ysf_engine.h"
#include "ysf/ysf_codeplug.h"
#include "codeplug/codeplug_modes.h"
#include "dmr/ambe/ambeVoice.h"
#include "dmr/call/dmr_call.h"
#if CONFIG_P25 && CONFIG_IMBE
#include "p25/p25Voice.h"
#endif
#if CONFIG_P25 && !defined(HAL_VOCODER_LEND_BYTES)
#include "radio/radio_p25.h"
#endif

#if CONFIG_P25 && !defined(HAL_VOCODER_LEND_BYTES)
// P25's memory is idle while YSF runs (one air mode at a time): no copy of our own
#define YSF_MEM_SHARED	1
#else
#define YSF_MEM_SHARED	0
#if CONFIG_NXDN
// N2UGS: NXDN's engine memory is idle while YSF runs (one air mode at a time): no copy of our own
#include "radio/radio_nxdn.h"
#define YSF_MEM_NXDN	RADIO_NXDN_LENDS
#if YSF_MEM_NXDN
#include "nxdn/nxdn_engine.h"
_Static_assert(sizeof(ysf_engine_t) <= sizeof(nxdn_engine_t), "YSF does not fit NXDN's engine memory");
#endif
#else
#define YSF_MEM_NXDN	0
#endif
#if !YSF_MEM_NXDN
static ysf_engine_t own_mem;
#endif
#endif

static const radio_ysf_settings_t defaults = {
	.dt = YSF_DT_VD_MODE2, .narrow = true, .rx_dgid = 0, .tx_dgid = 0,
	.dest = YSF_CP_DEST_ALL, .src = "", .down = "", .up = "",
};
static radio_ysf_settings_t set;
static radio_ysf_settings_t quick;
static uint8_t quick_mask;
static ysf_engine_t *eng;		// while running
static bool tx_ambe_ready;		// radio task publishes it to the provider task
static radio_ysf_stats_t stats;

// WIRES-X: the request staged or on air, the reply being gathered, and what the UI shows. Where the board defines
// YSF_WX_SECTION it lives in spare SRAM, outside the start-up BSS clear, so it is cleared here at init
#ifdef YSF_WX_SECTION
__attribute__((section(YSF_WX_SECTION)))
#endif
static struct {
	radio_ysf_wx_view_t view;
	ysf_wx_rx_t rx;
	ysf_wx_reply_t reply;
	uint32_t room, started_ms, seen;	// seen: the engine's data_seen as the request was staged
	uint8_t unit[YSF_WX_UNIT], sequence, command, expected;
	uint8_t other;		// RADIO_WX_* the node answered with, not what was asked for: shown when the wait is over
	// The receive side fills reply while ready is false; the radio task copies it to view before releasing it
	bool ready, staged, transmitting;
} wx;

#define YSF_PATH_NONE	0u
#define YSF_PATH_AMBE	1u
#define YSF_PATH_VW	2u

// RX may arrive in a different voice mode from the configured TX mode. The
// provider requests a path; only the radio task switches the shared vocoder
// memory and audio stream.
static volatile uint8_t rx_request, rx_path, voice_path, voice_failed;
static volatile uint32_t rx_seq;
static uint32_t rx_handled;
static bool rx_audio;
static uint32_t rx_calls_base, tx_calls_base, filler_base, rejects_base, frames_base, voice_base;
static air_session_stats_t air_base;

void radio_ysf_init(void)
{
	set = defaults;
	quick_mask = 0;
	eng = NULL;
	memset(&wx, 0, sizeof(wx));
}

void radio_ysf_settings(radio_ysf_settings_t *out)
{
	*out = set;
}

void radio_ysf_set_settings(const radio_ysf_settings_t *s)
{
	set = *s;
	if (set.dt > YSF_DT_VOICE_FR)
		set.dt = defaults.dt;
	if (set.rx_dgid > RADIO_YSF_DGID_MAX)
		set.rx_dgid = 0;
	if (set.tx_dgid > RADIO_YSF_DGID_MAX)
		set.tx_dgid = 0;
	if (set.dest[0] == '\0')
		strcpy(set.dest, YSF_CP_DEST_ALL);
}

void radio_ysf_set_quick(const radio_ysf_settings_t *s, uint8_t mask, bool vfo)
{
	radio_ysf_settings_t *to = vfo ? &set : &quick;
	if (mask & RADIO_YSF_QUICK_DGID) {
		to->rx_dgid = s->rx_dgid <= RADIO_YSF_DGID_MAX ? s->rx_dgid : 0;
		to->tx_dgid = s->tx_dgid <= RADIO_YSF_DGID_MAX ? s->tx_dgid : 0;
	}
	if (mask & RADIO_YSF_QUICK_DEST) {
		strncpy(to->dest, s->dest, YSF_CALLSIGN_LEN);
		to->dest[YSF_CALLSIGN_LEN] = 0;
		if (to->dest[0] == '\0')
			strcpy(to->dest, YSF_CP_DEST_ALL);
	}
	if ((mask & RADIO_YSF_QUICK_DT) && vfo) {
		set.dt = s->dt;
		set.narrow = s->dt != YSF_DT_VOICE_FR;
	}
	quick_mask = vfo ? 0 : (uint8_t)(quick_mask | (mask & ~RADIO_YSF_QUICK_DT));
}

uint8_t radio_ysf_quick_settings(radio_ysf_settings_t *out)
{
	*out = quick;
	return quick_mask;
}

void radio_ysf_clear_quick(void)
{
	quick_mask = 0;
}

uint32_t radio_ysf_fit(bool narrow)
{
	return board.air != NULL ? ysf_engine_fit(board.air, narrow) : 0;
}

bool radio_ysf_fits(void)
{
	return ((radio_ysf_fit(false) | radio_ysf_fit(true)) & (AIR_FIT_RX | AIR_FIT_TX)) != 0;
}

bool radio_ysf_take(channel_t *ch)
{
	if (ch->kind != CODEPLUG_KIND_YSF || !radio_ysf_fits() || radio_listen_band(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_YSF;
	ch->bw = RADIO_BW_12K5;
	return true;
}

bool radio_ysf_receives(const channel_t *ch, uint16_t number)
{
	uint32_t wide = radio_ysf_fit(false) & AIR_FIT_RX, narrow = radio_ysf_fit(true) & AIR_FIT_RX;
	ysf_conv_cfg_t cc;

	if (wide == narrow)
		return wide != 0;	// the deviation doesn't matter: no channel record to read
	uint8_t variant = (ch->vfo_digital & VFO_DIG_YSF_MASK) >> 2;
	bool use_narrow = number != 0 && ysf_conv_load(number, ch, &cc) ? cc.conv.narrow :
		number == 0 && variant != 0 ? variant == VFO_VARIANT_SECOND : set.narrow;
	return use_narrow ? narrow != 0 : wide != 0;
}

// The engine's configuration for channel ch at number (0: the VFO): the one place YSF parameters come from. A live
// stored YSF channel's tag and record give them (docs/spec/ysf-codeplug.md 2), else the settings
static bool monitor;		// digital monitor: radio_ysf_monitor

void radio_ysf_monitor(bool on)
{
	monitor = on;
}

static void params_channel(const channel_t *ch, uint16_t number, ysf_engine_cfg_t *c);

static void params(const channel_t *ch, uint16_t number, ysf_engine_cfg_t *c)
{
	params_channel(ch, number, c);
	if (monitor)
		c->rx_dgid = 0;		// every DG-ID; what is sent stays
}

static void callsigns_to_cfg(const radio_ysf_settings_t *s, const ysf_identity_t *id, ysf_engine_cfg_t *c)
{
	// The radio-wide record supplies the defaults, including on the VFO.
	ysf_callsign_pack(s && s->src[0] ? s->src : id->src, (uint8_t *)c->src);
	ysf_callsign_pack(s && s->down[0] ? s->down : id->down, (uint8_t *)c->down);
	ysf_callsign_pack(s && s->up[0] ? s->up : id->up, (uint8_t *)c->up);
	memset(c->rem1, ' ', YSF_CALLSIGN_LEN);
	memset(c->rem2, ' ', YSF_CALLSIGN_LEN);
	memset(c->rem3, ' ', YSF_CALLSIGN_LEN);
	memset(c->rem4, ' ', YSF_CALLSIGN_LEN);
}

static void params_quick(ysf_engine_cfg_t *c)
{
	if (quick_mask & RADIO_YSF_QUICK_DGID) {
		c->rx_dgid = quick.rx_dgid;
		c->tx_dgid = quick.tx_dgid;
	}
	if (quick_mask & RADIO_YSF_QUICK_DEST)
		ysf_callsign_pack(quick.dest, (uint8_t *)c->dest);
}

static void params_channel(const channel_t *ch, uint16_t number, ysf_engine_cfg_t *c)
{
	ysf_conv_cfg_t cc;

	memset(c, 0, sizeof(*c));
	c->silence = dmr_ambe_silence;
	c->cm = YSF_CM_GROUP;
	c->mr = YSF_MR_DIRECT;
	if (number != 0 && ysf_conv_load(number, ch, &cc)) {
		c->dt = cc.conv.dt;
		c->narrow = cc.conv.narrow;
		c->rx_dgid = cc.conv.rx_dgid;
		c->tx_dgid = cc.conv.tx_dgid;
		ysf_callsign_pack(cc.conv.dest, (uint8_t *)c->dest);
		callsigns_to_cfg(NULL, &cc.id, c);
		params_quick(c);
		return;
	}
	c->dt = set.dt;
	uint8_t variant = (ch->vfo_digital & VFO_DIG_YSF_MASK) >> 2;
	c->narrow = number == 0 && variant != 0 ? variant == VFO_VARIANT_SECOND : set.narrow;
	c->rx_dgid = set.rx_dgid;
	c->tx_dgid = set.tx_dgid;
	ysf_callsign_pack(set.dest, (uint8_t *)c->dest);
	ysf_identity_load(&cc.id);
	callsigns_to_cfg(&set, &cc.id, c);
	params_quick(c);
}

// ── Voice: the DMR side's voice path (ambeVoice.h), its sink on receive and its source on transmit. The hooks run in
// the provider's task, which is the only one feeding that path while YSF runs (the DMR stack is stopped); the
// audio stream is started and stopped by the radio task (begin, end). Data units have no sink yet: they are dropped
// on receive and sent zeroed ──
static uint8_t path_for_dt(uint8_t dt)
{
	if (dt == YSF_DT_VD_MODE1 || dt == YSF_DT_VD_MODE2)
		return YSF_PATH_AMBE;
#if CONFIG_P25 && CONFIG_IMBE
	if (dt == YSF_DT_VOICE_FR)
		return YSF_PATH_VW;
#endif
	return YSF_PATH_NONE;
}

static void request_path(uint8_t path)
{
	__atomic_store_n(&rx_request, path, __ATOMIC_RELEASE);
	uint32_t seq = __atomic_load_n(&rx_seq, __ATOMIC_RELAXED) + 1;
	__atomic_store_n(&rx_seq, seq, __ATOMIC_RELEASE); // one writer: the provider task
}

static void v_start(const ysf_call_t *call, void *ctx)
{
	(void)ctx;
	__atomic_store_n(&rx_audio, false, __ATOMIC_RELEASE);
	__atomic_store_n(&voice_failed, YSF_PATH_NONE, __ATOMIC_RELEASE);
	request_path(path_for_dt(call->fich.dt));
}

static void v_voice(const uint8_t vch[9], void *ctx)
{
	const dmr_voice_sink_t *s = ambeVoiceSink();

	(void)ctx;
	if (__atomic_load_n(&rx_request, __ATOMIC_ACQUIRE) != YSF_PATH_AMBE ||
	    __atomic_load_n(&rx_path, __ATOMIC_ACQUIRE) != YSF_PATH_AMBE)
		return;
	s->frame(vch, s->ctx);
	__atomic_store_n(&rx_audio, true, __ATOMIC_RELEASE);
}

static void v_end(void *ctx)
{
	(void)ctx;
	__atomic_store_n(&rx_audio, false, __ATOMIC_RELEASE);
	request_path(YSF_PATH_NONE);
}

static bool v_tx(uint8_t vch[9], void *ctx)
{
	const dmr_voice_source_t *s = ambeVoiceSource();

	(void)ctx;
	return __atomic_load_n(&tx_ambe_ready, __ATOMIC_ACQUIRE) && s->next(vch, s->ctx);
}

// The encoder runs from the header on, so the first voice frames are ready when the engine asks
static void voice_tx(bool on)
{
#if CONFIG_P25 && CONFIG_IMBE
	if (eng->cfg.dt == YSF_DT_VOICE_FR) {
		p25VoiceTx(on);
		return;
	}
#endif
	const dmr_voice_source_t *s = ambeVoiceSource();

	if (on)
		s->begin(s->ctx);
	else
		s->end(s->ctx);
}

#if CONFIG_P25 && CONFIG_IMBE
// VW and AMBE+2 are exclusive where the board lends the vocoder's memory: the IMBE voice path borrows the AMBE vocoder's state memory.
static p25_voice_mem_t *vw_mem_get(void)
{
	size_t len = 0;
#ifdef HAL_VOCODER_LEND_BYTES
	_Static_assert(sizeof(p25_voice_mem_t) <= HAL_VOCODER_LEND_BYTES, "VW voice exceeds vocoder memory");
	void *m = board.vocoder != NULL && board.vocoder->lend != NULL ? board.vocoder->lend(&len) : NULL;
#else
	size_t offset = (sizeof(ysf_engine_t) + 7u) & ~(size_t)7u;
	void *m = radio_p25_idle_mem(&len);

	if (m == NULL || len < offset)
		return NULL;
	m = (uint8_t *)m + offset;
	len -= offset;
#endif
	return m != NULL && len >= sizeof(p25_voice_mem_t) && ((uintptr_t)m & 7u) == 0 ? m : NULL;
}

static void vw_voice(const uint8_t imbe[FEC_IMBE88_BYTES], uint8_t errs, void *ctx)
{
	if (__atomic_load_n(&rx_request, __ATOMIC_ACQUIRE) != YSF_PATH_VW ||
	    __atomic_load_n(&rx_path, __ATOMIC_ACQUIRE) != YSF_PATH_VW)
		return;
	p25VoiceHooks()->rx_voice(imbe, errs, ctx);
	__atomic_store_n(&rx_audio, true, __ATOMIC_RELEASE);
}

static bool vw_next(uint8_t imbe[FEC_IMBE88_BYTES], void *ctx)
{
	return p25VoiceHooks()->tx_voice(imbe, ctx);
}
#endif

// A Data FR frame (provider task): part of a WIRES-X reply while one is expected, whatever its DG-ID (a node answers with
// its own): the checksum and the kind of reply decide
static void wx_frame(const ysf_rx_frame_t *f, void *ctx)
{
	(void)ctx;
	uint8_t expected = __atomic_load_n(&wx.expected, __ATOMIC_ACQUIRE);

	if (!f || !expected) {
		wx.rx.next = 0;
		return;
	}
	if (__atomic_load_n(&wx.ready, __ATOMIC_ACQUIRE))
		return;
	if (ysf_wx_rx_frame(&wx.rx, f, &wx.reply) &&
	    wx.reply.command == (expected == YSF_WX_DX ? YSF_WX_DX : YSF_WX_LINK))
		__atomic_store_n(&wx.ready, true, __ATOMIC_RELEASE);
}

#define WX_WAIT_MS	8000u	// from the request's start: hardware nodes were heard to take up to 4.5 s

static void wx_reset(void)
{
	__atomic_store_n(&wx.expected, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&wx.ready, false, __ATOMIC_RELEASE);
	wx.staged = wx.transmitting = false;
	wx.rx.next = 0;
	memset(&wx.view, 0, sizeof(wx.view));
}

bool radio_ysf_wx_stage(uint8_t command, uint32_t room, uint32_t now_ms)
{
	if (wx.view.state == RADIO_WX_WAITING || !eng ||
	    (eng->session.fit & (AIR_FIT_RX | AIR_FIT_TX)) != (AIR_FIT_RX | AIR_FIT_TX) ||
	    eng->cfg.src[0] == ' ' || eng->cfg.src[0] == 0 ||
	    !ysf_wx_request(command, room, wx.sequence, wx.unit))
		return false;
	wx.sequence++;
	wx.command = command;
	wx.room = room;
	wx.started_ms = now_ms;
	wx.seen = eng->rx.data_seen;
	wx.other = RADIO_WX_IDLE;
	wx.view.state = RADIO_WX_WAITING;
	wx.staged = true;
	__atomic_store_n(&wx.ready, false, __ATOMIC_RELEASE);
	return true;
}

bool radio_ysf_wx_transmitting(void) { return wx.transmitting; }

void radio_ysf_wx_snapshot(radio_ysf_wx_view_t *out)
{
	*out = wx.view;
}

void radio_ysf_wx_refused(void)
{
	wx.staged = false;
	wx.view.state = RADIO_WX_REFUSED;
	__atomic_store_n(&wx.expected, 0, __ATOMIC_RELEASE);
}

// Every tick while YSF runs: a reply that answers the request ends the wait; none in WX_WAIT_MS is a timeout. A search
// takes any answer; a link takes the room asked for; an unlink takes "not linked"
void radio_ysf_wx_tick(uint32_t now_ms)
{
	if (wx.view.state != RADIO_WX_WAITING || wx.transmitting)
		return;
	if (__atomic_load_n(&wx.ready, __ATOMIC_ACQUIRE)) {
		static const uint8_t states[] = {
			[YSF_WX_OFFLINE] = RADIO_WX_OFFLINE, [YSF_WX_BUSY] = RADIO_WX_BUSY,
			[YSF_WX_UNLINKED] = RADIO_WX_UNLINKED, [YSF_WX_LINKED] = RADIO_WX_LINKED,
		};
		uint8_t command = __atomic_load_n(&wx.expected, __ATOMIC_ACQUIRE);
		uint8_t status = wx.reply.status;
		memcpy(wx.view.node, wx.reply.node, sizeof(wx.view.node));
		memcpy(wx.view.name, wx.reply.name, sizeof(wx.view.name));
		wx.view.node_id = wx.reply.node_id;
		wx.view.room = wx.reply.room;
		wx.other = states[status];
		if (status != YSF_WX_LINKED ||
		    (command != YSF_WX_UNLINK && (command != YSF_WX_LINK || wx.room == wx.reply.room))) {
			wx.view.state = states[status];
			__atomic_store_n(&wx.expected, 0, __ATOMIC_RELEASE);
		}
		__atomic_store_n(&wx.ready, false, __ATOMIC_RELEASE);
	}
	if (wx.view.state == RADIO_WX_WAITING && now_ms - wx.started_ms >= WX_WAIT_MS) {
		wx.view.state = wx.other != RADIO_WX_IDLE ? wx.other :
			eng != NULL && eng->rx.data_seen != wx.seen ? RADIO_WX_GARBLED : RADIO_WX_TIMEOUT;
		__atomic_store_n(&wx.expected, 0, __ATOMIC_RELEASE);
	}
}

static const ysf_engine_hooks_t voice_hooks = {
	.rx_start = v_start, .rx_voice = v_voice, .rx_end = v_end, .tx_voice = v_tx, .rx_fr = wx_frame,
#if CONFIG_P25 && CONFIG_IMBE
	.rx_vw = vw_voice, .tx_vw = vw_next,
#endif
};

static void voice_end(bool vw)
{
#if CONFIG_P25 && CONFIG_IMBE
	if (vw) {
		p25VoiceEnd();
		return;
	}
#else
	(void)vw;
#endif
	ambeVoiceStop();
}

static uint8_t configured_path(void)
{
#if CONFIG_P25 && CONFIG_IMBE
	if (eng->cfg.dt == YSF_DT_VOICE_FR)
		return YSF_PATH_VW;
#endif
	return YSF_PATH_AMBE;
}

static bool voice_start(uint8_t path)
{
#if CONFIG_P25 && CONFIG_IMBE
	if (path == YSF_PATH_VW) {
		p25_voice_mem_t *mem = vw_mem_get();

		if (mem == NULL)
			return false;
		p25VoiceBegin(mem, YSF_BLOCKS);
		return true;
	}
#endif
	if (path == YSF_PATH_AMBE) {
		ambeVoiceStart();
		return true;
	}
	return false;
}

// Serialize all vocoder and stream ownership changes in the radio task. The
// configured TX path is restored whenever no receive voice call owns it.
static void voice_poll(void)
{
	uint32_t seq = __atomic_load_n(&rx_seq, __ATOMIC_ACQUIRE);
	uint8_t request = __atomic_load_n(&rx_request, __ATOMIC_ACQUIRE);
	uint8_t active = __atomic_load_n(&rx_path, __ATOMIC_ACQUIRE);
	uint8_t owner = __atomic_load_n(&voice_path, __ATOMIC_ACQUIRE);
	uint8_t desired = request == YSF_PATH_NONE ? configured_path() : request;

	if (active != YSF_PATH_NONE && (seq != rx_handled || active != request)) {
		if (active == YSF_PATH_AMBE) {
			const dmr_voice_sink_t *s = ambeVoiceSink();
			s->end(s->ctx);
		}
#if CONFIG_P25 && CONFIG_IMBE
		else if (active == YSF_PATH_VW) {
			p25VoiceHooks()->rx_end(NULL);
		}
#endif
		__atomic_store_n(&rx_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
	}
	rx_handled = seq;
	if (owner != desired && __atomic_load_n(&voice_failed, __ATOMIC_ACQUIRE) != desired) {
		if (owner != YSF_PATH_NONE)
			voice_end(owner == YSF_PATH_VW);
		__atomic_store_n(&voice_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
		if (voice_start(desired)) {
			__atomic_store_n(&voice_path, desired, __ATOMIC_RELEASE);
			__atomic_store_n(&voice_failed, YSF_PATH_NONE, __ATOMIC_RELEASE);
		} else {
			__atomic_store_n(&voice_failed, desired, __ATOMIC_RELEASE);
		}
	}
	if (request != YSF_PATH_NONE && __atomic_load_n(&rx_path, __ATOMIC_ACQUIRE) == YSF_PATH_NONE &&
	    __atomic_load_n(&voice_path, __ATOMIC_ACQUIRE) == request) {
		if (request == YSF_PATH_AMBE) {
			const dmr_voice_sink_t *s = ambeVoiceSink();
			s->begin(NULL, s->ctx);
		}
#if CONFIG_P25 && CONFIG_IMBE
		else if (request == YSF_PATH_VW) {
			p25VoiceHooks()->rx_start(NULL, NULL);
		}
#endif
		__atomic_store_n(&rx_path, request, __ATOMIC_RELEASE);
	}
#if CONFIG_P25 && CONFIG_IMBE
	if (__atomic_load_n(&voice_path, __ATOMIC_ACQUIRE) == YSF_PATH_VW)
		p25VoicePoll();
#endif
}

static ysf_engine_t *mem_get(void)
{
#if YSF_MEM_SHARED
	size_t len = 0;
	void *m = radio_p25_idle_mem(&len);

	if (m == NULL || len < sizeof(ysf_engine_t) || ((uintptr_t)m & 7u) != 0)
		return NULL;
	return m;
#elif YSF_MEM_NXDN
	size_t len = 0;
	void *m = radio_nxdn_idle_mem(&len);

	if (m == NULL || len < sizeof(ysf_engine_t) || ((uintptr_t)m & 7u) != 0)
		return NULL;
	return m;
#else
	return &own_mem;
#endif
}

bool radio_ysf_begin(const channel_t *ch, uint16_t number)
{
	ysf_engine_cfg_t cfg;

	radio_ysf_end();
	stats.begins++;
	params(ch, number, &cfg);
	eng = mem_get();
	if (eng == NULL || board.air == NULL || ysf_engine_fit(board.air, cfg.narrow) == 0) {
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
	bool vw = cfg.dt == YSF_DT_VOICE_FR;
	uint8_t path = YSF_PATH_AMBE;

	if (vw) {
#if CONFIG_P25 && CONFIG_IMBE
		path = YSF_PATH_VW;
		cfg.silence_vw = imbe_silence;
#else
		eng = NULL;
		stats.begin_fails++;
		return false;
#endif
	}
	__atomic_store_n(&rx_request, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&rx_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&rx_seq, 0, __ATOMIC_RELEASE);
	rx_handled = 0;
	__atomic_store_n(&voice_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&voice_failed, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&rx_audio, false, __ATOMIC_RELEASE);
	if (!voice_start(path)) {
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
	__atomic_store_n(&voice_path, path, __ATOMIC_RELEASE);
	if (!ysf_engine_begin(eng, board.air, &cfg, &voice_hooks, NULL)) {
		voice_end(vw);
		__atomic_store_n(&voice_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
	rx_calls_base = tx_calls_base = filler_base = rejects_base = frames_base = voice_base = 0;
	memset(&air_base, 0, sizeof(air_base));
	wx_reset();
	return true;
}

void radio_ysf_end(void)
{
	if (eng == NULL)
		return;
	ysf_engine_end(eng);	// the provider closed: no hook runs after this
	__atomic_store_n(&tx_ambe_ready, false, __ATOMIC_RELEASE);
	uint8_t active = __atomic_load_n(&rx_path, __ATOMIC_ACQUIRE);
	if (active == YSF_PATH_AMBE) {
		const dmr_voice_sink_t *s = ambeVoiceSink();
		s->end(s->ctx);
	}
#if CONFIG_P25 && CONFIG_IMBE
	else if (active == YSF_PATH_VW) {
		p25VoiceHooks()->rx_end(NULL);
	}
#endif
	__atomic_store_n(&rx_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&rx_request, YSF_PATH_NONE, __ATOMIC_RELEASE);
	__atomic_store_n(&rx_audio, false, __ATOMIC_RELEASE);
	uint8_t owner = __atomic_load_n(&voice_path, __ATOMIC_ACQUIRE);
	if (owner != YSF_PATH_NONE)
		voice_end(owner == YSF_PATH_VW);
	__atomic_store_n(&voice_path, YSF_PATH_NONE, __ATOMIC_RELEASE);
	wx_reset();
	eng = NULL;
}

bool radio_ysf_running(void)
{
	return eng != NULL;
}

void radio_ysf_retuned(void)
{
	if (eng != NULL)
		ysf_engine_retuned(eng);
}

void radio_ysf_apply(const channel_t *ch, uint16_t number)
{
	ysf_engine_cfg_t cfg;

	if (eng == NULL || ysf_engine_tx_state(eng) != AIR_TX_IDLE)
		return;
	params(ch, number, &cfg);
	if (cfg.dt != eng->cfg.dt || cfg.narrow != eng->cfg.narrow) {
		radio_ysf_begin(ch, number);	// the mode is the session's: a new data type or deviation is a new session
		return;
	}
	cfg.silence_vw = eng->cfg.silence_vw;	// the voice path's memory stays lent
	ysf_engine_set(eng, &cfg);
}

// The engine's counters into ours; they restart with each engine, so ours add what moved since the last look
static void count(const ysf_engine_view_t *ev)
{
	const air_session_stats_t *a = &eng->session.stats;

	stats.rx_calls += ev->rx_calls - rx_calls_base;
	stats.tx_calls += ev->tx_calls - tx_calls_base;
	stats.tx_filler += ev->tx_filler - filler_base;
	stats.rx_rejects += ev->rx_rejects - rejects_base;
	stats.frames += ev->rx_frames - frames_base;
	stats.voice += ev->rx_voice_frames - voice_base;
	rx_calls_base = ev->rx_calls;
	tx_calls_base = ev->tx_calls;
	filler_base = ev->tx_filler;
	rejects_base = ev->rx_rejects;
	frames_base = ev->rx_frames;
	voice_base = ev->rx_voice_frames;
	stats.rx_chunks += a->rx_chunks - air_base.rx_chunks;
	stats.tx_underruns += a->tx_underruns - air_base.tx_underruns;
	stats.tx_syms += a->tx_syms - air_base.tx_syms;
	air_base = *a;
}

// The engine's configuration as settings: what the screen, the view and the debug link show
static void cfg_settings(const ysf_engine_cfg_t *c, radio_ysf_settings_t *out)
{
	out->dt = c->dt;
	out->narrow = c->narrow;
	out->rx_dgid = c->rx_dgid;
	out->tx_dgid = c->tx_dgid;
	ysf_callsign_unpack((const uint8_t *)c->dest, out->dest);
	ysf_callsign_unpack((const uint8_t *)c->src, out->src);
	ysf_callsign_unpack((const uint8_t *)c->down, out->down);
	ysf_callsign_unpack((const uint8_t *)c->up, out->up);
	if (out->dest[0] == '\0')
		strcpy(out->dest, YSF_CP_DEST_ALL);
}

bool radio_ysf_in_force(radio_ysf_settings_t *out)
{
	ysf_engine_t *e = eng;

	if (e == NULL)
		return false;
	cfg_settings(&e->cfg, out);
	return true;
}

// What the screen shows of the parameters: the DG-IDs, the data type and the deviation, what PTT calls. Those in
// force while the engine runs (a stored channel's own), else the settings
static void settings_view(radio_ysf_view_t *n)
{
	radio_ysf_settings_t s = set;

	if (eng != NULL)
		cfg_settings(&eng->cfg, &s);
	n->rx_dgid = s.rx_dgid;
	n->tx_dgid = s.tx_dgid;
	n->tx_dt = s.dt;
	n->fit = (uint16_t)radio_ysf_fit(s.narrow);
	strcpy(n->talk, s.dest);
	if (s.narrow)
		n->flags |= RADIO_YSF_NARROW;
}

bool radio_ysf_poll(radio_ysf_view_t *v)
{
	ysf_engine_view_t ev;
	radio_ysf_view_t n;

	if (eng == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.tx = AIR_TX_IDLE;
	} else {
		voice_poll();
		ysf_engine_view(eng, &ev);
		count(&ev);
		memset(&n, 0, sizeof(n));
		n.flags = RADIO_YSF_ON;
		if (ev.rx_active) {
			n.flags |= RADIO_YSF_RX;
			if (__atomic_load_n(&rx_audio, __ATOMIC_ACQUIRE))
				n.flags |= RADIO_YSF_PLAYED;
		}
		if (ev.rx.late)
			n.flags |= RADIO_YSF_LATE;
		n.tx = ev.tx;
		n.dgid = ev.rx.fich.sc;
		n.dt = ev.rx.fich.dt;
		strcpy(n.dest, ev.rx.dest);
		strcpy(n.src, ev.rx.src);
	}
	n.wx_state = wx.view.state;
	settings_view(&n);
	bool changed = memcmp(&n, v, sizeof(n)) != 0;
	*v = n;
	return changed;
}

static bool ysf_no_tx(void)
{
	return eng != NULL && (eng->session.fit & AIR_FIT_TX) == 0;
}

static bool ambe_mode(void)
{
	return eng->cfg.dt == YSF_DT_VD_MODE1 || eng->cfg.dt == YSF_DT_VD_MODE2;
}

static bool ysf_tx_prepare(void)
{
	if (eng == NULL)
		return false;
	if (__atomic_load_n(&voice_path, __ATOMIC_ACQUIRE) != configured_path() &&
	    __atomic_load_n(&rx_request, __ATOMIC_ACQUIRE) == YSF_PATH_NONE)
		voice_poll();
	// a WIRES-X request staged: this keying sends it, not voice
	if (wx.staged) {
		air_session_tx_preamble(&eng->session, 0x77, 200);
		wx.transmitting = ysf_engine_tx_prepare_data(eng, wx.unit);
		if (wx.transmitting && ambe_mode())
			ambeVoiceStop();
#if CONFIG_P25 && CONFIG_IMBE
		else if (wx.transmitting && eng->cfg.dt == YSF_DT_VOICE_FR)
			p25VoicePause();
#endif
		return wx.transmitting;
	}
	if (__atomic_load_n(&voice_path, __ATOMIC_ACQUIRE) != configured_path())
		return false;
	air_session_tx_preamble(&eng->session, 0x77, 200);
	if (!ysf_engine_tx_prepare(eng))
		return false;
	if (ambe_mode()) {
		// Close the RX audio stream while the modem still owns the RX PCM path.
		ambeVoiceStop();
	}
#if CONFIG_P25 && CONFIG_IMBE
	else if (eng->cfg.dt == YSF_DT_VOICE_FR) {
		p25VoicePause();
	}
#endif
	return true;
}

static bool ysf_tx_go(void)
{
	if (eng == NULL || !ysf_engine_tx_go(eng))
		return false;
	if (wx.transmitting) {	// the request is on air: from its end, the reply is listened for
		wx.staged = false;
		__atomic_store_n(&wx.expected, wx.command, __ATOMIC_RELEASE);
		return true;
	}
	if (ambe_mode()) {
		// The provider has switched from RX to the TX PHY. Start microphone
		// PCM now so its buffer, interrupt and encoder belong to this call.
		voice_tx(true);
		if (!ambeVoiceStreaming()) {
			voice_tx(false);
			stats.tx_pcm_fails++;
			ysf_engine_tx_abort(eng);
			return false;
		}
		__atomic_store_n(&tx_ambe_ready, true, __ATOMIC_RELEASE);
	}
#if CONFIG_P25 && CONFIG_IMBE
	else if (eng->cfg.dt == YSF_DT_VOICE_FR) {
		voice_tx(true);
		if (!p25VoiceStreaming()) {
			voice_tx(false);
			stats.tx_pcm_fails++;
			ysf_engine_tx_abort(eng);
			return false;
		}
	}
#endif
	return true;
}

static void ysf_tx_stop(void)
{
	if (eng != NULL && !wx.transmitting) {	// a request burst ends by itself
		voice_tx(false);	// the engine fills the frame on air with silence
		ysf_engine_tx_stop(eng);
	}
}

static void ysf_tx_abort(void)
{
	if (wx.staged || wx.transmitting)
		radio_ysf_wx_refused();
	if (eng != NULL) {
		__atomic_store_n(&tx_ambe_ready, false, __ATOMIC_RELEASE);
		voice_tx(false);
		ysf_engine_tx_abort(eng);
	}
}

static uint8_t ysf_tx_state(void)
{
	return eng != NULL ? (uint8_t)ysf_engine_tx_state(eng) : (uint8_t)AIR_TX_IDLE;
}

static void ysf_tx_clear(void)
{
	if (eng != NULL) {
		__atomic_store_n(&tx_ambe_ready, false, __ATOMIC_RELEASE);
		voice_tx(false);
		ysf_engine_tx_clear(eng);
		wx.transmitting = false;
		if (ambe_mode()) {
			// The radio is back in RX. Re-arm PCM for the next incoming call.
			ambeVoiceStop();
			ambeVoiceStart();
		}
	}
}

const radio_air_ops_t radio_ysf_air = {
	radio_ysf_running, ysf_no_tx, ysf_tx_prepare, ysf_tx_go, ysf_tx_stop, ysf_tx_abort, ysf_tx_state,
	ysf_tx_clear, NULL,
};

void radio_ysf_stats(radio_ysf_stats_t *out)
{
	*out = stats;
}

void radio_ysf_reset_stats(void)
{
	memset(&stats, 0, sizeof(stats));
}

#endif	// CONFIG_YSF
