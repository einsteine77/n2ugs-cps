// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 on a channel, the radio core's side (radio_m17.h)
#include "config.h"
#if CONFIG_M17	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "radio/radio.h"
#include "radio/radio_m17.h"
#include "radio/radio_bands.h"
#include "m17/m17_engine.h"
#include "m17/m17_codeplug.h"
#include "m17/m17_voice.h"
#include "codeplug/codeplug_modes.h"
#if CONFIG_M17_META_TEXT
#include "codeplug/codeplug_kv.h"
#endif
#if CONFIG_M17_PACKET
#include "hal_time.h"
#include "m17/m17_packet.h"
#include "aprs/aprs.h"
#endif

// M17's memory while it runs: the engine, then Codec 2's arena, then the codec's stack. Where the vocoder lends its
// code window (HAL_VOCODER_WINDOW: idle while no DMR voice runs, and M17 is no DMR voice) M17 keeps no RAM of its
// own; elsewhere (the host tests) a static block holds the engine and the arena, and the codec runs on the caller's
// stack
#define ENG_BYTES	((sizeof(m17_engine_t) + 7u) & ~(size_t)7u)
#define MEM_BYTES	(ENG_BYTES + M17_VOICE_ARENA)
#ifndef HAL_VOCODER_WINDOW
static uint64_t own_mem[MEM_BYTES / 8];
#endif
static bool window;			// the vocoder's window is lent to us
static m17_engine_t *eng;		// while running

// The memory for a session: false when there is none of the size (no lending vocoder, or a window too small)
static bool mem_get(uint8_t **mem, size_t *len)
{
#ifdef HAL_VOCODER_WINDOW
	*mem = NULL;
	if (board.vocoder != NULL && board.vocoder->lend_window != NULL) {
		*mem = board.vocoder->lend_window(len);
		window = true;
	}
	if (*mem == NULL || ((uintptr_t)*mem & 7u) != 0 || *len < MEM_BYTES + M17_VOICE_STACK)
		return false;
#else
	*mem = (uint8_t *)own_mem;
	*len = sizeof(own_mem);
#endif
	return true;
}

static void mem_put(void)
{
	if (window && board.vocoder->reclaim_window != NULL)
		board.vocoder->reclaim_window();
	window = false;
}
static radio_m17_settings_t set;
static bool monitor;

#if CONFIG_M17_META_TEXT
// N2UGS: the status text sent in the META of our voice (the codeplug's CODEPLUG_KEY_FORK_M17_TEXT, read at each begin
// and apply; the engine reads it only while transmitting, and apply waits for that to end)
static char meta_tx[M17_META_TEXT_MAX + 1];

static void meta_tx_load(void)
{
	int n = codeplug_kv_get(CODEPLUG_KEY_FORK_M17_TEXT, meta_tx, M17_META_TEXT_MAX);

	meta_tx[n > 0 ? n : 0] = '\0';
	for (char *p = meta_tx; *p; p++)
		if ((uint8_t)*p < 0x20u || (uint8_t)*p > 0x7Eu)
			*p = '?';
}

// The META texts heard, newest first, one per caller (a caller's newer text replaces theirs). Written by the
// provider's task, copied by any task under the sequence (odd while it is written)
static struct {
	char call[M17_CALLSIGN_LEN + 1];
	char text[M17_META_TEXT_MAX + 1];
} texts[RADIO_M17_TEXTS];
static uint8_t ntexts;
static volatile uint8_t text_seq;

static void on_text(const m17_call_t *c, const char *text, void *ctx)
{
	(void)ctx;
	text_seq++;
	__asm__ volatile("" ::: "memory");
	uint8_t i = 0;
	while (i < ntexts && strcmp(texts[i].call, c->src) != 0)
		i++;
	if (i == ntexts && ntexts < RADIO_M17_TEXTS)
		ntexts++;
	if (i >= ntexts)
		i = (uint8_t)(ntexts - 1u);	// a new caller: the oldest goes
	memmove(&texts[1], &texts[0], (size_t)i * sizeof texts[0]);
	strncpy(texts[0].call, c->src, M17_CALLSIGN_LEN);
	texts[0].call[M17_CALLSIGN_LEN] = '\0';
	strncpy(texts[0].text, text, M17_META_TEXT_MAX);
	texts[0].text[M17_META_TEXT_MAX] = '\0';
	__asm__ volatile("" ::: "memory");
	text_seq++;
}

bool radio_m17_text(uint8_t i, char call[M17_CALLSIGN_LEN + 1], char text[M17_META_TEXT_MAX + 1])
{
	uint8_t seq;
	bool ok;

	do {
		seq = text_seq;
		__asm__ volatile("" ::: "memory");
		ok = i < ntexts;
		if (ok) {
			memcpy(call, texts[i].call, M17_CALLSIGN_LEN + 1u);
			memcpy(text, texts[i].text, M17_META_TEXT_MAX + 1u);
		}
		__asm__ volatile("" ::: "memory");
	} while ((seq & 1u) || seq != text_seq);
	return ok;
}
#endif

#if CONFIG_M17_PACKET
// N2UGS: a packet heard whole (the provider's task): an SMS into Messages (the store APRS messages share, its text
// cut to RADIO_M17_SMS_MAX); another protocol as a line saying so
static void on_packet(const m17_call_t *c, const uint8_t *data, uint16_t n, void *ctx)
{
	char text[RADIO_M17_SMS_MAX + 1];

	(void)ctx;
	if (!m17_sms_decode(data, n, text, sizeof text))
		strcpy(text, "(M17 data packet)");
	aprs_msg_store(APRS_MSG_SRC_M17, c->src, c->dst, text, 0, hal_millis());
}

// A message the UI asked to send (radio_m17_sms_queue), until the radio task takes it (radio_m17_sms_take)
static char sms_to[M17_CALLSIGN_LEN + 1];
static char sms_text[RADIO_M17_SMS_MAX + 1];
static volatile bool sms_pending;

bool radio_m17_sms_queue(const char *to, const char *text)
{
	if (sms_pending || text == NULL || text[0] == '\0')
		return false;
	strncpy(sms_to, to != NULL && to[0] != '\0' ? to : M17_DEST_ALL, M17_CALLSIGN_LEN);
	sms_to[M17_CALLSIGN_LEN] = '\0';
	strncpy(sms_text, text, RADIO_M17_SMS_MAX);
	sms_text[RADIO_M17_SMS_MAX] = '\0';
	sms_pending = true;
	return true;
}

void radio_m17_sms_cancel(void)
{
	sms_pending = false;
}

bool radio_m17_sms_take(bool can_send, uint32_t now_ms)
{
	if (!sms_pending)
		return false;
	uint8_t data[RADIO_M17_SMS_MAX + 2];
	uint16_t n = m17_sms_encode(sms_text, RADIO_M17_SMS_MAX, data, sizeof data);
	bool ok = can_send && eng != NULL && n != 0 && m17_engine_tx_packet(eng, m17_dest_encode(sms_to), data, n);

	aprs_msg_store(APRS_MSG_SRC_M17, sms_to, "", sms_text,
		       ok ? APRS_MSG_F_SENT : (uint8_t)(APRS_MSG_F_SENT | APRS_MSG_F_FAILED), now_ms);
	sms_pending = false;
	return ok;
}
#endif

void radio_m17_init(const hal_audio_t *audio)
{
	memset(&set, 0, sizeof(set));
	strcpy(set.dest, M17_DEST_ALL);
	eng = NULL;
	m17VoiceInit(audio);
}

void radio_m17_settings(radio_m17_settings_t *out)
{
	*out = set;
}

void radio_m17_set_settings(const radio_m17_settings_t *s)
{
	set = *s;
	set.can &= M17_CAN_MAX;
	set.dest[M17_CALLSIGN_LEN] = '\0';
	if (set.dest[0] == '\0')
		strcpy(set.dest, M17_DEST_ALL);
}

uint32_t radio_m17_fit(void)
{
	return board.air != NULL ? m17_engine_fit(board.air) : 0;
}

bool radio_m17_fits(void)
{
	return (radio_m17_fit() & (AIR_FIT_RX | AIR_FIT_TX)) != 0;
}

bool radio_m17_take(channel_t *ch)
{
	if (ch->kind != CODEPLUG_KIND_M17 || !radio_m17_fits() || radio_listen_band(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_M17;
	ch->bw = RADIO_BW_12K5;
	return true;
}

void radio_m17_monitor(bool on)
{
	monitor = on;
}

// The engine's configuration for channel ch at number (0: the VFO): a live stored M17 channel's tag, else the settings
static void params(const channel_t *ch, uint16_t number, m17_engine_cfg_t *c)
{
	m17_conv_t cv = { .can = set.can };
	char src[M17_CALLSIGN_LEN + 1];

	strcpy(cv.dest, set.dest);
	if (number != 0)
		m17_conv_load(number, ch, &cv);
	m17_source_load(src);
	c->tx_can = cv.can;
	c->rx_can = monitor ? M17_CAN_ANY : cv.can;
	c->src = m17_addr_encode(src);
	c->dst = m17_dest_encode(cv.dest);
#if CONFIG_M17_META_TEXT
	meta_tx_load();
	c->meta_text = meta_tx;
#endif
}

bool radio_m17_begin(const channel_t *ch, uint16_t number)
{
	m17_engine_cfg_t cfg;
	uint8_t *mem;
	size_t len;

	radio_m17_end();
	params(ch, number, &cfg);
	if (board.air == NULL || m17_engine_fit(board.air) == 0)
		return false;
	if (!mem_get(&mem, &len)) {
		mem_put();
		return false;
	}
	eng = (m17_engine_t *)(void *)mem;
	void *top = NULL;
	m17_voice_runner_t run = NULL;
#ifdef HAL_VOCODER_WINDOW
	// The codec's stack: the rest of the window, from its top (8-byte aligned) down
	top = (void *)((uintptr_t)(mem + len) & ~(uintptr_t)7u);
	run = board.vocoder->call_on_stack;
#endif
	m17VoiceBegin(mem + ENG_BYTES, M17_VOICE_ARENA, run, top, board.air->now_us);
	m17_engine_hooks_t hooks = *m17VoiceHooks();
#if CONFIG_M17_PACKET
	hooks.rx_packet = on_packet;
#endif
#if CONFIG_M17_META_TEXT
	hooks.rx_text = on_text;
#endif
	if (!m17_engine_begin(eng, board.air, &cfg, &hooks, NULL)) {
		m17VoiceEnd();
		eng = NULL;
		mem_put();
		return false;
	}
	return true;
}

void radio_m17_end(void)
{
	if (eng == NULL)
		return;
	m17_engine_end(eng);	// the provider closed: no hook runs after this
	m17VoiceEnd();		// the stream stopped: the codec is done with the memory
	eng = NULL;
	mem_put();
}

bool radio_m17_running(void)
{
	return eng != NULL;
}

void radio_m17_retuned(void)
{
	if (eng != NULL)
		m17_engine_retuned(eng);
}

void radio_m17_apply(const channel_t *ch, uint16_t number)
{
	m17_engine_cfg_t cfg;

	if (eng == NULL || m17_engine_tx_state(eng) != AIR_TX_IDLE)
		return;
	params(ch, number, &cfg);
	m17_engine_set(eng, &cfg);
}

// N2UGS: a counter for the Diagnostics screen, saturated
static uint16_t sat16(uint32_t n)
{
	return (uint16_t)(n > 0xFFFFu ? 0xFFFFu : n);
}

// Microseconds as tenths of a millisecond, saturated
static uint16_t t10(uint32_t us)
{
	return (uint16_t)(us / 100u > 0xFFFFu ? 0xFFFFu : us / 100u);
}

bool radio_m17_poll(radio_m17_view_t *v)
{
	m17_engine_view_t ev;
	radio_m17_view_t n;

	if (eng == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.why = RADIO_M17_WHY_NONE;
		n.tx = AIR_TX_IDLE;
		strcpy(n.talk, set.dest);
		n.tx_can = set.can;
	} else {
		m17VoicePoll();
		m17_engine_view(eng, &ev);
		memset(&n, 0, sizeof(n));
		n.flags = RADIO_M17_ON;
		if (ev.rx_active)
			n.flags |= RADIO_M17_RX;
		if (ev.rx_active && ev.rx_played)
			n.flags |= RADIO_M17_PLAYED;
		if (ev.rx.late)
			n.flags |= RADIO_M17_LATE;
		n.tx = ev.tx;
		n.can = (uint8_t)M17_TYPE_CAN(ev.rx.type);
		n.tx_can = eng->cfg.tx_can;
		strcpy(n.src, ev.rx.src);
		strcpy(n.dst, ev.rx.dst);
		m17_addr_decode(eng->cfg.dst, n.talk);
		if (ev.rx_active && !ev.rx_played) {
			uint16_t t = ev.rx.type;
			n.why = !ev.rx.have_lsf ? RADIO_M17_WHY_NO_LSF :
				!(t & M17_TYPE_STREAM) || M17_TYPE_DT(t) != M17_DT_VOICE ? RADIO_M17_WHY_DATA :
				M17_TYPE_ENC(t) != 0 ? RADIO_M17_WHY_ENC : RADIO_M17_WHY_CAN;
		}
		n.diag.calls = sat16(ev.rx_calls);
		n.diag.frames = sat16(ev.rx_frames);
		n.diag.rejects = sat16(ev.rx_rejects);
		n.diag.lsf_ok = sat16(ev.lsf_ok);
		n.diag.lsf_late = sat16(ev.lsf_late);
		n.diag.lsf_bad = sat16(ev.lsf_bad);
	}
	n.fit = (uint16_t)radio_m17_fit();
#if CONFIG_M17_META_TEXT
	n.text_seq = (uint8_t)(text_seq >> 1);	// a text heard: Home shows it
#endif
	m17_voice_stats_t vs;
	m17VoiceGetStats(&vs);
	n.enc_t10 = t10(vs.enc_us_max);
	n.dec_t10 = t10(vs.dec_us_max);
	if (m17VoiceSlow())
		n.flags |= RADIO_M17_SLOW;
	if (eng == NULL) {
		n.diag = v->diag;	// the last channel's counts stay
	} else {
		n.diag.played = sat16(vs.rx_calls);
		n.diag.underruns = sat16(vs.rx_underruns);
		n.diag.overflows = sat16(vs.rx_overflows);
		n.diag.dec_t10 = t10(vs.dec_us);
	}
	bool changed = memcmp(&n, v, offsetof(radio_m17_view_t, diag)) != 0;
	*v = n;
	return changed;
}

// ── Transmit: the radio_air_ops_t table ──
static bool m17_no_tx(void)
{
	return eng != NULL && (eng->session.fit & AIR_FIT_TX) == 0;
}

static bool m17_tx_prepare(void)
{
	if (eng == NULL || !m17_engine_tx_prepare(eng))
		return false;
	m17VoicePause();	// the RX PCM stream ends while the modem still owns it, as YSF's VW path
	return true;
}

static bool m17_tx_go(void)
{
#if CONFIG_M17_PACKET
	if (eng != NULL && m17_engine_tx_is_packet(eng))
		return m17_engine_tx_go(eng);	// a packet: no microphone
#endif
	if (eng == NULL || !m17_engine_tx_go(eng))
		return false;
	// The provider is in the TX PHY: the microphone stream starts now, so its encoder belongs to this call
	m17VoiceTx(true);
	if (!m17VoiceStreaming()) {
		m17VoiceTx(false);
		m17_engine_tx_abort(eng);
		return false;
	}
	return true;
}

static void m17_tx_stop(void)
{
	if (eng != NULL) {
		m17VoiceTx(false);	// the engine sends the last frame (silence if none is ready) and the EoT
		m17_engine_tx_stop(eng);
	}
}

static void m17_tx_abort(void)
{
	if (eng != NULL) {
		m17VoiceTx(false);
		m17_engine_tx_abort(eng);
	}
}

// Cut a transmission that cannot keep up. Clearing TX stops PCM and allows the next PTT to retry.
static uint8_t m17_tx_fault(void)
{
	return m17VoiceTxSlow() ? (uint8_t)TXDENY_CPU : (uint8_t)TXDENY_NONE;
}

static uint8_t m17_tx_state(void)
{
	return eng != NULL ? (uint8_t)m17_engine_tx_state(eng) : (uint8_t)AIR_TX_IDLE;
}

static void m17_tx_clear(void)
{
	if (eng != NULL) {
		m17VoiceTx(false);
		m17_engine_tx_clear(eng);
		m17VoicePause();	// back in RX: the stream starts again with the next call heard (m17VoicePoll)
	}
}

const radio_air_ops_t radio_m17_air = {
	radio_m17_running, m17_no_tx, m17_tx_prepare, m17_tx_go, m17_tx_stop, m17_tx_abort, m17_tx_state, m17_tx_clear,
	m17_tx_fault,
};

#endif	// CONFIG_M17
