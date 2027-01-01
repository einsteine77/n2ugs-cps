// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The radio core's state machine: channel / zone / VFO selection, software squelch, PTT checks and the TX timer,
// and the everyday features around them (docs/spec/radio-features.md): scan, busy channel lockout, roger beep and
// 1750 Hz burst, VOX, beeps, the battery monitor and receiver battery saving.
// No RTOS here: radio_task.c serializes the calls, and the host tests drive it directly.
#include <string.h>
#include "board.h"
#include "radio/voice_audio.h"
#include "radio/radio_sm.h"
#include "radio/digital_rx_trim.h"
#include "radio/tones.h"
#include "settings/settings.h"
#include "config.h"
#include "hal_dtmf.h"
#include "dtmf/dtmf_cfg.h"
#include "codeplug/codeplug_modes.h"	// channel kinds (docs/spec/channel-modes.md): parked channels, in every build
#include "codeplug/codeplug_tag.h"	// CODEPLUG_SYSTEM_NONE
#include "codeplug/id_ranges.h"	// N2UGS: ID ranges
#include "storage/storage.h"	// storage_map, storage_lock (the ID ranges area)
#if CONFIG_ZONE_WRITE
#include "codeplug/zone_edit.h"
#define ZONE_WRITE_BUSY()	zone_edit_busy()
#define ZONES_MOVED(sm)		(zone_edit_shifts() != (sm)->zone_shifts)
#else
#define ZONE_WRITE_BUSY()	false
#define ZONES_MOVED(sm)		false
#endif
#if CONFIG_DMR
#include "dmr/call/dmr_call.h"
#include "dmr/ambe/ambeVoice.h"
#include "codeplug/dmr_iddb.h"
#endif
#if CONFIG_DMR_PRIVACY
#include "dmr/dmrPrivacy.h"
#endif
#include "radio/beep.h"	// beep_t (beep_play only with CONFIG_BEEP)
#include "radio/sigtone.h"
#include "radio/vibe.h"	// vibe_t (vibe_play only with CONFIG_VIBRATE)
#include "radio/tx_limit.h"	// the test TX limit (radio-features.md 3.1)
#if CONFIG_MONITOR_SCAN
#include "hal_time.h"
#if CONFIG_DMR
#include "codeplug/codeplug_records.h"
#include "dmr/trunk/t3_pdu.h"
#endif
#endif
#if CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF
#include "air/air_session.h"	// air_tx_state_t
#endif
#if CONFIG_NXDN
#include "nxdn/nxdn_codeplug.h"
#endif
#if CONFIG_P25
#include "radio/radio_p25.h"	// P25 conventional (docs/spec/p25.md 7)
#if CONFIG_IMBE
#include "p25/p25Voice.h"
#endif
#endif
#if CONFIG_M17
#include "m17/m17_voice.h"	// M17 voice (docs/spec/m17.md 6): the beep mixer
#if CONFIG_M17_PACKET
#include "aprs/aprs.h"	// N2UGS: M17 text messages share APRS's Messages store
#endif
#endif
#if CONFIG_NET_USRP || CONFIG_APRS_RX
#include "usbaudio/audio_mux.h"	// the PCM stream shared with a host audio session and APRS
#endif
#if CONFIG_DMR_DATA_CORE
#include "dmr/dmrDataService.h"
#include "dmr/dmr_data_api.h"	// dmr_sms_format_t
#include "position/nmea.h"	// DMR APRS positions heard (data_position)
#endif
#include "radio/radio_keys.h"	// the codeplug settings area's keys: tones, data service
RADIO_TONE_ROWS_DEF;	// N2UGS: the one copy of the tone rows (radio_keys.h)
#if CONFIG_DMR_EMERGENCY
#include "dmr/dmr_emergency.h"
#endif
#if CONFIG_SFR
#include "radio/radio_sfr.h"		// standalone SFR roles (docs/spec/sfr.md 4)
#endif
#include "dmr/sfr.h"			// the SFR bytes the VFO keeps in every build (vfo_sfr_set)
#if CONFIG_HOTSPOT
#include "radio/radio_hotspot.h"	// the CW ID handover
#endif
#if CONFIG_SFR_CWID
static void cw_cancel(radio_sm_t *sm);
#endif
#if CONFIG_DMR_IP_GATEWAY
#include "hostlink/hostlink_net_air.h"	// the IP gateway's air side (the data service's packet hook)
#include "hostlink/hostlink_net.h"	// control station passthrough
#include "dmr/ipGateway.h"		// the off-net route's gateway ID
#endif
#if CONFIG_DMR_AIR_QUEUE
#include "dmr/dmrAirQueue.h"	// what the gateway and zone sharing send, in order (docs/spec/dmr-data.md 12)
#endif
#if CONFIG_ZONE_SHARE
#include "dmr/zone_share_api.h"
#endif
#if CONFIG_AM_RX
#include "radio/radio_am.h"	// air band AM receive (docs/spec/airband-and-broadcast.md 3)
#endif
#if CONFIG_BCAST_FM
#include "radio/radio_bcast.h"	// broadcast FM receive (docs/spec/airband-and-broadcast.md 4)
#endif
#include "radio/radio_bands.h"	// the listen bands, never DMR
#if CONFIG_APRS_AFSK
#include "aprs/afsk.h"			// AFSK_BAUD, the tones
#endif
#if CONFIG_MDC1200
#include "mdc/mdc1200.h"		// the MDC-1200 ID burst (docs/spec/radio-features.md 3.8)
#if CONFIG_FIRE_TONES
#include "storage/storage.h"
#include "mdc/firetone.h"		// fire tones (N2UGS): Quick Call II paging on watched FM channels
#endif
#endif
#if CONFIG_POSITION
#include "position/position.h"		// our position for DMR GPS Info and LRRP (docs/spec/position.md)
#endif

static void ptt_release(radio_sm_t *sm, bool roger, uint32_t now_ms);

#if CONFIG_DMR
// W2WFP mode-aware contacts (docs/spec/w2wfp.md 20): a contact may be marked DMR, NXDN or P25 (key 0x8025, two bits
// each), so one ID can name different stations in different modes. The contacts with this ID, collected first (the
// settings area is read outside the contact walk's lock), then the one of the call's mode, else one marked any
#define W2_CONTACT_ANY	0u
#define W2_CONTACT_DMR	1u
#define W2_CONTACT_NXDN	2u
#define W2_CONTACT_P25	3u
#define W2_CONTACT_SAME	4u	// contacts of one ID looked at, at most
typedef struct {
	uint32_t id;
	bool group;
	uint8_t n;
	uint16_t idx[W2_CONTACT_SAME];
} w2_same_t;

static bool w2_same_id(uint16_t index, const contact_t *c, void *ctx)
{
	w2_same_t *f = ctx;
	if (c != NULL && c->id == f->id && (c->type == CONTACT_PRIVATE) != f->group) {
		f->idx[f->n++] = index;
	}
	return f->n < W2_CONTACT_SAME;
}

static uint8_t w2_contact_mode(uint16_t index)
{
	uint8_t b = 0;
	if (codeplug_kv_get_at(CODEPLUG_KEY_W2_CONTACT_MODE, (uint16_t)((index - 1u) / 4u), &b, 1) <= 0) {
		return W2_CONTACT_ANY;
	}
	return (uint8_t)((b >> (2u * ((index - 1u) % 4u))) & 3u);
}

// W2WFP (w2wfp.md 28): the trunked system a contact belongs to (the system's number, 1-255), 0 none
static uint8_t w2_contact_sys(uint16_t index)
{
	uint8_t b = 0;
	return codeplug_kv_get_at(CODEPLUG_KEY_W2_CONTACT_SYS, (uint16_t)(index - 1u), &b, 1) > 0 ? b : 0u;
}

// The trunked system the channel in use follows, as contacts name it (its number), 0 on any other channel
static uint8_t w2_call_sys;
static uint8_t w2_sys_of(const channel_t *ch)
{
	return codeplug_kind_trunked(ch->kind) && ch->system < 0xFFu ? (uint8_t)(ch->system + 1u) : 0u;
}

// A contact for the call: of the call's mode, else of any mode (w2wfp.md 20). A contact of a trunked system names only
// that system's calls; on the system's own channels its contacts come first (w2wfp.md 28)
static bool w2_contact_find(uint32_t id, bool group, uint8_t mode, contact_t *out)
{
	if (id == 0 || id > 0xFFFFFFu) {
		return false;
	}
	uint8_t probe;
	if (codeplug_kv_get_at(CODEPLUG_KEY_W2_CONTACT_MODE, 0, &probe, 1) < 0 &&
	    codeplug_kv_get_at(CODEPLUG_KEY_W2_CONTACT_SYS, 0, &probe, 1) < 0) {
		return codeplug_contact_find(id, group, out);	// no contact has a mode or a system: as before
	}
	w2_same_t f = { .id = id, .group = group };
	codeplug_contacts_each(w2_same_id, &f);
	uint16_t best = 0;
	uint8_t best_score = 0;
	for (uint8_t i = 0; i < f.n; i++) {
		uint8_t m = w2_contact_mode(f.idx[i]), s = w2_contact_sys(f.idx[i]);
		if (s != 0 && s != w2_call_sys) {
			continue;	// another system's, or a trunked system's on a conventional channel
		}
		if (m != mode && m != W2_CONTACT_ANY) {
			continue;
		}
		uint8_t score = (uint8_t)((s != 0 ? 4u : 0u) + (m == mode ? 2u : 1u));
		if (score > best_score) {
			best_score = score;
			best = f.idx[i];
		}
	}
	return best != 0 && codeplug_contact(best, out);
}
#endif

#if CONFIG_DMR || CONFIG_AIR
// N2UGS (codeplug/id_ranges.h): the area at EEPROM image + IDRANGE_AREA, its CRC checked once per codeplug
static bool idrange_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
	uint32_t base = *(const uint32_t *)ctx;
	if (off + len > IDRANGE_AREA_BYTES) {
		return false;
	}
	storage_lock();
	bool ok = board.flash->read(base + off, buf, len);
	storage_unlock();
	return ok;
}

// A private ID's name from the ID ranges (the narrowest range holding it), "" and false when none does
static bool id_range_name(uint32_t id, char out[CODEPLUG_NAME_LEN + 1])
{
	static uint32_t checked_serial;
	static bool checked;
	static uint16_t count;
	out[0] = '\0';
	const hal_flash_map_t *map = storage_map();
	uint32_t base = map != NULL ? map->openfw_eeprom + IDRANGE_AREA : 0;
	if (map == NULL || board.flash == NULL || base + IDRANGE_AREA_BYTES > board.flash->size) {
		return false;
	}
	uint32_t serial = codeplug_serial();
	if (!checked || serial != checked_serial) {
		count = idrange_check(idrange_read, &base);
		checked_serial = serial;
		checked = true;
	}
	char name[IDRANGE_NAME + 1];
	if (count == 0 || !idrange_name(idrange_read, &base, count, id, name)) {
		return false;
	}
	memcpy(out, name, CODEPLUG_NAME_LEN);
	out[CODEPLUG_NAME_LEN] = '\0';
	return true;
}
#endif

// The radio's own DMR ID when the codeplug's general settings hold none (build value; 0 = refuse DMR transmit)
#ifndef RADIO_DMR_ID_DEFAULT
#define RADIO_DMR_ID_DEFAULT	0
#endif

// Simplex frequencies tried, in order, for the VFO when there is nothing better to start from
// The VFO is analog (CONFIG_VFO_FM), digital (CONFIG_VFO_DMR) or both, with the mode a setting of the VFO itself
#define VFO_AVAILABLE	(CONFIG_VFO_FM || CONFIG_VFO_DMR)
// The mode a VFO starts in
#define VFO_MODE_DEFAULT	(CONFIG_VFO_FM ? RADIO_MODE_FM : RADIO_MODE_DMR)

// P25 on this board: built, and the air interface can receive it
static inline bool p25_ok(void)
{
#if CONFIG_P25
	return radio_p25_fits();
#else
	return false;
#endif
}

// NXDN on this board: built, and the air interface receives or transmits it at either rate
static inline bool nxdn_ok(void)
{
#if CONFIG_NXDN
	return radio_nxdn_fits();
#else
	return false;
#endif
}

// YSF on this board: built, and the air interface receives or transmits it at either deviation
static inline bool ysf_ok(void)
{
#if CONFIG_YSF
	return radio_ysf_fits();
#else
	return false;
#endif
}

// D-STAR on this board: built, and the air interface receives or transmits it
static inline bool dstar_ok(void)
{
#if CONFIG_DSTAR
	return radio_dstar_fits();
#else
	return false;
#endif
}

static inline bool m17_ok(void)
{
#if CONFIG_M17
	return radio_m17_fits();
#else
	return false;
#endif
}

// An air-framed mode this build runs (P25, NXDN, YSF): the radio core runs it with the board in its digital mode
static inline bool air_mode(uint8_t mode)
{
	return (CONFIG_P25 && mode == RADIO_MODE_P25) || (CONFIG_NXDN && mode == RADIO_MODE_NXDN) ||
	       (CONFIG_YSF && mode == RADIO_MODE_YSF) || (CONFIG_M17 && mode == RADIO_MODE_M17) ||
	       (CONFIG_DSTAR && mode == RADIO_MODE_DSTAR);
}
// What a scan stop hears of an air mode's call (air_heard)
enum { AIR_HEARD_NONE, AIR_HEARD_PENDING, AIR_HEARD_PLAYED, AIR_HEARD_OTHER };
#include "radio/radio_tetra.h"
#if CONFIG_AIR_RAW || CONFIG_TETRA
#define BENCH_HELD(sm)		((sm)->air_bench)	// the debug link's air interface bench has the modem
#else
#define BENCH_HELD(sm)		false
#endif

static const uint32_t vfo_start_hz[] = { 146520000, 145500000, 446000000, 433500000 };

// Used ahead of their definitions by the emergency and trunking code
static void ptt_down(radio_sm_t *sm, uint32_t now_ms);
#if CONFIG_FM_TX_TONES
static void channel_burst(radio_sm_t *sm, uint32_t now_ms);
#endif
static void ptt_release(radio_sm_t *sm, bool roger, uint32_t now_ms);

#if CONFIG_DMR_TRUNK
// The engine and the system it runs, in plain RAM (radio_sm_t sits in the CPU-only RAM, which is full on some radios)
static t3_ms_t t3m;
static radio_t3_setup_t t3s;	// the system, copied from the staged one at RADIO_T3_START
radio_t3_view_t radio_t3v;	// the whole trunking view (view.t3 is its brief: radio_sm_t3_brief); in RAM, not the
				// CPU-only RAM radio_sm_t may be in
#endif

// The VFO's step in use: auto follows the width (the air band's channels are 25 kHz apart). In the broadcast band
// it is always the broadcast step setting's, whatever the VFO step: a fixed 12.5 kHz step for the other bands
// shouldn't make the stations 8 or 16 knob clicks apart
static void step_update(radio_sm_t *sm)
{
	uint32_t hz = sm->vfo_step_set;
	if (hz == 0)
		hz = sm->view.ch.mode == RADIO_MODE_DSTAR ? 6250u :
		     sm->view.ch.bw == RADIO_BW_25K || sm->view.am ? 25000u : RADIO_VFO_STEP_HZ;
#if CONFIG_BCAST_FM
	if (sm->view.bcast)
		hz = radio_bcast_step_hz(sm->set.bcast_step);
#endif
	sm->view.vfo_step_hz = hz;
	sm->view.vfo_step_auto = sm->vfo_step_set == 0;
}

static void follow_volume(radio_sm_t *sm);
static void changed(radio_sm_t *sm)
{
	step_update(sm);	// every change that can move the width comes here
	sm->serial++;
}

void radio_settings_default(radio_settings_t *s)
{
	memset(s, 0, sizeof(*s));
	s->tot_s = RADIO_TOT_DEFAULT_S;
	s->tot_warn_s = 10;
	s->bcl = RADIO_BCL_OFF;
	s->scan_resume = SCAN_RESUME_CARRIER;
	s->scan_hold_s = RADIO_SCAN_HOLD_S;
	s->scan_delay_ms = RADIO_SCAN_DELAY_MS;
	s->scan_dwell_ms = RADIO_SCAN_DWELL_MS;
	s->zone_scan_dwell_ms = RADIO_ZONE_SCAN_DWELL_MS;
	s->dual_delay_ms = RADIO_DUAL_DELAY_MS;
	s->beep_level = 50;
	s->key_beep = true;
	s->talk_permit = true;
	s->vox = RADIO_VOX_OFF;
	s->vox_level = 5;
	s->vox_tail_ms = 1500;
	s->rx_save = 0;		// off until the board's receiver sleep is verified on the bench
	s->rx_save_idle_s = 10;
	s->battery_off_s = 0;
	s->backlight_dim_s = 30;
	s->backlight_off_s = 120;
	s->reply_s = RADIO_REPLY_CODEPLUG;
	s->roam_rssi_dbm = -105;	// ROAM_RSSI_DEFAULT
	s->roam_hyst_db = 6;		// ROAM_HYST_DEFAULT
	s->roam_probe = 0;		// passive: no automatic transmission (P7)
	s->roam_check_s = 0;
	s->roam_beacon_s = 60;		// ROAM_BEACON_DEFAULT_S: the common setting of networked repeaters
	s->roam_beacon_len_s = 4;	// ROAM_BEACON_LEN_DEFAULT
	s->roam_survey = 1;		// listening only (P7 allows it): the survey of the synchronized beacon window
	s->rpt_beacon = false;		// transmits: off until the user turns it on (P7)
	s->sfr_rx = 0;			// DMR_SFR_RX_REPEATER
	s->sfr_cwid = 0;		// transmits: off until the user turns it on
}

static void activity(radio_sm_t *sm, uint32_t now_ms)
{
	sm->activity_ms = now_ms;
#if CONFIG_BEEP
	beep_warm(now_ms);	// a sound may follow: the amplifier up now (a board with a speaker hang)
#endif
}

#if CONFIG_DMR || (CONFIG_FM && CONFIG_BEEP)
// The talk permit before keying (CAP_BEEP_NOT_ON_AIR): the hold's minimum covers the beep's start (beep_busy is true
// from beep_play on); the hold lasts while the beep plays or its audio is still in the board's buffers, so none of it
// is left to reach the modulator
#define PERMIT_HOLD_MIN_MS	40u
#define PERMIT_HOLD_MAX_MS	600u

static bool permit_busy(void)
{
#if CONFIG_BEEP
	const hal_audio_t *a = board.audio;
	return beep_busy() || (a != NULL && a->spk_pending != NULL && a->spk_pending());
#else
	return false;
#endif
}

static uint8_t permit_sound(const radio_sm_t *sm, uint8_t mode_default)
{
	switch (sm->set.permit_style) {
	case RADIO_PERMIT_CHIRP: return BEEP_TX_PERMIT;
	case RADIO_PERMIT_TRIPLE: return BEEP_TX_PERMIT_DV;
	default: return mode_default;
	}
}
#endif

// Whether a voice stream (DMR or P25) owns the PCM audio: beeps are mixed into it
static inline bool voice_streaming(void)
{
	bool on = false;
#if CONFIG_DMR
	on = ambeVoiceStreaming();
#endif
#if CONFIG_P25 && CONFIG_IMBE
	on = on || p25VoiceStreaming();
#endif
#if CONFIG_TETRA
	on = on || radio_tetra_streaming();
#endif
	return on;
}

#if CONFIG_BEEP
// The level a beep plays at, and whether it is mixed into the voice stream (running) or has its own stream
static uint8_t beep_level_now(const radio_sm_t *sm)
{
	uint8_t level = sm->set.beep_level;
	if (board.radio != NULL && board.radio->volume != NULL && !board.radio->volume_pcm) {
		level = radio_beep_level(level, sm->volume_sent);
	}
	return level;
}

static bool beep_shared_now(void)
{
	return voice_streaming();
}
#endif

// A beep at the settings' level: mixed into the voice stream when one runs, else on its own stream

static void beep(radio_sm_t *sm, uint8_t b)
{
#if CONFIG_BEEP
	if (radio_tone_off(sm->set.tones_off, b)) {
		return;		// Settings > Sound turned it off (the codeplug's settings area)
	}
	beep_play((beep_t)b, beep_level_now(sm), beep_shared_now());
#else
	(void)sm;
	(void)b;
#endif
}

// --- Signaling tones (sigtone.h, docs/spec/radio-features.md 4.3) ---


// Where the event's tone goes on this channel's mode (sig_out_t)
static uint8_t sig_out(const radio_sm_t *sm, sig_event_t ev)
{
#if CONFIG_SIG_TONES
	// W2WFP: P25 and NXDN take the digital (DMR) column too, not FM's (docs/spec/w2wfp.md 2)
	return sm->view.ch.mode == RADIO_MODE_FM ? sm->signaling[ev].fm : sm->signaling[ev].dmr;
#else
	(void)sm;
	(void)ev;
	return SIG_OUT_DEFAULT;	// built without the chains: the radio's own sounds
#endif
}

// Whether the event's tone sounds on the speaker instead of the radio's own: the setting says so, on a channel that
// allows beeps
static bool sig_local_on(const radio_sm_t *sm, sig_event_t ev)
{
	return CONFIG_BEEP && !sm->view.ch.no_beep && sig_out_local(sig_out(sm, ev));
}

// The event's tone on the speaker
static void sig_local(radio_sm_t *sm, sig_event_t ev)
{
#if CONFIG_BEEP && CONFIG_SIG_TONES
	beep_seg_t seg[SIG_STEPS];
	uint8_t n = sig_chain(sm->signaling[ev].hz, sm->signaling[ev].ms10, ev, seg);
	beep_play_custom(seg, n, beep_level_now(sm), beep_shared_now());
#else
	(void)sm;
	(void)ev;
#endif
}


#if CONFIG_DMR_DATA_CORE
static void data_kv_load(void);
#endif

// The keys of the codeplug's settings area the radio core holds (radio_keys.h), read at start, on a reload (a codeplug
// written) and whenever codeplug_kv_serial() moves on (a key written by the menu or the debug link). No copy of the
// area in RAM: a read is a few bytes of flash, and only on those events
static uint8_t kv_seen;		// codeplug_kv_serial() at the last load

// The Settings > Sound tones' keys over s->tones_off, the radio's own copy (docs/spec/codeplug-settings.md 5.2): true
// if one changed it
_Static_assert(RADIO_TONES_MASK <= (SETTINGS_TONES_OFF_MASK >> SETTINGS_TONES_OFF_SHIFT), "the tones fit sound_flags");
static bool tones_apply(radio_settings_t *s)
{
	radio_tones_t t;
	radio_tones_unpack(s->tones_off, &t);
	if (!codeplug_keys_apply(radio_tone_rows, RADIO_TONE_ROWS_N, &t)) {
		return false;
	}
	s->tones_off = radio_tones_pack(&t);
	return true;
}

#if CONFIG_SIG_TONES
// The CPS owns these records. Reloading an absent or invalid record restores the radio defaults.
static void sig_apply(radio_sm_t *sm)
{
	codeplug_kv_cursor_t c;
	uint16_t key;
	uint8_t value[SIG_REC_LEN];
	int len;

	memset(sm->signaling, 0, sizeof(sm->signaling));
	codeplug_kv_begin(&c, CODEPLUG_KEY_SIG_BEGIN, CODEPLUG_KEY_SIG_IDLE);
	while ((len = codeplug_kv_next(&c, &key, value, sizeof(value))) >= 0) {
		sig_event_t event = (sig_event_t)(key - CODEPLUG_KEY_SIG_BEGIN);
		sig_rec_t record;
		if (sig_rec_decode(value, len, event, &record)) {
			sm->signaling[event] = record;
		}
	}
}
#endif

static void radio_to_settings(const radio_settings_t *s, uint32_t now_ms);

static void kv_load(radio_sm_t *sm, uint32_t now_ms)
{
	kv_seen = codeplug_kv_serial();
#if CONFIG_SIG_TONES
	sig_apply(sm);
#endif
	{	// W2WFP: the PTT hold delay (a value out of its row's range reads as absent)
		radio_w2_t w = { 0 };
		w.scan_resume_s = 0xFFu;	// absent: the default
		w.talk_confirm = 0xFFu;
		codeplug_keys_apply(radio_w2_rows, RADIO_W2_ROWS_N, &w);
		sm->ptt_delay_ms = w.ptt_delay_ms;
		// The NXDN FM path test is retired (w2wfp.md 14): a radio that still holds its key from the test transmits
		// NXDN through the modem as before, whatever the key says, so no codeplug write is needed to undo it
		(void)w.nxdn_fm;
		sm->w2_fm_mode = 0;
		sm->w2_fm_amp = w.nxdn_fm_amp;
		sm->mdc_id = w.mdc_id;	// N2UGS: the radio's MDC-1200 unit ID (0 absent)
		// W2WFP scan resume after transmit (w2wfp.md 19): absent is 5 s, as a Kenwood's
		sm->w2_resume_ms = (uint16_t)((w.scan_resume_s == 0xFFu ? 5u : w.scan_resume_s) * 1000u);
		// W2WFP NXDN talk confirmation (w2wfp.md 24, 31): on unless set off; never a tone. Simple mode: the LED only
		sm->w2_conf_mode = w.talk_confirm == 0u ? 0u : 1u;
		// (Home's layout is the UI's key, ui_svc_storage.c's row: read here as it is stored, one byte)
		uint8_t home = 0;
		sm->w2_conf_led_only = codeplug_kv_get(CODEPLUG_KEY_W2_HOME, &home, 1) == 1 && home == 1u;
	}
	if (tones_apply(&sm->set)) {
		changed(sm);	// published with the settings (radio_get_settings): the menu shows it
		radio_to_settings(&sm->set, now_ms);	// the radio's own copy follows the key
	}
#if CONFIG_DMR_DATA_CORE
	data_kv_load();
#endif
}

// The TX time-out in effect (FM and DMR): the channel's own from the codeplug, or the radio's (settings, 180 s by
// default) when the channel's is 0 (builtin channels and the VFO too)
static void apply_tot(radio_sm_t *sm)
{
	uint16_t t = sm->view.ch.tot_s;
	sm->view.tot_s = t != 0 ? t : sm->set.tot_s;
}

static uint8_t master_power = SETTINGS_UNSET8;	// the settings' power for "default" channels
// The radio task's copy of the settings for the few places that read more than one field (data_init, cw_begin,
// reload). Static: off the radio task's stack; one copy, since none of them calls another (RAM is tight on some radios)
static settings_t st_copy;

static uint8_t default_power(void)
{
	if (board.power_count == 0) {
		return 0;
	}
	if (master_power < board.power_count) {
		return master_power;
	}
	return board.power_default < board.power_count ? board.power_default : board.power_count - 1;
}

static uint8_t channel_power(const channel_t *ch)
{
	if (ch->power == CODEPLUG_POWER_DEFAULT || ch->power >= board.power_count) {
		return default_power();
	}
	return ch->power;
}

uint8_t radio_sm_squelch_open_below(uint8_t level)
{
	if (level == 0) {
		return 255;
	}
	if (level > RADIO_SQUELCH_MAX) {
		level = RADIO_SQUELCH_MAX;
	}
	return (uint8_t)(RADIO_SQL_OPEN_L1 - (level - 1) * RADIO_SQL_DB_PER_STEP);
}

// The channel's stored FM squelch, or the radio default where it has none. The codeplug's 1-21 scale is qdmr's
// 1-10 doubled; this radio's control stops at 9. CODEPLUG_SQUELCH_OPEN is deliberately level 0, not the default.
static uint8_t channel_squelch(const radio_sm_t *sm, const channel_t *ch)
{
	if (sm->view.vfo || ch->mode != RADIO_MODE_FM || ch->squelch == CODEPLUG_SQUELCH_DEFAULT) {
		return sm->base_squelch;
	}
	if (ch->squelch == CODEPLUG_SQUELCH_OPEN) {
		return 0;
	}
	uint8_t level = (uint8_t)((ch->squelch + 1u) / 2u);
	return level > RADIO_SQUELCH_MAX ? RADIO_SQUELCH_MAX : level;
}

bool radio_view_wakes(const radio_view_t *v)
{
	if (v->hotspot) {
		return false;		// the host's traffic
	}
	switch (v->state) {
	case RS_TX:
		return !v->tx_auto;
	case RS_TX_DENIED:
		return true;		// PTT held: the screen says why
	case RS_RX:
		if (v->bcast) {
			return false;	// a broadcast program plays on: not something new to look at
		}
#if CONFIG_DMR
		if (v->ch.mode == RADIO_MODE_DMR) {
			return v->dmr.state == RDMR_RX;	// a call that plays; not data or a call we don't play
		}
#endif
#if CONFIG_P25
		if (v->ch.mode == RADIO_MODE_P25) {
			return (v->p25.flags & RADIO_P25_PLAYED) != 0;
		}
#endif
#if CONFIG_NXDN
		if (v->ch.mode == RADIO_MODE_NXDN) {
			return (v->nxdn.flags & RADIO_NXDN_PLAYED) != 0;
		}
#endif
		return true;		// FM: the squelch opened, something plays
	default:
		return false;
	}
}

static bool same_tone(const subtone_t *a, const subtone_t *b)
{
	return a->type == b->type && (a->type == TONE_NONE || a->value == b->value);
}

// Recompute the temporary flags. Bandwidth and tones count against the channel's own values; in the VFO they are
// the VFO's settings, never temporary
static void set_temporary(radio_sm_t *sm)
{
	uint16_t t = 0;
	if (sm->temp_power) {
		t |= RADIO_TEMP_POWER;
	}
	if (sm->temp_squelch) {
		t |= RADIO_TEMP_SQUELCH;
	}
	if (!sm->view.vfo) {
		if (sm->view.ch.bw != sm->base_bw) {
			t |= RADIO_TEMP_BW;
		}
		if (!same_tone(&sm->view.ch.tx_tone, &sm->base_tx_tone)) {
			t |= RADIO_TEMP_TX_TONE;
		}
		if (!same_tone(&sm->view.ch.rx_tone, &sm->base_rx_tone)) {
			t |= RADIO_TEMP_RX_TONE;
		}
		if (sm->view.ch.mode != sm->base_mode) {
			t |= RADIO_TEMP_MODE;
		}
		if (sm->temp_air) {
			t |= RADIO_TEMP_AIR;
		}
		if (sm->view.ch.mode == RADIO_MODE_DMR) {
			if (sm->view.ch.color_code != sm->base_cc) {
				t |= RADIO_TEMP_CC;
			}
			if (sm->temp_ts != 0) {
				t |= RADIO_TEMP_TS;
			}
		}
	}
	sm->view.temp = t;
	sm->view.temporary = t != 0;
}

// Back to the channel's own settings. Returns whether the receiver needs retuning (bandwidth, RX tone, mode, color
// code or timeslot changed: tune() also reconfigures the DMR call stack)
static bool clear_temporary(radio_sm_t *sm)
{
	bool retune = (sm->view.temp & (RADIO_TEMP_BW | RADIO_TEMP_RX_TONE | RADIO_TEMP_MODE | RADIO_TEMP_CC |
					RADIO_TEMP_TS | RADIO_TEMP_AIR)) != 0;
	sm->temp_air = false;
#if CONFIG_P25
	radio_p25_clear_quick();
#endif
#if CONFIG_NXDN
	radio_nxdn_clear_quick();
#endif
#if CONFIG_YSF
	radio_ysf_clear_quick();
#endif
	sm->temp_power = false;
	sm->temp_squelch = false;
	sm->temp_ts = 0;
	sm->ts_pending = 0;
	sm->view.power = channel_power(&sm->view.ch);
	sm->view.squelch = channel_squelch(sm, &sm->view.ch);
	if (!sm->view.vfo) {
		sm->view.ch.bw = sm->base_bw;
		sm->view.ch.rx_tone = sm->base_rx_tone;
		sm->view.ch.tx_tone = sm->base_tx_tone;
		sm->view.ch.mode = sm->base_mode;
		sm->view.ch.color_code = sm->base_cc;
		sm->view.ch.timeslot = sm->base_ts;
	}
#if CONFIG_DMR
	if (sm->hear_all_latch && (sm->latch_vfo != sm->view.vfo || sm->latch_ch != sm->view.channel_number)) {
		sm->hear_all_latch = false;	// a channel/VFO change drops DMon even when the digital engine stays up
	}
#endif
	set_temporary(sm);
	return retune;
}

// RX tone squelch: whether the tone counts as heard, debounced. Always heard when the channel sets no RX tone
// (DMR channels never use one)
static bool tone_needed(const radio_sm_t *sm)
{
	if (sm->view.am || sm->view.bcast) {
		return false;	// AM and broadcast: sub-audio ignored
	}
	return sm->view.ch.rx_tone.type != TONE_NONE && sm->view.ch.mode == RADIO_MODE_FM;
}

static void follow_tone(radio_sm_t *sm, bool raw)
{
	bool needed = tone_needed(sm);
	if (!needed) {
		raw = true;
	}
	if (raw == sm->view.tone_ok) {
		sm->tone_count = 0;
		return;
	}
	sm->tone_count++;
	if (!needed || sm->tone_count >= (raw ? RADIO_TONE_ON_POLLS : RADIO_TONE_OFF_POLLS)) {
		sm->view.tone_ok = raw;
		sm->tone_count = 0;
		changed(sm);
	}
}

// After a retune, or with a new RX tone: nothing heard yet (or no tone needed)
static void reset_tone(radio_sm_t *sm)
{
	sm->view.tone_ok = !tone_needed(sm);
	sm->tone_count = 0;
}

// The APRS job's phases (aprs_phase)
enum { APRS_RF_OFF = 0, APRS_RF_LISTEN, APRS_RF_KEYUP, APRS_RF_SEND };

// A broadcast station is listened to, not squelched: the state stays RX (so the screen shows the level; the LED stays
// off, outputs()) whatever the signal, and the audio plays. A scan keeps the squelch to stop on stations
static bool bcast_listening(const radio_sm_t *sm)
{
#if CONFIG_BCAST_FM
	bool own_rx = true;	// an APRS job has the channel receiver on its own frequency
#if CONFIG_APRS_AFSK
	own_rx = sm->aprs_phase == APRS_RF_OFF;
#endif
#if CONFIG_SCAN
	if (scan_on(&sm->scan)) {
		return false;
	}
#endif
	return own_rx && sm->view.bcast && !sm->view.bcast_fault;
#else
	(void)sm;
	return false;
#endif
}

static bool ptt_line_stuck(void)
{
	return board.input != NULL && board.input->ptt_line_stuck != NULL && board.input->ptt_line_stuck();
}

// The LEDs' timed signals over what the state shows (RADIO_LED_*_MS). A stuck PTT line flashes red and green fast.
// A deny flashes red, green, ... once: a radio without a screen has no other way to say PTT was refused. While the
// radio waits for a repeater to wake, red shows each wake-up burst going out, not the whole wait, which is mostly
// listening
static void led_signals(radio_sm_t *sm, bool *red, bool *green)
{
	uint32_t now = sm->led_now;
	bool timed = false;
	if (sm->set.led_mode == RADIO_LED_OFF) {
		*red = *green = sm->led_timed = false;
		return;
	}
	if (ptt_line_stuck()) {
		*red = ((now / RADIO_LED_STUCK_STEP_MS) & 1u) == 0;	// until the power cycle that releases it
		*green = !*red;
		sm->led_timed = true;
		return;
	}
	if (sm->deny_led) {
		uint32_t step = (now - sm->deny_led_ms) / RADIO_LED_DENY_STEP_MS;
		// A new transmission ends the flash: red then shows the air (or the wake-up bursts), not the refusal before
		if (step < RADIO_LED_DENY_STEPS && sm->view.state != RS_TX) {
			*red = (step & 1u) == 0;
			*green = !*red;
			sm->led_timed = true;
			return;
		}
		sm->deny_led = false;
	}
#if CONFIG_NXDN
	if (sm->w2_conf_led) {
		// W2WFP (w2wfp.md 31): the talk confirmation: green, dark, green, RADIO_LED_CONF_STEP_MS each
		uint32_t step = (now - sm->w2_conf_led_ms) / RADIO_LED_CONF_STEP_MS;
		if (step < RADIO_LED_CONF_STEPS && sm->view.state != RS_TX) {
			*green = (step & 1u) == 0;
			*red = false;
			sm->led_timed = true;
			return;
		}
		sm->w2_conf_led = false;
	}
#endif
#if CONFIG_DMR
	bool waking = sm->view.state == RS_TX && sm->view.ch.mode != RADIO_MODE_FM && !sm->hotspot &&
		(sm->view.dmr.state == RDMR_TX_WAIT || sm->view.dmr.state == RDMR_TX_PERMIT);
	if (sm->wake_led && now - sm->wake_led_ms >= RADIO_LED_WAKE_MS) {
		sm->wake_led = false;
	}
	if (waking) {
		*red = sm->wake_led;
		timed = sm->wake_led;
	}
#endif
#if CONFIG_SCAN
	if (sm->set.led_mode == RADIO_LED_SCAN_AMBER && !*red && !*green &&
	    (sm->scan.kind == SCAN_VFO || sm->scan.kind == SCAN_ZONE) &&
	    (sm->scan.phase == SCAN_PH_LISTEN || sm->scan.phase == SCAN_PH_PROBE)) {
		*red = *green = (now % 1000u) < 125u;
		timed = true;
	}
#endif
	sm->led_timed = timed;
}

static void deny_led_start(radio_sm_t *sm)
{
	sm->deny_led = true;
	sm->deny_led_ms = sm->led_now;
}

// A channel of a kind the radio doesn't run (docs/spec/channel-modes.md 6): tuned to its frequency but silent, never
// scanned and never keyed, whatever its record says. A built kind's mode module took its channel when it was read
// (channel_read), which gave it the mode's own: P25, NXDN or YSF. A Tier III channel runs on its record's DMR (the
// trunking engine follows its system)
static bool parked(const channel_t *ch)
{
#if CONFIG_MONITOR_SCAN
	if (ch->kind == CODEPLUG_KIND_AUTO)
		return !(ch->rx_only && ch->mode != RADIO_MODE_AUTO && (ch->vfo_digital & CODEPLUG_MONITOR_PROBE));
#endif
	if (ch->kind == CODEPLUG_KIND_NONE) {
		return false;
	}
	if (!codeplug_kind_built(ch->kind)) {
		return true;
	}
	// An AM channel runs on its record's FM, the receiver in AM (radio_am_channel): on a receiver that does AM
	if (radio_mode_tetra(ch->mode))
		return false;
	if (ch->kind == CODEPLUG_KIND_AM) {
		return !radio_am_capable();
	}
	return ch->kind != CODEPLUG_KIND_DMR_TRUNK && ch->mode != RADIO_MODE_P25 && ch->mode != RADIO_MODE_NXDN &&
	       ch->mode != RADIO_MODE_M17 && ch->mode != RADIO_MODE_DSTAR &&
	       ch->mode != RADIO_MODE_YSF;
}

// Channel number from the codeplug as the radio runs it: the mode module of its kind takes it
static bool channel_read(uint16_t number, channel_t *ch)
{
	if (!codeplug_channel(number, ch)) {
		return false;
	}
	if (CONFIG_TETRA && (ch->kind == CODEPLUG_KIND_TETRA_TMO || ch->kind == CODEPLUG_KIND_TETRA_DMO)) {
		ch->rx_only = true;
		ch->tx_hz = ch->rx_hz;
		ch->mode = ch->kind == CODEPLUG_KIND_TETRA_DMO ? RADIO_MODE_TETRA_DMO : RADIO_MODE_TETRA_TMO;
		return true;
	}
	if (ch->kind == CODEPLUG_KIND_AUTO) {
		ch->rx_only = true;
		ch->mode = RADIO_MODE_AUTO;
		return true;
	}
	if (radio_apply_nfm_rx(ch))
		return true;
	// A saved broadcast preset outside the active FM bands must not leave the receiver on its previous channel.
	if (!radio_channel_usable(ch))
		return false;
#if CONFIG_P25
	radio_p25_take(ch);
#endif
#if CONFIG_NXDN
	radio_nxdn_take(ch);
#endif
#if CONFIG_YSF
	radio_ysf_take(ch);
#endif
#if CONFIG_M17
	radio_m17_take(ch);
#endif
#if CONFIG_DSTAR
	if (ch->kind == CODEPLUG_KIND_DSTAR && dstar_ok() && !radio_listen_band(ch->rx_hz)) {
		ch->mode = RADIO_MODE_DSTAR;
		ch->bw = RADIO_BW_12K5;
	}
#endif
#if CONFIG_AM_RX
	radio_am_take(ch);
#endif
	return true;
}

#if CONFIG_APRS_RX && CONFIG_DUAL_WATCH
static aprs_rx_packet_t aprs_dual_packet(const radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->scan.kind == SCAN_DUAL && !sm->rx2_on && !sm->view.monitor && !sm->ptt)
		return aprs_rx_packet(now_ms);
	return APRS_RX_PACKET_NONE;
}
#endif
// W2WFP (w2wfp.md 36): receive sensitivity on DMR, P25 and NXDN. A call is judged by its level when it starts to play:
// under the setting's level, the voice paths play it as silence to its end (the screen still shows it)
static bool digital_call_plays(const radio_sm_t *sm)
{
	if (sm->view.state != RS_RX) {
		return false;
	}
#if CONFIG_DMR
	if (sm->view.ch.mode == RADIO_MODE_DMR && sm->view.dmr.state == RDMR_RX) {
		return true;
	}
#endif
#if CONFIG_P25
	if (sm->view.ch.mode == RADIO_MODE_P25 && (sm->view.p25.flags & RADIO_P25_PLAYED) != 0) {
		return true;
	}
#endif
#if CONFIG_NXDN
	if (sm->view.ch.mode == RADIO_MODE_NXDN && (sm->view.nxdn.flags & RADIO_NXDN_PLAYED) != 0) {
		return true;
	}
#endif
	return false;
}

// The call's level: the modem's for a DMR call (the view's, which follows the call's bursts), else the receiver's
static int16_t rx_sens_level(const radio_sm_t *sm)
{
#if CONFIG_DMR
	if (sm->view.ch.mode == RADIO_MODE_DMR && sm->view.dmr.rssi_dbm != 0) {
		return sm->view.dmr.rssi_dbm;
	}
#endif
	return sm->view.rssi_dbm;
}

#if RADIO_DTMF_RX
#define RX_VOICE_OPEN(o)	((o) && dtmf_cfg()->inhibit != DTMF_INHIBIT_KILL)	// a remote kill mutes voice (N2UGS)
#else
#define RX_VOICE_OPEN(o)	(o)
#endif
static void rx_sens_gate(radio_sm_t *sm, uint32_t now_ms)
{
	bool call = digital_call_plays(sm);
	if (call && !sm->rxs_call) {
		sm->rxs_call = true;
		sm->rxs_decided = false;
		sm->rxs_ms = now_ms;
		sm->rxs_level = rx_sens_level(sm);
	} else if (!call && sm->rxs_call) {
		sm->rxs_call = false;
		sm->rxs_open = true;
		voice_audio_gate(RX_VOICE_OPEN(true));
		return;
	}
	if (!call || sm->rxs_decided) {
		return;
	}
	int16_t floor_dbm = rx_sens_floor_dbm(sm->set.rx_sens);
	int16_t level = rx_sens_level(sm);
	// A DMR call's level at its start is still the last call's, held: the voice waits as silence until the level
	// moves (the call's own is in) or RADIO_RX_SENS_WAIT_MS passes (the same level). The receiver's level for P25 and
	// NXDN is the signal's now. Normal never waits
	bool held = false;
#if CONFIG_DMR
	held = sm->view.ch.mode == RADIO_MODE_DMR && level == sm->rxs_level && now_ms - sm->rxs_ms < RADIO_RX_SENS_WAIT_MS;
#endif
	if (floor_dbm != INT16_MIN && held) {
		sm->rxs_open = false;
		voice_audio_gate(false);
		return;
	}
	sm->rxs_decided = true;
	sm->rxs_open = floor_dbm == INT16_MIN || level >= floor_dbm;
	voice_audio_gate(RX_VOICE_OPEN(sm->rxs_open));
}

#if RADIO_DTMF_RX
// DTMF receive (N2UGS): the channel decodes touch tones (to show them, or for its selective call)
static bool dtmf_watching(const radio_sm_t *sm)
{
	return sm->view.ch.mode == RADIO_MODE_FM &&
	       (sm->view.ch.dtmf_decode || sm->view.ch.dtmf_selcall || sm->view.ch.sel_ccir);
}

static bool dtmf_killed(void)
{
	return dtmf_cfg()->inhibit == DTMF_INHIBIT_KILL;
}

#endif

#if CONFIG_FIRE_TONES
#define RADIO_FIRE_OPEN_MS	30000u	// FIRETONE_MUTE_TIMED: a page opens the speaker this long (a call then going on ends first)

// What the channel does for fire tone departments (N2UGS, mdc/firetone.h): FIRETONE_MUTE_*, FIRETONE_WATCHES when it
// listens without muting, 0 when it doesn't listen. By the channel's number alone, so a scan knows it at the retune
static uint8_t fire_marks(const radio_sm_t *sm)
{
	uint32_t ch = (uint32_t)sm->view.channel_number - 1u;
	if (sm->view.ch.mode != RADIO_MODE_FM || sm->view.vfo || ch >= CODEPLUG_CHANNELS_MAX) {
		return FIRETONE_MUTE_OFF;
	}
	return sm->fire_mutes[ch / 4u] >> ((ch & 3u) * 2u) & 3u;
}

// Whether it mutes until one of them is paged: FIRETONE_MUTE_*. A scan that stops on it is mute from the first moment,
// before its departments are loaded
static uint8_t fire_mutes(const radio_sm_t *sm)
{
	uint8_t m = fire_marks(sm);
	return m == FIRETONE_WATCHES ? FIRETONE_MUTE_OFF : m;
}

static bool fire_opened(const radio_sm_t *sm)
{
	return sm->fire_open && sm->fire_open_ch == sm->view.channel_number;
}
#endif

#if RADIO_DTMF_RX || CONFIG_FIRE_TONES
// The speaker stays shut: a remote kill, a selective call channel whose code hasn't come, or a channel that mutes until
// paged with no page. On a channel with both, either opens it; the monitor key opens one that mutes until paged
static bool code_shut(const radio_sm_t *sm)
{
	bool wait = false, open = false;
#if RADIO_DTMF_RX
	if (dtmf_killed()) {
		return true;
	}
	if (dtmf_watching(sm) && sm->view.ch.dtmf_selcall) {
		wait = true;
		open = sm->dtmf_gate.open || (sm->view.ch.sel_ccir && sm->view.monitor);
	}
#endif
#if CONFIG_FIRE_TONES
	if (fire_mutes(sm) != FIRETONE_MUTE_OFF) {
		wait = true;
		open = open || fire_opened(sm) || sm->view.monitor;
	}
#endif
	return wait && !open;
}
#endif

// Speaker and LEDs follow the state; only changes go to the board
// FM: the board's speaker path follows the squelch (or the monitor). DMR voice goes out as PCM from the vocoder
// (core/dmr/ambe routes the speaker itself); the green LED shows a call being played
static void outputs(radio_sm_t *sm)
{
	bool tx = sm->view.state == RS_TX;
	bool fm = sm->view.ch.mode == RADIO_MODE_FM && !sm->hotspot && !parked(&sm->view.ch);
	bool open = !tx && fm && (sm->view.monitor || sm->view.state == RS_RX || (sm->view.state == RS_TX_DENIED && sm->deny_rx));
#if CONFIG_APRS_RX && CONFIG_DUAL_WATCH
	if (open && aprs_dual_packet(sm, sm->led_now) != APRS_RX_PACKET_NONE)
		open = false;
#endif
	bool green = open;
	if (sm->tail_mute && !sm->view.monitor) {
		open = false;	// N2UGS: the RX tone or the carrier has gone, the reception ends at the poll
	}
#if RADIO_MDC_RX
	if (sm->mdc_mute) {
		open = false;	// an MDC-1200 burst's data: the speaker off, the call still shown (GPL fork, N2UGS)
	}
#endif
#if RADIO_DTMF_RX || CONFIG_FIRE_TONES
	if (code_shut(sm)) {
		open = false;	// N2UGS: the carrier is still shown (green), the speaker waits for the code or the page
	}
#endif
#if RADIO_DTMF_RX
	if (dtmf_killed()) {
		voice_audio_gate(false);	// a kill mutes digital voice too (a revive opens it again: dtmf_act)
	}
#endif
#if CONFIG_P25
	if (sm->view.ch.mode == RADIO_MODE_P25 && !tx && sm->view.state == RS_RX &&
	    (sm->view.p25.flags & RADIO_P25_PLAYED) != 0) {
		green = true;
	}
#endif
#if CONFIG_NXDN
	if (sm->view.ch.mode == RADIO_MODE_NXDN && !tx && sm->view.state == RS_RX &&
	    (sm->view.nxdn.flags & RADIO_NXDN_PLAYED) != 0) {
		green = true;
	}
#endif
#if CONFIG_YSF
	if (sm->view.ch.mode == RADIO_MODE_YSF && !tx && sm->view.state == RS_RX &&
	    (sm->view.ysf.flags & RADIO_YSF_PLAYED) != 0) {
		green = true;
	}
#endif
#if CONFIG_DSTAR
	if (sm->view.ch.mode == RADIO_MODE_DSTAR && !tx && sm->view.state == RS_RX && sm->view.dstar.played) {
		green = true;
	}
#endif
#if CONFIG_M17
	if (sm->view.ch.mode == RADIO_MODE_M17 && !tx && sm->view.state == RS_RX &&
	    (sm->view.m17.flags & RADIO_M17_PLAYED) != 0) {
		green = true;
	}
#endif
#if CONFIG_DMR
	if (!fm && !tx && sm->view.state == RS_RX && sm->view.dmr.state == RDMR_RX) {
		green = true;
	}
	if ((sm->hotspot || sm->sfr_rpt) && board.dmr != NULL && board.dmr->is_transmitting()) {
		tx = true;
	}
#endif
#if RADIO_SM_CW
	if (sm->cw_phase != 0) {
		tx = true;	// a CW ID
	}
#endif

	// The broadcast receiver plays instead of the channel receiver while the channel is a broadcast one
	bool bcast = false;
#if CONFIG_BCAST_FM
	bcast = sm->view.bcast;
	bool bcast_play = bcast && !tx && bcast_listening(sm);
	if (sm->bcast_on && sm->bcast_audio_out != (int8_t)((open || bcast_play) && bcast)) {
		sm->bcast_audio_out = (int8_t)((open || bcast_play) && bcast);
		board.bcast->audio((open || bcast_play) && bcast);
	}
#endif
	if (sm->audio_out != (int8_t)(open && !bcast)) {
		sm->audio_out = (int8_t)(open && !bcast);
		board.radio->audio(open && !bcast);
	}
#if CONFIG_DUAL_WATCH
	// The second receiver has the speaker while the selected channel is quiet: that one's calls always win
	if (board.rx2 != NULL) {
		int8_t on = (int8_t)(sm->rx2_on && !tx && !green);
		if (sm->rx2_audio_out != on) {
			sm->rx2_audio_out = on;
			board.rx2->audio(on != 0);
		}
	}
#endif
	bool red = tx;
	if (bcast) {
		green = false;	// a broadcast station playing isn't a call: the LED stays dark (after dual watch's use above)
	}
	led_signals(sm, &red, &green);
	if (sm->green_out != (int8_t)green) {
		sm->green_out = (int8_t)green;
		board.power->led(LED_GREEN, green);
	}
	if (sm->red_out != (int8_t)red) {
		sm->red_out = (int8_t)red;
		board.power->led(LED_RED, red);
	}
	sm->view.leds = (uint8_t)((green ? RADIO_LED_GREEN : 0u) | (red ? RADIO_LED_RED : 0u));
}

static void end_reception(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->view.state == RS_RX) {
		sm->view.state = RS_IDLE;
		sm->view.last_rx_ms = now_ms != 0 ? now_ms : 1;
#if RADIO_MDC_RX
		if (sm->view.ch.mode == RADIO_MODE_FM) {
			sm->view.mdc.source = 0;	// the MDC-1200 ID was this reception's; last_source keeps it
			sm->view.mdc.name[0] = '\0';
		}
#endif
	}
	sm->close_count = 0;
}

// Receive on what view.ch says now
static void dmr_begin(radio_sm_t *sm);
static void dmr_end(radio_sm_t *sm);
#if RADIO_MDC_RX
static void mdc_rx_stop(radio_sm_t *sm);
#endif
#if CONFIG_AIR
// Not inlined: tune's frame is on the radio task's deepest path
static void air_stop(radio_sm_t *sm) __attribute__((noinline));
static void air_begin(radio_sm_t *sm) __attribute__((noinline));
static void air_apply(radio_sm_t *sm);
static bool air_running(void);
#if CONFIG_SCAN
static uint8_t air_heard(const radio_sm_t *sm);
#endif
#endif

#if CONFIG_BCAST_FM
// Let the tuner finish before a scan uses its RSSI. A failed tune must not block the scan indefinitely.
#define RADIO_BCAST_SCAN_TUNE_MS 200u

// The broadcast receiver on or off. Off mutes it first
static void bcast_power(radio_sm_t *sm, bool on)
{
	if (on == sm->bcast_on) {
		return;
	}
	if (on) {
		sm->bcast_on = board.bcast->power(true);
		sm->bcast_audio_out = -1;
		sm->bcast_volume_out = -1;
		return;
	}
	board.bcast->audio(false);
	board.bcast->power(false);
	sm->bcast_on = false;
}

// Broadcast or not for what view.ch says now (radio_bcast.h): on a broadcast channel the receiver is switched on and
// tuned; view.bcast_fault says it didn't answer. Never in hotspot mode, where the host link owns the radio
static void bcast_tune(radio_sm_t *sm)
{
	sm->view.bcast = !sm->view.am && !sm->hotspot && radio_bcast_channel(&sm->view.ch);
	sm->view.bcast_khz = 0;
	if (!sm->view.bcast) {
		bcast_power(sm, false);
		sm->view.bcast_fault = false;
		return;
	}
	bcast_power(sm, true);
	sm->view.bcast_fault = !sm->bcast_on || !board.bcast->tune(radio_bcast_khz(sm->view.ch.rx_hz));
}

// The squelch and the meter on the broadcast receiver's signal strength; its volume follows the radio's
static void bcast_status(radio_sm_t *sm, radio_status_t *st)
{
	bcast_status_t bs;
	bool got = sm->bcast_on && board.bcast->status(&bs) && !bs.tuning &&
		   bs.khz == radio_bcast_khz(sm->view.ch.rx_hz);
	uint8_t rssi = got ? bs.rssi : 0;
	sm->view.bcast_khz = got ? bs.khz : 0;
	st->rssi_dbm = (int16_t)(rssi + RADIO_BCAST_DBUV_DBM);
	st->noise = radio_bcast_noise(rssi);
	st->carrier = false;
	st->tone_ok = true;
	uint8_t vol = radio_bcast_volume(board.radio->volume != NULL ? sm->volume_sent : -1);
	if (sm->bcast_on && sm->bcast_volume_out != (int8_t)vol) {
		sm->bcast_volume_out = (int8_t)vol;
		board.bcast->volume(vol);
	}
}
#endif

#if CONFIG_TONE_SCAN
static bool tone_scan_active(const radio_sm_t *sm)
{
	return sm->view.tone_scan_phase == RADIO_TSCAN_WAIT || sm->view.tone_scan_phase == RADIO_TSCAN_CHECK;
}

static void tone_scan_end(radio_sm_t *sm, uint8_t phase)
{
	if (tone_scan_active(sm)) {
		board.radio->rx_tone_test(&sm->view.ch.rx_tone);
		reset_tone(sm);
	}
	if (sm->view.tone_scan_phase != phase) {
		sm->view.tone_scan_phase = phase;
		if (phase != RADIO_TSCAN_FOUND)
			sm->view.tone_scan_tone = (subtone_t){ TONE_NONE, 0 };
		changed(sm);
	}
}
#endif

static bool tune(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_RSSI_GRAPH
	sm->view.rssi_sample_hz = 0;
#endif
#if CONFIG_DMR_REPLAY
	ambeVoiceReplayRetune();
#endif
#if CONFIG_TONE_SCAN
	tone_scan_end(sm, RADIO_TSCAN_IDLE);
#endif
	sm->retune_pending = sm->retune_due = false;	// this tune is the one they wait for
#if CONFIG_SFR_CWID
	cw_cancel(sm);		// the repeater's ID: the board is set up for the channel below
#endif
	end_reception(sm, now_ms);
#if CONFIG_AM_RX
	sm->view.vfo_am = sm->view.vfo && (sm->vfo_am_mask & (1u << sm->view.vfo_index));
	if (sm->view.vfo)
		sm->view.ch.rx_only = sm->view.vfo_am || radio_mode_tetra(sm->view.ch.mode) || sm->view.ch.mode == RADIO_MODE_AUTO || sm->vfo_ch.rx_only;
#endif
	radio_apply_nfm_rx(&sm->view.ch);
	if (radio_listen_band(sm->view.ch.rx_hz)) {
		// Analog reception there, whatever the channel says; the VFO stays FM when it leaves the band. The channel's
		// own mode follows, so FM there is not a temporary change (dual watch brings a pane back already FM)
		sm->view.ch.mode = RADIO_MODE_FM;
		if (sm->view.vfo)
			sm->vfo_ch.mode = RADIO_MODE_FM;
		else
			sm->base_mode = RADIO_MODE_FM;
		set_temporary(sm);
	}
#if CONFIG_AM_RX
	sm->view.am = radio_am_channel(&sm->view.ch) ||
		(sm->view.vfo_am && radio_am_vfo_allowed(sm->view.ch.rx_hz));
#endif
#if CONFIG_APRS_RX
	// Release the FM audio copy before retuning so another channel or modem can take it.
	if (aprs_rx_listening() && (sm->view.ch.mode != RADIO_MODE_FM || sm->view.am || sm->hotspot ||
				    sm->view.ch.rx_hz != aprs_rx_freq())) {
		aprs_rx_stop();
	}
#endif
	reset_tone(sm);
#if CONFIG_BATTERY_SAVE
	sm->save_on = sm->save_asleep = false;	// rx() below wakes the receiver
	sm->view.rx_sleeping = false;
#endif
	radio_mode_t mode = (CONFIG_DMR && sm->view.ch.mode == RADIO_MODE_DMR && !parked(&sm->view.ch)) ?
		RADIO_MODE_DMR : RADIO_MODE_FM;
	// P25, NXDN and YSF run with the board in its digital mode, the DMR stack stopped; a retune starts the engine over
	bool air = air_mode(sm->view.ch.mode);
	bool tetra = CONFIG_TETRA && radio_mode_tetra(sm->view.ch.mode);
#if CONFIG_TETRA
	if (tetra)
		sm->view.ch.rx_only = true;
	if (!sm->air_bench && radio_tetra_running() && !tetra)
		radio_tetra_end();
#endif
#if RADIO_MDC_RX
	if (air || tetra) {
		// The FM sample copy shares the digital provider's interrupt. Release it before opening the provider.
		mdc_rx_stop(sm);
	}
#endif
	bool air_same = false;
#if CONFIG_TETRA
	// A channel step within TETRA keeps the borrowed vocoder window and audio stream.
	air_same = tetra && radio_tetra_running();
#endif
	if (air) {
		mode = (radio_mode_t)sm->view.ch.mode;
#if CONFIG_P25
		air_same = air_same || (mode == RADIO_MODE_P25 && radio_p25_running());
#endif
#if CONFIG_NXDN
		air_same = air_same || (mode == RADIO_MODE_NXDN && radio_nxdn_running());
#endif
#if CONFIG_YSF
		air_same = air_same || (mode == RADIO_MODE_YSF && radio_ysf_running());
#endif
#if CONFIG_M17
		air_same = air_same || (mode == RADIO_MODE_M17 && radio_m17_running());
#endif
	}
	// No sub-audio squelch in DMR, P25, NXDN or YSF, whatever tone the channel or the VFO still holds from its FM settings
	static const subtone_t no_tone = { TONE_NONE, 0 };
	if (sm->board_mode == RADIO_MODE_DMR && mode != RADIO_MODE_DMR && !air_same) {
#if CONFIG_DMR
		// Channel selection has already restored the destination's latch. Stopping the old modem clears it.
		bool monitor = air && sm->hear_all_latch;
#endif
		dmr_end(sm);
#if CONFIG_DMR
		sm->hear_all_latch = monitor;
#endif
	}
#if CONFIG_AIR
	if (!air && air_running()) {
		air_stop(sm);		// to DMR: the engine closes and the vocoder's memory is back before DMR starts
	}
#endif
	radio_mode_t board_mode = (air || tetra) ? RADIO_MODE_DMR : mode;
	if (board_mode != sm->board_mode) {
		sm->board_mode = board_mode;
		board.radio->set_mode(board_mode);
	}
#if CONFIG_AM_RX
	if (sm->view.am && !board.radio->rx_am(sm->view.ch.rx_hz, (radio_bw_t)sm->view.ch.bw)) {
		sm->view.am = false;	// the board refused: fall back to FM RX
		reset_tone(sm);
	}
#endif
#if CONFIG_BCAST_FM
	bcast_tune(sm);		// the channel receiver keeps its last frequency, muted, while the broadcast one plays
#endif
	bool tuned = true;
	if (!sm->view.am && !sm->view.bcast)
		tuned = board.radio->rx(sm->view.ch.rx_hz, (air || tetra) ? RADIO_BW_12K5 : (radio_bw_t)sm->view.ch.bw,
				(tetra || mode != RADIO_MODE_FM) ? &no_tone : &sm->view.ch.rx_tone);
#if CONFIG_TETRA
	if (tetra && !sm->air_bench) {
		sm->tetra_tuned = tuned ? sm->view.ch.rx_hz : 0;
		if (tuned)
			radio_tetra_select(sm->view.ch.rx_hz, sm->view.ch.mode == RADIO_MODE_TETRA_DMO);
		else
			radio_tetra_end();
	}
#endif
	if (mode == RADIO_MODE_DMR) {
		dmr_begin(sm);		// after set_mode(DMR): the modem only starts in DMR mode
	}
#if CONFIG_AIR
	if (air) {
		air_begin(sm);
	}
#endif
	if (sm->activity_reset) {
		// After dmr_end/dmr_begin: stopping the old stack may have just published its final last-heard record
		sm->activity_reset = false;
		sm->view.last_rx_ms = 0;
#if CONFIG_DMR
		dmr_call_clear_last_heard();
		memset(&sm->view.dmr.last, 0, sizeof sm->view.dmr.last);
		sm->view.dmr.last_ms = 0;
		sm->view.dmr.reply_active = false;
		sm->view.dmr.reply_s = 0;
#endif
	}
	outputs(sm);
	changed(sm);
	return tuned;
}

// From position start in z, the first readable channel going in dir (wraps once round the zone)
static bool find_channel(const zone_t *z, int start, int dir, uint16_t *pos, channel_t *ch)
{
	int n = z->count;
	for (int i = 0; i < n; i++) {
		int p = ((start + dir * i) % n + n) % n;
		if (channel_read(z->channels[p], ch)) {
			*pos = (uint16_t)p;
			return true;
		}
	}
	return false;
}

static void set_zone(radio_sm_t *sm, uint16_t index, const zone_t *z)
{
	if (z != &sm->zone) {
		sm->zone = *z;
	}
	sm->zone.name[CODEPLUG_NAME_LEN] = '\0';
	sm->view.zone_index = index;
	sm->view.zone_size = sm->zone.count;
	memcpy(sm->view.zone_name, sm->zone.name, sizeof(sm->view.zone_name));
}

#if CONFIG_DMR_TRUNK
static bool t3_channel(radio_sm_t *sm, uint16_t number, const channel_t *ch);
static void t3_off(radio_sm_t *sm);
static void t3_follow(radio_sm_t *sm);
#endif

// A channel's own settings into the view, temporary changes dropped (P7)
static void load_channel(radio_sm_t *sm, const channel_t *ch)
{
	sm->view.ch = *ch;
#if CONFIG_MONITOR_SCAN
	sm->auto_suspended = false;
#endif
	sm->view.talkaround = false;
	sm->view.ch.name[CODEPLUG_NAME_LEN] = '\0';
#if !CONFIG_SUBTONE
	sm->view.ch.rx_tone = sm->view.ch.tx_tone = (subtone_t){ TONE_NONE, 0 };	// built without CTCSS / DCS
#endif
	sm->base_bw = sm->view.ch.bw;
	sm->base_rx_tone = sm->view.ch.rx_tone;
	sm->base_tx_tone = sm->view.ch.tx_tone;
	sm->base_mode = sm->view.ch.mode;
	sm->base_cc = sm->view.ch.color_code;
	sm->base_ts = sm->view.ch.timeslot;
	clear_temporary(sm);
	apply_tot(sm);
}

// A channel change
static void set_channel(radio_sm_t *sm, uint16_t pos, const channel_t *ch)
{
#if CONFIG_DMR_TRUNK
	// A trunked channel starts its system; any other leaves it. Another channel of the system running keeps the
	// engine where it is (a payload channel, another TSCC), not on the record's frequencies
	bool kept = t3_channel(sm, sm->zone.channels[pos], ch);
	uint32_t rx_hz = sm->view.ch.rx_hz, tx_hz = sm->view.ch.tx_hz;
	uint8_t cc = sm->view.ch.color_code, ts = sm->view.ch.timeslot;
#endif
	sm->activity_reset = true;
	sm->view.vfo = false;
	sm->view.zone_pos = pos;
	sm->view.channel_number = sm->zone.channels[pos];
#if RADIO_MDC_RX
	// Another channel: the MDC-1200 IDs heard were the last one's
	sm->view.mdc.source = sm->view.mdc.last_source = 0;
	sm->view.mdc.last_ms = 0;
	sm->view.mdc.name[0] = sm->view.mdc.last_name[0] = '\0';
#endif
	load_channel(sm, ch);
#if CONFIG_DMR_TRUNK
	if (kept) {
		sm->view.ch.rx_hz = rx_hz;	// as t3_retune left them
		sm->view.ch.tx_hz = tx_hz;
		sm->view.ch.mode = RADIO_MODE_DMR;
		sm->view.ch.dmo = false;
		sm->view.ch.color_code = cc;
		sm->view.ch.timeslot = ts;
	}
	if (sm->t3_tagged && radio_t3v.unavail) {
		sm->view.ch.rx_only = true;	// a system that can't be used: the tag's transmit bit keys nothing on the
						// record's frequencies
	}
#endif
}

static bool read_zone(uint16_t index, zone_t *z)
{
	if (!codeplug_zone(index, z)) {
		return false;
	}
	if (z->count > CODEPLUG_ZONE_MAX) {
		z->count = CODEPLUG_ZONE_MAX;
	}
	return z->count > 0;
}

static uint32_t vfo_default_hz(void)
{
	for (unsigned i = 0; i < sizeof(vfo_start_hz) / sizeof(vfo_start_hz[0]); i++) {
		if (board_in_band(vfo_start_hz[i], true)) {
			return vfo_start_hz[i];
		}
	}
	for (uint8_t i = 0; i < board_band_count(); i++) {
		if (board.bands[i].tx) {
			uint32_t mid = board.bands[i].lo_hz + (board.bands[i].hi_hz - board.bands[i].lo_hz) / 2;
			return mid - mid % RADIO_VFO_STEP_HZ;
		}
	}
	return board_band_count() > 0 ? board.bands[0].lo_hz : 0;
}

// A new RX frequency. A split VFO keeps its offset within one transmit band (board_offset_carries); otherwise it is
// simplex
static void vfo_set_hz(radio_sm_t *sm, uint32_t hz)
{
#if CONFIG_MONITOR_SCAN
	if (hz != sm->vfo_ch.rx_hz)
		sm->auto_suspended = false;	// a new frequency starts AUTO again
#endif
	uint32_t tx = sm->vfo_ch.tx_hz - sm->vfo_ch.rx_hz + hz;
	if (!sm->vfo_seeded || !board_offset_carries(sm->vfo_ch.rx_hz, hz, tx))
		tx = hz;
	sm->vfo_ch.rx_hz = hz;
	sm->vfo_ch.tx_hz = tx;
	sm->vfo_seeded = true;
	if (sm->view.vfo) {
		if (board_nfm_rx_only(sm->view.ch.rx_hz))
			sm->view.ch.rx_only = sm->vfo_ch.rx_only;
		sm->view.talkaround = false;	// it was for the frequency before
		sm->view.ch.rx_hz = hz;
		sm->view.ch.tx_hz = tx;
		sm->view.ch.dmo = sm->vfo_ch.dmo;
	}
}

static void load_vfo(radio_sm_t *sm)
{
	if (!sm->vfo_seeded) {
		bool keep = !sm->view.vfo && board_in_band(sm->view.ch.rx_hz, false);
		uint32_t hz = keep ? sm->view.ch.rx_hz : vfo_default_hz();
		vfo_set_hz(sm, hz);
	}
#if CONFIG_DMR_TRUNK
	t3_off(sm);
#endif
	sm->activity_reset = true;
	sm->view.talkaround = false;
	sm->view.ch = sm->vfo_ch;
	sm->view.vfo = true;
#if RADIO_MDC_RX
	sm->view.mdc.source = sm->view.mdc.last_source = 0;	// as set_channel
	sm->view.mdc.last_ms = 0;
	sm->view.mdc.name[0] = sm->view.mdc.last_name[0] = '\0';
#endif
	sm->view.channel_number = 0;
	clear_temporary(sm);
	apply_tot(sm);
}

static void enter_vfo(radio_sm_t *sm, uint32_t now_ms)
{
	load_vfo(sm);
	tune(sm, now_ms);
}

#if CONFIG_DUAL_WATCH
// VFO idx (0 or 1) becomes the one in use: vfo_ch and its talk target swap with vfo_other. The caller retunes when
// the radio is in the VFO
static void vfo_use(radio_sm_t *sm, uint8_t idx)
{
	idx &= 1u;
	if (idx == sm->vfo_idx) {
		return;
	}
	radio_vfo_t t = sm->vfo_other;
	sm->vfo_other.ch = sm->vfo_ch;
	sm->vfo_other.seeded = sm->vfo_seeded;
	sm->vfo_other.talk_id = sm->vfo_talk_id;
	sm->vfo_other.talk_private = sm->vfo_talk_private;
	sm->vfo_ch = t.ch;
	sm->vfo_seeded = t.seeded;
	sm->vfo_talk_id = t.talk_id;
	sm->vfo_talk_private = t.talk_private;
	sm->vfo_idx = idx;
	sm->view.vfo_index = idx;
}
#endif

radio_vfo_copy_t radio_vfo_copy_check(const channel_t *ch, bool in_vfo)
{
	if (!VFO_AVAILABLE) {
		return VFO_COPY_NO_VFO;
	}
	if (in_vfo) {
		return VFO_COPY_ALREADY;
	}
	if (radio_mode_tetra(ch->mode))
		return board_in_band(ch->rx_hz, false) ? VFO_COPY_OK : VFO_COPY_OUT_OF_BAND;
	if (ch->kind != CODEPLUG_KIND_NONE || (ch->mode == RADIO_MODE_DMR ? !CONFIG_VFO_DMR : !CONFIG_VFO_FM)) {
		return VFO_COPY_NO_MODE;	// the VFO holds plain FM and DMR only
	}
	if (!board_in_band(ch->rx_hz, false) || (ch->tx_hz != 0 && !board_in_band(ch->tx_hz, false))) {
		return VFO_COPY_OUT_OF_BAND;
	}
	return VFO_COPY_OK;
}

// The VFO's SFR role from byte A (sfr.h), as a channel's: role bits 0 = none, the flag clear. No byte B: the outbound
// color code is the VFO's own
static void vfo_sfr_set(channel_t *c, uint8_t a)
{
	bool on = (a & 0x07u) != 0;
	c->sfr_flag1 = on ? SFR_CHANNEL_FLAG1_ENABLED : 0;
	c->sfr_a = on ? a : 0;
	c->sfr_b = 0;
}

// Copy to VFO: the channel as it is in effect now (view.ch holds the temporary bandwidth, tones, mode, color code and
// timeslot; the temporary power is view.power; a talk target chosen for now counts, a one-shot or reply target does
// not) becomes the VFO's own settings, which are saved like any VFO change. Not copied, the VFO has nothing to hold
// them: the RX group list, Basic and Enhanced privacy, roaming, data and emergency settings, the squelch level
static void vfo_copy(radio_sm_t *sm, uint32_t now_ms)
{
	const channel_t *c = &sm->view.ch;
	if (radio_vfo_copy_check(c, sm->view.vfo) != VFO_COPY_OK) {
		return;
	}
	channel_t *v = &sm->vfo_ch;
	v->rx_hz = c->rx_hz;
	v->tx_hz = c->tx_hz != 0 && !c->dmo ? c->tx_hz : c->rx_hz;
	v->mode = c->mode;
#if CONFIG_AM_RX
	sm->vfo_am_mask &= (uint8_t)~(1u << sm->view.vfo_index);
#endif
	v->bw = c->bw;
	v->power = sm->temp_power ? sm->view.power : c->power;
	if (c->mode == RADIO_MODE_DMR) {
#if CONFIG_VFO_DMR
		uint8_t over = sm->one_shot ? 0 : sm->manual ? sm->manual_ts : sm->talk_ts;
		if (sm->temp_ts != 0) {
			over = sm->temp_ts;
		}
		v->color_code = c->color_code & 0x0Fu;
		v->timeslot = over != 0 ? over : (c->timeslot == 2 ? 2 : 1);
		sm->vfo_talk_id = sm->manual ? sm->manual_id : sm->talk_id;
		sm->vfo_talk_private = sm->manual ? sm->manual_private : sm->talk_private;
		if (c->dmr_privacy == CP_DMR_PRIV_AES128) {
			v->dmr_privacy_key = c->dmr_privacy_key;
			v->vfo_digital &= (uint8_t)~VFO_DIG_DMR_OFF;
			v->vfo_digital |= VFO_DIG_DMR_AES128;
		}
#endif
	} else {
		v->rx_tone = c->rx_tone;	// a DMR channel has no tones: the VFO keeps its own for its FM mode
		v->tx_tone = c->tx_tone;
	}
	// The channel's SFR role too (it acts on a simplex VFO only, as on a channel), with the VFO's color code; an FM
	// channel has none, so the VFO's old role doesn't come back at the next switch to DMR
	vfo_sfr_set(v, (c->sfr_flag1 & SFR_CHANNEL_FLAG1_ENABLED) ? c->sfr_a : 0);
	sm->vfo_seeded = true;
	enter_vfo(sm, now_ms);
}

static void leave_vfo(radio_sm_t *sm, uint32_t now_ms)
{
	uint16_t pos;
	channel_t ch;
	if (!sm->have_channels || !find_channel(&sm->zone, sm->view.zone_pos, 1, &pos, &ch)) {
		return;
	}
	set_channel(sm, pos, &ch);
	tune(sm, now_ms);
}

// Next band edge past hz in dir, wrapping round the board's bands
static uint32_t band_wrap(uint32_t hz, int dir)
{
	bool found = false;
	uint32_t best = 0;
	for (uint8_t i = 0; i < board_band_count(); i++) {
		const band_t *b = &board.bands[i];
		if (dir > 0 && b->lo_hz > hz && (!found || b->lo_hz < best)) {
			best = b->lo_hz;
			found = true;
		} else if (dir < 0 && b->hi_hz < hz && (!found || b->hi_hz > best)) {
			best = b->hi_hz;
			found = true;
		}
	}
	if (found) {
		return best;
	}
	for (uint8_t i = 0; i < board_band_count(); i++) {
		const band_t *b = &board.bands[i];
		uint32_t edge = dir > 0 ? b->lo_hz : b->hi_hz;
		if (!found || (dir > 0 ? edge < best : edge > best)) {
			best = edge;
			found = true;
		}
	}
	return best;
}

static void vfo_step(radio_sm_t *sm, int dir, uint32_t now_ms)
{
	step_update(sm);
#if CONFIG_AM_RX
	int64_t hz = radio_am_step(sm->view.ch.rx_hz, dir, sm->view.vfo_step_hz);	// the 8.33 kHz grid kept exact
#else
	int64_t hz = (int64_t)sm->view.ch.rx_hz + (int64_t)dir * sm->view.vfo_step_hz;
#endif
#if CONFIG_BCAST_FM
	if (sm->view.bcast) {
		hz = radio_bcast_step(sm->view.ch.rx_hz, dir, sm->set.bcast_step);	// 200 kHz lands on the odd tenths
	}
#endif
	uint32_t next;
	if (hz > 0 && hz <= (int64_t)UINT32_MAX && board_in_band((uint32_t)hz, false)) {
		next = (uint32_t)hz;
	} else {
		next = band_wrap(sm->view.ch.rx_hz, dir);
	}
	vfo_set_hz(sm, next);
	tune(sm, now_ms);
}

// A trunked channel whose system isn't set up (dmr-trunking-codeplug.md 4): stepping passes it by
static bool channel_locked(const channel_t *ch)
{
#if CONFIG_DMR_TRUNK
	return ch->kind == CODEPLUG_KIND_DMR_TRUNK && !radio_t3_usable(ch->system);
#else
	(void)ch;
	return false;
#endif
}

static void channel_step(radio_sm_t *sm, int dir, uint32_t now_ms)
{
	uint16_t pos;
	channel_t ch;
	int start = sm->view.zone_pos + dir;
	for (int i = 0;; i++) {
		if (i >= sm->zone.count || !find_channel(&sm->zone, start, dir, &pos, &ch)) {
			return;		// nothing else in the zone the radio can use
		}
		if (!channel_locked(&ch)) {
			break;
		}
		start = pos + dir;
	}
	set_channel(sm, pos, &ch);
	tune(sm, now_ms);
}

static uint8_t fm_squelch_open_margin(const radio_sm_t *sm, uint8_t level)
{
	return level == 1 && sm->view.ch.mode == RADIO_MODE_FM && !sm->view.am && !sm->view.bcast ?
	       board.radio->fm_squelch_l1_margin : 0;
}

// Something on the channel by the noise reading, at the squelch level (the default level when the squelch is open)
static bool carrier_heard(const radio_sm_t *sm, uint8_t noise)
{
	uint8_t sq = sm->view.squelch != 0 ? sm->view.squelch : RADIO_SQUELCH_DEFAULT;
	return noise < radio_sm_squelch_open_below(sq) + fm_squelch_open_margin(sm, sq);
}

#if CONFIG_TONE_SCAN
#define TONE_SCAN_LIMIT_MS 120000u
#define TONE_SCAN_CTCSS_MS 325u
#define TONE_SCAN_DCS_MS 450u

static void tone_scan_trial(radio_sm_t *sm, uint32_t now_ms)
{
	subtone_t tone = tones_picker(sm->tone_trial);
	if (!board.radio->rx_tone_test(&tone)) {
		tone_scan_end(sm, RADIO_TSCAN_NONE);
		return;
	}
	sm->tone_matches = 0;
	sm->tone_trial_ms = now_ms;
	if (sm->view.tone_scan_phase != RADIO_TSCAN_CHECK) {
		sm->view.tone_scan_phase = RADIO_TSCAN_CHECK;
		changed(sm);
	}
}

static void tone_scan_poll(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	if (now_ms - sm->tone_scan_ms >= TONE_SCAN_LIMIT_MS) {
		tone_scan_end(sm, RADIO_TSCAN_NONE);
		return;
	}
	if (!carrier_heard(sm, st->noise)) {
		if (sm->view.tone_scan_phase != RADIO_TSCAN_WAIT) {
			sm->view.tone_scan_phase = RADIO_TSCAN_WAIT;
			changed(sm);
		}
		return;
	}
	if (sm->view.tone_scan_phase == RADIO_TSCAN_WAIT) {
		tone_scan_trial(sm, now_ms);
		return;
	}
	uint32_t age = now_ms - sm->tone_trial_ms;
	uint32_t settle_ms = sm->tone_scan_dcs ? 250u : 150u;
	if (age >= settle_ms) {
		sm->tone_matches = st->tone_ok ? (uint8_t)(sm->tone_matches + 1u) : 0;
		if (sm->tone_matches == 3) {
			sm->view.tone_scan_tone = tones_picker(sm->tone_trial);
			tone_scan_end(sm, RADIO_TSCAN_FOUND);
			return;
		}
	}
	if (age >= (sm->tone_scan_dcs ? TONE_SCAN_DCS_MS : TONE_SCAN_CTCSS_MS)) {
		uint16_t end = sm->tone_scan_dcs ? TONES_PICKER_COUNT : 1u + TONES_CTCSS_COUNT;
		if (++sm->tone_trial == end) {
			tone_scan_end(sm, RADIO_TSCAN_NONE);
		} else {
			tone_scan_trial(sm, now_ms);
		}
	}
}
#endif

// Busy channel lockout (FM): refuse while the channel is in use (by anyone, or by a group with another tone)
static bool bcl_busy(const radio_sm_t *sm)
{
	if (sm->view.ch.mode != RADIO_MODE_FM || sm->set.bcl == RADIO_BCL_OFF) {
		return false;
	}
	bool carrier = sm->view.state == RS_RX || carrier_heard(sm, sm->view.noise);
	if (sm->set.bcl == RADIO_BCL_CARRIER) {
		return carrier;
	}
	return carrier && tone_needed(sm) && !sm->view.tone_ok;
}

// The test TX limit applies to all RF keying, including manual FM PTT.
static bool key_rf(const radio_sm_t *sm, uint32_t hz, radio_bw_t bw, uint8_t power, const subtone_t *tone)
{
#if CONFIG_MONITOR_SCAN
	if (mc_session_tx_blocked(&sm->monitor_session))
		return false;
#else
	(void)sm;
#endif
	if (radio_mode_tetra(sm->view.ch.mode) || sm->view.ch.kind == CODEPLUG_KIND_TETRA_TMO ||
	    sm->view.ch.kind == CODEPLUG_KIND_TETRA_DMO)
		return false;
	if (sm->view.ch.mode == RADIO_MODE_AUTO || sm->view.ch.kind == CODEPLUG_KIND_AUTO)
		return false;
	if (!tx_limit_allows(hz)) {
		tx_limit_refused(hz);
		return false;
	}
#if CONFIG_DMR_REPLAY
	ambeVoiceReplayRetune();
#endif
	if (board.radio->tx_ctcss_tail != NULL) {
		board.radio->tx_ctcss_tail(sm->view.ch.mode == RADIO_MODE_FM ? (ctcss_tail_t)sm->view.ch.ctcss_tail : CTCSS_TAIL_OFF);
	}
	return board.radio->tx(hz, bw, power, tone);
}

static bool key_tx(const radio_sm_t *sm, uint32_t hz, radio_bw_t bw, uint8_t power, const subtone_t *tone)
{
	return !board_manual_fm_tx_only(hz) && key_rf(sm, hz, bw, power, tone);
}

#define AIR_TRUNK	(CONFIG_P25_TRUNK || CONFIG_NXDN)
#if AIR_TRUNK
// A trunked air channel's transmit side: P25's follower (p25-trunking.md 7) or NXDN's (nxdn-trunking.md 4), one
// contract. talk: 0 wait, 1 go, 2 fail; ptt: 0 when the request goes out
typedef struct {
	bool (*tx)(void);
	uint8_t (*ptt)(bool down);
	uint8_t (*talk)(uint32_t *hz);
	void (*talk_end)(void);
	uint32_t (*burst_hz)(void);
	bool (*burst_start)(void);
	void (*burst_drop)(void);
} trunk_ops_t;
enum { TRUNK_WAIT, TRUNK_GO, TRUNK_FAIL };
#if CONFIG_P25_TRUNK
_Static_assert((int)RADIO_P25T_WAIT == (int)TRUNK_WAIT && (int)RADIO_P25T_GO == (int)TRUNK_GO &&
	       (int)RADIO_P25T_FAIL == (int)TRUNK_FAIL && (int)RADIO_P25T_WHY_NONE == 0, "P25's trunk contract");
static const trunk_ops_t p25_trunk_ops = { radio_p25_trunk_tx, radio_p25_trunk_ptt, radio_p25_trunk_talk,
	radio_p25_trunk_talk_end, radio_p25_trunk_burst_hz, radio_p25_trunk_burst_start, radio_p25_trunk_burst_drop };
#endif
#if CONFIG_NXDN
_Static_assert((int)RADIO_NXDNT_WAIT == (int)TRUNK_WAIT && (int)RADIO_NXDNT_GO == (int)TRUNK_GO &&
	       (int)RADIO_NXDNT_FAIL == (int)TRUNK_FAIL && (int)RADIO_NXDNT_WHY_NONE == 0, "NXDN's trunk contract");
static const trunk_ops_t nxdn_trunk_ops = { radio_nxdn_trunk_tx, radio_nxdn_trunk_ptt, radio_nxdn_trunk_talk,
	radio_nxdn_trunk_talk_end, radio_nxdn_trunk_burst_hz, radio_nxdn_trunk_burst_start, radio_nxdn_trunk_burst_drop };
#endif

// The trunked channel running now, NULL none
static const trunk_ops_t *trunk_ops(void)
{
#if CONFIG_P25_TRUNK
	if (radio_p25_trunked()) {
		return &p25_trunk_ops;
	}
#endif
#if CONFIG_NXDN
	if (radio_nxdn_trunked()) {
		return &nxdn_trunk_ops;
	}
#endif
	return NULL;
}
#endif

static uint8_t tx_check(const radio_sm_t *sm)
{
#if CONFIG_MONITOR_SCAN
	if (mc_session_tx_blocked(&sm->monitor_session))
		return TXDENY_INHIBIT;
#endif
	const channel_t *ch = &sm->view.ch;
	if (radio_mode_tetra(ch->mode) || ch->kind == CODEPLUG_KIND_TETRA_TMO || ch->kind == CODEPLUG_KIND_TETRA_DMO)
		return TXDENY_RX_ONLY;
	if (sm->view.vfo_am)
		return TXDENY_AM;
	if (board_nfm_rx_only(ch->rx_hz) || board_nfm_rx_only(ch->tx_hz))
		return TXDENY_RX_ONLY;
	// A trunked channel's frequencies are the system's: checked when it keys (p25t_tick, p25t_burst)
#if AIR_TRUNK
	const trunk_ops_t *tk = trunk_ops();
	bool trunk = ch->kind == CODEPLUG_KIND_P25_TRUNK || tk != NULL;
#else
	bool trunk = ch->kind == CODEPLUG_KIND_P25_TRUNK;
#endif
	if (sm->set.tx_inhibit || (!trunk && !tx_limit_allows(ch->tx_hz))) {
		return TXDENY_INHIBIT;		// the test TX limit denies PTT as the inhibit does
	}
#if CONFIG_DTMF_PTTID
	if (dtmf_cfg()->inhibit != 0) {
		return TXDENY_INHIBIT;		// N2UGS: stunned or killed by a remote DTMF code
	}
#endif
#if CONFIG_AM_RX
	if (sm->view.am || radio_am_tx_refused(ch->tx_hz)) {
		return TXDENY_AM;	// the air band is receive only, whatever the codeplug says
	}
#endif
#if CONFIG_BCAST_FM
	if (sm->view.bcast || radio_bcast_tx_refused(ch->tx_hz)) {
		return TXDENY_BCAST;	// so is the broadcast band
	}
#endif
	if ((!CONFIG_AIR_AES || !CONFIG_DMR_PRIVACY) && ch->mode == RADIO_MODE_DMR &&
	    (sm->view.vfo ? (ch->vfo_digital & VFO_DIG_DMR_AES128) != 0 : ch->dmr_privacy == CP_DMR_PRIV_AES128)) {
		return TXDENY_MODE;
	}
	if (parked(ch)) {
		return TXDENY_MODE;	// before receive only: the record underneath says so, the mode is the reason
	}
	if (trunk) {
		// Its tag's receive only, the system's listen only, or no follower with a transmit side (p25-trunking.md 7)
#if AIR_TRUNK
		if (ch->rx_only || tk == NULL || !tk->tx()) {
			return TXDENY_RX_ONLY;
		}
#else
		return TXDENY_RX_ONLY;
#endif
	} else if (ch->tx_hz == 0) {
		return TXDENY_NO_FREQ;
	} else if (ch->rx_only) {
		return TXDENY_RX_ONLY;
	}
	if (ch->mode == RADIO_MODE_DMR ? !CONFIG_DMR : ch->mode == RADIO_MODE_P25 ? !CONFIG_P25 :
	    ch->mode == RADIO_MODE_NXDN ? !CONFIG_NXDN : ch->mode == RADIO_MODE_YSF ? !CONFIG_YSF :
	    ch->mode == RADIO_MODE_M17 ? !CONFIG_M17 : ch->mode == RADIO_MODE_DSTAR ? !CONFIG_DSTAR : !CONFIG_FM) {
		return TXDENY_MODE;
	}
	if (!trunk && !board_in_band(ch->tx_hz, true)) {
		return TXDENY_BAND;
	}
	if (ch->mode != RADIO_MODE_FM && board_manual_fm_tx_only(ch->tx_hz)) {
		return TXDENY_MODE;
	}
	if (board_hwopt_pending() != NULL) {
		// Unset, or stored but not applied until a restart: the transmitter may be set up for the wrong hardware
		return TXDENY_HWOPT;
	}
	if (sm->batt.level == BATT_CRITICAL) {
		return TXDENY_BATTERY;
	}
	if (bcl_busy(sm)) {
		return TXDENY_BUSY;
	}
	return TXDENY_NONE;
}

// The board didn't key a frequency tx_check passed: a hardware option it still needs, or its own refusal (no
// calibration there, for one), never the band
static uint8_t board_refusal(void)
{
	return board_hwopt_pending() != NULL ? TXDENY_HWOPT : TXDENY_REFUSED;
}

// A busy refusal over a call the user hears is quiet: the screen says "Channel busy", and no tone covers the call. On
// FM that call plays on while PTT is held (deny_rx, set by ptt_down). With nothing playing (a wrong-tone carrier
// behind a closed squelch, a DMR call not ours) the tone is the only sign, so it plays
static void deny(radio_sm_t *sm, uint8_t reason)
{
	bool audible = sm->deny_rx;
#if CONFIG_DMR
	audible = audible || (sm->view.ch.mode == RADIO_MODE_DMR && sm->view.dmr.state == RDMR_RX);
#endif
	if (reason != TXDENY_BUSY) {
		sm->deny_rx = false;
	}
	sm->view.state = RS_TX_DENIED;
	sm->view.tx_deny = reason;
	sm->view.tot_warning = false;
	deny_led_start(sm);
	outputs(sm);
	changed(sm);
	if (reason != TXDENY_BUSY || !audible) {
		beep(sm, BEEP_TX_DENY);
	}
}

// The TX timer in the view, and the warning tot_warn_s before the time-out (FM and DMR)
static void tx_timer(radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t elapsed = now_ms - sm->tx_start_ms;
	if (elapsed / 1000 != sm->view.tx_elapsed_ms / 1000) {
		changed(sm);
	}
	sm->view.tx_elapsed_ms = elapsed;
	uint16_t tot = sm->view.tot_s, warn = sm->set.tot_warn_s;
	if (tot != 0 && warn != 0 && tot > warn && !sm->tot_warned && elapsed >= (uint32_t)(tot - warn) * 1000u) {
		sm->tot_warned = true;
		sm->view.tot_warning = true;
		changed(sm);
		beep(sm, BEEP_TOT_WARN);
	}
}

// Whether the talk permit sounds on the speaker (DMR, and before keying FM, P25 and NXDN on a board that can't play it
// on air): the radio's own tone when the setting is the default (and the
// talk permit is on), else the start of transmission tone's sequence when it is set to sound there
__attribute__((unused)) static bool permit_local(const radio_sm_t *sm)
{
	return sig_out(sm, SIG_EV_BEGIN) == SIG_OUT_DEFAULT ? sm->set.talk_permit : sig_local_on(sm, SIG_EV_BEGIN);
}

#if CONFIG_DMR || CONFIG_AIR
static void permit_play(radio_sm_t *sm, uint8_t b)
{
	if (sm->view.ch.no_beep || !permit_local(sm)) {
		return;
	}
	if (sig_out(sm, SIG_EV_BEGIN) == SIG_OUT_DEFAULT) {
		beep(sm, b);
	} else {
		sig_local(sm, SIG_EV_BEGIN);
	}
}
#endif

// Whether the talk permit sounds before keying on this channel: the board can't play it on air, and it is on
__attribute__((unused)) static bool permit_before_key(const radio_sm_t *sm)
{
	return CONFIG_BEEP && (board.caps & CAP_BEEP_NOT_ON_AIR) != 0 && permit_local(sm) && !sm->view.ch.no_beep;
}

// How long PTT may wait for the talk permit: the radio's own tone, or the start tone's sequence when it is set
__attribute__((unused)) static uint32_t permit_hold_max(const radio_sm_t *sm)
{
#if CONFIG_SIG_TONES
	if (sig_out(sm, SIG_EV_BEGIN) != SIG_OUT_DEFAULT) {
		return SIG_MAX_MS + 100u;
	}
#else
	(void)sm;
#endif
	return PERMIT_HOLD_MAX_MS;
}

// FM: the start tone set to the speaker plays before the radio keys on a board that can't sound it on air (a
// radio that mutes its speaker as the transmitter comes up, so a tone at the key was heard only now and then)
__attribute__((unused)) static bool fm_begin_early(const radio_sm_t *sm)
{
	// A board with a sidetone hears a start tone that also goes on air through it (lead_side): only a speaker-only
	// tone plays early there. A board that mutes its speaker can have a sidetone too, so excluding every sidetone
	// board left its tone at the key
	uint8_t out = sig_out(sm, SIG_EV_BEGIN);
	return CONFIG_SIG_TONES && permit_before_key(sm) && out != SIG_OUT_DEFAULT && !sm->host_audio &&
	       !(board.radio->tx_tone_side != NULL && sig_out_air(out, SIG_EV_BEGIN));
}

// --- DMR: the call stack on DMR channels (core/dmr/call), voice through core/dmr/ambe ---
#if CONFIG_DMR
static void add_name(radio_sm_t *sm, const contact_t *c)
{
	if (sm->name_count >= RADIO_NAMES_MAX || c->name[0] == '\0') {
		return;
	}
	radio_name_t *n = &sm->names[sm->name_count++];
	n->id = c->id;
	n->group = c->type != CONTACT_PRIVATE;
	memcpy(n->name, c->name, sizeof(n->name));
}

// A name for an ID: the channel's contacts (talk target, listen list), then the lookup cache, then every codeplug
// contact and, for a private ID, the DMR ID database (both read from flash once per ID, the answer cached, "" too)
static void find_name_in(radio_sm_t *sm, uint32_t id, bool group, bool no_db, char *out);

static void find_name(radio_sm_t *sm, uint32_t id, bool group, char *out)
{
	find_name_in(sm, id, group, false, out);
}

// The name of a call's caller: on a Connect Plus (SaiaNet), Capacity Plus or XPT system only the codeplug's contacts, not the DMR ID
// database, whose unit IDs are other systems' (GPL fork, N2UGS): the call is named by its talkgroup, RadioReference's
static void find_caller(radio_sm_t *sm, uint32_t id, char *out)
{
	bool cp = false;
#if CONFIG_DMR_TRUNK
	cp = sm->t3_on && (t3s.cfg.opts & (T3_OPT_CONNECT_PLUS | T3_OPT_CAPACITY_PLUS | T3_OPT_XPT)) != 0;
#endif
	find_name_in(sm, id, false, cp, out);
}

static void find_name_in(radio_sm_t *sm, uint32_t id, bool group, bool no_db, char *out)
{
	out[0] = '\0';
	if (id == 0) {
		return;
	}
	for (uint8_t i = 0; i < sm->name_count; i++) {
		if (sm->names[i].id == id && sm->names[i].group == group) {
			memcpy(out, sm->names[i].name, CODEPLUG_NAME_LEN + 1);
			return;
		}
	}
	for (uint8_t i = 0; i < RADIO_LOOKUPS; i++) {
		if (sm->lookups[i].id == id && sm->lookups[i].group == group && sm->lookups[i].no_db == no_db) {
			memcpy(out, sm->lookups[i].name, CODEPLUG_NAME_LEN + 1);
			return;
		}
	}
	radio_name_t *n = &sm->lookups[sm->lookup_next];
	sm->lookup_next = (uint8_t)((sm->lookup_next + 1u) % RADIO_LOOKUPS);
	n->id = id;
	n->group = group;
	n->no_db = no_db;
	n->name[0] = '\0';
	contact_t c;
	w2_call_sys = w2_sys_of(&sm->view.ch);	// W2WFP (w2wfp.md 28): a trunked system's contacts name its calls only
	if (w2_contact_find(id, group, 1u, &c)) {	// W2WFP: a DMR call names a DMR contact or one of any mode (1: DMR)
		memcpy(n->name, c.name, sizeof(n->name));
	} else if (!group && id_range_name(id, n->name)) {
		// N2UGS: the user's ID range names it, before the DMR ID database
	} else if (!group && !no_db) {
		char text[DMR_IDDB_TEXT_MAX + 1];
		if (dmr_iddb_lookup(id, text, sizeof(text))) {
			memcpy(n->name, text, CODEPLUG_NAME_LEN);
			n->name[CODEPLUG_NAME_LEN] = '\0';
		}
	}
	memcpy(out, n->name, CODEPLUG_NAME_LEN + 1);
}

// One contact of the channel's RX group list (codeplug_listen_list_each): its talkgroup heard, its name shown
static bool listen_add(uint16_t idx, void *ctx)
{
	radio_sm_t *sm = ctx;
	contact_t c;
	if (codeplug_contact(idx, &c)) {
		if (c.type != CONTACT_PRIVATE && sm->listen_count < CODEPLUG_LIST_MEMBERS) {
			sm->listen[sm->listen_count++] = c.id;
		}
		add_name(sm, &c);
	}
	return true;
}

// The channel's talk target and listen list from the codeplug contacts, with their names for the screens
static void dmr_load_channel(radio_sm_t *sm)
{
	const channel_t *ch = &sm->view.ch;
	contact_t c;
	sm->name_count = 0;
	sm->listen_count = 0;
	sm->talk_id = 9;		// no contact: local talkgroup 9, the usual default
	sm->talk_private = false;
	sm->talk_ts = 0;
	if (sm->manual && (sm->manual_vfo != sm->view.vfo || sm->manual_ch != sm->view.channel_number)) {
		sm->manual = false;	// a chosen target lasts as long as its channel (temporary state, docs/ux)
	}
	if (sm->one_shot && (sm->view.vfo || sm->one_shot_ch != sm->view.channel_number)) {
		sm->one_shot = false;		// and a one-shot target
	}
	if (sm->view.vfo) {
		// The VFO's own target, kept with its other settings. It has no RX group list, so it hears its talkgroup,
		// all call and private calls to us, plus everything with digital monitor (docs/spec/dmr-voice.md 2)
		if (sm->vfo_talk_id != 0) {
			sm->talk_id = sm->vfo_talk_id;
			sm->talk_private = sm->vfo_talk_private;
		}
		return;
	}
	uint16_t talk = codeplug_channel_talk_contact(ch);
	if (talk != 0 && codeplug_contact(talk, &c)) {
		sm->talk_id = c.id;
		sm->talk_private = c.type == CONTACT_PRIVATE;
		sm->talk_ts = c.timeslot;
		add_name(sm, &c);
	}
	if (ch->listen_list != 0) {
		(void)codeplug_listen_list_each(ch->listen_list, listen_add, sm);	// N2UGS: the whole chain
	}
}

#if CONFIG_DMR_PRIVACY
static dmrPrivacyKey_t privacy_key;	// the call stack's privacy hook context (radio task only)
#endif
#if CONFIG_DMR_PRIVACY && CONFIG_AIR_AES
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_records.h"
#include "dmr/dmrAes.h"
#include "crypto/aes256.h"
static uint8_t dmr_cipher_key[AES256_KEY_BYTES];	// the call stack points here (radio task only)
#endif

// Hang time (ms) as the call stack's reply window (whole seconds, rounded up); 0 keeps the stack's default
static uint8_t hang_s(uint16_t ms, uint8_t dflt)
{
	if (ms == 0) {
		return dflt;
	}
	uint32_t s = (ms + 999u) / 1000u;
	return (uint8_t)(s > 30u ? 30u : s);
}

// Longest our DMR end tone waits for the audio path to open after the transmission (the engine's last burst)
#define DMR_END_WAIT_MS		400u


// Digital monitor on now: latched on this channel, or carried by a zone or VFO scan started with it on, so every
// stop hears every talkgroup and a call on any of them holds the scan (#595)
static bool hear_all_on(const radio_sm_t *sm)
{
#if CONFIG_SCAN
	if (sm->scan_hear_all && scan_on(&sm->scan) && sm->scan.kind != SCAN_DUAL) {
		return true;
	}
#endif
	return sm->hear_all_latch;
}

static void dmr_configure(radio_sm_t *sm)
{
	const channel_t *ch = &sm->view.ch;
	dmr_call_config_t cfg;
	dmr_call_config_default(&cfg);
	cfg.own_id = ch->dmr_id != 0 ? ch->dmr_id : sm->own_id;
	cfg.cc = ch->color_code & 0x0Fu;
	// The talk target: a one-shot target (the focused row PTT went to), else one chosen for now, else the channel's.
	// A timeslot chosen for now beats a contact's timeslot override
	uint8_t ts_override = sm->one_shot ? 0 : sm->manual ? sm->manual_ts : sm->talk_ts;
	if (sm->temp_ts != 0) {
		ts_override = sm->temp_ts;
	}
	cfg.ts = ts_override != 0 ? ts_override : (ch->timeslot == 2 ? 2 : 1);
	cfg.rmo = ch->tx_hz != 0 && ch->rx_hz != ch->tx_hz && !ch->dmo;
#if CONFIG_MONITOR_SCAN
	// A monitor channel is RX only. Probe base-station and direct sync separately.
	if (ch->vfo_digital & CODEPLUG_MONITOR_PROBE) {
		cfg.rmo = (ch->vfo_digital & 3u) == VFO_VARIANT_FIRST;
		cfg.recheck_headers = sm->monitor_session.owns_rx; // pass flagged headers to the RX-only probe
	}
#endif
#if CONFIG_SFR
	// A user of a single frequency repeater: the inbound slot and its sync, the copies heard (sfr.md 4)
	sfrConfig_t sc;
	sm->view.dmr.sfr_role = radio_sfr_channel(ch, &sc);
	sm->view.dmr.sfr_inbound = sc.inboundSlot;
	if (sfrRoleIsUser(sm->view.dmr.sfr_role) && !cfg.rmo) {
		cfg.sfr_user = true;
		radio_sfr_user(&sc, &cfg.ts, &cfg.tx_sync, &cfg.rx_sync, &cfg.cc2);
		cfg.sfr_rx = sm->set.sfr_rx;
	}
#endif
	cfg.talk_target.id = sm->one_shot ? sm->one_shot_id : sm->manual ? sm->manual_id : sm->talk_id;
	cfg.talk_target.private_call = sm->one_shot ? sm->one_shot_private : sm->manual ? sm->manual_private :
		sm->talk_private;
	cfg.listen.hear_all = sm->view.monitor || hear_all_on(sm);
	// Digital monitor hears everything on the frequency: any color code, either timeslot (dmr-voice.md 1)
	cfg.listen.any_cc = cfg.listen.both_ts = cfg.listen.hear_all;
	cfg.listen.groups = sm->listen;
	cfg.listen.group_count = sm->listen_count;
	// The channel's TX time-out when it has one, else the radio's
	cfg.tot_s = sm->view.tot_s;	// apply_tot: the channel's, else the radio's
	if (sm->set.reply_s <= 30u) {
		cfg.reply_window_s = cfg.reply_window_private_s = sm->set.reply_s;	// the radio's setting
	} else {
		cfg.reply_window_s = hang_s(sm->group_hang_ms, cfg.reply_window_s);
		cfg.reply_window_private_s = hang_s(sm->private_hang_ms, cfg.reply_window_s);
	}
	sm->win_group_s = cfg.reply_window_s;
	sm->win_private_s = cfg.reply_window_private_s != 0 ? cfg.reply_window_private_s : cfg.reply_window_s;
#if CONFIG_DMR_GPS
	// The channel's own position setting for its timeslot (the codeplug): GPS Info in its calls with the radio-wide
	// setting off too
	sm->view.dmr.gps_tx_channel = !sm->view.vfo &&
		(ch->alias_tx & (cfg.ts == 2 ? CODEPLUG_ALIAS_TS2_GPS : CODEPLUG_ALIAS_TS1_GPS)) != 0;
#endif
	bool alias = false;
#if CONFIG_DMR_TALKER_ALIAS
	alias = sm->radio_name[0] != '\0' && !sm->view.vfo &&
		(ch->alias_tx & (cfg.ts == 2 ? CODEPLUG_ALIAS_TS2_TEXT : CODEPLUG_ALIAS_TS1_TEXT)) != 0;
	if (alias) {
		memcpy(cfg.tx_alias, sm->radio_name, sizeof(sm->radio_name));
		cfg.tx_alias_format = DMR_TA_ISO8;
	}
#endif
	bool privacy = false;
#if CONFIG_DMR_PRIVACY
	privacy_key.type = (dmrPrivacyType_t)sm->privacy_type;
	privacy_key.key = sm->privacy_key;
	if (sm->view.vfo) {
		if (ch->vfo_digital & VFO_DIG_DMR_OFF)
			privacy_key.type = DMR_PRIVACY_OFF;
		else if (ch->vfo_digital & VFO_DIG_DMR_AES128)
			privacy_key = (dmrPrivacyKey_t){ DMR_PRIVACY_AES128, ch->dmr_privacy_key };
		else if (ch->dmr_privacy_key != 0)
			privacy_key = (dmrPrivacyKey_t){ DMR_PRIVACY_AES256, ch->dmr_privacy_key };
	} else if (ch->kind == CODEPLUG_KIND_NONE && ch->dmr_privacy != CP_DMR_PRIV_DEFAULT) {
		static const dmrPrivacyType_t types[] = {
			[CP_DMR_PRIV_AES] = DMR_PRIVACY_AES256, [CP_DMR_PRIV_BASIC] = DMR_PRIVACY_MOTOROLA_BP,
			[CP_DMR_PRIV_ENHANCED] = DMR_PRIVACY_MOTOROLA_EP, [CP_DMR_PRIV_OFF] = DMR_PRIVACY_OFF,
			[CP_DMR_PRIV_AES128] = DMR_PRIVACY_AES128,
		};
		if (ch->dmr_privacy <= CP_DMR_PRIV_AES128)
			privacy_key = (dmrPrivacyKey_t){ types[ch->dmr_privacy], ch->dmr_privacy_key };
	}
	privacy = privacy_key.type != DMR_PRIVACY_OFF;
	if (privacy) {
		cfg.tx_fid = dmrPrivacyFID(privacy_key.type, cfg.tx_fid);
		cfg.tx_svc = dmrPrivacyServiceOptions(privacy_key.type, cfg.tx_svc);
		if (privacy_key.type < DMR_PRIVACY_AES256 && dmrPrivacyKeyIsValid(privacy_key.type, privacy_key.key)) {
			cfg.privacy = dmrPrivacyCallHook;
			cfg.privacy_ctx = &privacy_key;
			cfg.privacy_profile = (uint32_t)privacy_key.type << 16 | privacy_key.key;
			cfg.basic_ras = privacy_key.type == DMR_PRIVACY_MOTOROLA_BP;
		}
	}
#if CONFIG_AIR_AES
	static const uint8_t algs[] = {
		[DMR_PRIVACY_AES256] = DMR_AES_ALG,
		[DMR_PRIVACY_AES128] = DMR_AES128_ALG,
		[DMR_PRIVACY_MOTOROLA_EP] = DMR_ARC4_ALG,
	};
	cfg.cipher_alg = algs[privacy_key.type];
	if (cfg.cipher_alg != 0) {
		cfg.cipher_kid = (uint8_t)privacy_key.key;
		unsigned n = dmrVoiceCipherKeyBytes(cfg.cipher_alg);
		if (cfg.cipher_kid && codeplug_traffic_key(CODEPLUG_SYSTEM_NONE, cfg.cipher_alg, cfg.cipher_kid, dmr_cipher_key, n) == (int)n)
			cfg.cipher_key = dmr_cipher_key;
	}
#endif
#endif
#if CONFIG_DMR_EMERGENCY
	// In emergency: every call carries the emergency service option, goes to the emergency target, and doesn't wait
	// for a busy channel (docs/spec/dmr-emergency.md 3)
	if (dmr_emergency_in_progress()) {
		uint32_t id;
		bool priv;
		dmr_emergency_target(&id, &priv);
		if (id != 0) {
			cfg.talk_target.id = id;
			cfg.talk_target.private_call = priv;
		}
		cfg.tx_svc |= DMR_SVC_EMERGENCY;
		cfg.access = DMR_ACCESS_IMPOLITE;
	}
	sm->em_cfg_serial = dmr_emergency_config_serial();
#endif
	if (permit_before_key(sm)) {
		cfg.permit_hold_ms = PERMIT_HOLD_MIN_MS;
#if CONFIG_SIG_TONES
		if (sig_local_on(sm, SIG_EV_BEGIN))
			cfg.permit_max_ms = SIG_MAX_MS + 100u;
#endif
		cfg.permit_busy = permit_busy;
	}
#if CONFIG_DMR_TRUNK
	// A trunked system: both slots on the control channel; on a payload channel the engine chose the call, so it
	// plays whatever its talkgroup, and PTT talks to it
	if (sm->t3_on) {
		cfg.own_id = t3s.cfg.own_id;	// the system's ID: calls to it, and the source of ours
		cfg.both_slots = sm->t3_both;
		cfg.xpt = t3_ms_is_xpt(&t3m);
		cfg.capplus = t3_ms_is_cap(&t3m) && !cfg.xpt;
		cfg.recheck_headers = sm->t3_recheck && (t3s.cfg.opts & T3_OPT_LISTEN_ONLY);
		// Digital monitor follows every grant (t3_monitor), not every burst: the call plays on its own slot and the
		// system's color code, while the other slot carries another call
		cfg.listen.any_cc = cfg.listen.both_ts = false;
		if (t3m.state == T3_FOLLOW) {
			const t3_call_t *c = &t3m.call;
			cfg.listen.hear_all = true;
			cfg.talk_target.private_call = !c->group;
			cfg.talk_target.id = c->group || c->src == cfg.own_id ? c->dst : c->src;
			// 361-2 5.3.2.1, 5.3.3.1: a broadcast or all-call says so in its LC, whatever grant came back (a
			// TV_GRANT to an all-unit ID is one too, table 7.11)
			if (c->ours && (c->op == T3_OP_BTV_GRANT || (c->group && c->dst >= T3_ID_ALLMSIDL))) {
				cfg.tx_svc |= DMR_SVC_BROADCAST;
			}
		}
		cfg.reply_window_s = cfg.reply_window_private_s = 0;
	}
#endif
	dmr_call_configure(&cfg);
#if CONFIG_SIG_TONES
	sm->dmr_end_wait = false;	// a pending end tone belongs to the channel it was sent on
#endif
	sm->view.dmr.own_id = cfg.own_id;
	// The channel's color code, timeslot and repeater mode in the same update as the channel: dmr_publish copies the
	// stack's own only at the next tick, and a reader between the two (dual watch's snapshot at each hop) would take
	// the old channel's timeslot for the new one
	sm->view.dmr.cc = cfg.cc;
	sm->view.dmr.ts = cfg.ts;
	sm->view.dmr.rmo = cfg.rmo;
	sm->view.dmr.hear_all = cfg.listen.hear_all;
	sm->view.dmr.hear_all_latch = hear_all_on(sm);
	sm->view.dmr.one_shot = sm->one_shot;
	sm->view.dmr.target_manual = sm->manual;
	// The target with its flags in one update (dmr_publish copies the stack's own at the next tick): a reader never
	// sees the new manual / one-shot flag beside the old target
	sm->view.dmr.target_id = cfg.talk_target.id;
	sm->view.dmr.target_private = cfg.talk_target.private_call;
	find_name(sm, cfg.talk_target.id, !cfg.talk_target.private_call, sm->view.dmr.target_name);
	sm->view.dmr.alias_tx = alias;
	sm->view.dmr.privacy = privacy;
	sm->view.dmr.tx_privacy = cfg.cipher_key != NULL ? RDMR_PRIVACY_CIPHER :
		cfg.privacy != NULL ? RDMR_PRIVACY_BASIC : RDMR_PRIVACY_NONE;
}

// The VFO's talk target (typed, a contact): a setting of the VFO, kept with it, and in force from now on
static void vfo_set_talk(radio_sm_t *sm, uint32_t id, bool private_call)
{
	sm->vfo_talk_id = id;
	sm->vfo_talk_private = private_call;
	sm->talk_id = id;
	sm->talk_private = private_call;
	sm->one_shot = false;		// an explicit choice replaces a one-shot or call back target
	sm->manual = false;
	if (sm->dmr_running) {
		dmr_configure(sm);
		sm->dmr_serial = dmr_call_view()->serial - 1u;	// publish the new target at the next tick
	}
	changed(sm);
}

// A talk target (typed, a contact, a call back): reconfigures the stack, which ends the reply window. On a channel
// it is for now; in the VFO a typed or picked one (keep) is the VFO's own target, a call back is for now
static void dmr_set_manual(radio_sm_t *sm, uint32_t id, bool private_call, uint8_t ts, bool keep)
{
	if (id == 0 || id > DMR_ID_MAX) {
		return;
	}
	if (sm->view.vfo && keep) {
		if (CONFIG_VFO_DMR) {
			vfo_set_talk(sm, id, private_call);
		}
		return;
	}
	if (sm->view.ch.mode != RADIO_MODE_DMR) {
		return;
	}
	sm->one_shot = false;		// an explicit choice replaces a one-shot target
	sm->manual = true;
	sm->manual_id = id;
	sm->manual_private = private_call;
	sm->manual_ts = ts;
	sm->manual_ch = sm->view.channel_number;
	sm->manual_vfo = sm->view.vfo;
	if (sm->dmr_running) {
		dmr_configure(sm);
		sm->dmr_serial = dmr_call_view()->serial - 1u;	// publish the new target at the next tick
	}
#if CONFIG_DMR_TRUNK
	t3_follow(sm);		// N2UGS: on a listen-only trunked channel, the one talkgroup followed
#endif
	changed(sm);
}

// The stack follows a change of the channel's DMR settings (temporary color code, timeslot, hear all)
static void dmr_reconfigure(radio_sm_t *sm)
{
	if (sm->dmr_running) {
		dmr_configure(sm);
		sm->dmr_serial = dmr_call_view()->serial - 1u;	// publish at the next tick
	}
	changed(sm);
}

// Digital monitor (the hear all latch: every talkgroup on the slot and color code) on or off, for this channel, and
// during a scan for the rest of the scan (RREQ_DMR_HEAR_ALL, and the monitor key's press on DMR)
static void set_hear_all_latch(radio_sm_t *sm, bool on)
{
#if CONFIG_SCAN
	// The setting can change while a zone scan is on an FM channel. Apply it at the next digital stop.
	if (sm->scan.kind == SCAN_ZONE && sm->view.ch.mode == RADIO_MODE_FM) {
		sm->scan_hear_all = on;
		return;
	}
#endif
	if (on == hear_all_on(sm)) {
		return;
	}
	sm->hear_all_latch = on;
	sm->scan_hear_all = on;
	sm->latch_ch = sm->view.channel_number;
	sm->latch_vfo = sm->view.vfo;
	sm->view.dmr.hear_all_latch = on;
	dmr_reconfigure(sm);
#if CONFIG_AIR
	if (air_mode(sm->view.ch.mode)) {
		sm->view.dmr.hear_all = on;
		air_apply(sm);		// P25, NXDN and YSF: every NAC, RAN or DG-ID and every call, as the engine's squelch
	}
#endif
}

// A timeslot for now (RREQ_DMR_TS). The slot the radio would use without it (a contact's override, else the
// channel's) clears it again
static void dmr_set_timeslot(radio_sm_t *sm, int32_t ts, bool busy)
{
	if (sm->view.ch.mode != RADIO_MODE_DMR || (ts != 1 && ts != 2)) {
		return;
	}
	if (busy) {
		// A data burst list (ARS after a slot change, a position) is not the user's transmission: the change waits
		// for its end instead of being lost (a TS2 call went out on TS1, 2026-10-27)
		if (sm->view.state == RS_TX && sm->tx_no_ptt && !sm->hotspot) {
			sm->ts_pending = (uint8_t)ts;
		}
		return;
	}
	sm->ts_pending = 0;
	if (sm->view.vfo) {
		// The VFO's own slot, not a temporary change
		if (ts != sm->view.ch.timeslot) {
			sm->view.ch.timeslot = (uint8_t)ts;
			sm->vfo_ch.timeslot = (uint8_t)ts;
			dmr_reconfigure(sm);
		}
		return;
	}
	uint8_t over = sm->one_shot ? 0 : sm->manual ? sm->manual_ts : sm->talk_ts;
	uint8_t natural = over != 0 ? over : (sm->base_ts == 2 ? 2 : 1);
	uint8_t want = ts == natural ? 0 : (uint8_t)ts;
	if (want == sm->temp_ts) {
		return;
	}
	sm->temp_ts = want;
	sm->view.ch.timeslot = want != 0 ? want : sm->base_ts;
	set_temporary(sm);
	dmr_reconfigure(sm);
}

#if CONFIG_SFR
// The repeater role lets go of the modem and the keying
static void sfr_rpt_end(radio_sm_t *sm)
{
	if (!sm->sfr_rpt) {
		return;
	}
	radio_sfr_stop();
	if (sm->dmr_keyed) {
		sm->dmr_keyed = false;
		board.radio->tx_off();
	}
	sm->sfr_rpt = false;
	sm->view.dmr.sfr_rpt = false;
	sm->view.dmr.sfr_keyed = false;
	sm->view.dmr.sfr_busy = false;
}

// The repeater role waits while the radio may not transmit (TX inhibit, the battery, the band) and while a scan or dual
// watch runs: they visit the channel to listen, and their activity check reads the call stack
static bool sfr_rpt_wait(radio_sm_t *sm)
{
#if CONFIG_SCAN
	if (scan_on(&sm->scan)) {
		return true;
	}
#endif
	return tx_check(sm) != TXDENY_NONE;
}

#if CONFIG_SFR_CWID
#define SFR_RPT_RESUMING(sm)	((sm)->cw_sfr)	// back from its CW ID: the same role, its counters carry on
#else
#define SFR_RPT_RESUMING(sm)	false
#endif

// A channel whose SFR role is a repeater: the runner takes the modem instead of the call stack, and the keying is armed
// on the channel's frequency for the modem's per-burst keying, as in hotspot mode. Not while it must wait (sfr_rpt_wait),
// or when the board won't key: then the channel is an ordinary one. False: the call stack's channel
static bool sfr_rpt_begin(radio_sm_t *sm)
{
	static const subtone_t none = { TONE_NONE, 0 };
	const channel_t *ch = &sm->view.ch;
	sfrConfig_t sc;

	sm->view.dmr.sfr_role = radio_sfr_channel(ch, &sc);
	sm->view.dmr.sfr_inbound = sc.inboundSlot;
	sfr_rpt_end(sm);
	sm->sfr_denied = false;
	if (!sfrRoleIsRepeater(sm->view.dmr.sfr_role) || board.dmr == NULL) {
		return false;
	}
	if (sfr_rpt_wait(sm)) {
		sm->sfr_denied = true;	// radio_sm_tick starts the role once it may
		return false;
	}
	if (sm->dmr_running) {
		dmr_call_ptt(false);
		dmr_call_stop();
		ambeVoiceStop();
		sm->dmr_running = false;
	}
	if (!radio_sfr_start(board.dmr, &sc, sm->set.rpt_beacon ? sm->set.roam_beacon_s : 0, sm->set.roam_beacon_len_s,
			     SFR_RPT_RESUMING(sm), 0)) {	// the beacon schedule starts at the first poll
		return false;
	}
	sm->dmr_keyed = key_tx(sm, ch->tx_hz, RADIO_BW_12K5, sm->view.power, &none);
	if (!sm->dmr_keyed) {
		radio_sfr_stop();	// the board refused the keying: no repeater that can't send
		return false;
	}
#if CONFIG_SFR_CWID
	if (!sm->cw_sfr) {
		memset(&sm->cwid, 0, sizeof(sm->cwid));	// a new role (not back from its ID): the first ID after its first
	}						// transmission
#endif
	sm->sfr_rpt = true;
	sm->view.dmr.sfr_rpt = true;
	sm->view.dmr.active = false;
	return true;
}
#endif

// On a DMR channel, after set_mode(DMR) and rx(): configure, and start the stack if it isn't running
static void dmr_begin(radio_sm_t *sm)
{
	if (sm->dmr_killed) {
		sm->view.dmr.active = false;	// killed (6.4.10.0): no DMR at all, conventional or trunked, PTT denied
		return;
	}
#if CONFIG_SFR
	if (sfr_rpt_begin(sm)) {
		return;
	}
#endif
	// A new frequency with the stack running: the receiver drops the slot timing it took on the last one and searches
	// again. Without it a modem may keep that timing and decode nothing from another transmitter until its own stale
	// restart, 390-600 ms later: longer than a scan's dwell (gotchas 17.2). A start (set_mode) searches anyway
	if (sm->dmr_running && sm->dmr_rx_hz != sm->view.ch.rx_hz) {
		board.dmr->rx_restart();
	}
	sm->dmr_rx_hz = sm->view.ch.rx_hz;
	dmr_load_channel(sm);
	dmr_configure(sm);
	if (!sm->dmr_running && board.dmr != NULL) {
		sm->dmr_running = dmr_call_start();
	}
	sm->view.dmr.active = sm->dmr_running;
	sm->dmr_serial = dmr_call_view()->serial - 1u;	// copy the stack's view at the next tick
}

// A split or color code change in the VFO, whose SFR role reads both (radio_sfr_channel): the role is looked at again,
// so a repeater stops on a split and starts on one frequency, and takes a new color code
static void dmr_reconfigure_sfr(radio_sm_t *sm)
{
#if CONFIG_SFR
	if (sm->view.vfo && sm->view.ch.mode == RADIO_MODE_DMR && (sm->sfr_rpt || sm->view.ch.sfr_flag1 != 0)) {
		dmr_begin(sm);
		changed(sm);
		return;
	}
#endif
	dmr_reconfigure(sm);
}

// Leaving DMR (or into hotspot mode): drop any transmission, stop the stack and the PCM stream
static void dmr_end(radio_sm_t *sm)
{
#if CONFIG_AIR
	air_stop(sm);
#endif
#if CONFIG_SFR
	sfr_rpt_end(sm);
#endif
	dmr_call_ptt(false);
#if CONFIG_BEEP
	sm->dmr_roger_pending = false;
#endif
	dmr_call_stop();
	ambeVoiceStop();
	if (sm->dmr_keyed) {
		sm->dmr_keyed = false;
		board.radio->tx_off();
	}
	sm->dmr_running = false;
#if CONFIG_SFR
	sm->view.dmr.sfr_role = SFR_ROLE_OFF;	// no role in force outside DMR (the VFO keeps its stored one in FM)
	sm->view.dmr.sfr_inbound = 0;
#endif
	sm->manual = false;		// a chosen talk target ends with the channel
	sm->view.dmr.target_manual = false;
	sm->one_shot = false;
	sm->view.dmr.one_shot = false;
	sm->hear_all_latch = false;	// and so does the hear all latch
	sm->view.dmr.hear_all_latch = false;
	sm->view.dmr.hear_all = sm->view.monitor;
	memset(&sm->view.dmr.call, 0, sizeof(sm->view.dmr.call));
	sm->view.dmr.active = false;
	sm->view.dmr.state = RDMR_IDLE;
	sm->view.dmr.reply_active = false;
	sm->view.dmr.alias[0] = '\0';
}

static uint8_t dmr_deny_reason(uint8_t err)
{
	switch (err) {
	case DMR_TX_ERR_BUSY: return TXDENY_BUSY;
	case DMR_TX_ERR_NO_REPEATER: return TXDENY_NO_REPEATER;
	case DMR_TX_ERR_REJECTED:
	case DMR_TX_ERR_STALLED: return TXDENY_REJECTED;	// stalled: the modem never sent a burst
	case DMR_TX_ERR_TIMEOUT: return TXDENY_TIMEOUT;
	case DMR_TX_ERR_CEASED: return TXDENY_CEASED;
	default: return TXDENY_NO_DMR;
	}
}

static bool dmr_tx_phase(uint8_t phase)
{
	return phase == DMR_CALL_PHASE_TX_ACCESS || phase == DMR_CALL_PHASE_TX_WAKEUP ||
		phase == DMR_CALL_PHASE_TX_VOICE || phase == DMR_CALL_PHASE_TX_ENDING || phase == DMR_CALL_PHASE_TX_DATA ||
		phase == DMR_CALL_PHASE_TX_PERMIT;
}

#if CONFIG_DMR_GPS
// Our position for DMR GPS Info (docs/spec/dmr-voice.md): the position service's (GPS, host, fixed). send: the
// "send position in DMR calls" setting
static bool own_position(int32_t *lat, int32_t *lon, uint32_t *err_m, bool *send, uint32_t now_ms)
{
#if CONFIG_POSITION
	return position_now(lat, lon, err_m, send, now_ms);
#else
	(void)lat;
	(void)lon;
	(void)err_m;
	(void)now_ms;
	*send = false;
	return false;	// built without a position source
#endif
}

// At PTT: our GPS Info for this transmission, or none. It goes out when the radio-wide setting or the channel's own
// (the codeplug) asks for it
static void dmr_gps_tx(const radio_sm_t *sm, uint32_t now_ms)
{
	int32_t lat, lon;
	uint32_t err_m;
	bool send;
	if (own_position(&lat, &lon, &err_m, &send, now_ms) && (send || sm->view.dmr.gps_tx_channel)) {
		dmr_gps_t g = { .err = dmr_gps_err_code(err_m), .lat = lat, .lon = lon };
		dmr_call_set_tx_gps(&g);
	} else {
		dmr_call_set_tx_gps(NULL);
	}
}
#endif

static void copy_call(radio_sm_t *sm, const dmr_caller_t *c, radio_dmr_call_t *out, uint32_t now_ms)
{
	out->src = c->src;
	out->dst = c->dst;
	out->group = c->group;
	out->to_us = c->to_us;
	out->encrypted = c->encrypted;
	out->emergency = c->emergency;
	out->pi_header = c->pi_header;
	find_caller(sm, c->src, out->src_name);
	find_name(sm, c->dst, c->group, out->dst_name);
	out->gps_valid = false;
	out->gps_range = false;
#if !CONFIG_DMR_GPS
	(void)now_ms;
#else
	if (c->gps_valid) {
		int32_t lat, lon;
		uint32_t err_m;
		bool send;
		out->gps_valid = true;
		out->gps_err = c->gps.err;
		out->gps_lat = c->gps.lat;
		out->gps_lon = c->gps.lon;
		if (own_position(&lat, &lon, &err_m, &send, now_ms)) {
			out->gps_range = true;
			dmr_gps_range(lat, lon, c->gps.lat, c->gps.lon, &out->gps_dist_m, &out->gps_bearing);
		}
	}
#endif
}

// The stack's view into radio_view_t.dmr
static void dmr_publish(radio_sm_t *sm, uint32_t now_ms)
{
	const dmr_call_view_t *cv = dmr_call_view();
	radio_dmr_view_t *d = &sm->view.dmr;
	if (cv->serial == sm->dmr_serial) {
		return;
	}
	sm->dmr_serial = cv->serial;
	switch (cv->phase) {
	case DMR_CALL_PHASE_RX_VOICE: d->state = RDMR_RX; break;
	case DMR_CALL_PHASE_RX_BUSY: d->state = RDMR_RX_OTHER; break;
	case DMR_CALL_PHASE_TX_ACCESS:
	case DMR_CALL_PHASE_TX_WAKEUP: d->state = RDMR_TX_WAIT; break;
	case DMR_CALL_PHASE_TX_VOICE: d->state = RDMR_TX; break;
	case DMR_CALL_PHASE_TX_ENDING: d->state = RDMR_TX_ENDING; break;
	case DMR_CALL_PHASE_TX_DATA: d->state = RDMR_TX_DATA; break;
	case DMR_CALL_PHASE_TX_PERMIT: d->state = RDMR_TX_PERMIT; break;
	default: d->state = RDMR_IDLE; break;
	}
	d->codec = sm->codec;
	d->rx_decrypt = cv->rx_decrypt;
	d->rx_privacy_blocked = cv->rx_privacy_blocked;
	d->cc = cv->cc;
	d->ts = cv->ts;
	d->rx_cc = cv->rx_cc;
	d->rx_ts = cv->rx_ts;
	d->rmo = cv->rmo;
	d->repeater_up = cv->repeater_up;
	d->target_id = cv->tx_target.id;
	d->target_private = cv->tx_target.private_call;
	find_name(sm, d->target_id, !d->target_private, d->target_name);
	d->reply_active = cv->reply_active;
	d->reply_s = cv->reply_s;
	d->one_shot = sm->one_shot;
#if CONFIG_DMR_EMERGENCY
	bool emergency = cv->caller.emergency;
#if CONFIG_DMR_TRUNK
	// Trunked: the grant's Emergency flag too (table 7.11), should a site's voice LC lose its option bit
	emergency |= sm->t3_on && t3m.state == T3_FOLLOW && t3m.call.emergency && !t3m.call.ours;
#endif
	if (d->state == RDMR_RX && emergency) {
		dmr_emergency_heard(DMR_EMERGENCY_ALERT_CALL, cv->caller.src, cv->caller.dst, cv->caller.group, cv->call_start_ms);
	}
#endif
	if (d->state != RDMR_IDLE) {
		copy_call(sm, &cv->caller, &d->call, now_ms);
		d->late_entry = cv->caller.late_entry;
#if CONFIG_DMR_TALKER_ALIAS
		memcpy(d->alias, cv->caller.alias, sizeof(d->alias));
		d->alias[RADIO_ALIAS_MAX] = '\0';
#else
		d->alias[0] = '\0';
#endif
	}
	if (cv->rssi_dbm != 0 || d->state == RDMR_RX || d->state == RDMR_RX_OTHER) {
		d->rssi_dbm = cv->rssi_dbm;	// an RX call without a modem level gets the held one at the next poll
	}
	d->call_ms = cv->call_ms;
	if (cv->last_heard_ms != 0) {
		copy_call(sm, &cv->last_heard, &d->last, now_ms);
		d->last_ms = cv->last_heard_ms;
	}
	d->underruns = cv->tx_underruns;
	changed(sm);
}

// Follow the stack: release the board's TX arming once the stack is off the air (after the modem's TX done), PTT
// refusals, TX while the stack sends without PTT, the RX state from the calls and data heard
static void dmr_follow(radio_sm_t *sm, uint32_t now_ms)
{
	const dmr_call_view_t *cv = dmr_call_view();
	bool tx = dmr_tx_phase(cv->phase);

	if (cv->wake_sent != sm->wake_seen) {
		sm->wake_seen = cv->wake_sent;
		sm->wake_led = true;	// a wake-up burst just went out: one blink
		sm->wake_led_ms = now_ms;
	}

	if (sm->dmr_keyed && !tx) {
		sm->dmr_keyed = false;
#if CONFIG_DMR_TRUNK
		if (sm->t3_on) {
			sm->t3_tx_end_ms = now_ms != 0 ? now_ms : 1;	// for the turnaround (t3_tap)
		}
#endif
		// The stack is off the air: the receiver stays as the last burst left it when it can (a reply in our own
		// timeslot comes 30 ms after our terminator; a receive set-up then misses it)
		if (board.radio->dmr_tx_end == NULL || !board.radio->dmr_tx_end()) {
			board.radio->tx_off();
		}
	}
	if (sm->ptt) {
		sm->tx_no_ptt = false;	// the user keyed: that transmission counts
		if (sm->view.tx_auto) {
			sm->view.tx_auto = false;
			changed(sm);
		}
		if (cv->phase == DMR_CALL_PHASE_TX_DENIED && sm->view.state != RS_TX_DENIED) {
			deny(sm, dmr_deny_reason(cv->tx_error));
#if CONFIG_DMR_ROAMING
			if (cv->tx_error == DMR_TX_ERR_NO_REPEATER) {
				roam_trigger(&sm->roam, ROAM_WHY_TX_FAIL);	// the site didn't wake: look for another
			}
#endif
		}
	} else if (tx && !sm->hotspot && sm->view.state != RS_TX && sm->view.state != RS_TX_DENIED) {
		// On the air without PTT: a data burst list (ARS, SMS, a position, the IP gateway) or a roaming probe. The
		// view says TX like a call does, so the strip, the LEDs and everything that asks whether the radio is
		// transmitting see it
		sm->view.state = RS_TX;
		sm->tx_no_ptt = true;
		sm->view.tx_auto = true;
		sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
		sm->view.tx_deny = TXDENY_NONE;
		sm->view.tx_elapsed_ms = 0;
		sm->tx_start_ms = now_ms;
		sm->tot_warned = false;
		sm->view.tot_warning = false;
		changed(sm);
	} else if (sm->view.state == RS_TX && !tx) {
		bool data = sm->view.dmr.state == RDMR_TX_DATA;
		sm->tx_no_ptt = false;
		sm->view.state = RS_IDLE;
		sm->view.tx_deny = TXDENY_NONE;
		changed(sm);
		if (sm->ts_pending != 0) {
			uint8_t ts = sm->ts_pending;
			sm->ts_pending = 0;	// taken or refused now, never left for a later transmission
			dmr_set_timeslot(sm, ts, sm->hotspot);
		}
#if CONFIG_BEEP
		if (sm->dmr_roger_pending && cv->tx_error == DMR_TX_OK) {
			if (sig_out(sm, SIG_EV_END) == SIG_OUT_DEFAULT && sm->set.dmr_roger) {
				beep(sm, BEEP_DMR_ROGER);
#if CONFIG_SIG_TONES
			} else if (sig_local_on(sm, SIG_EV_END)) {
				sm->dmr_end_wait = true;
				sm->dmr_end_ms = now_ms;
#endif
			}
		}
		sm->dmr_roger_pending = false;
#endif
		if (cv->tx_error == DMR_TX_ERR_NO_REPEATER && !data) {	// a data sender hears about its own failure
			// A short press goes on waking the repeater after the release: its failure still gets the deny tone and
			// the deny flash
			beep(sm, BEEP_TX_DENY);
			deny_led_start(sm);
#if CONFIG_DMR_ROAMING
			roam_trigger(&sm->roam, ROAM_WHY_TX_FAIL);
#endif
		}
	}
#if CONFIG_DMR_GPS && CONFIG_APRS_RX
	// A caller's position (ETSI GPS Info) into the APRS station list, once per change of the call view
	if (cv->serial != sm->dmr_serial && cv->phase <= DMR_CALL_PHASE_RX_BUSY && cv->caller.gps_valid) {
		aprs_dmr_heard(cv->caller.src, cv->caller.alias, cv->caller.gps.lat, cv->caller.gps.lon, now_ms);
	}
#endif
	dmr_publish(sm, now_ms);
	if (sm->view.state != RS_TX && sm->view.state != RS_TX_DENIED) {
		bool rx = cv->state == DMR_CALL_STATE_RX;
		if (rx && sm->view.state != RS_RX) {
			sm->view.state = RS_RX;
			changed(sm);
		} else if (!rx && sm->view.state == RS_RX) {
			end_reception(sm, now_ms);
			changed(sm);
		}
	}
	if (sm->view.state == RS_TX) {
		tx_timer(sm, now_ms);
	}
	outputs(sm);

	// Talk permit when the voice goes on air (unless turned off in the settings), call end when a call we played
	// ends (neither on no-beep channels). A board whose beeps can't sound on air plays a short permit before keying
	// instead, in the stack's hold (permit_seq)
	bool early = (board.caps & CAP_BEEP_NOT_ON_AIR) != 0;
	uint8_t permit = permit_sound(sm, early ? BEEP_TX_PERMIT_SHORT : BEEP_TX_PERMIT);
	if (cv->wake_admits != sm->dmr_wake_admits) {
		sm->dmr_wake_admits = cv->wake_admits;
		permit_play(sm, permit);	// a short press: the repeater woke after PTT was let go
	}
	if (cv->permit_seq != sm->dmr_permit_seq) {
		sm->dmr_permit_seq = cv->permit_seq;
		if (permit_before_key(sm)) {
			permit_play(sm, permit);	// the stack holds the key-up until it has played
		}
	}
	uint8_t st = sm->view.dmr.state;
	if (st != sm->dmr_prev_state) {
		if (!sm->view.ch.no_beep) {
			if (st == RDMR_TX && !early) {
				permit_play(sm, permit);
			} else if (sm->dmr_prev_state == RDMR_RX && (st == RDMR_IDLE || st == RDMR_RX_OTHER) &&
				   sm->view.state != RS_TX_DENIED) {	// a refusal's idle: the call plays on
				// The call heard ended: the radio's call end tone, unless the channel free tone is set
				if (sig_out(sm, SIG_EV_IDLE) == SIG_OUT_DEFAULT) {
					beep(sm, BEEP_CALL_END);
				} else if (sig_local_on(sm, SIG_EV_IDLE)) {
					sig_local(sm, SIG_EV_IDLE);
				}
			}
		}
		sm->dmr_prev_state = st;
	}
#if CONFIG_SIG_TONES
	if (sm->dmr_end_wait && sm->view.ch.mode != RADIO_MODE_DMR) {
		sm->dmr_end_wait = false;	// the channel is not DMR any more
	}
	if (sm->dmr_end_wait) {
		const hal_audio_t *a = board.audio;
		bool blocked = a != NULL && a->speaker_blocked != NULL && a->speaker_blocked();
		if (st == RDMR_TX || (!blocked && !sm->dmr_keyed) || now_ms - sm->dmr_end_ms >= DMR_END_WAIT_MS) {
			sm->dmr_end_wait = false;
			if (st != RDMR_TX) {
				sig_local(sm, SIG_EV_END);
			}
		}
	}
#endif
}

// --- One-shot talk target: PTT while a list row is focused talks to that row's target once, and keeps it as the
// talk target for the reply window after the call (information-architecture.md 1). The stack sees it as the talk
// target, so replies on that talkgroup are heard; radio_sm_tick ends it ---

static bool same_dmr_target(uint32_t id_a, bool priv_a, uint32_t id_b, bool priv_b)
{
	return id_a == id_b && priv_a == priv_b;
}

// At PTT down: the focused target, if it isn't where PTT goes already
static void one_shot_start(radio_sm_t *sm)
{
	if (sm->focus_id == 0 || !sm->dmr_running) {
		if (sm->one_shot) {
			sm->one_shot_until = 0;	// PTT again inside the window: it runs again after this call
		}
		return;
	}
	const dmr_call_view_t *cv = dmr_call_view();
	if (same_dmr_target(cv->tx_target.id, cv->tx_target.private_call, sm->focus_id, sm->focus_private)) {
		if (sm->one_shot) {
			sm->one_shot_until = 0;
		}
		return;
	}
	sm->one_shot = true;
	sm->one_shot_id = sm->focus_id;
	sm->one_shot_private = sm->focus_private;
	sm->one_shot_ch = sm->view.channel_number;
	sm->one_shot_until = 0;
	dmr_configure(sm);
	sm->dmr_serial = cv->serial - 1u;	// publish the new target at the next tick
}

static void one_shot_end(radio_sm_t *sm)
{
	if (!sm->one_shot) {
		return;
	}
	sm->one_shot = false;
	sm->view.dmr.one_shot = false;
	if (sm->dmr_running) {
		dmr_configure(sm);
		sm->dmr_serial = dmr_call_view()->serial - 1u;
	}
	changed(sm);
}

// Every tick: the window runs from the end of our call (or of the target's answer), then the target goes back
static void one_shot_follow(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->one_shot) {
		return;
	}
	radio_dmr_view_t *d = &sm->view.dmr;
	const radio_dmr_call_t *c = &d->call;
	bool theirs = sm->view.state == RS_RX && d->state == RDMR_RX &&
		(sm->one_shot_private ? c->src == sm->one_shot_id : (c->group && c->dst == sm->one_shot_id));
	if (sm->ptt || sm->view.state == RS_TX || sm->view.state == RS_TX_DENIED || theirs) {
		sm->one_shot_until = 0;
		return;
	}
	const dmr_call_view_t *cv = dmr_call_view();
	if (sm->one_shot_until == 0) {
		uint8_t w = sm->one_shot_private ? sm->win_private_s : sm->win_group_s;
		sm->one_shot_until = now_ms + (uint32_t)w * 1000u;
		if (sm->one_shot_until == 0) {
			sm->one_shot_until = 1;
		}
	}
	int32_t left = (int32_t)(sm->one_shot_until - now_ms);
	if (left <= 0) {
		if (!cv->reply_active) {	// someone else's reply window runs: the target comes back after it
			one_shot_end(sm);
		}
		return;
	}
	if (!cv->reply_active) {
		uint8_t s = (uint8_t)((left + 999) / 1000);
		if (!d->reply_active || d->reply_s != s) {
			d->reply_active = true;
			d->reply_s = s;
			changed(sm);
		}
	}
}

// PTT on a DMR channel (band, RX-only and frequency checks passed): arm the board's per-burst keying, then the stack
// decides when the bursts go out
// The event's tone on air in DMR (sigtone.h): sent as voice in place of the mic, from the first voice of the
// transmission (start) or after the last of it (end, which holds the over open for it). Not on a no-beep channel, and
// not while the host sends its own audio
static void sig_air_dmr(radio_sm_t *sm, sig_event_t ev)
{
#if CONFIG_SIG_TONES
	if (sm->host_audio || sm->view.ch.no_beep || !sig_out_air(sig_out(sm, ev), ev)) {
		return;
	}
	beep_seg_t seg[SIG_AIR_STEPS];
	uint8_t n = sig_chain(sm->signaling[ev].hz, sm->signaling[ev].ms10, ev, seg);
	// A guard of silence on the outer side: before a start tone (the transmission's first frames), after an end tone
	// (its last), where a lossy link such as a hotspot has been seen to clip
	const beep_seg_t guard = { 0, ev == SIG_EV_END ? SIG_AIR_END_GUARD_MS : SIG_AIR_GUARD_MS };
	if (ev == SIG_EV_END) {
		seg[n++] = guard;
	} else {
		memmove(&seg[1], &seg[0], n * sizeof seg[0]);
		seg[0] = guard;
		n++;
	}
	ambeVoiceTxTone(seg, n, ev == SIG_EV_END);
#else
	(void)sm;
	(void)ev;
#endif
}

static void dmr_ptt_down(radio_sm_t *sm, uint32_t now_ms)
{
	const channel_t *ch = &sm->view.ch;
	if (!sm->codec) {
		deny(sm, TXDENY_NO_CODEC);
		return;
	}
	if (!sm->dmr_running) {
		deny(sm, TXDENY_NO_DMR);
		return;
	}
	if ((ch->dmr_id != 0 ? ch->dmr_id : sm->own_id) == 0) {
		deny(sm, TXDENY_NO_ID);
		return;
	}
	if (!sm->dmr_keyed) {
		static const subtone_t none = { TONE_NONE, 0 };
		if (!key_tx(sm, ch->tx_hz, (radio_bw_t)ch->bw, sm->view.power, &none)) {
			deny(sm, board_refusal());
			return;
		}
		sm->dmr_keyed = true;
	}
#if CONFIG_BEEP
	sm->dmr_roger_pending = false;
#endif
	one_shot_start(sm);
	sm->view.state = RS_TX;
	sm->view.tx_auto = false;
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_deny = TXDENY_NONE;
	sm->view.tx_elapsed_ms = 0;
	sm->tx_start_ms = now_ms;
	changed(sm);
#if CONFIG_DMR_GPS
	dmr_gps_tx(sm, now_ms);
#endif
#if CONFIG_SIG_TONES
	// Tone records can change while the channel stays selected.
	bool hold = permit_before_key(sm);
	dmr_call_set_permit(hold ? PERMIT_HOLD_MIN_MS : 0, sig_local_on(sm, SIG_EV_BEGIN) ? SIG_MAX_MS + 100u : 0,
			    hold ? permit_busy : NULL);
#endif
	sig_air_dmr(sm, SIG_EV_BEGIN);
	dmr_call_ptt(true);
	dmr_call_poll(now_ms);
	dmr_follow(sm, now_ms);
}

#if CONFIG_DMR_DATA_CORE
// --- DMR data: the data service (core/dmr/dmrDataService.c) on the call stack. The service decides what to send and
// when (listen before talk, retries); this side checks the channel allows it, arms the board's per-burst keying as
// PTT does, and lends the list to the stack. dmr_follow releases the keying once the stack is off the air ---

#if CONFIG_DMR_TRUNK_TX && CONFIG_DMR_EMERGENCY
// Emergency on a Tier III system (docs/spec/dmr-trunking.md 7.8): the alarm acknowledged, so its cancel is due when
// the emergency ends, on the system that took the alarm; the last status heard that was looked at
static struct {
	bool alarm_sent;
	bool alarm_group;
	uint8_t alarm_sys;	// radio_t3_setup_t.sys: another system's IDs are another network's
	uint32_t alarm_dst;
	uint32_t status_seen;
} t3_em;
#endif

static struct {
	const dmrBurst_t *list;		// the service's buffer, valid until dmrDataServiceTxDone
	int count, next;
#if CONFIG_DMR_TRUNK_TX
	// A Tier III system: list waits while the engine gets a packet data channel for it (data_t3_tick)
	bool t3_wait;
	bool t3_asked;
	bool t3_group;
	uint32_t t3_dst;
	uint32_t t3_ip;		// to IPI: the IPv4 destination, asked for as a multi-part call (dmr-trunking.md 7.7)
	uint8_t t3_status;	// not 0: the list is the emergency alarm or a radio check, sent as this status instead
	bool t3_sent;		// sent on the packet data channel: its outcome ends the call (t3_ms_data_done)
	uint32_t t3_failures;	// dmrDataServiceIpFailures when it was sent
#endif
} data_tx;

static bool data_next(dmr_tx_burst_t *out, void *ctx)
{
	(void)ctx;
	if (data_tx.list == NULL || data_tx.next >= data_tx.count) {
		return false;
	}
	const dmrBurst_t *d = &data_tx.list[data_tx.next++];
	memset(out, 0, sizeof(*out));
	out->kind = d->dataType;
	out->host_crc = (d->flags & DMR_BURST_FLAG_MCU_CRC) != 0;	// CRC_MCU_Control (gotcha 5.1)
	out->sync_override = DMR_SYNC_NONE;
	out->len = d->length <= DMR_PAYLOAD_MAX ? d->length : DMR_PAYLOAD_MAX;
	memcpy(out->payload, d->payload, out->len);
	return true;
}

static void data_done(uint8_t err, void *ctx)
{
#if CONFIG_DMR_ROAMING
	radio_sm_t *sm = ctx;
	if (err == DMR_TX_ERR_NO_REPEATER && sm != NULL) {
		roam_trigger(&sm->roam, ROAM_WHY_TX_FAIL);	// the site didn't wake for our data either
	}
#else
	(void)ctx;
#endif
	data_tx.list = NULL;
	dmrDataServiceTxDone(err);
}

// Every data / control burst the stack heard on our slot
static void data_rx(const dmr_burst_t *b, uint32_t now_ms, void *ctx)
{
	(void)ctx;
	dmrBurst_t d;
	d.dataType = b->kind;
	d.length = b->len <= DMR_BURST_PAYLOAD_MAX ? b->len : DMR_BURST_PAYLOAD_MAX;
	d.flags = b->crc_ok ? 0 : DMR_BURST_FLAG_RX_CRC_ERROR;
	memcpy(d.payload, b->payload, d.length);
#if CONFIG_DMR_TRUNK_TX
	if (b->kind != DMR_BURST_CSBK) {
		t3_ms_data_heard(&t3m, now_ms);	// a reply on the radio's data channel holds it a while longer
	}
#endif
	dmrDataServiceRxBurst(&d, now_ms);
}

// A DMR VFO sends data as a DMR channel does: it has its own color code, slot and talk target, and tx_check covers its
// frequency. An FM VFO is out by the mode
static bool data_can_send(const radio_sm_t *sm)
{
	bool roaming = false;
#if CONFIG_DMR_ROAMING
	roaming = roam_searching(&sm->roam);	// never on a site being looked at
#endif
#if CONFIG_DMR_TRUNK_TX
	// A trunked system: data asks for a channel on the TSCC, or goes on the packet data call the radio is in. Never
	// while hunting or in a voice call
	if (sm->t3_on && !(t3m.state == T3_CAMPED || (t3m.state == T3_FOLLOW && t3m.call.data))) {
		return false;
	}
#endif
	return sm->dmr_running && !sm->hotspot && sm->view.ch.mode == RADIO_MODE_DMR &&
		tx_check(sm) == TXDENY_NONE && sm->view.dmr.own_id != 0 && !roaming;
}

static bool data_send(radio_sm_t *sm, const dmrBurst_t *bursts, int count)
{
	if (!sm->dmr_keyed) {
		static const subtone_t none = { TONE_NONE, 0 };
		const channel_t *ch = &sm->view.ch;
		if (!key_tx(sm, ch->tx_hz, (radio_bw_t)ch->bw, sm->view.power, &none)) {
			return false;
		}
		sm->dmr_keyed = true;
	}
	data_tx.list = bursts;
	data_tx.count = count;
	data_tx.next = 0;
	dmr_data_source_t src = { .next = data_next, .done = data_done, .ctx = sm,
				  .count = (uint8_t)(count > 255 ? 255 : count), .tag = dmrDataServiceTxStartingName() };
	if (!dmr_call_data_tx(&src)) {
		data_tx.list = NULL;
		return false;	// the keying is released by dmr_follow (the stack isn't transmitting)
	}
	return true;
}

#if CONFIG_DMR_TRUNK_TX
// Packet data on a Tier III system (docs/spec/dmr-trunking.md 7.7): it goes on a payload channel the TSCC grants for
// it (6.6.3). The list waits here while the engine asks; the caller sends first (6.6.3.3), so it goes as soon as the
// radio is there. On a packet data call already (a response, a retry, the next packet to the same party) it goes at once
static bool data_t3_start(radio_sm_t *sm, const dmrBurst_t *bursts, int count)
{
	// Preambles wake a radio on a conventional channel; on the payload channel the called party is already there
	int i = 0;
	while (i < count && bursts[i].dataType != DMR_BURST_DATA_HEADER) {
		i++;
	}
	if (data_tx.t3_wait) {
		return false;
	}
#if CONFIG_DMR_EMERGENCY
	// The emergency alarm CSBK: on a trunked system it is the status service, status 126 (361-4 6.6.6.3.1), sent once
	// (the TSCC acknowledges it; the module's repeats are for a channel nobody acknowledges on)
	if (strcmp(dmrDataServiceTxStartingName(), "emergency") == 0) {
		uint32_t id;
		bool priv;
		dmr_emergency_target(&id, &priv);
		if (id == 0 || t3m.state != T3_CAMPED || t3m.ax.state != T3_AX_IDLE) {
			return false;
		}
		data_tx.list = NULL;
		data_tx.t3_wait = true;
		data_tx.t3_asked = false;
		data_tx.t3_group = !priv;
		data_tx.t3_dst = id;
		data_tx.t3_status = T3_STATUS_EMERGENCY;
		return true;
	}
#endif
#if CONFIG_DMR_SIGNALING
	// A radio check: on a trunked system the status polling service (6.6.6.2), whose answer is the called MS's own
	// status. Its answer finishes the check (dmrDataServiceSignalResult); there is no conventional answer CSBK
	if (strcmp(dmrDataServiceTxStartingName(), "signal") == 0 && count >= 1 && bursts[0].length >= 10 &&
	    (bursts[0].payload[0] & 0x3Fu) == DMR_CSBKO_RADIO_CHECK) {
		const uint8_t *c = bursts[0].payload;
		uint32_t id = ((uint32_t)c[4] << 16) | ((uint32_t)c[5] << 8) | c[6];
		if (id == 0 || t3m.state != T3_CAMPED || t3m.ax.state != T3_AX_IDLE) {
			return false;
		}
		data_tx.list = NULL;
		data_tx.t3_wait = true;
		data_tx.t3_asked = false;
		data_tx.t3_group = false;
		data_tx.t3_dst = id;
		data_tx.t3_status = T3_STATUS_POLL;
		return true;
	}
#endif
	if (i == count || bursts[i].length < 8) {
		return false;
	}
	// 361-1 9.2.6: G/I in octet 0, the destination in octets 2-4
	const uint8_t *h = bursts[i].payload;
	bool group = (h[0] & 0x80) != 0;
	uint32_t dst = ((uint32_t)h[2] << 16) | ((uint32_t)h[3] << 8) | h[4];
	if (t3m.state == T3_FOLLOW && t3m.call.data) {
		const t3_call_t *c = &t3m.call;
		bool same = group == c->group && (dst == c->dst || (!group && dst == c->src));
		if (same && t3_ms_data_ready(&t3m, sm->t3_now) && data_send(sm, bursts + i, count - i)) {
			data_tx.t3_sent = c->ours;
			data_tx.t3_failures = dmrDataServiceIpFailures();
			return true;
		}
		return false;
	}
	if (t3m.state != T3_CAMPED || t3m.ax.state != T3_AX_IDLE) {
		return false;
	}
	// Off-net IP on a system with an IP gateway: the IP gateway's ID is the destination (data_tick routes it there),
	// the packet's own destination the call's extended address
	uint32_t ip = !group && dst == T3_ID_IPI ? dmrDataServiceTxIpDst() : 0;
	if (!group && dst == T3_ID_IPI && ip == 0) {
		return false;
	}
	data_tx.list = bursts + i;
	data_tx.count = count - i;
	data_tx.next = 0;
	data_tx.t3_wait = true;
	data_tx.t3_asked = false;
	data_tx.t3_group = group;
	data_tx.t3_dst = dst;
	data_tx.t3_ip = ip;
	data_tx.t3_status = 0;
	return true;
}

static void data_t3_fail(uint8_t err)
{
	data_tx.t3_wait = false;
	data_tx.list = NULL;
	dmrDataServiceTxDone(err);
}

// From t3_tick: ask for the channel, send once on it, or give the list back failed
static void data_t3_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (data_tx.t3_sent && !dmrDataServiceIsBusy() && !dmrDataServiceIpBusy()) {
		// The single item (and any confirmed retries) is over: so is the radio's data call (dmr-trunking.md 7.7)
		data_tx.t3_sent = false;
		t3_ms_data_done(&t3m, now_ms, dmrDataServiceIpFailures() == data_tx.t3_failures);
	}
	if (!data_tx.t3_wait) {
		return;
	}
	if (!data_tx.t3_asked) {
		bool ok = data_tx.t3_status != 0 ?
			t3_ms_status(&t3m, now_ms, data_tx.t3_dst, data_tx.t3_group, data_tx.t3_status) :
			data_tx.t3_ip != 0 ? t3_ms_pdata_ip(&t3m, now_ms, data_tx.t3_ip) :
			t3_ms_pdata(&t3m, now_ms, data_tx.t3_dst, data_tx.t3_group);
		if (!ok) {
			data_t3_fail(DMR_TX_ERR_REJECTED);
			return;
		}
		data_tx.t3_asked = true;
		return;
	}
	const t3_ms_t *m = &t3m;
	if (data_tx.t3_status != 0) {
		if (m->ax.svc == T3_SVC_STATUS && (m->ax.state != T3_AX_IDLE || m->ax.result == T3_RES_PENDING)) {
			return;
		}
		bool ok = m->ax.svc == T3_SVC_STATUS && m->ax.result == T3_RES_DONE;
		uint8_t status = data_tx.t3_status;
		data_tx.t3_wait = false;
		data_tx.t3_status = 0;
		if (status == T3_STATUS_POLL) {
#if CONFIG_DMR_SIGNALING
			dmrDataServiceSignalResult(data_tx.t3_dst, ok);	// answered: the MS is there
#endif
			dmrDataServiceTxDone(ok ? DMR_TX_OK : DMR_TX_ERR_NO_REPEATER);
			return;
		}
#if CONFIG_DMR_EMERGENCY
		if (ok) {
			t3_em.alarm_dst = data_tx.t3_dst;
			t3_em.alarm_group = data_tx.t3_group;
			t3_em.alarm_sys = t3s.sys;
			t3_em.alarm_sent = true;
		}
		dmrDataServiceTxDone(ok ? DMR_TX_OK : DMR_TX_ERR_NO_REPEATER);
		if (ok) {
			dmrDataServiceEmergencyAlarmCancel();	// acknowledged: no repeats; the module goes on to the call
		}
#endif
		return;
	}
	if (t3m.state == T3_FOLLOW && t3m.call.data && t3m.call.ours) {
		if (t3_ms_data_ready(&t3m, now_ms) && !sm->ptt) {
			data_tx.t3_wait = false;
			if (!data_send(sm, data_tx.list, data_tx.count)) {
				dmrDataServiceTxDone(DMR_TX_ERR_REJECTED);
			} else {
				data_tx.t3_sent = true;
				data_tx.t3_failures = dmrDataServiceIpFailures();
			}
		}
		return;
	}
	if (m->ax.svc != T3_SVC_PDATA || (m->ax.state == T3_AX_IDLE && m->ax.result != T3_RES_PENDING)) {
		// Refused, no answer, timed out, or the call came and went without the radio sending
		data_t3_fail(m->ax.result == T3_RES_REFUSED ? DMR_TX_ERR_REJECTED : DMR_TX_ERR_NO_REPEATER);
	}
}
#endif

static bool data_tx_start(const dmrBurst_t *bursts, int count, void *ctx)
{
	radio_sm_t *sm = ctx;
	if (!data_can_send(sm) || sm->ptt || count <= 0) {
		return false;
	}
#if CONFIG_DMR_TRUNK_TX
	if (sm->t3_on) {
		return data_t3_start(sm, bursts, count);
	}
#endif
	return data_send(sm, bursts, count);
}

static bool data_channel_clear(uint32_t now_ms, void *ctx)
{
#if CONFIG_DMR_TRUNK
	// A trunked system gives the slot: random access on the TSCC, a grant on the payload channel
	const radio_sm_t *sm = ctx;
	if (sm->t3_on) {
		return true;
	}
#else
	(void)ctx;
#endif
	return dmr_call_channel_clear(now_ms);
}

#if CONFIG_APRS_RX
// A DMR APRS position (an NMEA sentence on UDP 10110, docs/spec/aprs.md 8.2) into the station list, as a GPS Info is
static void data_position(uint32_t src, const uint8_t *nmea, int length, uint32_t now_ms, void *ctx)
{
	nmea_fix_t f;
	(void)ctx;
	if (nmea_parse_unchecked(nmea, (size_t)length, &f) && f.fix) {
		// No talker alias in a data call: the ID database's "callsign name ..." in its place (aprs_dmr_heard takes
		// the first word when it is a callsign, else the DMR ID)
		char text[DMR_IDDB_TEXT_MAX + 1] = "";
		if (!dmr_iddb_lookup(src, text, sizeof(text))) {
			text[0] = '\0';
		}
		aprs_dmr_heard(src, text, f.lat, f.lon, now_ms);
	}
}
#endif

static bool data_in_rx_group(uint32_t tg, void *ctx)
{
	const radio_sm_t *sm = ctx;
#if CONFIG_DMR_TRUNK
	if (sm->t3_on) {
		return t3_ms_wants_group(&t3m, tg, false);
	}
#endif
	for (uint16_t i = 0; i < sm->listen_count; i++) {
		if (sm->listen[i] == tg) {
			return true;
		}
	}
	return false;
}

// The data service's settings as last saved: a change (dmr_data_set_settings, applied by the service's tick) is
// noted in the settings store from data_tick
static dmrDataSettings_t data_saved;

// The ARS server and the IP gateway as the codeplug's settings area gives them (docs/spec/codeplug-settings.md 5),
// read at start, whenever codeplug_serial() (a codeplug written) or codeplug_kv_serial() (a key written) moves on and
// whenever the settings change. A key that is present holds its
// setting: a change made another way is put back at the next tick, before it is saved. An absent key leaves the
// setting as the radio has it (the settings store's copy), so a codeplug from a tool that doesn't carry the area
// changes nothing. No copy of the keys in RAM: a read is a few bytes of flash, and only on those events. The keys are the
// table in radio_keys.h (codeplug_keys_apply)
static void data_kv_load(void)
{
	dmrDataSettings_t set;
	dmrDataServiceGetSettings(&set);
	if (codeplug_keys_apply(radio_keys, RADIO_KEYS_N, &set)) {
		dmrDataServiceSetSettings(&set);
	}
}

static void data_save_settings(uint32_t now_ms)
{
	dmrDataSettings_t cur;
	dmrDataServiceGetSettings(&cur);
	if (cur.arsServer == data_saved.arsServer && cur.radioCheckReply == data_saved.radioCheckReply &&
	    cur.callAlertAck == data_saved.callAlertAck && cur.lrrpReply == data_saved.lrrpReply &&
	    cur.smsFormat == data_saved.smsFormat && cur.radioCheckEtsi == data_saved.radioCheckEtsi &&
	    cur.udpCompress == data_saved.udpCompress && cur.ipConfirmed == data_saved.ipConfirmed &&
	    cur.ipConfirmedTries == data_saved.ipConfirmedTries && cur.ipGatewayId == data_saved.ipGatewayId &&
	    memcmp(cur.ipConfirmedRule, data_saved.ipConfirmedRule, sizeof(cur.ipConfirmedRule)) == 0) {
		return;
	}
	if (codeplug_keys_apply(radio_keys, RADIO_KEYS_N, &cur)) {
		dmrDataServiceSetSettings(&cur);	// the codeplug's key holds against the change
	}
	data_saved = cur;
	settings_t *st = settings_begin();
	st->ds_ars_server = cur.arsServer;
	st->ds_flags = (uint8_t)((cur.radioCheckReply ? SETTINGS_DS_RADIO_CHECK_REPLY : 0) |
				 (cur.callAlertAck ? SETTINGS_DS_CALL_ALERT_ACK : 0) |
				 (cur.lrrpReply ? SETTINGS_DS_LRRP_REPLY : 0) |
				 (cur.smsFormat == DMR_SMS_FORMAT_ETSI ? SETTINGS_DS_SMS_ETSI : 0) |
				 (cur.smsFormat == DMR_SMS_FORMAT_ETSI_IP ? SETTINGS_DS_SMS_ETSI_IP : 0) |
				 (cur.radioCheckEtsi ? SETTINGS_DS_RADIO_CHECK_ETSI : 0) |
				 (cur.udpCompress == DMR_UDPC_OFF ? SETTINGS_DS_UDPC_OFF : 0) |
				 (cur.udpCompress == DMR_UDPC_ALL ? SETTINGS_DS_UDPC_ALL : 0));
	st->ds_ip_cnf = (uint8_t)((cur.ipConfirmedTries & 0x0F) | SETTINGS_DS_CHECK_SET |
				  ((cur.ipConfirmed == DMR_IPC_OFF ? SETTINGS_DS_IPC_OFF :
				    cur.ipConfirmed == DMR_IPC_ALL ? SETTINGS_DS_IPC_ALL : 0u) << SETTINGS_DS_IPC_SHIFT));
	memcpy(st->ds_ip_rule, cur.ipConfirmedRule, sizeof(st->ds_ip_rule));
	st->ds_ip_gateway = cur.ipGatewayId;
	st->ds_stored = 1;
	settings_end(now_ms);
}

#if CONFIG_DMR_EMERGENCY
// --- DMR emergency (core/dmr/dmr_emergency.c): the module decides; this keys the hot mic as the 1750 Hz burst keys
// the transmitter (PTT taken over by a real press), reconfigures the stack when the emergency starts or ends, sounds
// the alert tone and keeps the settings in the store (settings_t em_*) ---

static uint32_t em_saved_serial;

static void emergency_init(const settings_t *st)
{
	dmr_emergency_settings_t es;
	dmr_emergency_settings_default(&es);
	if (st->em_stored == 1) {
		es.mode = st->em_mode;
		es.dst = st->em_dst;
		es.dst_private = (st->em_flags & SETTINGS_EM_DST_PRIVATE) != 0;
		es.etsi_fid = (st->em_flags & SETTINGS_EM_ETSI_FID) != 0;
		es.rx_tone = (st->em_flags & SETTINGS_EM_NO_TONE) == 0;
		es.alarm_tries = st->em_alarm_tries;
		es.hot_mic_s = st->em_hot_mic_s;
	}
	dmr_emergency_init(&es);
	em_saved_serial = dmr_emergency_settings_serial();
}

static void emergency_save(uint32_t now_ms)
{
	if (dmr_emergency_settings_serial() == em_saved_serial) {
		return;
	}
	em_saved_serial = dmr_emergency_settings_serial();
	dmr_emergency_settings_t es;
	dmr_emergency_get_settings_now(&es);
	settings_t *st = settings_begin();
	st->em_mode = es.mode;
	st->em_dst = es.dst;
	st->em_flags = (uint8_t)((es.dst_private ? SETTINGS_EM_DST_PRIVATE : 0) | (es.etsi_fid ? SETTINGS_EM_ETSI_FID : 0) |
				 (es.rx_tone ? 0 : SETTINGS_EM_NO_TONE));
	st->em_alarm_tries = es.alarm_tries;
	st->em_hot_mic_s = es.hot_mic_s;
	st->em_stored = 1;
	settings_end(now_ms);
}

#if CONFIG_DMR_TRUNK_TX
static uint32_t t3_base_talk_id(bool *group);
#endif

static void emergency_tick(radio_sm_t *sm, uint32_t now_ms)
{
	dmr_emergency_channel_t c = {
		.can_transmit = data_can_send(sm),
		.talk_id = sm->manual ? sm->manual_id : sm->talk_id,
		.talk_private = sm->manual ? sm->manual_private : sm->talk_private,
	};
#if CONFIG_DMR_TRUNK_TX
	if (sm->t3_on) {
		bool group;
		c.talk_id = t3_base_talk_id(&group);
		c.talk_private = !group;
		c.can_transmit = t3m.state == T3_CAMPED || t3_ms_can_talk(&t3m);	// the hot mic lasts into the granted call
	}
#endif
	dmr_emergency_tick(now_ms, &c);
	if (sm->dmr_running && dmr_emergency_config_serial() != sm->em_cfg_serial) {
		dmr_configure(sm);	// the emergency option and target on or off; takes effect at the next call
	}
	bool want = dmr_emergency_hot_mic();
	if (want && !sm->em_keyed && !sm->ptt) {
		ptt_down(sm, now_ms);
		sm->em_keyed = sm->ptt;		// held by the hot mic, even when refused (the deny shows until it ends)
	} else if (!want && sm->em_keyed) {
		sm->em_keyed = false;
		ptt_release(sm, false, now_ms);
	}
	if (dmr_emergency_take_tone()) {
		beep(sm, BEEP_EMERGENCY);
	}
	emergency_save(now_ms);
}
#endif

#if CONFIG_DMR_LRRP
// LRRP's position (dmrDataEnv_t.ownPosition): the position service's, with the ambiguity setting applied as for DMR
// GPS Info
static bool data_own_position(lrrpPosition_t *position, uint32_t now_ms, void *ctx)
{
	(void)ctx;
	position_fix_t f;
	uint32_t err_m;
	if (position_report(&f, &err_m, now_ms) == POSITION_SRC_NONE) {
		return false;
	}
	uint16_t kn = f.speed_kmh == 0xFFFFu ? 0xFFFFu : (uint16_t)(((uint32_t)f.speed_kmh * 1000u + 926u) / 1852u);
	lrrpPositionFromE7(f.lat, f.lon, kn, f.course, f.utc_hms, f.date, position);
	return true;
}
#endif

static void data_init(radio_sm_t *sm)
{
	dmrDataEnv_t env = { .txStart = data_tx_start, .channelClear = data_channel_clear,
			     .inRxGroup = data_in_rx_group, .ctx = sm,
			     .noRate34 = board.dmr != NULL && board.dmr->tx_rate34_bad };
#if CONFIG_DMR_AIR_QUEUE
	airqInit();
#endif
#if CONFIG_APRS_RX
	env.position = data_position;
#endif
#if CONFIG_DMR_LRRP
	env.ownPosition = data_own_position;
#endif
#if CONFIG_DMR_IP_GATEWAY
	env.packet = hostlink_net_air_packet;
	hostlink_net_air_start();
#endif
	// No ARS server until the user sets one (docs/ux/principles.md). Radio checks are answered and call alerts
	// acknowledged (that is what makes them work for the radio asking); LRRP answers "no fix" without a position
	// source
	// IP packets: compressed headers where the ports allow, confirmed only for the rules the user sets
	dmrDataSettings_t set = { .arsServer = 0, .radioCheckReply = true, .callAlertAck = true, .lrrpReply = true,
				  .hasGps = false, .smsFormat = DMR_SMS_FORMAT_ETSI_IP, .udpCompress = DMR_UDPC_AUTO,
				  .ipConfirmed = DMR_IPC_RULES, .ipConfirmedTries = DMR_IPC_TRIES_DEFAULT };
#if CONFIG_DMR_LRRP
	// The position service answers (data_own_position). A source can come later (a GPS found after start-up, a fixed
	// position typed in): no fix until then
	set.hasGps = true;
#endif
	settings_t *st = &st_copy;
	settings_read(st);
	if (st->ds_stored == 1) {	// as saved (docs/spec/settings-store.md 3)
		set.arsServer = st->ds_ars_server <= 0xFFFFFFu ? st->ds_ars_server : 0;
		// A record from before the default became On answers too (as zone shares, docs/spec/dmr-data.md 8)
		set.radioCheckReply = !(st->ds_ip_cnf & SETTINGS_DS_CHECK_SET) ||
				      (st->ds_flags & SETTINGS_DS_RADIO_CHECK_REPLY) != 0;
		set.callAlertAck = (st->ds_flags & SETTINGS_DS_CALL_ALERT_ACK) != 0;
		set.lrrpReply = (st->ds_flags & SETTINGS_DS_LRRP_REPLY) != 0;
		// A record from before ETSI IP text has neither format bit: TMS, as that firmware sent (only the default
		// changed, docs/spec/dmr-data.md 8)
		set.smsFormat = (st->ds_flags & SETTINGS_DS_SMS_ETSI_IP) ? DMR_SMS_FORMAT_ETSI_IP :
				(st->ds_flags & SETTINGS_DS_SMS_ETSI) ? DMR_SMS_FORMAT_ETSI : DMR_SMS_FORMAT_TMS;
		set.radioCheckEtsi = (st->ds_flags & SETTINGS_DS_RADIO_CHECK_ETSI) != 0;
		set.udpCompress = (st->ds_flags & SETTINGS_DS_UDPC_OFF) ? DMR_UDPC_OFF :
				  (st->ds_flags & SETTINGS_DS_UDPC_ALL) ? DMR_UDPC_ALL : DMR_UDPC_AUTO;
		uint8_t ipc = (uint8_t)(st->ds_ip_cnf >> SETTINGS_DS_IPC_SHIFT) & 3u;
		set.ipConfirmed = ipc == SETTINGS_DS_IPC_OFF ? DMR_IPC_OFF : ipc == SETTINGS_DS_IPC_ALL ? DMR_IPC_ALL :
				  DMR_IPC_RULES;
		set.ipConfirmedTries = (st->ds_ip_cnf & 0x0F) ? (st->ds_ip_cnf & 0x0F) : DMR_IPC_TRIES_DEFAULT;
		memcpy(set.ipConfirmedRule, st->ds_ip_rule, sizeof(set.ipConfirmedRule));
		set.ipGatewayId = st->ds_ip_gateway & 0xFFFFFFu;	// 0 in a record from before it (off)
	}
	// The settings store's copy as saved, then the keys over it: a key it doesn't hold yet (a factory reset leaves the
	// codeplug, a power cut before the copy was saved) differs from data_saved, so the first tick saves the copy
	// (docs/spec/codeplug-settings.md 5.2: the radio's own copy follows the key)
	data_saved = set;
	codeplug_keys_apply(radio_keys, RADIO_KEYS_N, &set);
	data_tx.list = NULL;
	dmrDataServiceInit(&env);
	dmrDataServiceSetSettings(&set);
#if CONFIG_ZONE_SHARE
	zone_share_init();
	// On unless the user turned it off (docs/spec/zone-share.md 5)
	zone_share_set_offers(settings_zs_accept(st) ? ZS_OFFERS_ASK : ZS_OFFERS_OFF);
#endif
	dmr_call_set_data_rx(data_rx, NULL);
#if CONFIG_DMR_EMERGENCY
	emergency_init(st);
#endif
}

static void data_tick(radio_sm_t *sm, uint32_t now_ms)
{
	const channel_t *ch = &sm->view.ch;
	dmrDataChannel_t c = {
		.ownId = sm->view.dmr.own_id,
		.talkGroup = sm->talk_private ? 0 : sm->talk_id,
		.rmo = sm->view.dmr.rmo,
		.canTransmit = data_can_send(sm),
	};
	uint32_t h = 2166136261u;	// FNV-1a of what a registration is for
	// Talkaround is the same registration: turning it on or off sends nothing by itself
	uint32_t vals[] = { ch->rx_hz, sm->view.talkaround ? sm->ta_tx_hz : ch->tx_hz, sm->view.dmr.ts, sm->view.dmr.cc };
#if CONFIG_DMR_TRUNK
	if (sm->t3_on) {
		// A trunked system: the call's talkgroup; one registration for the system, whichever channel it is on
		c.talkGroup = t3m.state == T3_FOLLOW && t3m.call.group ? t3m.call.dst : 0;
		vals[0] = t3s.cfg.own_id;
		vals[1] = vals[2] = vals[3] = 0;
	}
#endif
	for (unsigned i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
		h = (h ^ vals[i]) * 16777619u;
	}
	c.channelKey = h;
#if CONFIG_DMR_IP_GATEWAY
	// Control station passthrough while the PC can take the packets (docs/spec/usb-network.md 5.2)
	dmrDataServiceSetPassthrough(hostlink_net_passthrough_active());
#endif
	dmrDataServiceTick(now_ms, &c);
#if CONFIG_DMR_IP_GATEWAY
	hostlink_net_air_tick(sm->view.dmr.own_id, now_ms);
#endif
#if CONFIG_DMR_AIR_QUEUE
	airqTick(sm->view.dmr.own_id, now_ms);	// the next queued packet, when the service is free
#endif
#if CONFIG_ZONE_SHARE
	zone_share_tick(now_ms);
#endif
	data_save_settings(now_ms);
	if (sm->power_off_req && sm->power_off_busy) {
		sm->power_off_busy = dmrDataServicePowerOff();	// ARS deregistration, until it has gone out
	}
#if CONFIG_DMR_IP_GATEWAY
	// the setting in force (data_save_settings above follows it); on a system with an IP gateway, that gateway
	uint32_t off_net = data_saved.ipGatewayId;
#if CONFIG_DMR_TRUNK_TX
	if (sm->t3_on && radio_t3v.ip_gw) {
		off_net = T3_ID_IPI;
	}
#endif
	ipGatewaySetOffNetId(off_net);
#endif
}
#endif

#if CONFIG_DMR_TRUNK
// --- A Tier III trunked system (docs/spec/dmr-trunking.md 11). The engine (dmr/trunk/t3_ms.c) decides; this side tunes
// where it says, hands it the control bursts the stack hears (the RX tap) and one tick per slot, sends its CSBKs through
// the stack's data path, and turns PTT on the control channel into a call request ---

static bool t3_send_next(dmr_tx_burst_t *out, void *ctx)
{
	radio_sm_t *sm = ctx;
	if (sm->t3_send_left == 0) {
		return false;
	}
	uint8_t i = (uint8_t)(sm->t3_send_n - sm->t3_send_left);
	sm->t3_send_left--;
	memset(out, 0, sizeof(*out));
	// A short data upload is a UDT header, then its rate 1/2 blocks in the next frames
	out->kind = !sm->t3_send_udt ? DMR_BURST_CSBK : (i == 0 ? DMR_BURST_DATA_HEADER : DMR_BURST_RATE_12_DATA);
	out->host_crc = true;
	out->sync_override = DMR_SYNC_NONE;
	out->len = T3_CSBK_BYTES;
	memcpy(out->payload, sm->t3_send_burst[i], T3_CSBK_BYTES);
	return true;
}

static void t3_send_done(uint8_t err, void *ctx)
{
	radio_sm_t *sm = ctx;
	sm->t3_sending = false;
	if (err != DMR_TX_OK) {
		radio_t3v.send_fail++;
	}
	sm->t3_sent_report = err == DMR_TX_OK ? 1u : 2u;	// to the engine at the next step (t3_ms_sent)
}

// The color code a channel uses: its own, else the control channel's, else the system's
static uint8_t t3_chan_cc(const radio_sm_t *sm, const t3_chan_t *c)
{
	if (c->cc != T3_CC_ANY) {
		return c->cc & 0x0Fu;
	}
	if (t3m.confirmed && t3m.tscc.cc != T3_CC_ANY) {
		return t3m.tscc.cc & 0x0Fu;
	}
	return t3s.cc & 0x0Fu;
}

// Power save (dmr-trunking.md 7.13): the receiver off while the engine sleeps, on boards whose rx_sleep works on DMR.
// Awake again, the modem searches the TSCC's slot timing afresh: the old timing went with the signal
static void t3_rx_sleep(radio_sm_t *sm, bool off, uint32_t now_ms)
{
	if (off == sm->t3_rx_off) {
		return;
	}
	sm->t3_rx_off = off;
	radio_t3v.rx_off = off;
	board.radio->rx_sleep(off);
	if (off) {
		sm->t3_rx_off_at = now_ms;
		radio_t3v.rx_offs++;
		return;
	}
	radio_t3v.rx_off_ms += now_ms - sm->t3_rx_off_at;
	if (sm->dmr_running) {
		board.dmr->rx_restart();
	}
}

static void t3_retune(radio_sm_t *sm, const t3_chan_t *c, uint8_t slot, uint32_t now_ms)
{
	sm->t3_tune_held = false;
	sm->t3_tx_end_ms = 0;	// the turnaround counts on the channel transmitted on only
	t3_rx_sleep(sm, false, now_ms);
	channel_t *ch = &sm->view.ch;
	uint8_t ts = slot == 2 ? 2 : 1;
	bool rf = ch->rx_hz != c->rx_hz || sm->board_mode != RADIO_MODE_DMR || !sm->dmr_running;
	ch->rx_hz = c->rx_hz;
	ch->tx_hz = c->tx_hz;
	ch->mode = RADIO_MODE_DMR;
	ch->dmo = false;
	ch->color_code = t3_chan_cc(sm, c);
	ch->timeslot = ts;	// a control channel: its first slot carries the TSCC (dedicated)
	sm->t3_cc = ch->color_code;
	sm->t3_both = slot == 0;
	sm->temp_ts = 0;
	if (rf) {
		tune(sm, now_ms);
	} else {
		dmr_reconfigure(sm);
	}
}

// Where the engine says. A burst list still with the stack (an answer before leaving a payload channel, 6.6.2.3.2.7)
// goes out first: a new slot or channel would drop it before its slot came
static void t3_tune(radio_sm_t *sm, const t3_act_t *a, uint32_t now_ms)
{
	if (sm->t3_sending) {
		sm->t3_tune_held = true;
		sm->t3_tune_chan = a->chan;
		sm->t3_tune_slot = a->slot;
		sm->t3_tune_ms = now_ms;
		return;
	}
	t3_retune(sm, &a->chan, a->slot, now_ms);
}

static void t3_send(radio_sm_t *sm, const t3_act_t *a, uint32_t now_ms)
{
	// PTT held while waiting for our grant is the request itself, not talking. A held retune: the engine is
	// elsewhere already
	if (sm->t3_tune_held || sm->view.ch.timeslot != (a->slot == 2 ? 2 : 1) || (sm->ptt && !sm->t3_ptt_wait) ||
	    sm->view.state == RS_TX) {
		radio_t3v.send_fail++;	// not on the slot asked for, or talking: the engine retries what needs it
		t3_ms_sent(&t3m, now_ms, false);
		return;
	}
	if (!sm->dmr_keyed) {
		static const subtone_t none = { TONE_NONE, 0 };
		if (!key_tx(sm, sm->view.ch.tx_hz, (radio_bw_t)sm->view.ch.bw, sm->view.power, &none)) {
			radio_t3v.send_fail++;
			t3_ms_sent(&t3m, now_ms, false);
			return;
		}
		sm->dmr_keyed = true;
	}
	uint8_t nb = a->udt && a->blocks != NULL ? (a->nblocks > T3_UDT_BLOCKS_MAX ? T3_UDT_BLOCKS_MAX : a->nblocks) : 0u;
	memcpy(sm->t3_send_burst[0], a->burst, T3_CSBK_BYTES);
	for (uint8_t i = 0; i < nb; i++) {
		memcpy(sm->t3_send_burst[1 + i], a->blocks[i], T3_CSBK_BYTES);
	}
	sm->t3_send_udt = a->udt;
	sm->t3_send_n = (uint8_t)(1u + nb);
	sm->t3_send_left = sm->t3_send_n;
	dmr_data_source_t src = { .next = t3_send_next, .done = t3_send_done, .ctx = sm, .count = sm->t3_send_n,
				  .tag = "t3" };
	if (!dmr_call_data_tx(&src)) {
		sm->t3_send_left = 0;
		radio_t3v.send_fail++;	// the keying is released by dmr_follow
		t3_ms_sent(&t3m, now_ms, false);
		return;
	}
	sm->t3_sending = true;
	radio_t3v.last_tx_op = (a->udt ? a->burst[9] : a->burst[0]) & 0x3Fu;
	memcpy(radio_t3v.last_tx, a->burst, T3_CSBK_BYTES);
	radio_t3v.last_tx_ms = now_ms != 0 ? now_ms : 1;
}

// The RX tap on a Capacity Plus or XPT system: the engine takes the CSBKs and the calls' LCs, and only the followed call's
// voice (and what comes with it, a PI header) goes on to the stack: any other call on the rest channel is not played
static bool t3_tap_cap(radio_sm_t *sm, const dmr_burst_t *b, uint32_t now_ms)
{
	// Slot not known: on a call the one listened to; else none, a call's LSN being its slot's
	uint8_t slot = (b->ts == 1 || b->ts == 2) ? (uint8_t)b->ts : sm->t3_both ? 0u : sm->view.ch.timeslot;
	// Burst A carries no color code (dmr_call.c, cc_known)
	uint8_t cc = b->kind == DMR_BURST_VOICE && b->voice_index % 6u == 0 ? sm->view.ch.color_code : b->cc;
	bool header = b->kind == DMR_BURST_VOICE_LC_HEADER;
	if (header || b->kind == DMR_BURST_VOICE || b->kind == DMR_BURST_TERMINATOR_LC) {
		uint8_t full[DMR_LC_BYTES];
		const uint8_t *lc = b->lc_valid ? b->lc : NULL;
		bool sure = header && lc != NULL && b->crc_ok;
		if (header && b->len >= DMR_LC_FULL_BYTES) {
			// Some modems unmask the parity (dmr_call.c, rx_header_lc)
			sure = dmr_lc_decode_full(b->payload, DMR_RS_MASK_VOICE_HEADER, full) >= 0 ||
			       dmr_lc_decode_full(b->payload, 0, full) >= 0;
			lc = sure ? full : NULL;
		}
		if (b->kind == DMR_BURST_TERMINATOR_LC && t3_ms_is_xpt(&t3m) && b->len >= DMR_LC_FULL_BYTES) {
			// An XPT site sends a call's setup in a terminator's burst too
			sure = dmr_lc_decode_full(b->payload, DMR_RS_MASK_TERMINATOR, full) >= 0 ||
			       dmr_lc_decode_full(b->payload, 0, full) >= 0;
			lc = sure ? full : NULL;
		}
		return !t3_ms_cap_burst(&t3m, now_ms, slot, cc, lc, sure, b->kind == DMR_BURST_TERMINATOR_LC);
	}
	if (b->crc_ok) {
		t3_ms_cap_alive(&t3m, now_ms, slot != 0 ? slot : 1u, b->cc);
	}
	if (b->kind == DMR_BURST_CSBK && b->len >= T3_CSBK_BYTES) {
		uint8_t d[T3_CSBK_BYTES];
		memcpy(d, b->payload, sizeof(d));
		if (!b->crc_ok && sm->t3_recheck) {
			t3_crc_recover(d, T3_CRC_MASK_CSBK);	// as on Tier III: the channel accepts a restricted site's CRC
		}
		t3_ms_rx(&t3m, now_ms, slot != 0 ? slot : 1u, b->kind, b->cc, d);
		radio_t3v.last_rx_op = b->payload[0] & 0x3Fu;
		radio_t3v.last_rx_slot = slot;
		radio_t3v.last_rx_ms = now_ms != 0 ? now_ms : 1;
		return true;
	}
	return !(b->kind == DMR_BURST_PI_HEADER && t3m.state == T3_FOLLOW && slot == t3m.call.slot);
}

// The RX tap: control bursts to the engine, activity on the followed slot. Voice and the rest go on to the stack
static bool t3_tap(const dmr_burst_t *b, uint32_t now_ms, void *ctx)
{
	radio_sm_t *sm = ctx;
	if (!sm->t3_on) {
		return false;
	}
	if (t3_ms_is_cap(&t3m)) {
		return t3_tap_cap(sm, b, now_ms);
	}
	uint8_t slot = (b->ts == 1 || b->ts == 2) ? (uint8_t)b->ts : 0;
	// TV_Inactive measures signal quality (6.6.2.3.2.9 a): every burst with a sync counts, a hang's idles included
	if (slot != 0) {
		t3_ms_activity(&t3m, now_ms, slot);
		if (b->kind == DMR_BURST_VOICE || b->kind == DMR_BURST_VOICE_LC_HEADER || b->kind == DMR_BURST_TERMINATOR_LC) {
			t3_ms_call_burst(&t3m, now_ms, slot, b->cc);
		}
		// Connect Plus: only voice holds a followed call, and an idle control channel's bursts hold the camp
		t3_ms_cp_burst(&t3m, now_ms, slot, b->cc,
			       b->kind == DMR_BURST_VOICE || b->kind == DMR_BURST_VOICE_LC_HEADER ? T3_CPB_VOICE :
			       b->kind == DMR_BURST_TERMINATOR_LC ? T3_CPB_END : T3_CPB_OTHER);
		if (sm->t3_tx_end_ms != 0) {
			uint32_t gap = now_ms - sm->t3_tx_end_ms;
			sm->t3_tx_end_ms = 0;
			radio_t3v.turns++;
			radio_t3v.turn_ms = gap > 0xFFFFu ? 0xFFFFu : (uint16_t)gap;
			if (radio_t3v.turn_ms > radio_t3v.turn_max_ms) {
				radio_t3v.turn_max_ms = radio_t3v.turn_ms;
			}
			if (gap > 90u) {
				radio_t3v.turn_slow++;
			}
		}
	}
	if (b->kind != DMR_BURST_CSBK && b->kind != DMR_BURST_MBC_HEADER && b->kind != DMR_BURST_MBC_CONT &&
	    b->kind != DMR_BURST_DATA_HEADER && b->kind != DMR_BURST_RATE_12_DATA) {
		return false;
	}
	if (t3m.state == T3_FOLLOW && t3m.call.data && b->kind != DMR_BURST_CSBK && b->kind != DMR_BURST_MBC_HEADER &&
	    b->kind != DMR_BURST_MBC_CONT) {
		return false;	// a packet data call: its data is the data service's (UDT is a control channel's)
	}
	if (slot == 0) {
		slot = sm->view.ch.timeslot;	// not known: the slot we listen to
	}
	if (b->len >= T3_CSBK_BYTES) {
		// Whether the data service can take packet data to the radio now (6.6.3.2.6)
#if CONFIG_DMR_DATA_CORE
		t3m.data_nack = dmr_call_data_busy() ? T3_RC_EQUIP_BUSY : 0u;
#else
		t3m.data_nack = T3_RC_MS_NOT_SUPPORTED;
#endif
		const uint8_t *data = b->payload;
		uint8_t recovered[T3_CSBK_BYTES];
		if (!b->crc_ok && sm->t3_recheck && (t3s.cfg.opts & T3_OPT_LISTEN_ONLY) &&
		    (b->kind == DMR_BURST_CSBK || b->kind == DMR_BURST_MBC_HEADER)) {
			memcpy(recovered, data, sizeof recovered);
			t3_crc_recover(recovered, b->kind == DMR_BURST_CSBK ? T3_CRC_MASK_CSBK : T3_CRC_MASK_MBC_HDR);
			data = recovered;
		}
		t3_ms_rx(&t3m, now_ms, slot, b->kind, b->cc, data);
		if (b->kind != DMR_BURST_RATE_12_DATA) {
			// A UDT header's opcode is in octet 9
			radio_t3v.last_rx_op = data[b->kind == DMR_BURST_DATA_HEADER ? 9 : 0] & 0x3Fu;
			radio_t3v.last_rx_slot = slot;
			radio_t3v.last_rx_ms = now_ms != 0 ? now_ms : 1;
		}
	}
	return true;
}

#if CONFIG_DMR_TRUNK_TX
// The system's talk target, as the emergency module's channel target too
static uint32_t t3_base_talk_id(bool *group)
{
	const radio_t3_setup_t *s = &t3s;
	*group = !s->talk_private;
	if (s->talk_id != 0) {
		return s->talk_id;
	}
	*group = true;
	if (t3m.dgna_onekey != 0) {
		return t3m.dgna_onekey;	// DGNA's One-key talkgroup (6.6.8.1)
	}
	for (uint8_t i = 0; i < s->cfg.ntg; i++) {
		if (s->cfg.tg[i].flags & T3_TG_TALK) {
			return s->cfg.tg[i].id;
		}
	}
	return s->cfg.ntg != 0 ? s->cfg.tg[0].id : 0;
}

// PTT's target: in emergency, the emergency target; else the focused row's (one call), the one chosen for now, the
// system's own, as on a conventional channel
static uint32_t t3_talk_id(const radio_sm_t *sm, bool *group)
{
#if CONFIG_DMR_EMERGENCY
	if (dmr_emergency_in_progress()) {
		uint32_t id;
		bool priv;
		dmr_emergency_target(&id, &priv);
		if (id != 0) {
			*group = !priv;
			return id;
		}
	}
#endif
	if (sm->focus_id != 0) {
		*group = !sm->focus_private;
		return sm->focus_id;
	}
	if (sm->manual) {
		*group = !sm->manual_private;
		return sm->manual_id;
	}
	return t3_base_talk_id(group);
}
#endif

static void t3_publish(radio_sm_t *sm)
{
	radio_t3_view_t *v = &radio_t3v;
	const t3_ms_t *m = &t3m;
	v->on = sm->t3_on;
	v->state = (uint8_t)m->state;
	v->reg = (uint8_t)m->reg;
	v->confirmed = m->confirmed;
	v->syscode = m->syscode;
	v->tscc_lcn = m->tscc.lcn;
	v->rx_hz = sm->view.ch.rx_hz;
	v->tx_hz = sm->view.ch.tx_hz;
	v->slot = sm->t3_both ? 0 : sm->view.ch.timeslot;
	v->cc = sm->t3_cc;
	v->aloha_mask = m->aloha.mask;
	v->aloha_sf = m->aloha.service_fn;
	v->aloha_nrand = m->aloha.nrand_wait;
	v->aloha_backoff = m->aloha.backoff;
	v->aloha_reg = m->aloha.reg;
	v->call_dst = m->call.dst;
	v->call_src = m->call.src;
	v->call_group = m->call.group;
	v->call_ours = m->call.ours;
	v->ax_svc = (uint8_t)m->ax.svc;
	v->ax_result = (uint8_t)m->ax.result;
	v->ax_reason = m->ax.reason;
	v->ax_state = (uint8_t)m->ax.state;
	v->ax_info = m->ax.info;
	v->own_status = m->own_status;
	v->reg_tgs = m->reg_tgs;
	_Static_assert(T3_RA_LOG == sizeof(v->ra) / sizeof(v->ra[0]), "the view holds the whole log");
	v->nra = (uint8_t)(m->st.ra_tries < T3_RA_LOG ? m->st.ra_tries : T3_RA_LOG);
	for (uint8_t i = 0; i < v->nra; i++) {
		uint8_t k = (uint8_t)((m->st.ra_tries - v->nra + i) % T3_RA_LOG);
		v->ra[i].tx_ms = m->st.ra_log[k].tx_ms;
		v->ra[i].rx_ms = m->st.ra_log[k].rx_ms;
		v->ra[i].tx_slot = m->st.ra_log[k].tx_slot;
		v->ra[i].frames = m->st.ra_log[k].frames;
		v->ra[i].rx_slot = m->st.ra_log[k].rx_slot;
		v->ra[i].op = m->st.ra_log[k].op;
		v->ra[i].air_ms = m->st.ra_log[k].air_ms;
	}
	v->reg_tg_ok = m->reg_tg_ok;
	v->call_data = m->call.data;
	v->stunned = m->stunned;
	v->stuns = m->stuns;
	v->revives = m->revives;
	v->auth_key = m->cfg != NULL && m->cfg->auth_key_set;
	v->auths = m->auths;
	v->massregs = m->massregs;
	v->moves = m->moves;
	v->ps_rq = m->ps_rq;
	v->ps_offset = m->ps_offset;
	v->asleep = m->asleep;
	v->sleeps = m->sleeps;
	v->csc_valid = m->csc_valid;
	v->csc = m->csc;
	v->ip_advised = m->ip_advised;
	v->ahoys = m->st.ahoys;
	v->ahoy_src = m->st.ahoy_src;
	v->ahoy_ms = m->st.ahoy_ms;
	v->ahoy_kind = m->st.ahoy_kind;
	_Static_assert(RADIO_T3_DGNA == T3_DGNA_MAX, "the view holds the DGNA list");
	memcpy(v->dgna, m->dgna, sizeof(v->dgna));
	v->ndgna = m->ndgna;
	v->dgna_onekey = m->dgna_onekey;
	v->dgna_alias_tg = m->dgna_alias_tg;
	v->dgnas = m->dgnas;
	v->divert_to = m->ax.divert_to;
	v->divert_group = m->ax.divert_group;
	v->als_calls = m->als_calls;
	v->killed = m->killed;
	v->kills = m->kills;
	v->tscc_auth_fails = m->tscc_auth_fails;
	v->call_als = m->call.als;
#if CONFIG_DMR_DATA_CORE && CONFIG_DMR_TRUNK_TX
	v->pd_wait = data_tx.t3_wait;
#endif
	v->st_count = m->status_rx.count;
	v->st_src = m->status_rx.src;
	v->st_dst = m->status_rx.dst;
	v->st_group = m->status_rx.group;
	v->st_value = m->status_rx.value;
	v->st_ms = m->status_rx.ms;
	v->sd_count = m->sd_rx.count;
	v->sd_src = m->sd_rx.src;
	v->sd_dst = m->sd_rx.dst;
	v->sd_group = m->sd_rx.group;
	v->sd_format = m->sd_rx.format;
	v->sd_len = m->sd_rx.len;
	memcpy(v->sd_data, m->sd_rx.data, sizeof(v->sd_data));
	v->sd_ms = m->sd_rx.ms;
#if CONFIG_DMR_TRUNK_GW
	v->cli_count = m->cli.count;
	v->cli_gw = m->cli.gw;
	v->call_cli = m->call.cli;
	v->cli_dst = m->cli.dst;
	v->cli_group = m->cli.group;
	v->cli_n = m->cli.n;
	memcpy(v->cli_bcd, m->cli.bcd, sizeof(v->cli_bcd));
	v->cli_ms = m->cli.ms;
#endif
#if CONFIG_DMR_TRUNK_SUPL
	v->supl_count = m->supl_rx.count;
	v->supl_src = m->supl_rx.src;
	v->supl_dst = m->supl_rx.dst;
	v->supl_group = m->supl_rx.group;
	v->supl_format = m->supl_rx.format;
	v->supl_len = m->supl_rx.len;
	memcpy(v->supl_data, m->supl_rx.data, sizeof(v->supl_data));
	v->supl_ms = m->supl_rx.ms;
#endif
	v->ptt_wait = sm->t3_ptt_wait;
	v->can_talk = t3_ms_can_talk(m);
	v->ticks = sm->t3_ticks;
	v->csbk = m->st.csbk;
	v->crc_bad = m->st.crc_bad;
	v->grants = m->st.grants;
	v->followed = m->st.followed;
	v->unmapped = m->st.unmapped;
	v->lent = m->st.lent;
	v->lent_calls = m->st.lent_calls;
	v->last_unmapped = m->st.last_unmapped;
	v->returns = m->st.returns;
	v->hunts = m->st.hunts;
	v->foreign = m->st.foreign;
	v->learned = m->st.learned;
	v->sent = m->st.sent;
	v->ra_tries = m->st.ra_tries;
	v->votes = m->st.votes;
	v->vote_moves = m->st.vote_moves;
	v->weak_leaves = m->st.weak_leaves;
	v->adj_refused = m->st.adj_refused;
	v->level_dbm = m->level_dbm;
	v->leave_dbm = t3s.cfg.leave_dbm;
	v->reg_area = m->reg_area;
	v->dmrla = t3s.cfg.dmrla;
	v->vote_on = m->vote.on;
	v->hunt_strict = m->hunt_strict;
	_Static_assert(T3_ADJ_MAX == sizeof v->adj / sizeof v->adj[0], "radio_t3_view_t.adj");
	v->nadj = m->nadj;
	for (uint8_t i = 0; i < m->nadj; i++) {
		v->adj[i].rx_hz = m->adj[i].chan.rx_hz;
		v->adj[i].sys14 = m->adj[i].sys14;
		v->adj[i].prio = (uint8_t)(m->adj[i].conf_prio << 4 | m->adj[i].adj_prio);
		v->adj[i].dbm = m->adj[i].dbm;
		v->adj[i].sampled_ms = m->adj[i].sampled_ms;
	}
	v->own_id = t3s.cfg.own_id;
}

// The settings' t3_stun for a stun of codeplug system sys (n + 1; 0 = a staged system, never kept)
static uint8_t t3_stun_word(uint8_t sys, uint8_t model, uint16_t net)
{
	if (sys == 0 || sys > RADIO_T3_SYSTEMS) {
		return 0;
	}
	uint8_t h = (uint8_t)(model ^ net ^ (net >> 4) ^ (net >> 8));
	return (uint8_t)(SETTINGS_T3_STUN | ((sys - 1u) << 4) | (h & 0x0Fu));
}

#if CONFIG_DMR_TRUNK_GW
// RREQ_T3_DIAL: the 16 BCD nibbles radio_req_t3_dial packs, into the system in use (the engine reads cfg.dial when
// the gateway asks); a new start copies the staged system's digits again
static void t3_dial(int32_t a, uint32_t b)
{
	uint32_t w[2] = { (uint32_t)a, b };
	uint8_t n = 0;
	memset(t3s.dial, 0xFF, sizeof t3s.dial);
	while (n < 16u) {
		uint8_t d = (uint8_t)(w[n / 8u] >> (28u - 4u * (n % 8u)) & 0xFu);
		if (d > 0xBu) {
			break;
		}
		t3s.dial[n / 2u] = (uint8_t)(n & 1u ? (t3s.dial[n / 2u] & 0xF0u) | d : (d << 4) | 0x0Fu);
		n++;
	}
	t3s.cfg.dial_n = n;
}
#endif

// A short data poll from the menus (6.6.5): the system's prearranged format and size; the answer comes as short data
// (into the inbox, t3_sd_inbox). A poll that can't start, is refused or goes unanswered counts in poll_fails
static void t3_poll(radio_sm_t *sm, uint32_t dst, uint32_t now_ms)
{
	radio_t3v.polls++;
#if CONFIG_DMR_TRUNK_TX
	uint8_t fmt = t3s.cfg.poll_len != 0 || t3s.cfg.poll_format != 0 ? t3s.cfg.poll_format : T3_UDTF_ISO8;
	uint8_t blocks = t3s.poll_blocks != 0 ? t3s.poll_blocks : T3_UDT_BLOCKS_MAX;
	if (sm->t3_on && !sm->t3_polling && t3_ms_sdata_poll(&t3m, now_ms, dst, fmt, blocks)) {
		sm->t3_polling = true;
		return;
	}
#else
	(void)dst;
	(void)now_ms;
#endif
	(void)sm;
	radio_t3v.poll_fails++;
}

static void t3_poll_tick(radio_sm_t *sm)
{
	const t3_ms_t *m = &t3m;
	if (!sm->t3_polling || (m->ax.svc == T3_SVC_SDPOLL && (m->ax.state != T3_AX_IDLE || m->ax.result == T3_RES_PENDING))) {
		return;
	}
	sm->t3_polling = false;
	if (m->ax.svc != T3_SVC_SDPOLL || m->ax.result != T3_RES_DONE) {
		radio_t3v.poll_fails++;
	}
}

// Short data text to the radio (6.6.4; a reply to its own poll too) goes into the message inbox as a received message.
// Other formats (binary, BCD, addresses, NMEA, IP) stay for the debug link only
static void t3_sd_inbox(radio_sm_t *sm)
{
	if (t3m.sd_rx.count == sm->t3_sd_seen) {
		return;
	}
	sm->t3_sd_seen = t3m.sd_rx.count;
#if CONFIG_DMR_DATA_CORE
	char text[(T3_UDT_MAX * 8) / 7 + 1];	// the most a UDT holds: ISO 7 bit, 52 characters (on the radio task's stack)
	if (!dmrDataDecodeUdtText(t3m.sd_rx.format, t3m.sd_rx.data, t3m.sd_rx.len * 8, text, sizeof text)) {
		return;
	}
	size_t n = strlen(text);
	while (n > 0 && text[n - 1] == 0x7F) {
		text[--n] = '\0';	// ISO 7 bit: the pad bits of the last octet, all ones, read as one more character
	}
	dmrDataServiceInboxAdd(t3m.sd_rx.src, t3m.sd_rx.dst, t3m.sd_rx.group, text);
#endif
}

// A stun or revive taken on a codeplug system: kept in the settings (written once the changes rest)
static void t3_keep_stun(radio_sm_t *sm, uint32_t now_ms)
{
	uint8_t want = t3m.stunned ? t3_stun_word(radio_t3v.sys, t3s.cfg.auth.model, t3s.cfg.auth.net) : 0u;
	if (want == sm->t3_stun_kept) {
		return;
	}
	settings_t *st = settings_begin();
	if (want != 0) {
		st->t3_stun = want;
	} else if (st->t3_stun == sm->t3_stun_kept) {
		st->t3_stun = 0;	// revived: only this system's stun goes
	}
	settings_end(now_ms);
	sm->t3_stun_kept = want;
}

// A kill taken (6.4.10.0: the radio "shall lose all DMR functionality"): kept in the settings, and the DMR stack stops
// now and never starts again until a factory reset clears it. FM stays
static void t3_keep_kill(radio_sm_t *sm, uint32_t now_ms)
{
	if (!t3m.killed || sm->dmr_killed) {
		return;
	}
	settings_t *st = settings_begin();
	st->t3_kill |= SETTINGS_T3_KILLED;
	settings_end(now_ms);
	sm->dmr_killed = true;
	sm->view.dmr.killed = true;
	if (sm->dmr_running) {
		dmr_end(sm);
		sm->view.dmr.active = false;
	}
	changed(sm);
}

// Digital monitor on a trunked channel follows every talkgroup's grant (T3_OPT_MONITOR), as it hears every talkgroup
// on a conventional one; off, the system's own setting again (t3_monitor_set, taken where t3s is loaded: t3s keeps
// monitor's bit while the engine stops for the fallback and starts again). The engine reads the option at each grant:
// a call already followed plays to its end
static void t3_monitor(radio_sm_t *sm)
{
	// N2UGS: a talkgroup chosen alone (t3_follow) mutes the system's own follow-everything; digital monitor still hears all
	if ((sm->t3_monitor_set && !sm->t3_solo) || hear_all_on(sm)) {
		t3s.cfg.opts |= T3_OPT_MONITOR;
	} else {
		t3s.cfg.opts &= (uint16_t)~T3_OPT_MONITOR;
	}
}

// N2UGS: on a listen-only trunked channel the talk target chosen for now (Up / Down, the picker) is the one talkgroup
// followed, so each talkgroup of the channel's RX group list can be heard alone; back to the channel's default follows
// the whole list again. On a system that transmits a chosen target only changes what PTT calls, as before. The engine
// reads the talkgroups at each grant: a call already followed plays to its end
static void t3_follow(radio_sm_t *sm)
{
	if (!sm->t3_tagged || sm->view.vfo) {
		return;
	}
	bool solo = sm->manual && !sm->manual_private && (t3s.cfg.opts & T3_OPT_LISTEN_ONLY) != 0;
	if (!solo && !sm->t3_solo) {
		return;
	}
	uint8_t ntg = t3s.cfg.ntg;
	t3_tg_t tg[T3_TG_MAX];
	memcpy(tg, t3s.cfg.tg, sizeof(tg));
	if (solo) {
		radio_t3_solo(&t3s, sm->manual_id);
	} else {
		radio_t3_talk(&sm->view.ch, &t3s);
	}
	sm->t3_solo = solo;
	t3_monitor(sm);
	if (sm->t3_on && (ntg != t3s.cfg.ntg || memcmp(tg, t3s.cfg.tg, ntg * sizeof(tg[0])) != 0)) {
		t3_ms_groups_changed(&t3m, sm->t3_now);
	}
}

// Start the engine on t3s
static void t3_begin(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->t3_on) {
		t3_ms_stop(&t3m);
		sm->t3_on = false;
	}
	if (t3s.cfg.own_id == 0) {
		t3s.cfg.own_id = sm->own_id;
	}
	if (t3s.cfg.nctrl == 0 || (t3s.cfg.own_id == 0 && !(t3s.cfg.opts & T3_OPT_LISTEN_ONLY))) {
		radio_t3v.unavail = true;	// nothing to hunt on, or no ID: shown, not silently idle
		t3_publish(sm);
		return;
	}
	if (t3s.cfg.leave_dbm == 0) {
		t3s.cfg.leave_dbm = sm->set.roam_rssi_dbm;	// the roaming threshold: weak below it (6.3.2.3)
	}
#if CONFIG_DMR_DATA_CORE
	// IP through the system: its gateway learns the radio's address at registration (6.4.11), the CAI address of
	// the ID the radio registers with
	t3s.cfg.ip_addr = t3s.ip_gw ? dmrDataIdAddress(false, t3s.cfg.reg_id != 0 ? t3s.cfg.reg_id : t3s.cfg.own_id) : 0u;
#endif
	// The view's counters start over with the engine; the channel's system and the fallback are the radio core's
	uint8_t sys = radio_t3v.sys, fallback = radio_t3v.fallback;		// not a whole copy: the view is big
	uint32_t fallbacks = radio_t3v.fallbacks, backs = radio_t3v.backs;
	uint16_t polls = radio_t3v.polls, poll_fails = radio_t3v.poll_fails;
	memset(&radio_t3v, 0, sizeof(radio_t3v));
	radio_t3v.polls = polls;
	radio_t3v.poll_fails = poll_fails;
	radio_t3v.sys = sys;
	radio_t3v.fallback = fallback;
	radio_t3v.fallbacks = fallbacks;
	radio_t3v.backs = backs;
	radio_t3v.ip_gw = t3s.ip_gw;
	radio_t3v.last_tx_op = 0xFF;
	sm->t3_tx_end_ms = 0;
	sm->t3_sent_report = 0;
	sm->t3_on = true;
	sm->t3_sending = false;
	sm->t3_tune_held = false;
	sm->t3_ptt_wait = false;
	sm->t3_als_keyed = false;
	sm->t3_als_quiet_ms = 0;
	sm->t3_talking = false;
	sm->t3_ticks = dmr_call_ticks(NULL);
	sm->t3_slot = 0;
	sm->t3_hunt_ms = now_ms | 1u;	// hunting from now (the fallback's clock)
	memset(sm->t3_at, 0, sizeof(sm->t3_at));
	sm->t3_cc = t3s.cc;
	t3_monitor(sm);
	dmr_call_set_rx_tap(t3_tap, sm);
	// A stun outlasts leaving the system and coming back (6.4.9): it is the network's, so another network's
	// doesn't carry over
	static int32_t last_net = -1;
	int32_t net = (int32_t)(((uint32_t)t3s.cfg.auth.model << 16) | t3s.cfg.auth.net);
	bool stunned = t3m.stunned && net == last_net;
	// ... and a restart, for a codeplug system: kept in the settings with the system's slot and network
	sm->t3_stun_kept = t3_stun_word(radio_t3v.sys, t3s.cfg.auth.model, t3s.cfg.auth.net);
	settings_t *st = settings_begin();
	bool kept = sm->t3_stun_kept != 0 && st->t3_stun == sm->t3_stun_kept;
	settings_end(now_ms);
	stunned = stunned || kept;
	if (!kept) {
		sm->t3_stun_kept = 0;
	}
	bool killed = t3m.killed || sm->dmr_killed;	// any network's
	last_net = net;
	t3_ms_start(&t3m, &t3s.cfg, now_ms);
	sm->t3_sd_seen = t3m.sd_rx.count;
	t3_ms_set_stunned(&t3m, stunned);
	t3_ms_set_killed(&t3m, killed);
	t3_publish(sm);
	changed(sm);
}

void radio_sm_t3_brief(radio_sm_t *sm)
{
	const radio_t3_view_t *x = &radio_t3v;
	radio_t3_brief_t *b = &sm->view.t3;
	b->on = x->on;
	b->sys = x->sys;
	b->unavail = x->unavail;
	b->fallback = x->fallback;
	b->fallbacks = x->fallbacks;
	b->backs = x->backs;
	b->state = x->state;
	b->reg = x->reg;
	b->polls = x->polls;
	b->poll_fails = x->poll_fails;
	b->call_tg = x->on && x->state == T3_FOLLOW && x->call_group && !x->call_data ? x->call_dst : 0;
	b->solo = sm->t3_solo;
}

// RADIO_T3_START: the debug link's staged system, on whatever channel the radio is on
static void t3_start(radio_sm_t *sm, uint32_t now_ms)
{
	t3_off(sm);
	sm->t3_recheck = false;
	t3s = *radio_t3_staged();
	radio_t3_fix(&t3s);
	sm->t3_monitor_set = (t3s.cfg.opts & T3_OPT_MONITOR) != 0;
	t3_begin(sm, now_ms);
}

static void t3_leave(radio_sm_t *sm)
{
	if (!sm->t3_on) {
		return;
	}
	t3_rx_sleep(sm, false, sm->t3_now);
	t3_ms_stop(&t3m);
	sm->t3_on = false;
#if CONFIG_DMR_DATA_CORE && CONFIG_DMR_TRUNK_TX
	if (data_tx.t3_wait) {
		data_t3_fail(DMR_TX_ERR_REJECTED);	// the system went before its channel came
	}
	data_tx.t3_sent = false;	// its data call went with the engine: not the next engine's to end
#endif
	sm->t3_both = false;
	sm->t3_ptt_wait = false;
	if (sm->t3_polling) {
		sm->t3_polling = false;
		radio_t3v.poll_fails++;		// left before the answer
	}
	dmr_call_set_rx_tap(NULL, NULL);
	t3_publish(sm);
}

// The system goes, and with it the fallback and the channel's tag (a conventional channel, the VFO, the debug link)
static void t3_off(radio_sm_t *sm)
{
	t3_leave(sm);
	sm->t3_solo = false;
	sm->t3_pending = false;
	sm->t3_tagged = false;
	sm->t3_fb = 0;
	sm->t3_fb_number = 0;
	radio_t3v.sys = 0;
	radio_t3v.unavail = false;
	radio_t3v.fallback = 0;
}

// A channel selected (docs/spec/dmr-trunking-codeplug.md 4): a trunked one starts its system, or on the system running
// takes the channel's talk target and talkgroups; an unavailable one leaves any; a conventional one leaves it. True:
// the system running kept its engine and channel
static bool t3_channel(radio_sm_t *sm, uint16_t number, const channel_t *ch)
{
	if (number == 0 || ch->kind != CODEPLUG_KIND_DMR_TRUNK) {
		t3_off(sm);
		return false;
	}
	sm->t3_fb = 0;
	radio_t3v.fallback = 0;
	radio_t3v.unavail = false;
	sm->t3_tagged = true;
	sm->t3_solo = false;		// a talkgroup chosen alone ends with its channel (N2UGS)
	sm->t3_recheck = ch->accept_bad_crc;
	if (sm->t3_on && t3s.sys == ch->system && sm->t3_ch_rx == ch->rx_only && sm->t3_kv == codeplug_kv_serial()) {
		// Another channel of the system running: the same TSCC, the new channel's talkgroups
		uint8_t ntg = t3s.cfg.ntg;
		t3_tg_t tg[T3_TG_MAX];
		memcpy(tg, t3s.cfg.tg, sizeof(tg));
		radio_t3_talk(ch, &t3s);
		t3_monitor(sm);
		sm->t3_fb_number = radio_t3_fallback(number, &t3s, &sm->t3_fb_ch);
		if (ntg != t3s.cfg.ntg || memcmp(tg, t3s.cfg.tg, ntg * sizeof(tg[0])) != 0) {
			t3_ms_groups_changed(&t3m, sm->t3_now);
		}
		return true;
	}
	t3_leave(sm);
	sm->t3_pending = false;
	// (a channel that names no system still shows as a trunked one)
	radio_t3v.sys = (uint8_t)(ch->system < CODEPLUG_SYSTEM_NONE ? ch->system + 1u : CODEPLUG_SYSTEM_NONE);
	if (!radio_t3_load(ch->system, &t3s)) {
		radio_t3v.unavail = true;	// no such system, no control channel, or no key where the system needs one
		sm->t3_fb_number = 0;
		return false;
	}
	if (!ch->rx_only && !(t3s.cfg.opts & T3_OPT_LISTEN_ONLY) && t3s.cfg.own_id == 0 && sm->own_id == 0) {
		radio_t3v.unavail = true;	// no ID to register with: the system's record nor the radio's
		sm->t3_fb_number = 0;
		return false;
	}
	sm->t3_kv = codeplug_kv_serial();
	sm->t3_ch_rx = ch->rx_only;
	if (ch->rx_only) {
		// A receive-only channel never transmits (channel-modes.md 2.1): no registration from it either
		t3s.cfg.opts |= T3_OPT_LISTEN_ONLY;
	}
	if (!(t3s.cfg.opts & T3_OPT_LISTEN_ONLY)) {
		// The system code learned from the air (dmr-trunking-codeplug.md 1) only for listening: a radio that
		// transmits registers on the system its codeplug names, never on whichever it heard first
		t3s.cfg.opts &= (uint16_t)~T3_OPT_LEARN_SYSCODE;
	}
	sm->t3_monitor_set = (t3s.cfg.opts & T3_OPT_MONITOR) != 0;
	radio_t3_talk(ch, &t3s);
	sm->t3_fb_number = radio_t3_fallback(number, &t3s, &sm->t3_fb_ch);
	sm->t3_pending = true;		// started by t3_tick, which has the clock
	return false;
}

// To the fallback channel (12.5): the engine stops, the radio works the channel as any conventional one
static void t3_to_fallback(radio_sm_t *sm, uint32_t now_ms)
{
	t3_leave(sm);
	if (sm->t3_fb == 0) {
		radio_t3v.fallbacks++;
	}
	sm->t3_fb = 1;
	radio_t3v.fallback = 1;
	load_channel(sm, &sm->t3_fb_ch);
	tune(sm, now_ms);
	sm->t3_probe_ms = now_ms + RADIO_T3_PROBE_MS;
	changed(sm);
}

// On the fallback channel: look for the TSCC every RADIO_T3_PROBE_MS while the channel is quiet
static void t3_fallback_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->t3_fb != 1 || (int32_t)(now_ms - sm->t3_probe_ms) < 0) {
		return;
	}
	bool quiet = sm->view.state == RS_IDLE && !sm->ptt &&
		     (sm->view.last_rx_ms == 0 || now_ms - sm->view.last_rx_ms >= RADIO_T3_PROBE_QUIET_MS) &&
		     (sm->view.last_tx_ms == 0 || now_ms - sm->view.last_tx_ms >= RADIO_T3_PROBE_QUIET_MS);
	if (!quiet) {
		return;		// tried again at the next tick: the probe waits for the channel to go quiet
	}
	sm->t3_fb = 2;
	radio_t3v.fallback = 2;
	t3_begin(sm, now_ms);
	sm->t3_probe_ms = now_ms + RADIO_T3_PROBE_HUNT_MS;
}

static void t3_stop(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->t3_on) {
		return;
	}
	if (sm->t3_als_keyed) {
		sm->t3_als_keyed = false;
		ptt_release(sm, false, now_ms);
	}
	t3_off(sm);
	// Back to the channel or the VFO the user had
	channel_t ch;
	if (sm->view.vfo) {
		sm->view.ch = sm->vfo_ch;
	} else if (sm->have_channels && codeplug_channel(sm->view.channel_number, &ch)) {
		sm->view.ch = ch;
	}
	tune(sm, now_ms);
}

static void t3_request(radio_sm_t *sm, uint8_t cmd, uint32_t now_ms)
{
	switch (cmd) {
	case RADIO_T3_START:
		t3_start(sm, now_ms);
		break;
	case RADIO_T3_STOP:
		t3_stop(sm, now_ms);
		break;
#if CONFIG_DMR_TRUNK_TX
	case RADIO_T3_DEREG:
		if (sm->t3_on) {
			(void)t3_ms_deregister(&t3m, now_ms);
		}
		break;
	case RADIO_T3_END:
		if (sm->t3_on) {
			t3_ms_end_call(&t3m, now_ms);
		}
		break;
	case RADIO_T3_STATUS:
		if (sm->t3_on) {
			const radio_t3_setup_t *st = radio_t3_staged();
			(void)t3_ms_status(&t3m, now_ms, st->sd_dst, st->sd_group, st->sd_status);
		}
		break;
	case RADIO_T3_SDATA:
		if (sm->t3_on) {
			const radio_t3_setup_t *st = radio_t3_staged();
			(void)t3_ms_sdata(&t3m, now_ms, st->sd_dst, st->sd_group, st->sd_format, st->sd_data, st->sd_len);
		}
		break;
	case RADIO_T3_ALS:
		if (sm->t3_on) {
			const radio_t3_setup_t *st = radio_t3_staged();
			(void)t3_ms_request_als(&t3m, now_ms, st->sd_dst, st->sd_group);
		}
		break;
	case RADIO_T3_SDPOLL:
		if (sm->t3_on) {
			const radio_t3_setup_t *st = radio_t3_staged();
			(void)t3_ms_sdata_poll(&t3m, now_ms, st->sd_dst, st->sd_format, st->sd_len);
		}
		break;
	case RADIO_T3_INTERRUPT:
	case RADIO_T3_ALS_END:
		if (sm->t3_on && !sm->ptt) {
			(void)t3_ms_interrupt(&t3m, now_ms, cmd == RADIO_T3_ALS_END);
		}
		break;
	case RADIO_T3_DIVERT:
		if (sm->t3_on) {
			const radio_t3_setup_t *st = radio_t3_staged();
			if (st->div_mode == RADIO_T3_DIV_SET) {
				(void)t3_ms_divert(&t3m, now_ms, st->div_svcs, st->sd_dst, st->sd_group);
			} else {
				(void)t3_ms_divert_clear(&t3m, now_ms, st->div_svcs, st->div_mode == RADIO_T3_DIV_CLEAR_IN);
			}
		}
		break;
#endif
	default:
		break;
	}
}

// PTT on a trunked system. True: handled here (a request on the control channel; PTT stays held while it runs)
static bool t3_ptt_down(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->t3_on) {
		return false;
	}
	if (t3_ms_can_talk(&t3m)) {
		sm->t3_talking = true;
		return false;	// on the payload channel: the stack sends the voice
	}
#if CONFIG_DMR_TRUNK_TX
	bool group;
	uint32_t dst = t3_talk_id(sm, &group);
	bool emergency = false;
#if CONFIG_DMR_EMERGENCY
	emergency = dmr_emergency_in_progress();
#endif
	if (t3m.state == T3_CAMPED && dst != 0 && t3_ms_request(&t3m, now_ms, dst, group, emergency)) {
		sm->t3_ptt_wait = true;
		sm->ptt = true;
		changed(sm);
		return true;
	}
#endif
	deny(sm, TXDENY_NO_DMR);
	return true;
}

static void t3_ptt_up(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->t3_on) {
		return;
	}
#if CONFIG_DMR_TRUNK_TX
	if (sm->t3_ptt_wait) {
		sm->t3_ptt_wait = false;
		if (t3m.ax.state != T3_AX_IDLE) {
			t3_ms_cancel(&t3m, now_ms);
		}
	}
#endif
	sm->t3_talking = false;
	(void)now_ms;
}

#if CONFIG_DMR_TRUNK_TX
// An Ambient Listening call to the radio (6.6.2.6.3): it transmits with no one at the PTT until T_ALS, then ends the
// call (terminator, then P_MAINT). A user's PTT meanwhile is the user's
static void t3_als_tick(radio_sm_t *sm, uint32_t now_ms)
{
	bool want = t3_ms_als_tx(&t3m, now_ms);
	if (want && !sm->t3_als_keyed && !sm->ptt) {
		ptt_down(sm, now_ms);
		sm->t3_als_keyed = sm->ptt;
		sm->t3_als_quiet_ms = 0;
	} else if (!want && sm->t3_als_keyed) {
		sm->t3_als_keyed = false;
		ptt_release(sm, false, now_ms);
		sm->t3_als_quiet_ms = now_ms | 1u;
	}
	if (sm->t3_als_quiet_ms != 0 && (int32_t)(now_ms - sm->t3_als_quiet_ms) >= 360) {	// quiet may be 1 ms ahead
		sm->t3_als_quiet_ms = 0;
		if (t3_ms_als_over(&t3m, now_ms)) {
			t3_ms_end_call(&t3m, now_ms);
		}
	}
}
#endif

#if CONFIG_DMR_TRUNK_TX && CONFIG_DMR_EMERGENCY
// An emergency alarm heard (status 126) raises the alert; the radio's own emergency over, its alarm is canceled with
// status 124 to the same target (361-4 6.6.6.3.2)
static void t3_emergency_tick(uint32_t now_ms)
{
	const t3_ms_t *m = &t3m;
	if (m->status_rx.count != t3_em.status_seen) {
		t3_em.status_seen = m->status_rx.count;
		if (m->status_rx.value == T3_STATUS_EMERGENCY) {
			dmr_emergency_heard(DMR_EMERGENCY_ALERT_ALARM, m->status_rx.src, m->status_rx.dst, m->status_rx.group,
					    now_ms);
		}
	}
	if (t3_em.alarm_sent && !dmr_emergency_in_progress() && t3s.sys == t3_em.alarm_sys && m->state == T3_CAMPED &&
	    m->ax.state == T3_AX_IDLE && !data_tx.t3_wait &&
	    t3_ms_status(&t3m, now_ms, t3_em.alarm_dst, t3_em.alarm_group, T3_STATUS_EMERGENCY_CANCEL)) {
		t3_em.alarm_sent = false;
	}
}
#endif

// Each radio tick while a system is selected: the slots since the last tick, then the engine's actions
static void t3_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->t3_pending) {
		sm->t3_pending = false;
		t3_begin(sm, now_ms);
	}
	t3_fallback_tick(sm, now_ms);
	if (!sm->t3_on) {
		return;
	}
	t3_monitor(sm);
	uint32_t tc = dmr_call_ticks(NULL);
	uint32_t n = tc - sm->t3_ticks;
	if (n > 8u) {
		n = 8u;		// a stall: the engine only needs the frames to count, not every one
	}
	for (uint32_t i = 0; i < n; i++) {
		// The tick's slot when the modem knows it, else alternating; its CACH's AT bit when the modem reads it. A
		// modem that never reports AT gets every slot as free, so random access still runs (docs 7)
		int8_t kts;
		uint8_t fl = dmr_call_tick_at(tc - n + 1u + i, &kts);
		uint8_t slot = (kts == 1 || kts == 2) ? (uint8_t)kts : (sm->t3_slot == 1 ? 2u : 1u);
		sm->t3_slot = slot;
		// fl is the AT of the CACH naming this slot; the one for this slot's inbound may be the other's (t3_ms_at_tc)
		sm->t3_at[slot - 1u] = fl;
		fl = sm->t3_at[t3_ms_at_tc(&t3m, slot) - 1u];
		bool known = (fl & DMR_TICK_AT_KNOWN) != 0;
		if (known) {
			radio_t3v.at_known++;
			if (fl & DMR_TICK_AT_BUSY) {
				radio_t3v.at_busy++;
			}
		}
		t3_ms_slot(&t3m, now_ms, slot, true, known && (fl & DMR_TICK_AT_BUSY) != 0);
	}
	sm->t3_ticks = tc;
	sm->t3_now = now_ms;
	// The stack's report on our last burst list, after the frames before it were counted: a random access burst's
	// answer window runs from here
	if (sm->t3_sent_report != 0) {
		t3_ms_sent(&t3m, now_ms, sm->t3_sent_report == 1u);
		sm->t3_sent_report = 0;
	}
	// The CACH short LC (C_SYS_Parms): the system's identity check and the Common_Slot_Counter power save counts by
	uint32_t slc, slc_bad;
	uint32_t slc_n = dmr_call_short_lc(&slc, &slc_bad);
	if (slc_n != sm->t3_slc_n) {
		sm->t3_slc_n = slc_n;
		t3_ms_slc(&t3m, now_ms, slc);
	}
	radio_t3v.slc_ok = slc_n;
	radio_t3v.slc_bad = slc_bad;
	radio_t3v.ticks += n;
	// Talking (or sending data) on the payload channel: the radio doesn't hear its own slot, so its transmission is the
	// call's activity (TV_Inactive would otherwise pull it back to the control channel mid-sentence)
	if (n != 0 && t3m.state == T3_FOLLOW && (sm->view.state == RS_TX || sm->dmr_keyed)) {
		t3_ms_activity(&t3m, now_ms, sm->view.ch.timeslot);
	}

	if (n != 0 && t3m.state != T3_FOLLOW) {
		t3_ms_level(&t3m, now_ms, sm->view.rssi_dbm);	// once a frame: the TSCC's or the one hunted or sampled
	}

	if (sm->t3_tune_held && (!sm->t3_sending || now_ms - sm->t3_tune_ms >= RADIO_T3_TUNE_HOLD_MS)) {
		t3_retune(sm, &sm->t3_tune_chan, sm->t3_tune_slot, now_ms);
	}
	t3_act_t a;
	while (t3_ms_poll(&t3m, now_ms, &a)) {
		if (a.type == T3_ACT_TUNE) {
			t3_tune(sm, &a, now_ms);
		} else if (a.type == T3_ACT_SEND) {
			t3_send(sm, &a, now_ms);
		}
	}
	t3_rx_sleep(sm, t3_ms_asleep(&t3m) && board.radio->rx_sleep_dmr && board.radio->rx_sleep != NULL &&
		    sm->board_mode == RADIO_MODE_DMR && sm->view.state == RS_IDLE && !sm->ptt, now_ms);
#if CONFIG_DMR_DATA_CORE && CONFIG_DMR_TRUNK_TX
	data_t3_tick(sm, now_ms);
#endif
#if CONFIG_DMR_TRUNK_TX && CONFIG_DMR_EMERGENCY
	t3_emergency_tick(now_ms);
#endif
	// Fallback (12.5): hunting with no TSCC for the hold time goes to it; a probe from it that finds the TSCC stays
	if (t3m.state != T3_HUNT) {
		sm->t3_hunt_ms = 0;
	} else if (sm->t3_hunt_ms == 0) {
		sm->t3_hunt_ms = now_ms | 1u;
	}
	if (sm->t3_fb == 2 && t3m.state == T3_CAMPED && t3m.confirmed) {
		// Found from the fallback channel: the trunked channel again (the engine tunes the radio)
		channel_t ch;
		if (codeplug_channel(sm->view.channel_number, &ch)) {
			load_channel(sm, &ch);
		}
		sm->t3_fb = 0;
		radio_t3v.fallback = 0;
		radio_t3v.backs++;
		beep(sm, BEEP_SYSTEM_BACK);
		changed(sm);
	} else if (sm->t3_fb == 2 && (int32_t)(now_ms - sm->t3_probe_ms) >= 0) {
		t3_to_fallback(sm, now_ms);	// not found: back to the fallback channel
		return;
	} else if (sm->t3_fb == 0 && sm->t3_fb_number != 0 && sm->t3_hunt_ms != 0 &&
		   (int32_t)(now_ms - sm->t3_hunt_ms) >=
			   (int32_t)(t3s.fb_hold_s != 0 ? t3s.fb_hold_s : RADIO_T3_FALLBACK_HOLD_S) * 1000) {
		t3_to_fallback(sm, now_ms);
		return;
	}
#if CONFIG_DMR_TRUNK_TX
	t3_als_tick(sm, now_ms);
	// Our grant came while PTT is held: talk now
	if (sm->t3_ptt_wait) {
		if (t3_ms_can_talk(&t3m) && t3m.state == T3_FOLLOW) {
			sm->t3_ptt_wait = false;
			sm->t3_talking = true;
			sm->ptt = false;	// ptt_down runs again on the payload channel
			ptt_down(sm, now_ms);
		} else if (t3m.ax.state == T3_AX_IDLE && t3m.ax.result != T3_RES_PENDING &&
			   t3m.ax.result != T3_RES_GRANTED) {
			sm->t3_ptt_wait = false;	// refused, no answer, timed out
			deny(sm, TXDENY_NO_DMR);
		}
	}
#endif
	t3_keep_stun(sm, now_ms);
	t3_keep_kill(sm, now_ms);
	t3_sd_inbox(sm);
	t3_poll_tick(sm);
	t3_publish(sm);
}
#endif

#else
static void dmr_begin(radio_sm_t *sm) { (void)sm; }
#if CONFIG_AIR
static void dmr_end(radio_sm_t *sm) { air_stop(sm); }
#else
static void dmr_end(radio_sm_t *sm) { (void)sm; }
#endif
#endif

// --- Scan (radio/scan.c decides; this tunes) ---
#if CONFIG_SCAN
// A channel scan and dual watch can listen to (number: where it is stored, 0 the VFO): not parked, and one a stop can
// judge. A P25 trunked channel is left out: it follows its system's control channel, nothing a stop of a few hundred
// milliseconds decides, and so is a Tier III one. An NXDN channel at a rate the board's air interface can't receive
// hears nothing, and a YSF channel at a deviation it can't receive
static bool scan_listens(const channel_t *ch, uint16_t number)
{
	(void)number;
	if (radio_mode_tetra(ch->mode) || parked(ch) || ch->kind == CODEPLUG_KIND_P25_TRUNK || ch->kind == CODEPLUG_KIND_DMR_TRUNK) {
		return false;
	}
#if CONFIG_NXDN
	if (ch->mode == RADIO_MODE_NXDN && !radio_nxdn_receives(ch, number)) {
		return false;
	}
#endif
#if CONFIG_YSF
	if (ch->mode == RADIO_MODE_YSF && !radio_ysf_receives(ch, number)) {
		return false;
	}
#endif
	return true;
}

// --- W2WFP scan lists (docs/spec/w2wfp.md 18): a named set of channels from any zone, kept in the settings area ---
#define SCAN_LIST_HDR		CODEPLUG_SCANLIST_HDR	// entries, priority kinds and channels, revert, timing, name length; the name follows
#define SCAN_LIST_MAX		CODEPLUG_ZONE_MAX	// entries a list takes (the nuisance bitmap's width)
#define SCAN_LISTS_MAX		16u	// lists the area holds, key 0x8012 + n

// A scan list's header as the editor writes it (w2wfp.md 18.2). Its channels follow the name, u16 each
typedef struct {
	uint8_t nch;		// entries
	uint8_t p1kind;		// 0 none, 1 a channel, 2 the selected channel
	uint8_t p2kind;
	uint8_t revert;		// scan_revert_t
	uint16_t p1, p2;	// the channels a fixed priority names
	uint16_t dwell_ms;	// 0: the radio's own
	uint16_t dropout_ms;	// 0: the radio's own
	uint16_t lookback_ms;	// how often the priority channels are checked, 0: the radio's
	uint16_t lookback2_ms;	// ... and how often while it holds a signal, 0: never while holding
	uint8_t name_len;	// the name's bytes as stored: the channels start after them
	char name[CODEPLUG_NAME_LEN + 1];
} scan_list_t;

// A list's header from the settings area (key 0x8012 + n). False when it isn't there or holds less than a header
static bool scan_list_read(uint8_t n, scan_list_t *l)
{
	uint8_t b[SCAN_LIST_HDR + CODEPLUG_NAME_LEN];
	int len = codeplug_kv_get((uint16_t)(CODEPLUG_KEY_W2_SCANLIST + n), b, sizeof b);
	if (len < (int)SCAN_LIST_HDR) {
		return false;
	}
	l->nch = b[0];
	l->p1kind = b[1];
	l->p1 = (uint16_t)(b[2] | (b[3] << 8));
	l->p2kind = b[4];
	l->p2 = (uint16_t)(b[5] | (b[6] << 8));
	l->revert = b[7];
	l->dwell_ms = (uint16_t)(b[8] | (b[9] << 8));
	l->dropout_ms = (uint16_t)(b[10] | (b[11] << 8));
	l->lookback_ms = (uint16_t)(b[12] | (b[13] << 8));
	l->lookback2_ms = (uint16_t)(b[14] | (b[15] << 8));
	l->name_len = b[16];
	// A name the value doesn't hold (a damaged entry) stops at its end, so the channels are still where it says
	uint16_t room = len > (int)SCAN_LIST_HDR ? (uint16_t)(len - SCAN_LIST_HDR) : 0;
	if (l->name_len > room) {
		l->name_len = (uint8_t)room;
	}
	uint8_t show = l->name_len > CODEPLUG_NAME_LEN ? CODEPLUG_NAME_LEN : l->name_len;
	memcpy(l->name, &b[SCAN_LIST_HDR], show);
	l->name[show] = '\0';
	return true;
}

// Entry i's channel number of the list the scan follows, 0 when it has none. Entries come a chunk at a time: one check
// of the settings area per SCAN_LIST_CHUNK stops, never the list whole in RAM
static uint16_t scan_list_entry(radio_sm_t *sm, uint16_t i)
{
	const scan_t *sc = &sm->scan;
	if (sc->list == 0 || i >= sc->list_n) {
		return 0;
	}
	uint8_t chunk = (uint8_t)(i / SCAN_LIST_CHUNK);
	if (sm->scan_chunk.list != sc->list || sm->scan_chunk.chunk != chunk) {
		uint16_t off = (uint16_t)(SCAN_LIST_HDR + sc->name_len + 2u * chunk * SCAN_LIST_CHUNK);
		int len = codeplug_kv_get_at((uint16_t)(CODEPLUG_KEY_W2_SCANLIST + sc->list - 1u), off,
					     sm->scan_chunk.buf, sizeof sm->scan_chunk.buf);
		sm->scan_chunk.list = sc->list;
		sm->scan_chunk.chunk = chunk;
		sm->scan_chunk.n = len > 0 ? (uint8_t)(len / 2) : 0;
	}
	uint8_t k = (uint8_t)(i % SCAN_LIST_CHUNK);
	return k < sm->scan_chunk.n ?
		(uint16_t)(sm->scan_chunk.buf[2 * k] | (sm->scan_chunk.buf[2 * k + 1] << 8)) : 0;
}

// The channel number of the stop at pos: a zone position, or a scan list's entry
static uint16_t scan_stop_number(const radio_sm_t *sm, uint16_t pos)
{
	if (sm->scan.list != 0) {
		return scan_list_entry((radio_sm_t *)sm, pos);
	}
	return pos < sm->zone.count ? sm->zone.channels[pos] : 0;
}

// The stops a scan visits: the zone's positions, or the list's entries
static uint16_t scan_count(const radio_sm_t *sm)
{
	return sm->scan.list != 0 ? sm->scan.list_n : sm->zone.count;
}

static bool scan_usable(uint16_t pos, void *ctx)
{
	radio_sm_t *sm = ctx;
	channel_t ch;
	uint16_t num = scan_stop_number(sm, pos);
	return num != 0 && channel_read(num, &ch) && !ch.scan_skip && scan_listens(&ch, num);
}

// The zone each scanned channel was last found in (index + 1), by the number's low bits: a guess that is checked
// against the zone before use, so it is never stale. Without it every hop to another zone read all of them from flash
#define SCAN_ZONE_HINTS	64u
static uint8_t scan_zone_hint[SCAN_ZONE_HINTS];

// Zone zi holds channel number: made the current one, with the channel's position in it
static bool scan_zone_has(radio_sm_t *sm, uint16_t zi, uint16_t number, uint16_t *pos)
{
	zone_t z;
	if (!read_zone(zi, &z)) {
		return false;
	}
	for (uint16_t i = 0; i < z.count; i++) {
		if (z.channels[i] == number) {
			set_zone(sm, zi, &z);
			*pos = i;
			return true;
		}
	}
	return false;
}

// Tune a channel by its number, in whichever zone holds it: a scan list takes channels from any zone. False when no
// zone holds it or it isn't readable
static bool scan_tune_number(radio_sm_t *sm, uint16_t number, uint32_t now_ms)
{
	channel_t ch;
	if (number == 0 || !channel_read(number, &ch)) {
		return false;
	}
	uint16_t pos = 0;
	bool found = false;
	for (uint16_t i = 0; i < sm->zone.count; i++) {	// the zone in use first: most stops are in it
		if (sm->zone.channels[i] == number) {
			pos = i;
			found = true;
			break;
		}
	}
	if (!found) {
		uint8_t *hint = &scan_zone_hint[number % SCAN_ZONE_HINTS];
		uint16_t n = codeplug_zone_count(), guess = *hint;
		found = guess != 0 && guess <= n && scan_zone_has(sm, (uint16_t)(guess - 1u), number, &pos);
		for (uint16_t zi = 0; zi < n && !found; zi++) {
			found = scan_zone_has(sm, zi, number, &pos);
			if (found && zi < UINT8_MAX) {
				*hint = (uint8_t)(zi + 1u);
			}
		}
	}
	if (!found) {
		return false;
	}
	set_channel(sm, pos, &ch);
	tune(sm, now_ms);
	return true;
}

// Dual watch (SCAN_DUAL): the receiver alternates between two channels, dual[0] and dual[1], skip flags ignored. With
// CONFIG_DUAL_WATCH each is a channel of any zone or the VFO, and PTT talks on the selected one without ending the
// watch; without it, two channels of the current zone (the debug link's) and PTT ends it as any scan

static bool dual_running(const radio_sm_t *sm)
{
	return sm->scan.kind == SCAN_DUAL;
}

static void dual_busy_set(radio_sm_t *sm, uint8_t busy)
{
	if (sm->view.dual_busy != busy) {
		sm->view.dual_busy = busy;
		changed(sm);
	}
}

// The receiver is on the other channel for a look (dual_wait_service): its squelch stays shut
static bool dual_peeking(const radio_sm_t *sm)
{
#if CONFIG_DUAL_WATCH
	return sm->dual_peek && dual_running(sm);
#else
	(void)sm;
	return false;
#endif
}

static bool dual_same(const radio_dual_ref_t *a, const radio_dual_ref_t *b)
{
	return a->vfo == b->vfo && a->pos == b->pos && (a->vfo || a->zone == b->zone);
}

// The receiver is on channel i now
static bool dual_here(const radio_sm_t *sm, uint8_t i)
{
	const radio_dual_ref_t *r = &sm->dual[i];
	return r->vfo ? sm->view.vfo && sm->vfo_idx == r->pos :
			!sm->view.vfo && r->zone == sm->view.zone_index && r->pos == sm->view.zone_pos;
}

// A channel's zone (the current one, or read into buf) and its settings; NULL when it can't be watched. buf may be
// NULL without CONFIG_DUAL_WATCH: only the current zone then
static const zone_t *dual_read(const radio_sm_t *sm, const radio_dual_ref_t *r, zone_t *buf, channel_t *ch)
{
	const zone_t *z = NULL;
	if (r->vfo) {
		return NULL;
	}
	if (sm->have_channels && r->zone == sm->view.zone_index) {
		z = &sm->zone;
	}
#if CONFIG_DUAL_WATCH
	else if (read_zone(r->zone, buf)) {
		z = buf;
	}
#else
	(void)buf;
#endif
	return z != NULL && r->pos < z->count && channel_read(z->channels[r->pos], ch) &&
	       scan_listens(ch, z->channels[r->pos]) ? z : NULL;
}

static bool dual_ok(const radio_sm_t *sm, const radio_dual_ref_t *r)
{
	if (r->vfo) {
		return CONFIG_DUAL_WATCH && VFO_AVAILABLE;
	}
	channel_t ch;
#if CONFIG_DUAL_WATCH
	zone_t z;
	return dual_read(sm, r, &z, &ch) != NULL;
#else
	return dual_read(sm, r, NULL, &ch) != NULL;
#endif
}

#if CONFIG_DUAL_WATCH
// Channel i's changes for now, as they are while the receiver is on it
static void dual_keep_save(radio_sm_t *sm, uint8_t i)
{
	radio_dual_keep_t *k = &sm->dual_keep[i];
	const channel_t *ch = &sm->view.ch;
	k->valid = true;
	k->temp_power = sm->temp_power;
	k->power = sm->view.power;
	k->temp_squelch = sm->temp_squelch;
	k->squelch = sm->view.squelch;
	k->temp_ts = sm->temp_ts;
	k->bw = ch->bw;
	k->mode = ch->mode;
	k->color_code = ch->color_code;
	k->timeslot = ch->timeslot;
	k->rx_tone = ch->rx_tone;
	k->tx_tone = ch->tx_tone;
	k->temp_air = sm->temp_air;
	k->air_mode = ch->mode;
	k->air_mask = 0;
	if (k->temp_air) {
#if CONFIG_P25
		if (ch->mode == RADIO_MODE_P25)
			k->air_mask = radio_p25_quick_settings(&k->air.p25);
#endif
#if CONFIG_NXDN
		if (ch->mode == RADIO_MODE_NXDN)
			k->air_mask = radio_nxdn_quick_settings(&k->air.nxdn);
#endif
#if CONFIG_YSF
		if (ch->mode == RADIO_MODE_YSF)
			k->air_mask = radio_ysf_quick_settings(&k->air.ysf);
#endif
	}
#if CONFIG_DMR
	k->manual = sm->manual && sm->manual_ch == sm->view.channel_number && sm->manual_vfo == sm->view.vfo;
	k->manual_id = sm->manual_id;
	k->manual_private = sm->manual_private;
	k->manual_ts = sm->manual_ts;
	k->hear_all_latch = sm->hear_all_latch && sm->latch_ch == sm->view.channel_number &&
			    sm->latch_vfo == sm->view.vfo;
#endif
}

// ... and back on it (the channel or the VFO just loaded, not tuned yet)
static void dual_keep_load(radio_sm_t *sm, uint8_t i, bool another)
{
	const radio_dual_keep_t *k = &sm->dual_keep[i];
	if (!k->valid) {
#if CONFIG_DMR
		if (another) {
			sm->manual = sm->one_shot = sm->hear_all_latch = false;
			sm->view.dmr.target_manual = sm->view.dmr.one_shot = sm->view.dmr.hear_all_latch = false;
		}
#endif
		return;
	}
	if (k->temp_power) {
		sm->temp_power = true;
		sm->view.power = k->power;
	}
	if (k->temp_squelch) {
		sm->temp_squelch = true;
		sm->view.squelch = k->squelch;
	}
	if (!sm->view.vfo) {	// the VFO keeps its own settings
		channel_t *ch = &sm->view.ch;
		ch->bw = k->bw;
		ch->mode = k->mode;
		ch->color_code = k->color_code;
		ch->timeslot = k->timeslot;
		ch->rx_tone = k->rx_tone;
		ch->tx_tone = k->tx_tone;
		sm->temp_ts = k->temp_ts;
	}
	sm->temp_air = !sm->view.vfo && k->temp_air && k->air_mode == sm->view.ch.mode && k->air_mask != 0;
	if (sm->temp_air) {
#if CONFIG_P25
		if (sm->view.ch.mode == RADIO_MODE_P25)
			radio_p25_set_quick(&k->air.p25, k->air_mask, false);
#endif
#if CONFIG_NXDN
		if (sm->view.ch.mode == RADIO_MODE_NXDN)
			radio_nxdn_set_quick(&k->air.nxdn, k->air_mask, false);
#endif
#if CONFIG_YSF
		if (sm->view.ch.mode == RADIO_MODE_YSF)
			radio_ysf_set_quick(&k->air.ysf, k->air_mask, false);
#endif
	}
	set_temporary(sm);
#if CONFIG_DMR
	sm->manual = k->manual;
	sm->manual_id = k->manual_id;
	sm->manual_private = k->manual_private;
	sm->manual_ts = k->manual_ts;
	sm->manual_ch = sm->view.channel_number;
	sm->manual_vfo = sm->view.vfo;
	sm->hear_all_latch = k->hear_all_latch;
	sm->latch_ch = sm->view.channel_number;
	sm->latch_vfo = sm->view.vfo;
#endif
}
#endif

// Tune channel i (the VFO with its own settings), with its changes for now. False when it can't be read now (the
// codeplug changed)
static bool dual_tune(radio_sm_t *sm, uint8_t i, uint32_t now_ms)
{
	const radio_dual_ref_t *r = &sm->dual[i];
	channel_t ch;
#if CONFIG_DUAL_WATCH
	sm->dual_peek = false;	// a look at the other channel ends with any tune (dual_wait_service starts one after)
	if (sm->dual_at != i && dual_here(sm, sm->dual_at)) {
		dual_keep_save(sm, sm->dual_at);
	}
	if (r->vfo) {
		if (!VFO_AVAILABLE) {
			return false;
		}
		vfo_use(sm, (uint8_t)r->pos);	// each channel its own VFO
		load_vfo(sm);
		dual_keep_load(sm, i, sm->dual_at != i);
		tune(sm, now_ms);	// both DMR and air engines take the restored latch when starting
		sm->dual_at = i;
		return true;
	}
	zone_t buf;
	const zone_t *z = dual_read(sm, r, &buf, &ch);
#else
	const zone_t *z = dual_read(sm, r, NULL, &ch);
#endif
	if (z == NULL) {
		return false;
	}
	if (z != &sm->zone) {
		set_zone(sm, r->zone, z);	// the view reports the tuned channel's zone, as it does its position
	}
	set_channel(sm, r->pos, &ch);
#if CONFIG_DUAL_WATCH
	dual_keep_load(sm, i, sm->dual_at != i);
#endif
	tune(sm, now_ms);
	sm->dual_at = i;
	return true;
}

#if CONFIG_DUAL_WATCH
// Two receivers (board.rx2, hal_rx2.h): the main receiver stays on the selected channel and the second one gets the
// other, so dual watch hears both at once. While the second one is down or refuses the channel, the main receiver
// alternates as on any radio, and the second is tried again after RADIO_RX2_RETRY_MS

#if CONFIG_DMR
// One contact of the second receiver's channel's RX group list (codeplug_listen_list_each)
static bool rx2_group_add(uint16_t idx, void *ctx)
{
	rx2_tune_t *t = ctx;
	contact_t c;
	if (t->group_count >= RX2_GROUPS) {
		return false;
	}
	if (codeplug_contact(idx, &c) && c.type != CONTACT_PRIVATE) {
		t->groups[t->group_count++] = c.id;
	}
	return true;
}
#endif

// Channel i's settings for the second receiver. False: it can't be read now
static bool rx2_settings(radio_sm_t *sm, uint8_t i, rx2_tune_t *t)
{
	static zone_t buf;		// only the radio task uses it
	const radio_dual_ref_t *r = &sm->dual[i];
	channel_t ch;
	memset(t, 0, sizeof(*t));
	if (r->vfo) {
		if (!VFO_AVAILABLE) {
			return false;
		}
		ch = r->pos == sm->vfo_idx ? sm->vfo_ch : sm->vfo_other.ch;
	} else if (dual_read(sm, r, &buf, &ch) == NULL) {
		return false;
	}
	if (air_mode(ch.mode)) {
		return false;	// the second receiver takes FM and DMR: the main one alternates onto a P25, NXDN or YSF channel
	}
	t->rx_hz = ch.rx_hz;
	t->mode = ch.mode;
	t->bw = ch.bw;
	t->squelch = sm->view.squelch;
	t->rx_tone = ch.rx_tone;
#if CONFIG_DMR
	if (ch.mode == RADIO_MODE_DMR) {
		contact_t c;
		t->color_code = ch.color_code & 0x0Fu;
		t->timeslot = ch.timeslot == 2 ? 2 : 1;
		t->own_id = ch.dmr_id != 0 ? ch.dmr_id : sm->own_id;
		t->talk_group = 9;
		if (r->vfo) {
			bool cur = r->pos == sm->vfo_idx;
			uint32_t id = cur ? sm->vfo_talk_id : sm->vfo_other.talk_id;
			if (id != 0) {
				t->talk_group = (cur ? sm->vfo_talk_private : sm->vfo_other.talk_private) ? 0 : id;
			}
		} else {
			uint16_t talk = codeplug_channel_talk_contact(&ch);
			if (talk != 0 && codeplug_contact(talk, &c)) {
				t->talk_group = c.type == CONTACT_PRIVATE ? 0 : c.id;
			}
			if (ch.listen_list != 0) {
				(void)codeplug_listen_list_each(ch.listen_list, rx2_group_add, t);	// N2UGS: the whole chain
			}
		}
	}
#endif
	return true;
}

static void rx2_publish(radio_sm_t *sm)
{
	if (sm->view.rx2 != sm->rx2_on) {
		sm->view.rx2 = sm->rx2_on;
		changed(sm);
	}
}

static void rx2_release(radio_sm_t *sm)
{
	if (sm->rx2_on) {
		sm->rx2_on = false;
		board.rx2->stop();
		outputs(sm);
		rx2_publish(sm);
	}
}

// Give the second receiver the channel not selected, and the main receiver the selected one. False: it can't now
static bool rx2_engage(radio_sm_t *sm, uint32_t now_ms)
{
	rx2_tune_t t;
	sm->rx2_try_ms = sm->rx2_refresh_ms = now_ms;
	if (board.rx2 == NULL || !rx2_settings(sm, (uint8_t)!sm->dual_sel, &t) || !board.rx2->tune(&t)) {
		rx2_release(sm);
		return false;
	}
	if (!dual_here(sm, sm->dual_sel)) {
		if (!dual_tune(sm, sm->dual_sel, now_ms)) {
			rx2_release(sm);
			return false;
		}
		scan_tuned(&sm->scan, now_ms);
	}
	sm->dual_at = sm->dual_sel;
	sm->rx2_on = true;
	rx2_publish(sm);
	return true;
}

// Every poll in dual watch on a radio with a second receiver. True: it has the other channel (nothing to alternate)
static bool rx2_service(radio_sm_t *sm, uint32_t now_ms)
{
	rx2_status_t st;
	board.rx2->status(&st);
	if (!sm->rx2_on) {
		if (st.up && now_ms - sm->rx2_try_ms >= RADIO_RX2_RETRY_MS) {
			return rx2_engage(sm, now_ms);
		}
		return false;
	}
	if (!st.up || (!st.tuned && now_ms - sm->rx2_try_ms >= RADIO_RX2_TUNE_MS)) {
		rx2_release(sm);	// gone, or it won't take the channel: alternate until it's back
		sm->rx2_try_ms = now_ms;
		return false;
	}
	if (st.tuned) {
		sm->rx2_try_ms = now_ms;	// the deadline runs from the last time it was on its settings
	}
	if (now_ms - sm->rx2_refresh_ms >= RADIO_RX2_REFRESH_MS) {
		rx2_tune_t t;
		sm->rx2_refresh_ms = now_ms;
		if (rx2_settings(sm, (uint8_t)!sm->dual_sel, &t)) {
			board.rx2->tune(&t);	// a codeplug edit or a squelch change; the same settings again send nothing
		}
	}
	if (!dual_here(sm, sm->dual_sel) && dual_tune(sm, sm->dual_sel, now_ms)) {
		scan_tuned(&sm->scan, now_ms);
	}
	return true;
}
#else
static void rx2_release(radio_sm_t *sm) { (void)sm; }
#endif

static void scan_publish(radio_sm_t *sm)
{
	const scan_t *sc = &sm->scan;
#if CONFIG_P25_TRUNK && CONFIG_SCAN
	if (sm->tscan) {
		// W2WFP (w2wfp.md 26): a trunked talk group scan shows as a zone scan holding the channel
		if (sm->view.scan != SCAN_ZONE || sm->view.scan_phase != SCAN_PH_HOLD) {
			sm->view.scan = SCAN_ZONE;
			sm->view.scan_phase = SCAN_PH_HOLD;
			sm->view.scan_pri = 0;
			changed(sm);
		}
		return;
	}
#endif
	// W2WFP: the priority marker, on a priority channel and on the look-back check that visits one (w2wfp.md 18.6)
	uint8_t pri = scan_on(sc) && sc->list != 0 &&
		(scan_priority_stop(sc) || sm->view.channel_number == sc->pri[0] ||
		 (sc->pri[1] != 0 && sm->view.channel_number == sc->pri[1]));
	if (sm->view.scan != sc->kind || sm->view.scan_phase != sc->phase || sm->view.scan_skipped != sc->skipped ||
	    sm->view.scan_pri != pri) {
		sm->view.scan = sc->kind;
		sm->view.scan_phase = sc->phase;
		sm->view.scan_skipped = sc->skipped;
		sm->view.scan_pri = pri;
		sm->view.scan_probes = (uint16_t)sc->probes;	// with the phase changes, not a change of their own
		sm->view.scan_synced = (uint16_t)sc->stats_synced;
		changed(sm);
	}
}

// End the scan: stay where it is, or (cancel) go back to where it started
static void scan_stop(radio_sm_t *sm, bool cancel, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	if (!scan_on(sc)) {
		return;
	}
	uint8_t kind = sc->kind;
	if (kind == SCAN_DUAL) {
		rx2_release(sm);
		dual_busy_set(sm, 0);
	}
#if CONFIG_DMR
	bool hear_all = hear_all_on(sm);	// never in dual watch (hear_all_on)
#endif
	scan_end(sc);
	// W2WFP: the list and the priority marker go with the scan (w2wfp.md 18.6); the screen drops the name it read
	sm->view.scan_list = 0;
	sm->scan_chunk.list = 0;
	if (cancel) {
		if (kind == SCAN_DUAL) {
			if (!dual_here(sm, sm->dual_sel)) {
				dual_tune(sm, sm->dual_sel, now_ms);	// dual watch: back on the selected channel
			}
		} else if (kind == SCAN_VFO) {
			if (sm->view.ch.rx_hz != sc->origin_hz) {
				vfo_set_hz(sm, sc->origin_hz);
				tune(sm, now_ms);
			}
		} else if (sc->list != 0) {
			// W2WFP: a scan list's start is a channel number, not a zone position (w2wfp.md 18.6)
			if (sc->origin_ch != 0 && sm->view.channel_number != sc->origin_ch) {
				scan_tune_number(sm, sc->origin_ch, now_ms);
			}
		} else if (sm->view.zone_pos != sc->origin_pos) {
			channel_t ch;
			if (channel_read(sm->zone.channels[sc->origin_pos], &ch)) {
				set_channel(sm, sc->origin_pos, &ch);
				tune(sm, now_ms);
			}
		}
	}
#if CONFIG_DMR
	// A scan with digital monitor leaves it on, latched on the channel it ends on (the stack still hears all)
	sm->scan_hear_all = false;
	if (hear_all && (sm->view.ch.mode == RADIO_MODE_DMR || air_mode(sm->view.ch.mode))) {
		set_hear_all_latch(sm, true);
	}
#endif
	scan_publish(sm);
}

#define SCAN_NO_POS	0xFFFFu

// Tune zone position pos as a scan stop, outside the sweep's order (the sweep goes on from where it was)
static bool scan_tune_pos(radio_sm_t *sm, uint16_t pos, uint32_t now_ms)
{
	uint16_t num = scan_stop_number(sm, pos);
	channel_t ch;
	bool ok;
	if (num == 0) {
		return false;
	}
	if (sm->scan.list != 0) {
		ok = scan_tune_number(sm, num, now_ms);	// the list's entry may be in another zone
	} else {
		ok = pos < sm->zone.count && channel_read(num, &ch);
		if (ok) {
			set_channel(sm, pos, &ch);
			tune(sm, now_ms);
		}
	}
	if (ok) {
		sm->scan_pos = pos;
		scan_tuned(&sm->scan, now_ms);
	}
	return ok;
}

// Move to the next stop. False (and the scan ends) when there is none
static bool scan_step(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_MDC1200
	if (sm->mdc_phase != 0) {
		return false;	// the ID first: the board sends one or the other
	}
#endif
	scan_t *sc = &sm->scan;
	// W2WFP: a look-back check on a priority channel heard nothing: back to the stop it came from, the sweep where it
	// was (w2wfp.md 18.4)
	uint16_t back_pos = sc->back_pos;
	uint16_t back = scan_priority_end(sc);
	if (back != 0 && scan_tune_number(sm, back, now_ms)) {
		// The stop gets back the time the check took, so it goes on with its dwell where it left off; the next
		// interval runs from the return, a check not being time the scan spends searching. Without both a look-back
		// no longer than the dwell would take the same stop again and again, and the sweep would stop moving
		uint32_t away = now_ms - sc->lookback_at;
		sm->scan_pos = back_pos;
		scan_tuned(sc, now_ms);
		sc->tuned_ms = now_ms > away ? now_ms - away : 0;
		sc->lookback_at = now_ms;
		scan_publish(sm);
		return true;
	}
	if (sc->kind == SCAN_DUAL) {
		if (!dual_tune(sm, (uint8_t)!sm->dual_at, now_ms)) {
			scan_stop(sm, false, now_ms);
			return false;
		}
		dual_busy_set(sm, (uint8_t)(sm->view.dual_busy & ~(1u << sm->dual_at)));	// the watch hears it itself now
	} else if (sc->kind == SCAN_VFO) {
		uint32_t from = sm->view.ch.rx_hz, step = sm->view.vfo_step_hz;
#if CONFIG_BCAST_FM
		if (sm->view.bcast && step != 0 && from >= sc->lo_hz && from <= sc->hi_hz)
			from -= (from - sc->lo_hz) % step;
#endif
		uint32_t hz = scan_next_hz(sc, from, step);
		if (hz == 0 || !board_in_band(hz, false)) {
			scan_stop(sm, false, now_ms);
			return false;
		}
#if CONFIG_NXDN
		if (sm->view.ch.mode == RADIO_MODE_NXDN && radio_listen_band(hz)) {
			scan_stop(sm, false, now_ms);
			return false;
		}
#endif
		vfo_set_hz(sm, hz);
		tune(sm, now_ms);
	} else {
		// The zone's priority channel peeked at during a hold (GPL fork), else the sweep's next stop. W2WFP (w2wfp.md
		// 18.3): a stop that won't tune (a scan list's entry that no zone holds) is passed over for the rest of the scan
		int peek = -1;
		if (sc->peeking && sc->list == 0 && !scan_pos_skipped(sc, sc->sweep_pos) && scan_usable(sc->sweep_pos, sm))
			peek = sc->sweep_pos;
		sc->peeking = false;
		if (peek < 0 || !scan_tune_pos(sm, (uint16_t)peek, now_ms)) for (;;) {
			int pos = scan_next_pos(sc, scan_count(sm), scan_usable, sm);
			if (pos < 0) {
				scan_stop(sm, false, now_ms);
				return false;
			}
			if (scan_tune_pos(sm, (uint16_t)pos, now_ms)) {
				break;
			}
			if (!scan_drop_pos(sc, (uint16_t)pos)) {
				scan_stop(sm, false, now_ms);
				return false;
			}
		}
		scan_publish(sm);
		return true;
	}
	scan_tuned(sc, now_ms);
	scan_publish(sm);
	return true;
}

static void scan_config(const radio_sm_t *sm, uint8_t kind, scan_cfg_t *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->settle_ms = RADIO_SCAN_ZONE_SETTLE_MS;
	uint16_t dwell_ms = kind == SCAN_ZONE ? sm->set.zone_scan_dwell_ms : sm->set.scan_dwell_ms;
	cfg->dwell_ms = dwell_ms < cfg->settle_ms ? cfg->settle_ms : dwell_ms;
	cfg->hold_ms = (uint16_t)(sm->set.scan_hold_s * 1000u);
	cfg->delay_ms = sm->set.scan_delay_ms;
	cfg->resume = sm->set.scan_resume;
	cfg->priority = sm->set.scan_priority;
	if (kind == SCAN_DUAL && cfg->resume == SCAN_RESUME_STOP) {
		cfg->resume = SCAN_RESUME_CARRIER;	// a signal holds dual watch; it doesn't end it
	}
	if (kind == SCAN_DUAL) {
		if (cfg->dwell_ms < RADIO_SCAN_DUAL_MIN_DWELL_MS)
			cfg->dwell_ms = RADIO_SCAN_DUAL_MIN_DWELL_MS;
		cfg->delay_ms = sm->set.dual_delay_ms;
	}
}

// List n (0-based, its header read) names channel ch among its entries
static bool scan_list_has(uint8_t n, const scan_list_t *l, uint16_t ch)
{
	uint8_t buf[32];
	for (uint16_t i = 0; i < l->nch; i += sizeof buf / 2u) {
		uint16_t off = (uint16_t)(SCAN_LIST_HDR + l->name_len + 2u * i);
		int len = codeplug_kv_get_at((uint16_t)(CODEPLUG_KEY_W2_SCANLIST + n), off, buf, sizeof buf);
		if (len < 2) {
			return false;
		}
		for (int k = 0; k + 1 < len && i + (uint16_t)(k / 2) < l->nch; k += 2) {
			if ((uint16_t)(buf[k] | (buf[k + 1] << 8)) == ch) {
				return true;
			}
		}
	}
	return false;
}

// N2UGS: the first scan list (by number) that names channel ch, 1-based; 0 when none does. The scan and the screen's
// "Scanning ..." both go by it; the per-zone list (key 0x8022) is no longer used
uint8_t radio_sm_scan_list_of(uint16_t ch)
{
	scan_list_t l;
	for (uint8_t n = 0; ch != 0 && n < SCAN_LISTS_MAX; n++) {
		if (scan_list_read(n, &l) && l.nch != 0 && scan_list_has(n, &l, ch)) {
			return (uint8_t)(n + 1u);
		}
	}
	return 0;
}

// The scan list a zone scan from here uses, read when the scan starts: its header, and the timing that holds over
// the radio's own settings (w2wfp.md 18.5). False (the whole zone) for a channel in no list, the VFO and the user's
// zone-only scan
static bool scan_list_head(radio_sm_t *sm, scan_list_t *l, uint8_t *list)
{
	if (sm->w2_zone_only || sm->view.vfo) {
		return false;
	}
	uint8_t n = radio_sm_scan_list_of(sm->view.channel_number);
	if (n == 0 || !scan_list_read((uint8_t)(n - 1u), l)) {
		return false;
	}
	*list = n;
	return true;
}

#if CONFIG_P25_TRUNK && CONFIG_SCAN
// W2WFP (w2wfp.md 26): a scan started on a P25 trunked channel. The radio can't leave the control channel to visit
// stops, so the scan is of talk groups: those of the zone's channels (or its scan list's) that are channels of the same
// trunked system, followed with the channel's own while the radio holds the control channel, as a Harris or Kenwood
// trunked radio scans
// A channel of the scan: a P25 trunked channel of this system, not skipped, whose talk contact is a group. Its talk
// group and that contact's index; false for any other
static bool tscan_chan(uint16_t num, uint8_t system, channel_t *ch, uint16_t *tg, uint16_t *contact)
{
	contact_t c;
	if (num == 0 || !channel_read(num, ch) || ch->scan_skip || ch->kind != CODEPLUG_KIND_P25_TRUNK ||
	    ch->system != system) {
		return false;
	}
	uint16_t talk = codeplug_channel_talk_contact(ch);
	if (talk == 0 || !codeplug_contact(talk, &c) || c.type == CONTACT_PRIVATE || c.id == 0 || c.id > 0xFFFFu) {
		return false;
	}
	*tg = (uint16_t)c.id;
	*contact = talk;
	return true;
}

// The scan's channels, in order: the zone's scan list's, else the zone's. fn false stops the walk
static void tscan_walk(radio_sm_t *sm, bool (*fn)(void *ctx, uint16_t num), void *ctx)
{
	scan_list_t sl;
	uint8_t list = 0;
	if (scan_list_head(sm, &sl, &list)) {
		uint8_t buf[32];
		for (uint16_t i = 0; i < sl.nch; i += sizeof buf / 2) {
			int len = codeplug_kv_get_at((uint16_t)(CODEPLUG_KEY_W2_SCANLIST + list - 1u),
						     (uint16_t)(SCAN_LIST_HDR + sl.name_len + 2u * i), buf, sizeof buf);
			for (int k = 0; k + 1 < len && i + (uint16_t)(k / 2) < sl.nch; k += 2) {
				if (!fn(ctx, (uint16_t)(buf[k] | (buf[k + 1] << 8)))) {
					return;
				}
			}
			if (len < (int)sizeof buf) {
				break;
			}
		}
	} else {
		for (uint16_t i = 0; i < sm->zone.count; i++) {
			if (!fn(ctx, sm->zone.channels[i])) {
				return;
			}
		}
	}
}

typedef struct {
	uint8_t system, n;
	uint16_t *ids;
} tscan_ids_t;

static bool tscan_add(void *ctx, uint16_t num)
{
	tscan_ids_t *t = ctx;
	channel_t ch;
	uint16_t tg, contact;
	if (tscan_chan(num, t->system, &ch, &tg, &contact)) {
		t->ids[t->n++] = tg;
	}
	return t->n < RADIO_P25_TRUNK_GROUPS;
}

static bool tscan_start(radio_sm_t *sm)
{
	if (sm->view.vfo || sm->view.ch.kind != CODEPLUG_KIND_P25_TRUNK || !radio_p25_trunked()) {
		return false;
	}
	static uint16_t ids[RADIO_P25_TRUNK_GROUPS];	// the radio task's
	tscan_ids_t t = { .system = sm->view.ch.system, .ids = ids };
	tscan_walk(sm, tscan_add, &t);
	radio_p25_trunk_scan(ids, t.n);
	sm->view.air_dst_id = 0xFFFFFFFFu;	// the group heard is named from the scan's channels now
	sm->tscan = true;
	sm->tscan_ch = sm->view.channel_number;
	scan_publish(sm);
	return true;
}

// W2WFP (w2wfp.md 32): the channel of the scan whose talk group a call is on, so the screen names what is heard (the
// channel the scan runs on is another's): its name into chan, its talk contact's into name. False when none
typedef struct {
	uint8_t system;
	uint16_t tg;
	char *chan, *name;
	bool found;
} tscan_find_t;

static bool tscan_match(void *ctx, uint16_t num)
{
	tscan_find_t *t = ctx;
	channel_t ch;
	contact_t c;
	uint16_t tg, contact;
	if (!tscan_chan(num, t->system, &ch, &tg, &contact) || tg != t->tg || !codeplug_contact(contact, &c)) {
		return true;
	}
	memcpy(t->chan, ch.name, CODEPLUG_NAME_LEN);
	t->chan[CODEPLUG_NAME_LEN] = '\0';
	memcpy(t->name, c.name, CODEPLUG_NAME_LEN);
	t->name[CODEPLUG_NAME_LEN] = '\0';
	t->found = true;
	return false;
}

static bool tscan_name(radio_sm_t *sm, uint32_t tg, char *chan, char *name)
{
	tscan_find_t t = { .system = sm->view.ch.system, .tg = (uint16_t)tg, .chan = chan, .name = name };
	if (!sm->tscan || tg == 0 || tg > 0xFFFFu) {
		return false;
	}
	tscan_walk(sm, tscan_match, &t);
	return t.found;
}

static void tscan_stop(radio_sm_t *sm)
{
	if (!sm->tscan) {
		return;
	}
	sm->tscan = false;
	sm->view.air_dst_id = 0xFFFFFFFFu;
	sm->view.air_dst_chan[0] = '\0';
	radio_p25_trunk_scan(NULL, 0);
	scan_publish(sm);
}
#endif

// The list's place in the scan: its entries take the place of the zone's positions, its priority channels are checked
// at the look-back interval, and PTT goes to its revert channel (w2wfp.md 18.3-18.5). After scan_begin
static void scan_list_apply(radio_sm_t *sm, const scan_list_t *l, uint8_t list)
{
	scan_t *sc = &sm->scan;
	uint16_t origin = sm->view.channel_number;
	uint16_t pri[2] = { 0, 0 };
	if (l->p1kind == 1) {
		pri[0] = l->p1;
	} else if (l->p1kind == 2) {
		pri[0] = origin;
	}
	if (l->p2kind == 1) {
		pri[1] = l->p2;
	} else if (l->p2kind == 2) {
		pri[1] = origin;
	}
	if (pri[1] == pri[0]) {
		pri[1] = 0;	// one channel named twice is checked once
	}
	sc->list_n = l->nch > SCAN_LIST_MAX ? SCAN_LIST_MAX : l->nch;
	sc->name_len = l->name_len;
	sm->scan_chunk.list = 0;	// nothing read of this list yet
	scan_list_set(sc, list, sc->list_n, pri, l->revert, l->lookback_ms, l->lookback2_ms, origin);
	// The sweep starts at the current channel's place in the list, else at its first entry (the stop before it, which
	// the sweep goes on from)
	sc->origin_pos = 0;
	bool found = false;
	for (uint16_t i = 0; i < sc->list_n; i++) {
		if (scan_list_entry(sm, i) == origin) {
			sc->origin_pos = i;
			found = true;
			break;
		}
	}
	sc->sweep_pos = found ? sc->origin_pos : (uint16_t)(sc->list_n - 1u);
	sm->view.scan_list = list;	// its name the screen reads from the codeplug when it draws the strip (ui_svc_scan_list_name)
}

static void scan_start(radio_sm_t *sm, uint8_t kind, uint32_t lo_hz, uint32_t hi_hz, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	if (scan_on(sc)) {
		scan_stop(sm, false, now_ms);
	}
	if (kind == SCAN_VFO) {
		if (!sm->view.vfo) {
			return;
		}
		if (lo_hz == 0 && hi_hz == 0) {
			// The band the VFO is in
#if CONFIG_BCAST_FM
			if (sm->view.bcast) {
				radio_bcast_limits(&lo_hz, &hi_hz);
			} else
#endif
			for (uint8_t i = 0; i < board_band_count(); i++) {
				if (sm->view.ch.rx_hz >= board.bands[i].lo_hz && sm->view.ch.rx_hz <= board.bands[i].hi_hz) {
					lo_hz = board.bands[i].lo_hz;
					hi_hz = board.bands[i].hi_hz;
				}
			}
			uint32_t lo = sm->set.scan_lo_hz, hi = sm->set.scan_hi_hz;
			if (lo != 0 && lo >= lo_hz && hi <= hi_hz && hi > lo && hi - lo >= sm->view.vfo_step_hz) {
				lo_hz = lo;
				hi_hz = hi;
			}
		}
#if CONFIG_BCAST_FM
		if (sm->view.bcast && radio_bcast_band(lo_hz) && radio_bcast_band(hi_hz)) {
#if CONFIG_AM_RX
			if (lo_hz < RADIO_AM_LO_HZ && radio_am_tx_refused(hi_hz))
				hi_hz = RADIO_AM_LO_HZ - 1u;
#endif
			// Anchor the wrap and the first advance to the same grid as the broadcast channels.
			uint32_t step = radio_bcast_step_hz(sm->set.bcast_step);
			uint32_t offset = sm->set.bcast_step == RADIO_BCAST_STEP_100 ? 0u : RADIO_BCAST_STEP_HZ;
			lo_hz += (offset + step - lo_hz % step) % step;
			hi_hz -= (hi_hz % step + step - offset) % step;
		}
#endif
		// The lower end of a VHF band can overlap the AM airband.
#if CONFIG_AM_RX && CONFIG_NXDN
		if (sm->view.ch.mode == RADIO_MODE_NXDN && radio_am_tx_refused(lo_hz)) {
			uint32_t step = sm->view.vfo_step_hz;
			if (step == 0 || hi_hz < RADIO_AM_HI_HZ)
				return;
			lo_hz += (RADIO_AM_HI_HZ - lo_hz + step - 1u) / step * step;
		}
#endif
		// Both ends in one band, and room for two stops
		bool same_band = false;
		for (uint8_t i = 0; i < board_band_count(); i++) {
			const band_t *b = &board.bands[i];
			if (lo_hz >= b->lo_hz && hi_hz <= b->hi_hz) {
				same_band = true;
			}
		}
		if (!same_band || hi_hz < lo_hz + sm->view.vfo_step_hz || !scan_listens(&sm->view.ch, 0)) {
			return;
		}
	} else if (sm->view.vfo || !sm->have_channels) {
		return;
	}
	scan_cfg_t cfg;
	scan_config(sm, kind, &cfg);
	// W2WFP: the zone's scan list, when it names one (w2wfp.md 18.3)
	scan_list_t sl;
	uint8_t list = 0;
	bool listed = kind == SCAN_ZONE && scan_list_head(sm, &sl, &list);
	sm->scan_list_dwell_ms = listed ? sl.dwell_ms : 0;
	sm->scan_list_drop_ms = listed ? sl.dropout_ms : 0;
	if (listed) {
		// the list's timing holds over the radio's own; its own priority is the look-back's, not the sweep's
		if (sl.dwell_ms != 0) {
			cfg.dwell_ms = sl.dwell_ms < cfg.settle_ms ? cfg.settle_ms : sl.dwell_ms;
		}
		if (sl.dropout_ms != 0) {
			cfg.delay_ms = sl.dropout_ms;
		}
		cfg.priority = false;
	}
#if CONFIG_DMR
	// Digital monitor on here (latched on this channel, not one left behind): on at every stop (#595)
	sm->scan_hear_all = sm->hear_all_latch && sm->latch_ch == sm->view.channel_number &&
			    sm->latch_vfo == sm->view.vfo;
	if (kind == SCAN_ZONE && sm->view.ch.mode == RADIO_MODE_FM) {
		const settings_t *st = settings_begin();
		sm->scan_hear_all = (st->ui_flags & SETTINGS_UI_HEAR_ALL) != 0;
		settings_end(now_ms);
	}
#endif
	sm->scan_pos = sm->view.zone_pos;
	sc->origin_vfo = sm->view.vfo;
	sc->origin_pos = sm->view.zone_pos;
	sc->origin_hz = sm->view.ch.rx_hz;
	sc->lo_hz = lo_hz;
	sc->hi_hz = hi_hz;
	scan_begin(sc, kind, &cfg, now_ms);
	if (listed) {
		scan_list_apply(sm, &sl, list);	// W2WFP: the list's priority channels and look-back (w2wfp.md 18.4)
	} else if (kind == SCAN_ZONE && sm->zone.count > 1 && sm->zone.priority) {
		// The zone's own priority channel (GPL fork): checked first, then peeked at during holds
		for (uint16_t i = 0; i < sm->zone.count; i++) {
			if (sm->zone.channels[i] == sm->zone.priority && scan_usable(i, sm)) {
				sc->priority_pos = i;
				sc->cfg.priority = sc->watch = true;
				sc->since_priority = SCAN_PRIORITY_EVERY; // check it immediately
				break;
			}
		}
	}
	if (kind != SCAN_VFO) {
		// Nothing to scan when no other channel qualifies
		scan_t probe = *sc;
		if (sc->watch && sc->priority_pos == sm->view.zone_pos)
			probe.since_priority = 0;
		int next = scan_next_pos(&probe, scan_count(sm), scan_usable, sm);
		// A list's stops are its entries: one entry alone is nothing to scan, whatever the sweep's start
		bool alone = sc->list != 0 ? sc->list_n < 2 : next == (int)sm->view.zone_pos;
		if (next < 0 || alone) {
			scan_end(sc);
			return;
		}
	}
	activity(sm, now_ms);
	scan_step(sm, now_ms);
}

// Dual watch on ref[0] and ref[1], ref[sel] selected. Asked again with the same pair: only the selection changes. A
// new pair keeps the receiver where it is (a call it holds too) if that channel is still one of the two, else it
// starts on the selected one
static void dual_start(radio_sm_t *sm, const radio_dual_ref_t ref[2], uint8_t sel, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	if (sel > 1 || dual_same(&ref[0], &ref[1]) || !dual_ok(sm, &ref[0]) || !dual_ok(sm, &ref[1])) {
		return;
	}
	bool running = dual_running(sm);
	if (scan_on(sc) && !running) {
		scan_stop(sm, false, now_ms);
	}
#if CONFIG_DUAL_WATCH
	for (uint8_t i = 0; i < 2; i++) {
		if (!dual_same(&sm->dual[i], &ref[i])) {
			sm->dual_keep[i].valid = false;	// another channel: its changes for now went with the old one
			dual_busy_set(sm, (uint8_t)(sm->view.dual_busy & ~(1u << i)));
		}
	}
#endif
	sm->dual[0] = ref[0];
	sm->dual[1] = ref[1];
	sm->dual_sel = sel;
	sm->view.dual_sel = sel;
	bool here = false;
	for (uint8_t i = 0; i < 2; i++) {
		if (dual_here(sm, i)) {
			sm->dual_at = i;
			here = true;
		}
	}
	if (running && here) {
#if CONFIG_DUAL_WATCH
		if (board.rx2 != NULL) {
			rx2_engage(sm, now_ms);	// the selection may have changed: the receivers swap channels
			scan_publish(sm);
		}
#endif
		return;
	}
	if (!running) {
		scan_cfg_t cfg;
		scan_config(sm, SCAN_DUAL, &cfg);
		scan_begin(sc, SCAN_DUAL, &cfg, now_ms);
		activity(sm, now_ms);
	}
#if CONFIG_DUAL_WATCH
	if (board.rx2 != NULL && rx2_engage(sm, now_ms)) {
		scan_publish(sm);
		return;
	}
#endif
	if (!here) {
		if (!dual_tune(sm, sel, now_ms)) {
			scan_end(sc);
			scan_publish(sm);
			return;
		}
		scan_tuned(sc, now_ms);
	}
	scan_publish(sm);
}

#if CONFIG_DUAL_WATCH
// PTT in dual watch: on the selected channel (tuned first if the receiver is on the other), and the watch goes on
// after the transmission (scan_talked every poll while it lasts)
static void dual_talk(radio_sm_t *sm, uint32_t now_ms)
{
	sm->dual_peek = false;
	if (!dual_here(sm, sm->dual_sel) && !dual_tune(sm, sm->dual_sel, now_ms)) {
		scan_stop(sm, false, now_ms);
		return;
	}
	scan_talked(&sm->scan, now_ms);
	scan_publish(sm);
}

// A request for the selected channel (the monitor, a change for now, a talk target) while the receiver is on the
// other: it tunes the selected one first, as PTT does, and the watch goes on from there. Monitor held pauses it there
// (scan_service)
static void dual_to_selected(radio_sm_t *sm, uint32_t now_ms)
{
	sm->dual_peek = false;
	if (dual_here(sm, sm->dual_sel)) {
		return;
	}
	if (!dual_tune(sm, sm->dual_sel, now_ms)) {
		scan_stop(sm, false, now_ms);
		return;
	}
	scan_tuned(&sm->scan, now_ms);
	scan_publish(sm);
}

// Requests that act on the channel the receiver is on: in dual watch that must be the selected one
static bool for_selected(uint8_t type)
{
	switch (type) {
	case RREQ_POWER: case RREQ_SQUELCH: case RREQ_CLEAR_TEMP: case RREQ_DMR_TARGET: case RREQ_DMR_CONTACT:
	case RREQ_DMR_CALL_BACK: case RREQ_DMR_TARGET_CLEAR: case RREQ_DMR_HEAR_ALL:
		return true;
	default:
		return false;
	}
}

static radio_dual_ref_t dual_ref(uint32_t a)
{
	radio_dual_ref_t r = { false, 0, 0 };
	if ((a & RADIO_DUAL_VFO) != 0) {
		r.vfo = true;
		r.pos = (uint16_t)(a & 1u);
	} else {
		r.zone = (uint16_t)((a >> 16) & 0x3FFFu);
		r.pos = (uint16_t)a;
	}
	return r;
}

static void dual_request(radio_sm_t *sm, const radio_req_t *req, uint32_t now_ms)
{
	uint32_t a = (uint32_t)req->arg, b = req->arg2;
	if (sm->view.state == RS_TX || sm->hotspot || sm->ptt) {
		return;
	}
	if (((a | b) & RADIO_DUAL_SEL) == 0) {
		if (dual_running(sm)) {
			scan_stop(sm, true, now_ms);	// on the selected channel
		}
		sm->dual_keep[0].valid = sm->dual_keep[1].valid = false;	// the user stopped it: the other's go
		return;
	}
	radio_dual_ref_t ref[2] = { dual_ref(a), dual_ref(b) };
	dual_start(sm, ref, (b & RADIO_DUAL_SEL) != 0 ? 1 : 0, now_ms);
}
#endif

#if CONFIG_DMR || CONFIG_AIR
// A DMR, P25, NXDN or YSF carrier by its signal strength at the squelch level (the default level when the squelch is open):
// the board's digital mode, whose noise reading may not follow the signal (gotchas 17.3)
static bool dmr_strength_heard(const radio_sm_t *sm, int16_t rssi_dbm)
{
	uint8_t sq = sm->view.squelch != 0 ? sm->view.squelch : RADIO_SQUELCH_DEFAULT;
	if (sq > RADIO_SQUELCH_MAX) {
		sq = RADIO_SQUELCH_MAX;
	}
	int16_t above = (int16_t)((sq - 1) * RADIO_SQL_DB_PER_STEP), floor_dbm;
	if (scan_floor(&sm->scan, &floor_dbm) && rssi_dbm <= floor_dbm + RADIO_DMR_SQL_L1_FLOOR_DB + above) {
		return false;
	}
	return rssi_dbm > RADIO_DMR_SQL_L1_DBM + above;
}
#endif

// The signal strength also counts on digital modes, whose noise reading can stay high on a burst. Only use it
// after the settle: a reading right after a retune can belong to the previous frequency (gotchas 17.3–17.4).
static bool scan_carrier_heard(const radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
#if CONFIG_DMR || CONFIG_AIR
	if (((CONFIG_DMR && sm->view.ch.mode == RADIO_MODE_DMR) || air_mode(sm->view.ch.mode)) &&
	    now_ms - sm->scan.tuned_ms >= sm->scan.cfg.settle_ms && dmr_strength_heard(sm, st->rssi_dbm)) {
		return true;
	}
#else
	(void)now_ms;
#endif
	return carrier_heard(sm, st->noise);
}

// The empty-channel dwell chosen for the scan that runs: a scan list's own, else the zone's or the VFO's
static uint16_t scan_dwell_chosen(const radio_sm_t *sm)
{
	if (sm->scan.kind != SCAN_ZONE) {
		return sm->set.scan_dwell_ms;
	}
	return sm->scan.list != 0 && sm->scan_list_dwell_ms != 0 ? sm->scan_list_dwell_ms : sm->set.zone_scan_dwell_ms;
}

// The fast choice (RADIO_ZONE_SCAN_FAST_MS) on a board that can read the receiver between polls. Look-back checks on a
// priority channel keep their longer listen. A VFO scan has no choice of its own in the menus: it is fast too while the
// zone's is, unless a longer VFO dwell was set, so a slower Zone scan speed gives it back the poll's 25 ms
static bool scan_fast_on(const radio_sm_t *sm)
{
	if (board.radio->scan_status == NULL || scan_priority_stop(&sm->scan)) {
		return false;
	}
	if (sm->scan.kind == SCAN_VFO) {
		return sm->set.zone_scan_dwell_ms == RADIO_ZONE_SCAN_FAST_MS && sm->set.scan_dwell_ms <= RADIO_SCAN_DWELL_MS;
	}
	return sm->scan.kind == SCAN_ZONE && scan_dwell_chosen(sm) < RADIO_SCAN_ZONE_SETTLE_MS;
}

// An empty stop left on the 10 ms tick instead of the 25 ms poll. The idea and the two-reading rule are from
// donttellmeimcute/DM32-nxdn-p25 (adaptive-zone-scan); scan lists, the VFO and DMR added here. It only ever skips: readings
// 7-12 ms and 20 ms after the retune must both be quiet, with the squelch hysteresis to spare. Anything heard, unsure
// or read late leaves the stop to the regular poll and its probes.
// DMR direct mode is on air 27.5 ms in every 60, so it takes five readings, at most 20 ms apart and over at least 34 ms:
// no burst fits between them. The 25 ms polls are out of step with stops that begin on a tick, so they can't do it
static void scan_fast_tick(radio_sm_t *sm, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	uint8_t mode = sm->view.ch.mode;
	bool dmr = CONFIG_DMR && mode == RADIO_MODE_DMR, air = air_mode(mode);
	if (sc->phase != SCAN_PH_LISTEN || sc->quiet_samples < 0 || sc->heard || sc->synced || !scan_fast_on(sm) ||
	    (mode != RADIO_MODE_FM && !dmr && !air) || sm->view.state != RS_IDLE || sm->view.monitor || sm->ptt ||
	    sm->standby || sm->hotspot || sm->view.bcast || BENCH_HELD(sm)) {
		return;
	}
#if CONFIG_FIRE_TONES
	if (fire_marks(sm) != 0) {
		return;		// N2UGS: a page is worth the regular poll's longer look
	}
#endif
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF) {
		return;
	}
#endif
#if CONFIG_DMR
	if (dmr && sm->view.dmr.state != RDMR_IDLE) {
		return;
	}
#endif
#if CONFIG_AIR
	if (air && air_heard(sm) != AIR_HEARD_NONE) {
		return;
	}
#endif
	uint32_t age = now_ms - sc->tuned_ms;
	uint8_t k = (uint8_t)sc->quiet_samples;
	uint32_t from, to;	// this reading's window
	if (dmr) {
		from = k == 4u ? 50u : 10u * k + 7u;
		to = k == 4u ? 60u : 10u * k + 16u;
	} else {
		from = k == 0 ? 7u : RADIO_ZONE_SCAN_FAST_MS;
		to = k == 0 ? 16u : RADIO_SCAN_ZONE_SETTLE_MS - 1u + RADIO_TICK_MS;
	}
	if (age < from) {
		return;
	}
	radio_status_t st;
	if (age > to || !board.radio->scan_status(sm->view.ch.rx_hz, &st) || st.noise == UINT8_MAX || st.rssi_dbm <= -160 ||
	    st.rssi_dbm >= 0) {
		sc->quiet_samples = -1;
		return;
	}
	uint8_t noise = st.noise > RADIO_SQL_HYST_DB ? (uint8_t)(st.noise - RADIO_SQL_HYST_DB) : 0;
	bool signal = carrier_heard(sm, noise);
#if CONFIG_DMR || CONFIG_AIR
	signal = signal || ((dmr || air) && dmr_strength_heard(sm, (int16_t)(st.rssi_dbm + RADIO_SQL_HYST_DB)));
#endif
	if (signal) {
		sc->quiet_samples = -1;
		return;
	}
	if (++k < (dmr ? 5u : 2u)) {
		sc->quiet_samples = (int8_t)k;
		return;
	}
	if (dmr || air) {
		scan_settled_level(sc, st.rssi_dbm);
	}
	scan_step(sm, now_ms);
	outputs(sm);
}

#if CONFIG_DMR
// One extra RF reading on the existing 10 ms modem tick. Before the normal settle it can only veto a fast
// skip. It never opens the squelch, starts a probe, or contributes to the learned noise floor.
static void scan_dmr_early_sample(radio_sm_t *sm, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	uint32_t age = now_ms - sc->tuned_ms;
	if ((sc->kind != SCAN_ZONE && sc->kind != SCAN_VFO) || sc->phase != SCAN_PH_LISTEN ||
	    sm->view.ch.mode != RADIO_MODE_DMR || sm->view.monitor || sc->quiet_samples ||
	    age < 7 || age > 16)
		return;
	if (scan_dwell_chosen(sm) >= RADIO_SCAN_DMR_FALLBACK_MS || scan_fast_on(sm))
		return;
	radio_status_t st;
	board.radio->status(&st);
	sc->quiet_samples = carrier_heard(sm, st.noise) || dmr_strength_heard(sm, st.rssi_dbm) ? -1 : 1;
}
#endif

#if CONFIG_DUAL_WATCH
// Dual watch on one receiver, in the wait after a signal (SCAN_PH_RESUME): the receiver stays for the reply, but after
// each dwell there it looks at the other channel for one. A carrier only sets view.dual_busy. If the digital engine
// has already opened voice, keep listening on that channel so the look cannot cut off a call. A hold (a signal, the
// DMR reply window) has no looks. True while a look runs: this poll's readings are the other channel's
static bool dual_wait_service(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
	uint32_t dwell = sc->cfg.dwell_ms;
	sc->cfg.delay_ms = sm->set.dual_delay_ms;	// a new setting applies at once
	if (sm->dual_peek) {
#if CONFIG_DMR || CONFIG_AIR
		bool playing = false;
#if CONFIG_DMR
		playing = sm->view.ch.mode == RADIO_MODE_DMR && sm->view.dmr.state == RDMR_RX;
#endif
#if CONFIG_AIR
		playing = playing || (air_mode(sm->view.ch.mode) && air_heard(sm) == AIR_HEARD_PLAYED);
#endif
		if (playing) {
			sm->dual_peek = false;
			dual_busy_set(sm, (uint8_t)(sm->view.dual_busy & ~(1u << sm->dual_at)));
			sc->phase = SCAN_PH_LISTEN;
			sc->phase_ms = now_ms;
			return false;	// scan_service holds the playing call on this frequency
		}
#endif
		uint32_t since = now_ms - sc->tuned_ms;
		if (since >= sc->cfg.settle_ms && scan_carrier_heard(sm, st, now_ms)) {
			sm->dual_peek_heard = true;
		}
		if (since < dwell) {
			return true;
		}
		uint8_t bit = (uint8_t)(1u << sm->dual_at);
		dual_busy_set(sm, sm->dual_peek_heard ? (uint8_t)(sm->view.dual_busy | bit) : (uint8_t)(sm->view.dual_busy & ~bit));
		if (!dual_tune(sm, (uint8_t)!sm->dual_at, now_ms)) {
			scan_stop(sm, false, now_ms);
			return true;
		}
		scan_tuned(sc, now_ms);
		sc->phase = SCAN_PH_RESUME;	// the wait goes on where it was
		sc->phase_ms = sm->dual_wait_ms;
		return true;
	}
	if (sc->phase != SCAN_PH_RESUME || sm->view.monitor || now_ms - sc->tuned_ms < dwell ||
	    now_ms - sc->phase_ms < dwell) {
		return false;
	}
	if (now_ms - sc->phase_ms + 2u * dwell > sc->cfg.delay_ms) {
		return false;	// no time for a look and a dwell back: the wait ends here
	}
	sm->dual_wait_ms = sc->phase_ms;
	uint8_t busy = sm->view.dual_busy;
	if (!dual_tune(sm, (uint8_t)!sm->dual_at, now_ms)) {
		scan_stop(sm, false, now_ms);
		return true;
	}
	scan_tuned(sc, now_ms);
	sc->phase = SCAN_PH_RESUME;
	sc->phase_ms = sm->dual_wait_ms;
	sm->dual_peek = true;
	sm->dual_peek_heard = false;
	sm->view.dual_busy = busy;	// the mark stays until this look says
	return true;
}
#endif

// Every poll while scanning: pause on the monitor, what the receiver hears, move on
static void scan_service(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	scan_t *sc = &sm->scan;
#if CONFIG_DUAL_WATCH
	if (sc->kind == SCAN_DUAL && board.rx2 != NULL && rx2_service(sm, now_ms)) {
		scan_publish(sm);
		return;
	}
#if CONFIG_APRS_RX
	// This applies to normal visits and to a peek during the other channel's reply window.
	aprs_rx_packet_t packet = aprs_dual_packet(sm, now_ms);
	if (packet == APRS_RX_PACKET_ACTIVE) {
		scan_publish(sm);
		return;
	}
	if (packet == APRS_RX_PACKET_EXPIRED && !sm->dual_peek) {
		// Continuous flags must give the other slot a turn even if the analog squelch is open.
		scan_step(sm, now_ms);
		return;
	}
#endif
	if (sc->kind == SCAN_DUAL && dual_wait_service(sm, st, now_ms)) {
		scan_publish(sm);
		return;
	}
#endif
	scan_pause(sc, sm->view.monitor, now_ms);
	// W2WFP: the look-back check on a priority channel (w2wfp.md 18.4). The receiver goes there even from a call, and
	// the scan runs its usual stop there; when nothing is heard, scan_step takes it back to the stop it came from
	uint16_t pch = scan_priority_due(sc, sm->view.channel_number, now_ms);
	if (pch != 0) {
		uint16_t back = sm->view.channel_number, back_pos = sm->scan_pos;
		if (scan_tune_number(sm, pch, now_ms)) {
			scan_priority_mark(sc, pch, back, back_pos, now_ms);
			scan_tuned(sc, now_ms);
			scan_publish(sm);
			return;
		}
	}
	bool dmr = sm->view.ch.mode == RADIO_MODE_DMR;
	bool air = air_mode(sm->view.ch.mode);
	bool carrier = scan_carrier_heard(sm, st, now_ms);
	bool active, sync = false, rejected = false;
#if CONFIG_BCAST_FM
	if (sm->view.bcast && sc->kind == SCAN_VFO) {
		if (!sm->view.bcast_fault && sm->view.bcast_khz == 0 &&
		    now_ms - sc->tuned_ms < RADIO_BCAST_SCAN_TUNE_MS)
			return;
		active = carrier;
	} else
#endif
#if CONFIG_DMR
	if (dmr) {
		active = sm->view.dmr.state == RDMR_RX;
		// Keep the floor from normal dwells so a strong signal on repeated peeks does not raise it.
		scan_level(sc, now_ms, st->rssi_dbm);
		// Sync: bursts with the channel's color code since this stop's settle, a call or a late entry still
		// waiting for its LC. A call known not to be for us (another group, a private call) holds nothing
		uint32_t heard_ms;
		sync = dmr_call_last_activity(&heard_ms) && (int32_t)(heard_ms - sc->tuned_ms) >= sc->cfg.settle_ms &&
		       now_ms - heard_ms <= RADIO_SCAN_DMR_SYNC_AGE_MS;
		if (sm->view.dmr.state == RDMR_RX_OTHER) {
			carrier = sync = false;
			rejected = true;
		}
#if CONFIG_DUAL_WATCH
		// Dual watch: the reply window holds the selected channel (PTT talks there)
		active = active || (dual_running(sm) && sm->dual_at == sm->dual_sel && sm->view.dmr.reply_active);
#endif
	} else
#endif
#if CONFIG_AIR
	if (air) {
		// P25, NXDN, YSF: a carrier by either reading, as on DMR. Sync: a call of the channel's NAC, RAN or DG-ID whose
		// squelch isn't decided yet (a late entry before its talk group or group is read). Active: a call that
		// plays. A call decided against (another talk group, encrypted) holds nothing
		uint8_t h = air_heard(sm);
		scan_level(sc, now_ms, st->rssi_dbm);
		active = h == AIR_HEARD_PLAYED;
		sync = h == AIR_HEARD_PENDING;
		if (h == AIR_HEARD_OTHER) {
			carrier = false;
			rejected = true;
		}
	} else
#endif
	{
		active = sm->view.state == RS_RX && (sm->view.squelch != 0 || carrier);
	}
	if (sc->kind != SCAN_DUAL) {
		// A rejected call's earlier carrier must not keep the scanner probing this stop.
		if (rejected)
			sc->heard = false;
		uint16_t dwell = scan_dwell_chosen(sm);	// W2WFP: a scan list's own holds over the radio's (w2wfp.md 18.3)
		if (dmr && scan_fast_on(sm)) {
			dwell = RADIO_SCAN_DMR_FALLBACK_MS;	// scan_fast_tick leaves a stop it is sure of before this
		} else if (dmr && dwell < RADIO_SCAN_DMR_FALLBACK_MS) {
			uint32_t age = now_ms - sc->tuned_ms;
			if (sc->quiet_samples == 1 && age >= RADIO_POLL_MS && age <= 30 && !carrier)
				sc->quiet_samples = 2;
			if (dwell < RADIO_SCAN_DMR_DWELL_MS)
				dwell = RADIO_SCAN_DMR_DWELL_MS;
			// Samples at 7-16, 25-30 and 50-52 ms leave at most 27 ms between readings around
			// a 60 ms TDMA cycle. Use the original three polls if a tick was late or ambiguous.
			if (sc->phase == SCAN_PH_LISTEN && age >= dwell && !rejected && !sc->heard &&
			    !carrier && !sync && (sc->quiet_samples != 2 || age > 52))
				dwell = RADIO_SCAN_DMR_FALLBACK_MS;
		}
		sc->cfg.dwell_ms = dwell < sc->cfg.settle_ms ? sc->cfg.settle_ms : dwell;
	}
	// A no-tone FM carrier still needs a poll for the squelch, which runs after this scan step.
	sc->cfg.probe_ms = dmr ? RADIO_SCAN_DMR_PROBE_MS : air ? RADIO_SCAN_AIR_PROBE_MS :
			   tone_needed(sm) ? RADIO_SCAN_FM_PROBE_MS : RADIO_SCAN_FM_CARRIER_MS;
	if (sm->view.ch.mode == RADIO_MODE_NXDN && sc->kind != SCAN_DUAL)
		sc->cfg.probe_ms = RADIO_SCAN_NXDN_PROBE_MS;
	sc->cfg.sync_ms = dmr ? RADIO_SCAN_DMR_SYNC_MS : air ? RADIO_SCAN_AIR_SYNC_MS : 0;
	sc->cfg.carrier_hold_ms = dmr || air ? RADIO_SCAN_DMR_CARRIER_MS : 0;
	if (sc->kind != SCAN_DUAL)
		sc->cfg.delay_ms = sc->list != 0 && sm->scan_list_drop_ms != 0 ? sm->scan_list_drop_ms : sm->set.scan_delay_ms;
	if (sc->watch) {
		// The priority call lasts through carrier drop and the normal reply delay.
		sc->cfg.resume = SCAN_RESUME_CARRIER;
		if (sc->phase == SCAN_PH_HOLD && active && sm->view.zone_pos != sc->priority_pos &&
		    now_ms - sc->tuned_ms >= 2000u && !scan_pos_skipped(sc, sc->priority_pos) &&
		    scan_usable(sc->priority_pos, sm)) {
			sc->since_priority = SCAN_PRIORITY_EVERY;
			if (scan_step(sm, now_ms))
				sc->peeking = true;
			return;
		}
	}
	uint8_t was = sc->phase;
	switch (scan_poll(sc, now_ms, active, carrier, sync)) {
	case SCAN_ACT_NEXT:
		scan_step(sm, now_ms);
		return;
	case SCAN_ACT_STOP:
		scan_stop(sm, false, now_ms);
		break;
	default:
		break;
	}
	if (sc->phase == SCAN_PH_HOLD && was != SCAN_PH_HOLD && was != SCAN_PH_RESUME) {
		scan_called(sc, sm->view.channel_number);	// W2WFP: the Last called / Last used revert channel
		if (sm->set.scan_beep) {
			beep(sm, BEEP_SCAN_HOLD);
		}
	}
	scan_publish(sm);
}

// A scan stop asked for (the debug link): dual watch stops on the selected channel, as the UI's stop does, and the
// view counts it so the UI knows it was asked for and doesn't start the watch again
static void scan_stop_asked(radio_sm_t *sm, bool cancel, uint32_t now_ms)
{
	if (dual_running(sm)) {
		cancel = true;
		sm->view.dual_stops++;
#if CONFIG_DUAL_WATCH
		// The user's stop, as dual_request's: the UI asks for nothing after it, so the other's go here
		sm->dual_keep[0].valid = sm->dual_keep[1].valid = false;
#endif
	}
	scan_stop(sm, cancel, now_ms);
}

static void scan_request(radio_sm_t *sm, const radio_req_t *req, uint32_t now_ms)
{
	if (sm->view.state == RS_TX || sm->hotspot || sm->ptt) {
		return;
	}
	switch (req->arg) {
	case RSCAN_STOP:
#if CONFIG_P25_TRUNK && CONFIG_SCAN
		tscan_stop(sm);
#endif
		scan_stop_asked(sm, false, now_ms);
		break;
	case RSCAN_CANCEL:
#if CONFIG_P25_TRUNK && CONFIG_SCAN
		tscan_stop(sm);
#endif
		scan_stop_asked(sm, true, now_ms);
		break;
	case RSCAN_END: {
		// N2UGS: the user's stop. While the scan searches, the channel it is on is chance: back to where it started, as
		// PTT goes. On a call, the wait after one, or paused by the monitor, it is the one listened to: stay there
		bool searching = sm->scan.phase == SCAN_PH_LISTEN || sm->scan.phase == SCAN_PH_PROBE;
#if CONFIG_P25_TRUNK && CONFIG_SCAN
		tscan_stop(sm);
#endif
		scan_stop_asked(sm, searching, now_ms);
		break;
	}
	case RSCAN_ZONE:
		sm->w2_zone_only = req->arg2 != 0;	// W2WFP: the zone's own channels, not its list (w2wfp.md 19)
#if CONFIG_P25_TRUNK && CONFIG_SCAN
		if (tscan_start(sm)) {
			break;
		}
#endif
		scan_start(sm, SCAN_ZONE, 0, 0, now_ms);
		break;
	case RSCAN_VFO:
		scan_start(sm, SCAN_VFO, 0, 0, now_ms);
		break;
	case RSCAN_DUAL: {
		// The current channel (selected) and position arg2 of the current zone
		radio_dual_ref_t ref[2] = {
			{ sm->view.vfo, sm->view.vfo ? 0 : sm->view.zone_index, sm->view.vfo ? 0 : sm->view.zone_pos },
			{ false, sm->view.zone_index, (uint16_t)req->arg2 },
		};
		dual_start(sm, ref, 0, now_ms);
		break;
	}
	case RSCAN_TOGGLE:
#if CONFIG_P25_TRUNK && CONFIG_SCAN
		if (sm->tscan) {
			tscan_stop(sm);
			break;
		}
#endif
		if (scan_on(&sm->scan)) {
			scan_stop_asked(sm, false, now_ms);
		} else {
			sm->w2_zone_only = req->arg2 != 0;	// W2WFP (w2wfp.md 19)
#if CONFIG_P25_TRUNK && CONFIG_SCAN
			if (!sm->view.vfo && tscan_start(sm)) {
				break;
			}
#endif
			scan_start(sm, sm->view.vfo ? SCAN_VFO : SCAN_ZONE, 0, 0, now_ms);
		}
		break;
	case RSCAN_NUISANCE:
		if (scan_on(&sm->scan) && !dual_running(sm)) {	// dual watch: both channels were picked
			// W2WFP: a scan list's stops are its entries (scan_pos), not zone positions
			bool ok = sm->scan.kind == SCAN_VFO ? scan_nuisance_hz(&sm->scan, sm->view.ch.rx_hz)
				: scan_nuisance_pos(&sm->scan, sm->scan.list != 0 ? sm->scan_pos : sm->view.zone_pos);
			if (ok) {
				scan_step(sm, now_ms);
			}
		}
		break;
	default:
		break;
	}
}
#else
static void scan_stop(radio_sm_t *sm, bool cancel, uint32_t now_ms) { (void)sm; (void)cancel; (void)now_ms; }
static bool dual_running(const radio_sm_t *sm) { (void)sm; return false; }
static bool dual_peeking(const radio_sm_t *sm) { (void)sm; return false; }
#endif

static void persist(radio_sm_t *sm, uint32_t now_ms);

// --- DMR repeater roaming (radio/roam.c decides; this builds the site list, measures, tunes and keeps the block
// list; docs/spec/dmr-roaming.md) ---
#if CONFIG_DMR_ROAMING
static bool roam_zone_flag(const radio_sm_t *sm, uint16_t zi)
{
	return zi < SETTINGS_ROAM_ZONE_BYTES * 8u && (sm->roam_zones[zi / 8u] & (1u << (zi % 8u))) != 0;
}

static void roam_cfg_of(const radio_settings_t *s, roam_cfg_t *c)
{
	c->rssi_dbm = s->roam_rssi_dbm;
	c->hyst_db = s->roam_hyst_db;
	c->probe = s->roam_probe;
	c->check_s = s->roam_check_s;
	c->beacon_s = s->roam_beacon_s;
	c->beacon_len_s = s->roam_beacon_len_s;
	c->survey = s->roam_survey;
}

// Where a channel talks: its default contact's ID and call type, else talkgroup 9 (as dmr_load_channel)
static void roam_talk_of(const channel_t *ch, uint32_t *id, bool *priv)
{
	contact_t c;
	uint16_t talk = codeplug_channel_talk_contact(ch);
	*id = 9;
	*priv = false;
	if (talk != 0 && codeplug_contact(talk, &c)) {
		*id = c.id;
		*priv = c.type == CONTACT_PRIVATE;
	}
}

// A DMR repeater channel the radio could roam to (docs/spec/dmr-roaming.md 2)
static bool roam_repeater(const channel_t *ch)
{
	return ch->mode == RADIO_MODE_DMR && !parked(ch) && !ch->rx_only && ch->tx_hz != 0 && ch->tx_hz != ch->rx_hz && !ch->dmo &&
		board_in_band(ch->rx_hz, false);
}

static void roam_publish(radio_sm_t *sm, uint32_t now_ms)
{
	const roam_t *r = &sm->roam;
	radio_roam_view_t *v = &sm->view.roam;
	bool on = r->state != ROAM_OFF;
	int16_t avg = on ? roam_signal(r, now_ms) : 0;
	bool zone_on = !sm->view.vfo && sm->have_channels && roam_zone_flag(sm, sm->view.zone_index);
	bool weak = avg != 0 && avg < sm->set.roam_rssi_dbm;
	uint8_t sites = on ? r->count : 0;
	uint8_t visit = roam_searching(r) ? r->visit : 0xFF;
	if (v->zone_on != zone_on || v->state != r->state || v->why != r->why || v->pending != r->pending ||
	    v->sites != sites || v->site != r->cur || v->home != r->home || v->weak != weak ||
	    v->searches != r->searches || v->roams != r->roams || v->aborts != r->aborts || v->visit != visit ||
	    v->surveys != r->surveys || v->beacons != r->beacons || v->win_conf != r->win_conf) {
		changed(sm);
	}
	uint32_t next = 0;
	v->visit = visit;
	v->win_conf = r->win_conf;
	v->win_next_ms = on && roam_window(r, now_ms, &next) ? next - now_ms : 0;
	v->confirm = r->confirm;
	v->surveys = r->surveys;
	v->visits = r->visits;
	v->cuts = r->cuts;
	v->beacons = r->beacons;
	v->confirms = r->confirms;
	v->site_fresh16 = 0;
	uint32_t period = (uint32_t)r->cfg.beacon_s * 1000u;
	for (uint8_t i = 0; i < RADIO_ROAM_SITES; i++) {
		const roam_site_t *s = &r->site[i];
		bool here = i < sites;
		uint32_t age = here && s->surv_ms != 0 ? (now_ms - s->surv_ms) / 1000u : 0xFFFFu;
		v->site_surv[i] = here ? s->surv_dbm : 0;
		v->site_age_s[i] = (uint16_t)(age > 0xFFFEu && age != 0xFFFFu ? 0xFFFEu : age);
		v->site_phase_ms[i] = here && s->phase_ms != 0 && period != 0 ? s->phase_ms % period : UINT32_MAX;
		if (here && roam_site_fresh(r, i, now_ms)) {
			v->site_fresh16 |= (uint16_t)(1u << i);
		}
	}
	v->zone_on = zone_on;
	v->state = r->state;
	v->why = r->why;
	v->pending = r->pending;
	v->sites = sites;
	v->site = r->cur;
	v->home = r->home;
	v->rssi_dbm = avg;
	v->weak = weak;
	v->searches = r->searches;
	v->roams = r->roams;
	v->stays = r->stays;
	v->aborts = r->aborts;
	v->probes = r->probes;
	v->triggers = r->triggers;
	for (uint8_t i = 0; i < RADIO_ROAM_SITES; i++) {
		v->site_number[i] = i < sites ? r->site[i].number : 0;
		v->site_rssi[i] = i < sites ? r->site[i].rssi_dbm : 0;
	}
}

// The site list from the current zone (docs/spec/dmr-roaming.md 2). user: the user picked this channel (it is home)
static void roam_rebuild(radio_sm_t *sm, uint32_t now_ms, bool user)
{
	roam_site_t sites[ROAM_SITES_MAX];
	bool flagged[ROAM_SITES_MAX];
	uint8_t n = 0;
	int cur = -1;
	channel_t here, ch;
	sm->roam_dirty = false;
	sm->roam_zone = sm->view.zone_index;
	sm->roam_channel = sm->view.vfo ? 0 : sm->view.channel_number;
	if (sm->view.vfo || !sm->have_channels || !roam_zone_flag(sm, sm->view.zone_index) ||
	    !channel_read(sm->view.channel_number, &here) || !roam_repeater(&here)) {
		roam_set_sites(&sm->roam, sites, 0, -1, -1, now_ms);
		roam_publish(sm, now_ms);
		return;
	}
	uint32_t talk_id;
	bool talk_priv, any_flag = false;
	roam_talk_of(&here, &talk_id, &talk_priv);
	for (uint16_t p = 0; p < sm->zone.count; p++) {
		uint32_t id;
		bool priv;
		if (!channel_read(sm->zone.channels[p], &ch)) {
			continue;
		}
		any_flag |= ch.roam;
		if (n >= ROAM_SITES_MAX || !roam_repeater(&ch)) {
			continue;
		}
		roam_talk_of(&ch, &id, &priv);
		if (id != talk_id || priv != talk_priv) {
			continue;
		}
		memset(&sites[n], 0, sizeof(sites[n]));
		sites[n].pos = p;
		sites[n].number = sm->zone.channels[p];
		flagged[n] = ch.roam;
		n++;
	}
	if (any_flag) {
		// The open-firmware Roaming flag narrows the zone to the flagged channels
		uint8_t k = 0;
		for (uint8_t i = 0; i < n; i++) {
			if (flagged[i]) {
				sites[k++] = sites[i];
			}
		}
		n = k;
	}
	for (uint8_t i = 0; i < n; i++) {
		if (sites[i].pos == sm->view.zone_pos) {
			cur = i;
		}
	}
	roam_set_sites(&sm->roam, sites, n, cur, user ? cur : -1, now_ms);
	roam_publish(sm, now_ms);
}

// Why a search can't start now (docs/spec/dmr-roaming.md 4.3)
static uint8_t roam_blocked(const radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->hotspot) {
		return RROAM_BLOCK_HOTSPOT;
	}
	if (sm->view.vfo || sm->view.ch.mode != RADIO_MODE_DMR || !sm->dmr_running) {
		return RROAM_BLOCK_MODE;
	}
#if CONFIG_SCAN
	if (scan_on(&sm->scan)) {
		return RROAM_BLOCK_SCAN;
	}
#endif
	if (sm->ptt || sm->view.state == RS_TX || sm->view.state == RS_TX_DENIED || sm->dmr_keyed || dmr_call_data_busy()) {
		return RROAM_BLOCK_TX;
	}
	if (sm->view.state == RS_RX || sm->view.dmr.state != RDMR_IDLE) {
		return RROAM_BLOCK_CALL;
	}
	if (sm->view.dmr.reply_active || sm->one_shot) {
		return RROAM_BLOCK_REPLY;
	}
	if (now_ms - sm->roam_quiet_ms < ROAM_QUIET_MS) {
		return RROAM_BLOCK_QUIET;
	}
	if (sm->view.temporary || sm->view.talkaround || sm->manual || sm->hear_all_latch || sm->view.monitor) {
		return RROAM_BLOCK_OVERRIDE;
	}
#if CONFIG_DMR_EMERGENCY
	if (dmr_emergency_in_progress()) {
		return RROAM_BLOCK_EMERGENCY;
	}
#endif
	return RROAM_BLOCK_NONE;
}

// Tune site idx (a roaming move, not the user's: the site list stays). force: retune even when already there
static bool roam_tune(radio_sm_t *sm, uint8_t idx, bool force, uint32_t now_ms)
{
	const roam_site_t *s = &sm->roam.site[idx];
	channel_t ch;
	if (idx >= sm->roam.count || s->pos >= sm->zone.count || sm->zone.channels[s->pos] != s->number ||
	    !channel_read(s->number, &ch)) {
		return false;
	}
	sm->roam_channel = s->number;
	if (!force && !sm->view.vfo && sm->view.zone_pos == s->pos) {
		return true;
	}
	set_channel(sm, s->pos, &ch);
	tune(sm, now_ms);
	return true;
}

void radio_sm_shown_view(const radio_sm_t *sm, radio_view_t *v)
{
	if (!sm->roam_shown || sm->roam.state != ROAM_SURVEY) {
		return;
	}
	v->ch = sm->roam_shown_ch;
	v->zone_pos = sm->roam_shown_pos;
	v->channel_number = sm->roam_shown_number;
}

// The wake probe: one BS_Dwn_Act CSBK through the stack's data path, which wakes the repeater first (its own
// activation bursts and retries) when it isn't up (docs/spec/dmr-roaming.md 4.5)
static uint8_t roam_probe_left;

static bool roam_probe_next(dmr_tx_burst_t *out, void *ctx)
{
	const radio_sm_t *sm = ctx;
	if (roam_probe_left == 0) {
		return false;
	}
	roam_probe_left--;
	memset(out, 0, sizeof(*out));
	out->kind = DMR_BURST_CSBK;
	out->host_crc = true;
	out->sync_override = DMR_SYNC_NONE;
	out->len = 12;
	dmr_csbk_bs_activation(sm->view.dmr.own_id, out->payload);
	return true;
}

static void roam_probe_done(uint8_t err, void *ctx)
{
	radio_sm_t *sm = ctx;
	sm->roam_probing = false;
	sm->roam_probe_err = err;
}

static bool roam_probe(radio_sm_t *sm)
{
	const channel_t *ch = &sm->view.ch;
	if (!sm->dmr_running || sm->ptt || sm->view.dmr.own_id == 0 || tx_check(sm) != TXDENY_NONE ||
	    dmr_call_data_busy()) {
		return false;
	}
	if (!sm->dmr_keyed) {
		static const subtone_t none = { TONE_NONE, 0 };
		if (!key_tx(sm, ch->tx_hz, (radio_bw_t)ch->bw, sm->view.power, &none)) {
			return false;
		}
		sm->dmr_keyed = true;
	}
	roam_probe_left = 1;
	dmr_data_source_t src = { .next = roam_probe_next, .done = roam_probe_done, .ctx = sm, .count = 1,
				  .tag = "roam" };
	if (!dmr_call_data_tx(&src)) {
		return false;	// dmr_follow releases the keying
	}
	sm->roam_probing = true;
	sm->roam_probe_err = 0xFF;
	return true;
}

// End a search now and go back to where it started (the user did something)
static void roam_cancel(radio_sm_t *sm, uint32_t now_ms)
{
	if (!roam_searching(&sm->roam)) {
		return;
	}
	roam_abort(&sm->roam, now_ms);
	bool restart = sm->roam_probing || dmr_call_data_busy() || sm->dmr_keyed;
	if (restart) {
		dmr_end(sm);		// our probe is on the air: stop it with the stack (tune() starts it again)
		sm->roam_probing = false;
	}
	if (!roam_tune(sm, sm->roam.cur, restart, now_ms)) {
		sm->roam_dirty = true;
	}
	roam_publish(sm, now_ms);
}

// Every poll (DMR builds, not in hotspot mode): the site list, the measurement, the search
static void roam_service(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	roam_t *r = &sm->roam;
	if (sm->view.state != RS_IDLE || sm->view.dmr.state != RDMR_IDLE) {
		sm->roam_quiet_ms = now_ms;
	}
	if (!roam_searching(r)) {
		bool moved = sm->view.zone_index != sm->roam_zone ||
			     sm->view.channel_number != sm->roam_channel || (sm->view.vfo && sm->roam_channel != 0);
		bool scanning = false;
#if CONFIG_SCAN
		scanning = scan_on(&sm->scan);
#endif
		if ((moved || sm->roam_dirty) && !scanning) {
			if (moved) {
				roam_lock(r, false, now_ms);	// a lock ends with the user's channel change
			}
			roam_rebuild(sm, now_ms, moved);
		}
	}
	if (r->state == ROAM_OFF) {
		roam_publish(sm, now_ms);
		return;
	}
	bool heard = sm->dmr_running && dmr_call_view()->repeater_up;
	roam_sample(r, now_ms, heard, sm->view.rssi_dbm, sm->view.state == RS_RX || sm->view.dmr.state != RDMR_IDLE);
	uint8_t blocked = roam_blocked(sm, now_ms);
	sm->view.roam.blocked = blocked;
	if (roam_searching(r) && (sm->roam_probing || sm->dmr_keyed)) {
		roam_publish(sm, now_ms);	// the probe is on the air: no retune until it is done
		return;
	}
	uint32_t roams = r->roams;
	bool was_away = roam_searching(r);
	switch (roam_poll(r, now_ms, blocked, sm->view.dmr.state == RDMR_RX)) {
	case ROAM_ACT_TUNE:
		if (roam_surveying(r) && !was_away) {
			// A survey round leaves: the screens keep the site it returns to (radio_sm_shown_view)
			sm->roam_shown = true;
			sm->roam_shown_ch = sm->view.ch;
			sm->roam_shown_pos = sm->view.zone_pos;
			sm->roam_shown_number = sm->view.channel_number;
		}
		if (roam_tune(sm, r->visit, false, now_ms)) {
			roam_tuned(r, now_ms);
		} else {
			roam_cancel(sm, now_ms);
			sm->roam_dirty = true;
		}
		break;
	case ROAM_ACT_PROBE:
		roam_probe_sent(r, roam_probe(sm));
		break;
	case ROAM_ACT_DONE:
		if (!roam_tune(sm, r->cur, false, now_ms)) {
			sm->roam_dirty = true;
		}
		if (r->roams != roams) {
			persist(sm, now_ms);	// powers up on this site
			if (sm->set.key_beep && !sm->view.ch.no_beep) {
				beep(sm, BEEP_SCAN_HOLD);
			}
		}
		break;
	default:
		break;
	}
	roam_publish(sm, now_ms);
}

static void roam_request(radio_sm_t *sm, uint8_t cmd, uint32_t now_ms)
{
	roam_t *r = &sm->roam;
	switch (cmd) {
	case RROAM_ZONE_OFF:
	case RROAM_ZONE_ON:
	case RROAM_ZONE_TOGGLE: {
		uint16_t zi = sm->view.zone_index;
		if (sm->view.vfo || !sm->have_channels || zi >= SETTINGS_ROAM_ZONE_BYTES * 8u) {
			break;
		}
		bool on = cmd == RROAM_ZONE_ON || (cmd == RROAM_ZONE_TOGGLE && !roam_zone_flag(sm, zi));
		if (!on) {
			roam_cancel(sm, now_ms);
		}
		uint8_t bit = (uint8_t)(1u << (zi % 8u));
		sm->roam_zones[zi / 8u] = (uint8_t)(on ? sm->roam_zones[zi / 8u] | bit : sm->roam_zones[zi / 8u] & ~bit);
		settings_t *s = settings_begin();
		// Only this zone's flag: the others are the zone writes' to move (zone_settle.c), and a reload not done yet
		// leaves this zone's index the old one
		uint16_t saved = zi;
#if CONFIG_ZONE_WRITE
		if (zone_edit_map(sm->zone_shifts, zone_edit_shifts(), zi, &saved) != ZONE_MAP_KEPT) {
			saved = SETTINGS_ROAM_ZONE_BYTES * 8u;	// gone or lost: the reload reads the saved flags again
		}
#endif
		if (saved < SETTINGS_ROAM_ZONE_BYTES * 8u) {
			uint8_t sb = (uint8_t)(1u << (saved % 8u));
			s->roam_zones[saved / 8u] = (uint8_t)(on ? s->roam_zones[saved / 8u] | sb : s->roam_zones[saved / 8u] & ~sb);
		}
		settings_end(now_ms);
		roam_rebuild(sm, now_ms, true);
		break;
	}
	case RROAM_NOW:
		if (sm->roam_dirty) {
			roam_rebuild(sm, now_ms, false);
		}
		roam_trigger(r, ROAM_WHY_MANUAL);
		break;
	case RROAM_LOCK:
	case RROAM_UNLOCK:
	case RROAM_LOCK_TOGGLE:
		roam_cancel(sm, now_ms);
		roam_lock(r, cmd == RROAM_LOCK || (cmd == RROAM_LOCK_TOGGLE && r->state != ROAM_LOCKED), now_ms);
		break;
	default:
		break;
	}
	roam_publish(sm, now_ms);
}
#else
static inline void roam_cancel(radio_sm_t *sm, uint32_t now_ms) { (void)sm; (void)now_ms; }
void radio_sm_shown_view(const radio_sm_t *sm, radio_view_t *v) { (void)sm; (void)v; }
#endif

#if CONFIG_APRS_AFSK
// --- APRS transmissions (core/aprs, docs/spec/aprs.md 6) ---
// The engine (aprs_tick) decides what to send; here the radio leaves the user's channel for the APRS frequency (FM,
// no subtone), waits for a clear channel (p-persistent CSMA on the noise reading), keys up, lets board.afsk send the
// tones, and tunes back. Only from idle: no PTT, no reception, no scan, no hotspot, no DMR call or data, TX allowed.
// Any user action (PTT, a request) cuts it short and the engine tries again later.

#define APRS_SETTLE_MS		50	// the receiver settles on the APRS frequency before the first carrier check
#define APRS_SLOT_MS		100	// CSMA slot time
#define APRS_PERSIST		63	// p = (63 + 1) / 256 per clear slot
#define APRS_KEYUP_MS		25	// carrier up before the tones (the preamble flags follow)
#define APRS_SEND_MAX_MS	6000u	// longer than any tone buffer (4096 symbols = 3.4 s)

static bool aprs_can_start(const radio_sm_t *sm)
{
#if CONFIG_TONE_SCAN
	if (tone_scan_active(sm))
		return false;
#endif
	if (sm->aprs_phase != APRS_RF_OFF || sm->ptt || sm->hotspot || sm->view.vfo_am ||
	    (sm->view.state != RS_IDLE && !(sm->view.state == RS_RX && bcast_listening(sm))) ||
	    sm->view.monitor || sm->power_off_req || sm->set.tx_inhibit || sm->batt.level == BATT_CRITICAL || board.afsk == NULL ||
	    board.afsk->tx_start == NULL) {
		return false;
	}
#if CONFIG_SCAN
	if (scan_on(&sm->scan) && !dual_running(sm)) {
		return false;
	}
#if CONFIG_DUAL_WATCH
	if (dual_peeking(sm)) {
		return false;
	}
	if (sm->rx2_on) {
		rx2_status_t st;
		board.rx2->status(&st);
		if (st.active) {
			return false;
		}
	}
#endif
#endif
#if CONFIG_FM_TX_TONES
	if (sm->roger_ms != 0 || sm->burst_keyed) {
		return false;
	}
#endif
#if CONFIG_VOX
	if (sm->vox_keyed) {
		return false;
	}
#endif
#if CONFIG_DMR
	if ((sm->dmr_running && sm->view.dmr.state != RDMR_IDLE) || sm->dmr_keyed) {
		return false;
	}
#if RADIO_SM_CW
	if (sm->cw_phase != 0) {
		return false;
	}
#endif
#endif
#if CONFIG_DMR_DATA_CORE
	if (dmrDataServiceIsBusy()) {
		return false;
	}
#endif
#if CONFIG_DMR_ROAMING
	if (sm->roam_probing) {
		return false;
	}
#endif
#if CONFIG_DMR_EMERGENCY
	if (sm->em_keyed) {
		return false;
	}
#endif
	return true;
}

// Back to the user's channel; how it ended for the engine
static void aprs_rf_end(radio_sm_t *sm, aprs_rf_result_t r, uint32_t now_ms)
{
	uint8_t phase = sm->aprs_phase;
	if (phase == APRS_RF_OFF) {
		return;
	}
	if (phase == APRS_RF_SEND) {
		board.afsk->tx_stop();
	}
	if (phase >= APRS_RF_KEYUP) {
		board.radio->tx_off();
		sm->tx_end_ms = now_ms;
	}
	sm->aprs_phase = APRS_RF_OFF;
	sm->view.state = RS_IDLE;
	sm->view.aprs_tx = false;
	aprs_rf_done(r, now_ms);
	tune(sm, now_ms);	// the channel again (DMR set up again if it was DMR)
#if CONFIG_SCAN
	if (dual_running(sm)) {
		scan_tuned(&sm->scan, now_ms);
		scan_publish(sm);
#if CONFIG_DUAL_WATCH
		if (board.rx2 != NULL) {
			rx2_engage(sm, now_ms);
		}
#endif
	}
#endif
}

static void aprs_rf_abort(radio_sm_t *sm, uint32_t now_ms)
{
	aprs_rf_end(sm, APRS_RF_ABORTED, now_ms);
}

static void aprs_rf_start(radio_sm_t *sm, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (!aprs_rf_take(&sm->aprs_job, now_ms)) {
		return;
	}
#if CONFIG_APRS_RX
	aprs_rx_stop();
#endif
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
	if (dual_running(sm)) {
		rx2_release(sm);	// the other receiver must be quiet while APRS has the transmitter
	}
#endif
	if (sm->board_mode == RADIO_MODE_DMR) {
		dmr_end(sm);		// the call stack lets go of the modem before the chip leaves DMR
	}
	if (sm->board_mode != RADIO_MODE_FM) {
		sm->board_mode = RADIO_MODE_FM;
		board.radio->set_mode(RADIO_MODE_FM);
	}
	sm->aprs_phase = APRS_RF_LISTEN;
	sm->aprs_ms = now_ms;
	sm->aprs_listen_ms = now_ms;
	sm->aprs_rand ^= now_ms;
	board.radio->rx(sm->aprs_job.hz, sm->aprs_job.narrow ? RADIO_BW_12K5 : RADIO_BW_25K, &none);
	outputs(sm);
	changed(sm);
}

// Every poll while on the APRS frequency
static void aprs_rf_service(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	switch (sm->aprs_phase) {
	case APRS_RF_LISTEN:
		if (now_ms - sm->aprs_listen_ms >= APRS_CSMA_GIVE_UP_MS) {
			aprs_rf_end(sm, APRS_RF_BUSY, now_ms);
			return;
		}
		if (now_ms - sm->aprs_ms < APRS_SETTLE_MS + APRS_SLOT_MS) {
			return;
		}
		sm->aprs_ms = now_ms - APRS_SETTLE_MS;	// the next check a slot later
		if (st->noise < radio_sm_squelch_open_below(RADIO_SQUELCH_DEFAULT)) {
			return;		// a carrier: wait
		}
		sm->aprs_rand = sm->aprs_rand * 1103515245u + 12345u;
		if ((sm->aprs_rand >> 24) > APRS_PERSIST) {
			return;		// clear, but not our turn this slot
		}
		sm->aprs_phase = APRS_RF_KEYUP;		// before tx(): aprs_rf_end unkeys from here on
		sm->aprs_ms = now_ms;
		sm->view.state = RS_TX;			// speaker off, red LED on, before keying
		sm->view.tx_auto = true;
		sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
		sm->view.tx_deny = TXDENY_NONE;
		sm->view.aprs_tx = true;
		outputs(sm);
		changed(sm);
		// APRS's own power level when it has one, else the radio's current one (a temporary change included), as for
		// PTT. The settings' default (the board's default power) ignored a lowered level
		if (!key_tx(sm, sm->aprs_job.hz, sm->aprs_job.narrow ? RADIO_BW_12K5 : RADIO_BW_25K,
				     aprs_tx_power(sm->view.power), &none)) {
			aprs_rf_end(sm, APRS_RF_NO_KEY, now_ms);
		}
		break;
	case APRS_RF_KEYUP:
		if (now_ms - sm->aprs_ms < APRS_KEYUP_MS) {
			return;
		}
		if (!board.afsk->tx_start(sm->aprs_job.tones, sm->aprs_job.nbits, AFSK_BAUD, AFSK_MARK_HZ, AFSK_SPACE_HZ,
					  sm->aprs_job.level)) {
			aprs_rf_end(sm, APRS_RF_NO_AFSK, now_ms);
			return;
		}
		sm->aprs_phase = APRS_RF_SEND;
		sm->aprs_ms = now_ms;
		break;
	case APRS_RF_SEND:
		if (!board.afsk->tx_busy()) {
			aprs_rf_end(sm, APRS_RF_SENT, now_ms);
		} else if (now_ms - sm->aprs_ms > APRS_SEND_MAX_MS) {
			aprs_rf_end(sm, APRS_RF_TIMEOUT, now_ms);
		}
		break;
	default:
		break;
	}
}

#else
static inline void aprs_rf_abort(radio_sm_t *sm, uint32_t now_ms) { (void)sm; (void)now_ms; }
#endif

#if CONFIG_APRS
// Every poll, before anything else: the engine, the "after PTT" trigger, a transmission to start
static void aprs_poll(radio_sm_t *sm, uint32_t now_ms)
{
	bool tx_now = sm->view.state == RS_TX && !sm->tx_no_ptt;
#if CONFIG_APRS_AFSK
	tx_now = tx_now && sm->aprs_phase == APRS_RF_OFF;
#endif
	if (sm->aprs_was_tx && !tx_now) {
		aprs_ptt_end(now_ms);
	}
	sm->aprs_was_tx = tx_now;
	aprs_radio_t r;
	memset(&r, 0, sizeof(r));
#if CONFIG_APRS_AFSK
	r.can_rf = aprs_can_start(sm);
	r.fm_rx = sm->aprs_phase == APRS_RF_OFF && sm->view.ch.mode == RADIO_MODE_FM && !sm->hotspot &&
		  !sm->view.am && !sm->view.bcast && sm->view.state != RS_TX;
	r.rx_hz = sm->view.ch.rx_hz;
#if CONFIG_APRS_RX
	r.sonde_rx = r.fm_rx && sm->view.ch.rx_only && !sm->view.scan &&
		r.rx_hz >= 400150000u && r.rx_hz <= 406000000u;
	if (r.sonde_rx)
		r.can_rf = false;	// do not interrupt the sonde with an automatic APRS beacon
#endif
#endif
#if CONFIG_DMR
	r.on_dmr = sm->dmr_running && !sm->hotspot;
	r.own_dmr_id = sm->own_id;
#endif
	aprs_tick(&r, now_ms);
#if CONFIG_APRS_AFSK
	if (r.can_rf && aprs_rf_pending()
#if CONFIG_APRS_RX && CONFIG_DUAL_WATCH
	    && aprs_dual_packet(sm, now_ms) == APRS_RX_PACKET_NONE
#endif
	   ) {
		aprs_rf_start(sm, now_ms);
	}
#endif
}
#endif

// --- DTMF (CONFIG_DTMF; radio-features.md 3.7): a digit key held during an FM transmission sends its pair ---

#if CONFIG_DTMF
// A digit key would send now: FM TX that PTT holds, with nothing else on the air
static bool dtmf_allowed(const radio_sm_t *sm)
{
	if (board.radio->tx_dtmf == NULL || sm->view.state != RS_TX || sm->view.ch.mode != RADIO_MODE_FM || !sm->ptt ||
			sm->hotspot || sm->host_audio) {
		return false;
	}
#if CONFIG_DTMF_PTTID
	if (sm->pid_phase != 0) {
		return false;	// the PTT ID owns the pairs while it goes out
	}
#endif
#if CONFIG_FM_TX_TONES
	if (sm->roger_ms != 0 || sm->view.tone_burst || sm->burst_keyed) {
		return false;
	}
#endif
	return true;
}

static void dtmf_start(radio_sm_t *sm, char digit, bool held, uint32_t now_ms)
{
	if (!board.radio->tx_dtmf(digit)) {
		return;
	}
	sm->view.dtmf = digit;
	sm->dtmf_held = held;
	sm->dtmf_on_ms = now_ms;
	sm->view.dtmf_sent++;
	size_t n = strlen(sm->view.dtmf_digits);
	if (n >= RADIO_DTMF_SHOWN) {
		memmove(sm->view.dtmf_digits, sm->view.dtmf_digits + 1, RADIO_DTMF_SHOWN - 1);	// keep the newest
		n = RADIO_DTMF_SHOWN - 1;
	}
	sm->view.dtmf_digits[n] = digit;
	sm->view.dtmf_digits[n + 1] = 0;
	changed(sm);
}

// The digit sounding off, the microphone back
static void dtmf_end(radio_sm_t *sm, uint32_t now_ms)
{
	board.radio->tx_dtmf(0);
	sm->view.dtmf = 0;
	sm->dtmf_held = false;
	sm->dtmf_off_ms = now_ms != 0 ? now_ms : 1;
	changed(sm);
}

// Everything off at once: the transmission ends, or something else takes the air
static void dtmf_cancel(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->view.dtmf != 0) {
		dtmf_end(sm, now_ms);
	}
	sm->dtmf_next = 0;
	if (sm->view.dtmf_ready) {
		sm->view.dtmf_ready = false;
		changed(sm);
	}
}

// Every poll while transmitting: the tone sounding ends once its key is up and it has had its shortest length; a
// waiting digit starts after the gap
static void dtmf_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (!dtmf_allowed(sm)) {
		dtmf_cancel(sm, now_ms);
		return;
	}
	if (!sm->view.dtmf_ready) {
		sm->view.dtmf_ready = true;
		changed(sm);
	}
	if (sm->view.dtmf != 0 && !sm->dtmf_held && now_ms - sm->dtmf_on_ms >= RADIO_DTMF_MIN_MS) {
		dtmf_end(sm, now_ms);
	}
	if (sm->view.dtmf == 0 && sm->dtmf_next != 0 &&
			(sm->dtmf_off_ms == 0 || now_ms - sm->dtmf_off_ms >= RADIO_DTMF_GAP_MS)) {
		char d = sm->dtmf_next;
		sm->dtmf_next = 0;
		dtmf_start(sm, d, sm->dtmf_next_held, now_ms);
	}
}

// RREQ_DTMF: a key down or up. Up always counts (a key held from before still lets go); down only while allowed
static void dtmf_key(radio_sm_t *sm, char digit, bool down, uint32_t now_ms)
{
	if (!down) {
		if (sm->view.dtmf == digit) {
			sm->dtmf_held = false;
		}
		if (sm->dtmf_next == digit) {
			sm->dtmf_next_held = false;
		}
		if (sm->view.state == RS_TX) {
			dtmf_poll(sm, now_ms);
		}
		return;
	}
	if (!dtmf_valid(digit) || !dtmf_allowed(sm)) {
		return;
	}
	activity(sm, now_ms);
	if (sm->view.dtmf == digit && sm->dtmf_held) {
		return;		// the same key again (a repeated edge)
	}
	if (sm->dtmf_next != 0) {
		return;		// one digit waits already: a third key in the rollover is dropped
	}
	// Another key down (rollover) ends the digit sounding once it has had its shortest length; this one waits for
	// that and the gap
	sm->dtmf_held = false;
	sm->dtmf_next = digit;
	sm->dtmf_next_held = true;
	dtmf_poll(sm, now_ms);
}
#else
static inline void dtmf_cancel(radio_sm_t *sm, uint32_t now_ms) { (void)sm; (void)now_ms; }
#endif

#if CONFIG_DTMF_PTTID
// --- DTMF PTT ID (N2UGS, dtmf/dtmf_cfg.h): the radio's ANI as DTMF at the start of an FM transmission (after the
// transmitter settles), at its end (the carrier held until the last digit), or both, as the channel says ---

enum { PID_OFF = 0, PID_PRE_WAIT, PID_PRE, PID_POST };	// radio_sm_t.pid_phase
#define RADIO_PID_SETTLE_MS		150u	// key-up to the first digit
#define RADIO_PID_SETTLE_TONE_MS	300u	// ... with a sub-audio tone: the receivers' squelch opens first

static void ptt_release(radio_sm_t *sm, bool roger, uint32_t now_ms);
static void fm_released(radio_sm_t *sm, bool roger, bool keyed, uint32_t now_ms);

// The channel sends the ANI at this point (1 the start, 2 the end)
static bool pid_wants(const radio_sm_t *sm, uint8_t when)
{
	const channel_t *ch = &sm->view.ch;
	if (ch->mode != RADIO_MODE_FM || (ch->dtmf_pttid & when) == 0 || board.radio->tx_dtmf == NULL || sm->hotspot ||
	    sm->host_audio)
		return false;
	return dtmf_cfg()->ani[0] != '\0';
}

static void pid_tone(radio_sm_t *sm, char digit)
{
	board.radio->tx_dtmf(digit);
	sm->view.dtmf = digit;
	if (digit != 0) {
		size_t n = strlen(sm->view.dtmf_digits);
		if (n >= RADIO_DTMF_SHOWN) {
			memmove(sm->view.dtmf_digits, sm->view.dtmf_digits + 1, RADIO_DTMF_SHOWN - 1);
			n = RADIO_DTMF_SHOWN - 1;
		}
		sm->view.dtmf_digits[n] = digit;
		sm->view.dtmf_digits[n + 1] = 0;
		sm->view.dtmf_sent++;
	}
	changed(sm);
}

static bool pid_send(radio_sm_t *sm, uint8_t phase, uint32_t now_ms)
{
	const dtmf_cfg_t *c = dtmf_cfg();
	if (!dtmf_seq_start(&sm->pid, c->ani, c->tone_ms, c->gap_ms, now_ms)) {
		sm->pid_phase = PID_OFF;
		return false;
	}
	sm->pid_phase = phase;
	return true;
}

// Whatever is on its way ends here: the microphone has the transmitter again
static void pid_cancel(radio_sm_t *sm)
{
	if (sm->pid.on) {
		pid_tone(sm, 0);
	}
	dtmf_seq_stop(&sm->pid);
	sm->pid_phase = PID_OFF;
	sm->pid_release = false;
}

// Every poll while transmitting with an ID on its way
static void pid_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->pid_phase == PID_PRE_WAIT) {
		uint32_t wait = sm->view.ch.tx_tone.type != TONE_NONE ? RADIO_PID_SETTLE_TONE_MS : RADIO_PID_SETTLE_MS;
		if (now_ms - sm->tx_start_ms >= wait && !pid_send(sm, PID_PRE, now_ms)) {
			return;
		}
		if (sm->pid_phase == PID_PRE_WAIT) {
			return;
		}
	}
	char d = 0;
	switch (dtmf_seq_poll(&sm->pid, now_ms, &d)) {
	case DTMF_SEQ_ON: pid_tone(sm, d); return;
	case DTMF_SEQ_OFF: pid_tone(sm, 0); return;
	case DTMF_SEQ_DONE: break;
	default: return;
	}
	bool post = sm->pid_phase == PID_POST;
	bool release = sm->pid_release, roger = sm->pid_release_roger;
	pid_cancel(sm);
	if (post) {
		fm_released(sm, true, false, now_ms);	// the roger beep and the tail, as if PTT were let go now
	} else if (release && !sm->ptt) {
		sm->ptt = true;		// the release that waited for the start ID, now
		ptt_release(sm, roger, now_ms);
	}
}
#endif

// --- FM transmit tones and the end of an FM transmission ---

#if CONFIG_MDC1200
// --- MDC-1200 PTT ID (radio-features.md 3.8): the channel's ID as a data burst at the start of a transmission, at
// its end, or both. The board's AFSK sender plays the tones in place of the microphone (hal_afsk.h) ---

enum { MDC_OFF = 0, MDC_PRE_WAIT, MDC_PRE, MDC_POST };	// radio_sm_t.mdc_phase

// Carrier up this long before the first burst, so the far receiver's squelch is open for it; longer when it also
// has to detect our sub-audio tone
#define RADIO_MDC_PRETIME_MS		100u
#define RADIO_MDC_PRETIME_TONE_MS	300u
#define RADIO_MDC_SEND_MAX_MS		600u	// a burst is 173 ms: a sender still busy by now is stuck
// hal_afsk_t level (50: the board's nominal 3 kHz peak at 25 kHz): N2UGS, Settings > Sound > MDC level, 10 per step
// on a 25 kHz channel and half that on 12.5 kHz. The old fixed 50 and 25 were too quiet on the air
static uint8_t mdc_level(const radio_sm_t *sm)
{
	uint8_t step = sm->set.mdc_level >= 1 && sm->set.mdc_level <= RADIO_MDC_LEVEL_MAX ? sm->set.mdc_level :
		       RADIO_MDC_LEVEL_DEFAULT;
	return (uint8_t)(sm->view.ch.bw == RADIO_BW_25K ? step * 10u : step * 5u);
}

static void fm_released(radio_sm_t *sm, bool roger, bool keyed, uint32_t now_ms);

// The burst's tones, valid while it is sent. With APRS on FM built that is its transmit buffer: PTT ended any APRS
// transmission (ptt_down), and none starts while this one lasts (aprs_can_start)
static uint8_t *mdc_tone_buf(void)
{
#if CONFIG_APRS_AFSK
	return aprs_rf_scratch();
#else
	static uint8_t buf[MDC1200_BURST_BYTES];
	return buf;
#endif
}

// The radio's own MDC-1200 ID: the codeplug's (CODEPLUG_KEY_FORK_MDC_ID, its row in radio_keys.h), else the menu's FM
// roger MDC ID
static uint16_t mdc_radio_id(const radio_sm_t *sm)
{
	return sm->mdc_id != 0 ? sm->mdc_id : sm->set.fm_roger_mdc_id;
}

// A channel's configured identity takes precedence over the radio's own ID; a channel set to send with no ID of its
// own sends the radio's
static uint16_t mdc_tx_id(const radio_sm_t *sm, uint8_t when)
{
	const channel_t *ch = &sm->view.ch;
	if (sm->set.mdc_tx_off || ch->mode != RADIO_MODE_FM || sm->host_audio || sm->hotspot || board.afsk == NULL ||
	    board.afsk->tx_start == NULL)
		return 0;	// N2UGS: Settings > Sound > MDC TX off sends nothing
	bool roger = when == CODEPLUG_ANI_POST && sig_out(sm, SIG_EV_END) == SIG_OUT_DEFAULT &&
		     sm->set.roger_beep == RADIO_FM_ROGER_MDC;
	bool send = ch->ani_type == CODEPLUG_ANI_MDC1200 && (ch->ani_opts & when) != 0;
	if (!send && !roger)
		return 0;
	if (ch->ani_type == CODEPLUG_ANI_MDC1200 && ch->ani_id != 0)
		return ch->ani_id;
	return mdc_radio_id(sm);
}

static bool mdc_send(radio_sm_t *sm, uint8_t when, uint8_t phase, uint32_t now_ms)
{
	uint16_t id = mdc_tx_id(sm, when);
	if (id == 0) {
		sm->mdc_phase = MDC_OFF;
		return false;
	}
	uint8_t arg = when == CODEPLUG_ANI_POST ? MDC1200_ARG_PTT_POST : MDC1200_ARG_PTT_PRE;
	uint8_t *tones = mdc_tone_buf();
	uint16_t n = mdc1200_tones(MDC1200_OP_PTT_ID, arg, id, tones);
	if (!board.afsk->tx_start(tones, n, MDC1200_BAUD, MDC1200_MARK_HZ, MDC1200_SPACE_HZ, mdc_level(sm))) {
		sm->mdc_phase = MDC_OFF;
		return false;
	}
	sm->mdc_phase = phase;
	sm->mdc_ms = now_ms;
	return true;
}

// Whatever is on its way ends here: the microphone has the transmitter again
static void mdc_cancel(radio_sm_t *sm)
{
	if (sm->mdc_phase == MDC_PRE || sm->mdc_phase == MDC_POST) {
		board.afsk->tx_stop();
	}
	sm->mdc_phase = MDC_OFF;
	sm->mdc_release = false;
}

static void ptt_release(radio_sm_t *sm, bool roger, uint32_t now_ms);

// Every poll while transmitting with an ID on its way
static void mdc_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->mdc_phase == MDC_PRE_WAIT) {
		uint32_t wait = sm->view.ch.tx_tone.type != TONE_NONE ? RADIO_MDC_PRETIME_TONE_MS : RADIO_MDC_PRETIME_MS;
		if (now_ms - sm->tx_start_ms >= wait) {
			mdc_send(sm, CODEPLUG_ANI_PRE, MDC_PRE, now_ms);
		}
		return;
	}
	if (board.afsk->tx_busy() && now_ms - sm->mdc_ms < RADIO_MDC_SEND_MAX_MS) {
		return;
	}
	bool post = sm->mdc_phase == MDC_POST;
	bool release = sm->mdc_release, roger = sm->mdc_release_roger;
	mdc_cancel(sm);
	if (post) {
		fm_released(sm, true, false, now_ms);	// the roger beep and the tail, as if PTT were let go now
	} else if (release && !sm->ptt) {
		sm->ptt = true;		// N2UGS: the release that waited for the start ID, now
		ptt_release(sm, roger, now_ms);
	}
}
#endif

#if RADIO_MDC_RX
// --- MDC-1200 IDs received (radio-features.md 3.8): on an FM channel set to decode them, the board's receive audio
// (hal_afsk_t rx, the path APRS listens on) runs through the decoder all the time the channel is received, squelch
// open or not, and an ID heard shows as the last caller. The decoder's state and the sample buffer are the idle APRS
// demodulator's: APRS has the audio path on its own frequency, and this gives way to it (aprs_rx_claims) ---

_Static_assert(sizeof(mdc1200_dec_t) <= sizeof(afsk_demod_t), "the decoder fits the APRS demodulator's memory");
_Static_assert(_Alignof(mdc1200_dec_t) <= _Alignof(afsk_demod_t), "the decoder is aligned as the APRS demodulator's memory");

// The channel decodes MDC-1200 IDs
// Not scanning, or the scan stopped on a signal (held, its hang time, paused): MDC-1200 IDs and fire tones can be
// heard there. A moving scan stays a poll on each channel, too short for a burst, and loads nothing for it
static bool scan_settled(const radio_sm_t *sm)
{
#if CONFIG_SCAN
	return !scan_on(&sm->scan) || sm->scan.phase == SCAN_PH_HOLD || sm->scan.phase == SCAN_PH_RESUME ||
	       sm->scan.phase == SCAN_PH_PAUSED;
#else
	(void)sm;
	return true;
#endif
}

static bool mdc_decodes(const radio_sm_t *sm)
{
	return sm->view.ch.ani_type == CODEPLUG_ANI_MDC1200 && (sm->view.ch.ani_opts & CODEPLUG_ANI_DECODE) != 0;
}

// The channel listens for fire tone departments (N2UGS): its table is loaded when the channel changes (fire_refresh),
// so a table loaded for another channel (a scan moving on) doesn't count
static bool fire_watching(const radio_sm_t *sm)
{
#if CONFIG_FIRE_TONES
	return sm->fire_on && sm->fire_ch == (sm->view.vfo ? 0 : sm->view.channel_number);
#else
	(void)sm;
	return false;
#endif
}

#if CONFIG_FIRE_TONES
// The codeplug's fire tone area (mdc/firetone.h), through the storage lock
static bool fire_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
	uint32_t base = *(const uint32_t *)ctx;
	if (off + len > FIRETONE_AREA_BYTES) {
		return false;
	}
	storage_lock();
	bool ok = board.flash->read(base + off, buf, len);
	storage_unlock();
	return ok;
}

// The channel's departments, loaded when the channel changes. The area's CRC is checked once per codeplug
// (codeplug_serial()); a scan that is moving loads nothing (it stops on a signal first: scan_settled)
static void fire_refresh(radio_sm_t *sm)
{
	uint16_t ch = sm->view.vfo ? 0 : sm->view.channel_number;
	uint32_t serial = codeplug_serial();
	static uint32_t loaded_serial;
	if (ch == sm->fire_ch && serial == loaded_serial) {
		return;	// N2UGS: a new codeplug (the CPS wrote it) loads the departments again, on the same channel too
	}
	sm->fire_ch = ch;
	loaded_serial = serial;
	firetone_init(&sm->fire, board.afsk != NULL ? board.afsk->rx_rate_hz : MDC1200_DEC_RATE);
	const hal_flash_map_t *map = storage_map();
	uint32_t base = map != NULL ? map->openfw_eeprom + FIRETONE_AREA : 0;
	if (map == NULL || base + FIRETONE_AREA_BYTES > board.flash->size) {
		sm->fire_on = false;
		return;
	}
	static uint32_t checked_serial;
	static bool checked, area_ok;
	if (!checked || serial != checked_serial) {
		area_ok = firetone_area_ok(fire_read, &base);
		checked_serial = serial;
		checked = true;
	}
	sm->fire_on = area_ok && firetone_area_load(&sm->fire, fire_read, &base, ch, true) != 0;
}

// A page: its department on the view (the UI raises the banner), and the alert once
static void fire_paged(radio_sm_t *sm, uint8_t entry, uint32_t now_ms)
{
	const firetone_entry_t *e = &sm->fire.e[entry - 1u];
	memcpy(sm->view.fire.name, e->name, sizeof sm->view.fire.name);
	sm->view.fire.last_ms = now_ms != 0 ? now_ms : 1;
	sm->view.fire.channel = sm->fire_ch;
	sm->view.fire.seq++;
	if (fire_mutes(sm) != FIRETONE_MUTE_OFF) {	// the page opens the speaker of a channel that mutes until paged
		sm->fire_open = true;
		sm->fire_open_ch = sm->fire_ch;
		sm->fire_open_ms = now_ms;
		sm->fire_open_mute = fire_mutes(sm);
		sm->view.fire.mute = RADIO_FIRE_MUTE_OPEN;
		sm->view.fire.latched = sm->fire_open_mute == FIRETONE_MUTE_LATCH;
		outputs(sm);
	}
	// With the volume all the way down, the alert volume takes over for the alert and the traffic after it
	// (radio/fire_loud.h): the speaker goes up before the alert sounds
	if (fire_loud_page(&sm->fire_loud, radio_volume_settable(), sm->volume_sent, now_ms) && !sm->view.fire.loud) {
		sm->view.fire.loud = true;
		follow_volume(sm);
	}
#if CONFIG_BEEP
	// A pager's warble (beep.h BEEP_FIRE_ALERT), at twice a beep's level now
	beep_play(BEEP_FIRE_ALERT, fire_alert_level(beep_level_now(sm)), beep_shared_now());
#endif
	changed(sm);
}

// Every poll: the channels that mute until paged, read once per codeplug, and the speaker a page opened. It shuts when its
// time is over (a call then going on ends first), or for one open until reset at the user's key (RREQ_FIRE_RESET); both
// at another channel, but not while dual watch or a scan looks elsewhere
static void fire_mute_poll(radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t serial = codeplug_serial();
	bool touched = false;
	if (!sm->fire_mutes_read || serial != sm->fire_mutes_serial) {
		sm->fire_mutes_read = true;
		sm->fire_mutes_serial = serial;
		memset(sm->fire_mutes, 0, sizeof sm->fire_mutes);
		const hal_flash_map_t *map = storage_map();
		uint32_t base = map != NULL ? map->openfw_eeprom + FIRETONE_AREA : 0;
		if (map != NULL && base + FIRETONE_AREA_BYTES <= board.flash->size && firetone_area_ok(fire_read, &base)) {
			firetone_area_mutes(fire_read, &base, sm->fire_mutes, sizeof sm->fire_mutes);
		}
		touched = true;
	}
	if (sm->fire_open) {
		bool here = fire_opened(sm) && !sm->view.vfo, away = !here;
#if CONFIG_SCAN
		away = away && !scan_on(&sm->scan);
#endif
		bool busy = here && (sm->view.state == RS_RX || sm->view.state == RS_TX);
		if (away || (sm->fire_open_mute == FIRETONE_MUTE_TIMED && !busy && now_ms - sm->fire_open_ms >= RADIO_FIRE_OPEN_MS)) {
			sm->fire_open = false;
			touched = true;
		}
	}
	uint8_t mute = fire_mutes(sm) == FIRETONE_MUTE_OFF ? RADIO_FIRE_MUTE_OFF : fire_opened(sm) ? RADIO_FIRE_MUTE_OPEN : RADIO_FIRE_MUTE_WAIT;
	if (touched || mute != sm->view.fire.mute) {
		sm->view.fire.mute = mute;
		sm->view.fire.latched = sm->fire_open && sm->fire_open_mute == FIRETONE_MUTE_LATCH;
		outputs(sm);
		changed(sm);
	}
}

// The alert volume held after a page (radio/fire_loud.h): let go once the traffic has ended, or by the user
static void fire_loud_end(radio_sm_t *sm)
{
	fire_loud_stop(&sm->fire_loud);
	if (sm->view.fire.loud) {
		sm->view.fire.loud = false;
		changed(sm);
	}
}

static void fire_loud_service(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->fire_loud.on) {
		return;
	}
	bool heard = sm->view.state == RS_RX && fire_watching(sm) && sm->fire_ch == sm->view.fire.channel;
	if (!fire_loud_poll(&sm->fire_loud, heard, now_ms)) {
		fire_loud_end(sm);
	}
}
#endif

#if RADIO_DTMF_RX
// DTMF receive (N2UGS, core/dtmf): a string heard. Shown when the channel decodes touch tones; the selective call code
// opens a selective call channel's gate; a remote stun / kill / revive code changes the radio's inhibit state
static void dtmf_act_beep(radio_sm_t *sm, uint8_t act)
{
#if CONFIG_BEEP
	static const beep_seg_t sel[] = { { 1000, 150 }, { 0, 60 }, { 1000, 150 } };
	static const beep_seg_t inh[] = { { 440, 500 } };
	static const beep_seg_t rev[] = { { 660, 120 }, { 0, 40 }, { 880, 120 } };
#if RADIO_SELCALL
	if (act == DTMF_ACT_SELCALL && sm->view.ch.sel_ccir) {	// called by ID: a ring, longer than a code's two beeps
		static const beep_seg_t ring[] = { { 1000, 120 }, { 1400, 120 }, { 1000, 120 }, { 1400, 120 }, { 0, 250 },
						   { 1000, 120 }, { 1400, 120 }, { 1000, 120 }, { 1400, 120 } };
		beep_play_custom(ring, sizeof ring / sizeof ring[0], beep_level_now(sm), beep_shared_now());
		return;
	}
#endif
	const beep_seg_t *s = act == DTMF_ACT_SELCALL ? sel : act == DTMF_ACT_REVIVE ? rev : inh;
	uint8_t n = act == DTMF_ACT_SELCALL || act == DTMF_ACT_REVIVE ? 3u : 1u;
	beep_play_custom(s, n, beep_level_now(sm), beep_shared_now());
#else
	(void)sm, (void)act;
#endif
}

static void dtmf_act(radio_sm_t *sm, uint8_t act)
{
	radio_dtmf_rx_view_t *v = &sm->view.dtmf_rx;
	if (act == DTMF_ACT_SELCALL) {
		dtmf_gate_open(&sm->dtmf_gate);
		v->event = RADIO_DTMF_EV_SELCALL;
	} else if (act != DTMF_ACT_NONE) {
		uint8_t was = dtmf_cfg()->inhibit, now = dtmf_sel_inhibit(was, act);
		if (now != was) {
			dtmf_cfg_set_inhibit(now);
		}
		if (now == DTMF_INHIBIT_NONE) {
			voice_audio_gate(sm->rxs_open);	// a kill had shut it
		}
		v->inhibit = now;
		v->event = act == DTMF_ACT_STUN ? RADIO_DTMF_EV_STUN : act == DTMF_ACT_KILL ? RADIO_DTMF_EV_KILL :
			   RADIO_DTMF_EV_REVIVE;
	}
	if (act != DTMF_ACT_NONE) {
		dtmf_act_beep(sm, act);
	}
	outputs(sm);
}

// A string or call heard on the channel, into the view, and what it does (DTMF_ACT_*)
static void dtmf_show(radio_sm_t *sm, const char *s, uint8_t act, uint32_t now_ms)
{
	radio_dtmf_rx_view_t *v = &sm->view.dtmf_rx;
	size_t n = strlen(s);
	n = n < RADIO_DTMF_RX_LEN ? n : RADIO_DTMF_RX_LEN;
	memset(v->text, 0, sizeof v->text);
	memcpy(v->text, s, n);
	(void)codeplug_dtmf_contact_find(v->text, v->name);
	memmove(v->hist[1], v->hist[0], sizeof v->hist[0] * (RADIO_DTMF_RX_HIST - 1u));
	memcpy(v->hist[0], v->text, sizeof v->hist[0]);
	v->last_ms = now_ms != 0 ? now_ms : 1;
	v->channel = sm->view.vfo ? 0 : sm->view.channel_number;
	v->event = RADIO_DTMF_EV_STRING;
	dtmf_act(sm, act);
	v->seq++;
	changed(sm);
}

#if RADIO_SELCALL
// A five-tone call heard (docs/spec/selcall.md): ours, or our group's, opens the speaker and rings; another's is shown
// when the channel shows the calls it hears
static void ccir_heard(radio_sm_t *sm, uint32_t now_ms)
{
	bool ours = ccir_match(ccir_cfg()->id, sm->ccir.done);
	if (ours || sm->view.ch.dtmf_decode)
		dtmf_show(sm, sm->ccir.done, ours ? DTMF_ACT_SELCALL : DTMF_ACT_NONE, now_ms);
}
#endif

static void dtmf_heard(radio_sm_t *sm, uint32_t now_ms)
{
	const char *s = sm->dtmfr.done;
#if CONFIG_FIRE_TONES
	// N2UGS: a DTMF page (mdc/firetone.h) for the channel's departments: the fire page's banner and alert
	if (fire_watching(sm)) {
		uint8_t page = firetone_dtmf_match(&sm->fire, s);
		if (page != 0) {
			fire_paged(sm, page, now_ms);
		}
	}
#endif
	if (sm->view.ch.sel_ccir) {
		return;		// a SelCall channel hears touch tones for its pages alone
	}
	uint8_t act = dtmf_sel_match(dtmf_cfg(), s, sm->view.ch.dtmf_selcall);
	if (!sm->view.ch.dtmf_decode && act == DTMF_ACT_NONE) {
		return;		// a selective call channel only: other strings aren't shown
	}
	dtmf_show(sm, s, act, now_ms);
}

// Every poll: a new channel starts afresh, the selective call gate follows the squelch, the view follows the settings
static void dtmfr_poll(radio_sm_t *sm, uint32_t now_ms)
{
	radio_dtmf_rx_view_t *v = &sm->view.dtmf_rx;
	uint32_t key = sm->view.vfo ? sm->view.ch.rx_hz : sm->view.channel_number;
	bool touched = false;
	if (key != sm->dtmf_key) {
		sm->dtmf_key = key;
		dtmf_rx_init(&sm->dtmfr);
#if RADIO_SELCALL
		ccir_rx_init(&sm->ccir);
#endif
		dtmf_gate_close(&sm->dtmf_gate);
		v->text[0] = v->name[0] = '\0';
		v->last_ms = 0;
		touched = true;
	}
	bool was = sm->dtmf_gate.open;
#if RADIO_SELCALL
	sm->dtmf_gate.hang_ms = sm->view.ch.sel_ccir ? RADIO_SELCALL_HANG_MS : 0;
	if (sm->view.ch.sel_ccir && sm->view.state == RS_TX && !was) {
		dtmf_gate_open(&sm->dtmf_gate);	// whoever transmits here waits for an answer
		touched = true;
	}
#endif
	if (dtmf_gate_update(&sm->dtmf_gate, sm->view.state == RS_RX || sm->view.state == RS_TX, now_ms) != was) {
		touched = true;		// our own reply keeps it open; 5 s after the last carrier it shuts
	}
	bool sel = dtmf_watching(sm) && sm->view.ch.dtmf_selcall;
	uint8_t inh = dtmf_cfg()->inhibit;
	if (v->selcall != sel || v->selcall_open != sm->dtmf_gate.open || v->inhibit != inh) {
		v->selcall = sel;
		v->selcall_open = sm->dtmf_gate.open;
		v->inhibit = inh;
		touched = true;
	}
	if (touched) {
		outputs(sm);
		changed(sm);
	}
}

// RREQ_DTMF_SEL: a key shut an open selective call channel, or Settings cleared a remote stun or kill
static void dtmf_sel_req(radio_sm_t *sm, int32_t cmd)
{
	if (cmd == RADIO_DTMF_SEL_REVIVE) {
		if (dtmf_cfg()->inhibit != DTMF_INHIBIT_NONE) {
			dtmf_act(sm, DTMF_ACT_REVIVE);
			sm->view.dtmf_rx.seq++;
			changed(sm);
		}
	} else if (sm->dtmf_gate.open) {
		dtmf_gate_close(&sm->dtmf_gate);
		sm->view.dtmf_rx.selcall_open = false;
		outputs(sm);
		changed(sm);
	}
}
#if CONFIG_FIRE_TONES
// N2UGS: the decoder runs for the channel's DTMF features, and for its DTMF pages (fire tone departments)
#define DTMFR_ON(sm)	(dtmf_watching(sm) || (fire_watching(sm) && firetone_has_dtmf(&(sm)->fire)))
#else
#define DTMFR_ON(sm)	dtmf_watching(sm)
#endif
#else
#define DTMFR_ON(sm)	false
#endif

static bool mdc_rx_wanted(const radio_sm_t *sm)
{
	const channel_t *ch = &sm->view.ch;
	const hal_afsk_t *h = board.afsk;
	if (ch->mode != RADIO_MODE_FM || (!mdc_decodes(sm) && !fire_watching(sm) && !DTMFR_ON(sm)) ||
	    sm->view.state == RS_TX || sm->view.state == RS_TX_DENIED || sm->ptt || sm->hotspot || sm->view.am ||
	    sm->view.bcast || sm->aprs_phase != APRS_RF_OFF || h == NULL || h->rx_start == NULL || h->rx_read == NULL ||
	    h->rx_rate_hz != MDC1200_DEC_RATE) {
		return false;
	}
	if (!scan_settled(sm)) {
		return false;	// the receiver hops: no burst would be whole
	}
	return !aprs_rx_claims(ch->rx_hz);
}

static void mdc_rx_stop(radio_sm_t *sm)
{
#if CONFIG_FIRE_TONES
	firetone_reset(&sm->fire);
#endif
#if RADIO_DTMF_RX
	dtmf_rx_init(&sm->dtmfr);	// a string cut off by our own transmission, or the channel's change, is dropped
#endif
#if RADIO_SELCALL
	ccir_rx_init(&sm->ccir);
#endif
	if (sm->mdc_rx) {
		if (board.afsk->rx_stop != NULL) {
			board.afsk->rx_stop();
		}
		sm->mdc_rx = false;
	}
	if (sm->mdc_mute) {
		sm->mdc_mute = false;
		outputs(sm);
	}
}

// Every poll, before APRS: it starts and stops with the channel, and what the board heard goes through the decoder
// An MDC-1200 unit's name (GPL fork, N2UGS): in the zone's block, then the shared block (radio.h, CODEPLUG_KEY_MDC_ZONES); in
// each, the private contact at that ID, else that entry of the DMR ID database. "" when none has one. Once per burst,
// so the flash reads need no cache
#if CONFIG_DMR	// contacts and the ID database are the DMR side's; an FM-only build shows the hex ID alone
static bool mdc_name_at(uint32_t id, char out[CODEPLUG_NAME_LEN + 1])
{
	contact_t c;
	if (codeplug_contact_find(id, false, &c)) {
		memcpy(out, c.name, CODEPLUG_NAME_LEN + 1);
		out[CODEPLUG_NAME_LEN] = '\0';
		return true;
	}
	char text[DMR_IDDB_TEXT_MAX + 1];
	if (dmr_iddb_lookup(id, text, sizeof(text))) {
		memcpy(out, text, CODEPLUG_NAME_LEN);
		out[CODEPLUG_NAME_LEN] = '\0';
		return true;
	}
	return false;
}
#endif

static void mdc_name(const radio_sm_t *sm, uint16_t unit, char out[CODEPLUG_NAME_LEN + 1])
{
	out[0] = '\0';
#if CONFIG_DMR
	uint8_t t[RADIO_MDC_ZONES_MAX * RADIO_MDC_ZONE_ENTRY];
	int len = codeplug_kv_get(CODEPLUG_KEY_MDC_ZONES, t, sizeof(t));
	if (len > (int)sizeof(t)) {
		len = (int)sizeof(t);	// a longer table (a later CPS): the entries that fit
	}
	uint8_t zone, shared;
	radio_mdc_blocks(t, len, sm->view.vfo ? NULL : sm->view.zone_name, sizeof(sm->view.zone_name), &zone, &shared);
	if (zone != 0u && mdc_name_at(((uint32_t)zone << 16) | unit, out)) {
		return;
	}
	if (shared != 0u) {
		(void)mdc_name_at(((uint32_t)shared << 16) | unit, out);
	}
#else
	(void)sm, (void)unit;
#endif
}

static void mdc_rx_service(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_FIRE_TONES
	fire_mute_poll(sm, now_ms);
	if (scan_settled(sm)) {
		fire_refresh(sm);	// not at every stop of a moving scan: each would read flash
	}
#endif
#if RADIO_DTMF_RX
	dtmfr_poll(sm, now_ms);
#endif
	if (!mdc_rx_wanted(sm)) {
		mdc_rx_stop(sm);
		return;
	}
	size_t size;
	mdc1200_dec_t *dec = aprs_rx_scratch(&size);
	if (!sm->mdc_rx) {
		mdc1200_dec_init(dec);
		sm->mdc_rx = board.afsk->rx_start();
		if (!sm->mdc_rx) {
			return;		// no memory for the audio now: the next poll tries again
		}
	}
	uint16_t max, n;
	int16_t *buf = aprs_rx_samples(&max);
	bool mdc_on = mdc_decodes(sm);
	bool dtmf_on = DTMFR_ON(sm);
	while ((n = board.afsk->rx_read(buf, max)) != 0) {
#if RADIO_SELCALL
		if (sm->view.ch.sel_ccir && ccir_rx_feed(&sm->ccir, buf, n)) {
			ccir_heard(sm, now_ms);
		}
#endif
#if RADIO_DTMF_RX
		if (dtmf_on && (dtmf_rx_feed(&sm->dtmfr, buf, n) & DTMF_RX_DONE) != 0) {
			dtmf_heard(sm, now_ms);
		}
#else
		(void)dtmf_on;
#endif
#if CONFIG_FIRE_TONES
		if (sm->fire_on) {
			uint8_t page = firetone_feed(&sm->fire, buf, n);
			if (page != 0) {
				fire_paged(sm, page, now_ms);
			}
		}
#endif
		mdc1200_packet_t p;
		if (mdc_on && mdc1200_dec(dec, buf, n, &p) != 0) {
			// Any burst names its sender: a PTT ID at either end of a transmission, or another message
			sm->view.mdc.source = sm->view.mdc.last_source = p.unit;
			sm->view.mdc.last_ms = now_ms != 0 ? now_ms : 1;
			mdc_name(sm, p.unit, sm->view.mdc.name);
			memcpy(sm->view.mdc.last_name, sm->view.mdc.name, sizeof(sm->view.mdc.last_name));
			changed(sm);
		}
	}
	// From the sync word to the burst's end the speaker is off: the preamble and sync word play, a short chirp, and
	// the data's warble doesn't (GPL fork, N2UGS)
	bool mute = mdc1200_dec_busy(dec);
	if (mute != sm->mdc_mute) {
		sm->mdc_mute = mute;
		outputs(sm);
	}
}
#endif

#if RADIO_SELCALL
// --- Sending a five-tone SelCall (N2UGS, docs/spec/selcall.md) ---
enum { SEL_OFF, SEL_WAIT, SEL_LEAD, SEL_TONES };	// radio_sm_t.sel_phase

// A call on its way ends here; the microphone has the transmitter again
static void sel_cancel(radio_sm_t *sm)
{
	if (sm->sel_phase >= SEL_LEAD) {
		board.radio->tx_tone(0);
	}
	sm->sel_phase = SEL_OFF;
	sm->sel_keyed = false;
}
#endif

// Back to receive after an FM transmission (PTT released, roger beep done, burst released)
// keyed: DMR per-burst keying is still armed (dmr_follow releases it), so no tx_off here
static void fm_tx_end(radio_sm_t *sm, bool keyed, uint32_t now_ms)
{
#if CONFIG_MDC1200
	mdc_cancel(sm);
#endif
#if RADIO_SELCALL
	sel_cancel(sm);
#endif
#if CONFIG_DTMF_PTTID
	pid_cancel(sm);
#endif
#if CONFIG_FM_TX_TONES
	sm->burst_timed = sm->burst_held = sm->burst_key_owned = false;
	sm->burst_ms = sm->burst_end_ms = 0;
#endif
	dtmf_cancel(sm, now_ms);
#if CONFIG_DTMF
	sm->view.dtmf_digits[0] = 0;
#endif
	if (sm->view.state == RS_TX && !keyed) {
		board.radio->tx_off();	// ends a sub-audio tail too
	}
#if CONFIG_SUBTONE
	sm->tail_ms = 0;
#endif
	if (sm->view.state == RS_TX || sm->view.state == RS_TX_DENIED) {
		bool sent = sm->view.state == RS_TX && sm->view.tx_deny == TXDENY_NONE;
		// A busy refusal's reception goes on as it was, its tone already heard; anything else starts from idle
		bool rx_on = sm->view.state == RS_TX_DENIED && sm->deny_rx;
		sm->deny_rx = false;
		sm->view.state = rx_on ? RS_RX : RS_IDLE;
		sm->view.tx_deny = TXDENY_NONE;
		sm->view.tot_warning = false;
		sm->view.tone_burst = false;
		sm->view.roger = false;
		sm->close_count = 0;
		if (!rx_on) {
			reset_tone(sm);
		}
		outputs(sm);
		changed(sm);
		// The end of transmission tone on the speaker, once the transmitter is off (so a board that can't beep on
		// air plays it too). Not after a time-out or a denial: they have their own beeps
		if (sent && sm->fm_end_tone_pending && sig_local_on(sm, SIG_EV_END)) {
			sig_local(sm, SIG_EV_END);
		}
	}
	sm->fm_end_tone_pending = false;
	sm->tx_end_ms = now_ms;
	if (sm->retune_pending) {
		sm->retune_pending = false;
		tune(sm, now_ms);	// a temporary bandwidth or RX tone was undone during TX
	}
}

#if CONFIG_SUBTONE
// The sub-audio tail at the end of an FM transmission (the DCS turn-off, or the channel's CTCSS tail): the board starts it, the core holds the
// carrier RADIO_SUBTONE_TAIL_MS, then unkeys. True when it runs (the poll unkeys)
static bool tail_start(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->view.state != RS_TX || sm->view.ch.mode != RADIO_MODE_FM || board.radio->tx_tail == NULL ||
			!board.radio->tx_tail(true)) {
		return false;
	}
	sm->tail_ms = now_ms != 0 ? now_ms : 1;
	return true;
}

static void tail_cancel(radio_sm_t *sm)
{
	if (sm->tail_ms != 0) {
		board.radio->tx_tail(false);
		sm->tail_ms = 0;
	}
}

static void tail_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (now_ms - sm->tail_ms >= RADIO_SUBTONE_TAIL_MS) {
		tail_cancel(sm);
		fm_tx_end(sm, false, now_ms);
	}
}
#endif

// The end of an FM transmission the user let go of: the sub-audio tail first, if the board sends one
static void fm_unkey(radio_sm_t *sm, bool keyed, uint32_t now_ms)
{
#if CONFIG_SUBTONE
	if (!keyed && tail_start(sm, now_ms)) {
		return;		// tail_poll unkeys
	}
#endif
	fm_tx_end(sm, keyed, now_ms);
}

#if CONFIG_FM_TX_TONES
#if CONFIG_SIG_TONES
// The start tone's sidetone stays on through the silent steps of the chain; it ends with the chain
static void tone_side_off(void)
{
	if (board.radio->tx_tone_side != NULL) {
		board.radio->tx_tone_side(false);
	}
}
#endif

static bool tx_tone(uint16_t hz)
{
	return board.radio->tx_tone != NULL && board.radio->tx_tone(hz);
}

#if CONFIG_SIG_TONES

// Step i of an on-air FM chain. A pause is a silent carrier (tx_tone_key), not tx_tone(0): that gives the microphone
// back on some chips (HR_C7000), so every gap would send live audio. A chain that opens with a pause first starts its
// first tone, then keys it off. A board without tx_tone_key can't key a silent carrier: the old behavior (tx_tone(0)
// between steps, the microphone live before a leading pause)
static bool chain_tone(const beep_seg_t *g, uint8_t n, uint8_t i)
{
	if (g[i].hz != 0) {
		return board.radio->tx_tone(g[i].hz);
	}
	if (board.radio->tx_tone_key == NULL) {
		return i == 0 || board.radio->tx_tone(0);
	}
	if (i == 0) {
		uint8_t k = 0;
		while (k < n && g[k].hz == 0) {
			k++;
		}
		if (k == n || !board.radio->tx_tone(g[k].hz)) {
			return false;
		}
	}
	return board.radio->tx_tone_key(false) || board.radio->tx_tone(0);
}

// The tone sent before unkeying on an FM channel when PTT is let go: the roger beep (the end tone's default, if it is
// on) or the end tone's sequence when it is set to go on air. Starts its first step; true when it runs (roger_poll
// goes through the rest and unkeys)
static bool roger_start(radio_sm_t *sm, uint32_t now_ms)
{
	uint8_t out = sig_out(sm, SIG_EV_END);
	beep_seg_t *g = sm->roger_seg;
	uint8_t n;
	if (out == SIG_OUT_DEFAULT) {
		if (sm->set.roger_beep != RADIO_FM_ROGER_CLASSIC) {
			return false;
		}
		g[0] = (beep_seg_t){ RADIO_ROGER_HZ1, RADIO_ROGER_STEP_MS };
		g[1] = (beep_seg_t){ RADIO_ROGER_HZ2, RADIO_ROGER_STEP_MS };
		n = 2;
	} else if (sig_out_air(out, SIG_EV_END)) {
		n = sig_chain(sm->signaling[SIG_EV_END].hz, sm->signaling[SIG_EV_END].ms10, SIG_EV_END, g);
	} else {
		return false;
	}
	if (board.radio->tx_tone == NULL || !chain_tone(g, n, 0)) {
		return false;
	}
	sm->roger_n = n;
	sm->roger_i = 0;
	sm->roger_lead = false;
	sm->roger_ms = now_ms != 0 ? now_ms : 1;
	return true;
}

// The next step of the tone, then its end (every poll while it runs)
static void roger_poll(radio_sm_t *sm, uint32_t now_ms)
{
	while (sm->roger_ms != 0 && now_ms - sm->roger_ms >= sm->roger_seg[sm->roger_i].ms) {
		sm->roger_ms += sm->roger_seg[sm->roger_i].ms;	// from the step's own start: no drift over the steps
		if (++sm->roger_i >= sm->roger_n) {
			tx_tone(0);
			tone_side_off();
			sm->roger_ms = 0;
			if (sm->roger_lead) {
				sm->roger_lead = false;	// the start tone is over: the transmission goes on, the microphone live
				return;
			}
			sm->view.roger = false;
			fm_unkey(sm, false, now_ms);
			return;
		}
		chain_tone(sm->roger_seg, sm->roger_n, sm->roger_i);
	}
}

static void roger_cancel(radio_sm_t *sm)
{
	if (sm->roger_ms != 0) {
		tx_tone(0);
		tone_side_off();
		sm->roger_ms = 0;
		sm->roger_lead = false;
		sm->view.roger = false;
		changed(sm);
	}
}
#else
// Without the chains: the roger beep alone, two fixed steps timed from roger_ms (no steps to keep in RAM)
static bool roger_start(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->set.roger_beep != RADIO_FM_ROGER_CLASSIC || !tx_tone(RADIO_ROGER_HZ1)) {
		return false;
	}
	sm->roger_ms = now_ms != 0 ? now_ms : 1;
	return true;
}

// The roger beep's second tone, then its end (every poll while it runs)
static void roger_poll(radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t t = now_ms - sm->roger_ms;
	if (t >= 2u * RADIO_ROGER_STEP_MS) {
		tx_tone(0);
		sm->roger_ms = 0;
		sm->view.roger = false;
		fm_unkey(sm, false, now_ms);
	} else if (t >= RADIO_ROGER_STEP_MS && t < RADIO_ROGER_STEP_MS + RADIO_POLL_MS) {
		tx_tone(RADIO_ROGER_HZ2);
	}
}

static void roger_cancel(radio_sm_t *sm)
{
	if (sm->roger_ms != 0) {
		tx_tone(0);
		sm->roger_ms = 0;
		sm->view.roger = false;
		changed(sm);
	}
}
#endif
#endif

#if CONFIG_SIG_TONES && CONFIG_FM_TX_TONES
// The start tone goes to the speaker with the board's sidetone, on air too
static bool lead_side(const radio_sm_t *sm)
{
	return board.radio->tx_tone_side != NULL && sig_local_on(sm, SIG_EV_BEGIN) &&
	       sig_out_air(sig_out(sm, SIG_EV_BEGIN), SIG_EV_BEGIN);
}

// The start tone on air in FM (sigtone.h): right after keying, the chain goes out as tone on the carrier with
// hal_radio_t.tx_tone, step by step as the roger beep does (roger_poll), and the microphone opens when it ends. Not on
// a no-beep channel, with the host's audio, or on a board with no tx_tone
static void fm_lead_start(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->host_audio || sm->view.ch.no_beep || board.radio->tx_tone == NULL ||
	    !sig_out_air(sig_out(sm, SIG_EV_BEGIN), SIG_EV_BEGIN)) {
		return;
	}
	beep_seg_t *g = sm->roger_seg;
	uint8_t n = sig_chain(sm->signaling[SIG_EV_BEGIN].hz, sm->signaling[SIG_EV_BEGIN].ms10, SIG_EV_BEGIN, g);
	if (!chain_tone(g, n, 0)) {
		return;
	}
	sm->roger_n = n;
	sm->roger_i = 0;
	sm->roger_ms = now_ms != 0 ? now_ms : 1;
	sm->roger_lead = true;
	// On the speaker too: the modem's sidetone plays what goes on air (the speaker copy of sig_local isn't played then)
	if (lead_side(sm)) {
		board.radio->tx_tone_side(true);
	}
}
#endif

#if CONFIG_P25
// --- P25 conventional: radio_p25.c runs the engine and the voice; the transmitter is the air modes' (below) ---

static uint32_t p25_own_id(const radio_sm_t *sm)
{
#if CONFIG_DMR
	return sm->own_id;
#else
	(void)sm;
	return codeplug_dmr_id();
#endif
}

#endif

#if CONFIG_AIR
// The stored channel an air mode runs on, 0 in the VFO: its tag gives the parameters (radio_p25_params, radio_nxdn.c, radio_ysf.c)
static uint16_t air_number(const radio_sm_t *sm)
{
	return sm->view.vfo ? 0u : sm->view.channel_number;
}
#endif

#if CONFIG_NXDN && CONFIG_APRS_AFSK
// --- W2WFP (docs/spec/w2wfp.md 14): NXDN 4800 through the FM path. The radio leaves its digital mode, keys FM on the
// channel's TX frequency and sends the call as shaped PCM (nxdn_fm.c) through the AFSK path's generator; PTT let go,
// the release frame goes out, then the channel is tuned again. Voice is silence for now: this checks the waveform ---
#include "nxdn/nxdn_fm.h"
#include "nxdn/nxdn_codeplug.h"
#define W2_FM_AMP_DEFAULT	200	// a first guess: the AFSK path gave about 7 Hz of deviation per count at 25 kHz (an HR_C7000 radio)

static nxdn_fm_t w2_fm;

static uint16_t w2_fm_gen(int16_t *out, uint16_t n, void *ctx)
{
	return nxdn_fm_samples((nxdn_fm_t *)ctx, out, n);
}

// PTT on an NXDN channel at 4800 with the FM path on: true when it took the press (keyed, or denied)
static bool w2_fm_ptt(radio_sm_t *sm, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	nxdn_conv_cfg_t cc;
	radio_nxdn_settings_t s;
	uint16_t number = sm->view.vfo ? 0u : sm->view.channel_number;

	if ((sm->w2_fm_mode & 1u) == 0 || sm->view.ch.mode != RADIO_MODE_NXDN || board.afsk == NULL ||
	    board.afsk->tx_gen_start == NULL || number == 0 || !nxdn_conv_load(number, &sm->view.ch, &cc) ||
	    cc.conv.rate9600 || !radio_nxdn_in_force(&s)) {
		return false;	// the 4FSK path, as upstream
	}
	nxdn_vcall_t v = {
		.msg = NXDN_MSG_VCALL, .cc_opt = 0, .call_type = s.unit_call ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP,
		.voice_opt = NXDN_VOICE_4800_EHR, .src = s.unit_id, .dst = s.tx_dst, .cipher = NXDN_CIPHER_NONE, .key_id = 0,
	};
	bool split = sm->view.ch.tx_hz != sm->view.ch.rx_hz;
	if (sm->board_mode == RADIO_MODE_DMR) {
		dmr_end(sm);		// the engine stops and the chip leaves DMR
	}
	if (sm->board_mode != RADIO_MODE_FM) {
		sm->board_mode = RADIO_MODE_FM;
		board.radio->set_mode(RADIO_MODE_FM);
	}
	sm->view.state = RS_TX;
	sm->view.tx_auto = false;
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_deny = TXDENY_NONE;
	sm->view.tx_elapsed_ms = 0;
	sm->tx_start_ms = now_ms;
	outputs(sm);
	if (!key_tx(sm, sm->view.ch.tx_hz, RADIO_BW_12K5, sm->view.power, &none)) {
		deny(sm, board_refusal());
		tune(sm, now_ms);
		return true;
	}
	nxdn_fm_begin(&w2_fm, &v, s.tx_ran, cc.conv.rtch ? NXDN_RF_RTCH : NXDN_RF_RDCH, split ? 2u : 0u, dmr_ambe_silence,
		      (int16_t)(sm->w2_fm_amp ? sm->w2_fm_amp : W2_FM_AMP_DEFAULT), (sm->w2_fm_mode & 2u) != 0);
	if (!board.afsk->tx_gen_start(w2_fm_gen, &w2_fm, (sm->w2_fm_mode & 4u) != 0)) {
		board.radio->tx_off();
		deny(sm, TXDENY_REFUSED);
		tune(sm, now_ms);
		return true;
	}
	sm->w2_fm_tx = true;
	sm->w2_fm_end = false;
	changed(sm);
	return true;
}

// PTT let go: the call ends (the release frame and the filter's tail still go out)
static bool w2_fm_release(radio_sm_t *sm)
{
	if (!sm->w2_fm_tx) {
		return false;
	}
	nxdn_fm_end(&w2_fm);
	sm->w2_fm_end = true;
	sm->ptt = false;
	return true;
}

// Every tick: the timer and the time-out; once the generator is done, unkey and tune the channel again
static void w2_fm_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->w2_fm_tx) {
		return;
	}
	tx_timer(sm, now_ms);
	if (!sm->w2_fm_end && sm->view.tot_s != 0 && sm->view.tx_elapsed_ms >= (uint32_t)sm->view.tot_s * 1000u) {
		nxdn_fm_end(&w2_fm);
		sm->w2_fm_end = true;
	}
	if (board.afsk->tx_busy()) {
		return;
	}
	board.afsk->tx_stop();
	board.radio->tx_off();
	sm->w2_fm_tx = sm->w2_fm_end = false;
	sm->tx_end_ms = now_ms;
	sm->view.state = RS_IDLE;
	tune(sm, now_ms);	// the channel again: its digital mode and the NXDN engine
	changed(sm);
}
#else
static inline bool w2_fm_ptt(radio_sm_t *sm, uint32_t now_ms) { (void)sm; (void)now_ms; return false; }
static inline bool w2_fm_release(radio_sm_t *sm) { (void)sm; return false; }
static inline void w2_fm_tick(radio_sm_t *sm, uint32_t now_ms) { (void)sm; (void)now_ms; }
#endif

#if CONFIG_AIR
// --- Air-framed modes (P25, NXDN, YSF): their modules (radio_p25.c, radio_nxdn.c, radio_ysf.c) run the engine and the
// voice; here, when it runs and the transmitter, the same for each (radio_air.h). One runs at a time ---

#if CONFIG_NXDN
// NXDN is the mode whose engine runs, or the channel's when none runs
static bool nxdn_now(const radio_sm_t *sm)
{
#if CONFIG_P25
	if (radio_p25_running()) {
		return false;
	}
#endif
	return radio_nxdn_running() || sm->view.ch.mode == RADIO_MODE_NXDN;
}
#endif

#if CONFIG_YSF
// YSF is the mode whose engine runs, or the channel's when none runs
static bool ysf_now(const radio_sm_t *sm)
{
#if CONFIG_P25
	if (radio_p25_running()) {
		return false;
	}
#endif
#if CONFIG_NXDN
	if (radio_nxdn_running()) {
		return false;
	}
#endif
	return radio_ysf_running() || sm->view.ch.mode == RADIO_MODE_YSF;
}
#endif

#if CONFIG_M17
// M17 is the mode whose engine runs, or the channel's when none runs. Asked first: true while its engine runs
static bool m17_now(const radio_sm_t *sm)
{
	if (radio_m17_running()) {
		return true;
	}
#if CONFIG_P25
	if (radio_p25_running()) {
		return false;
	}
#endif
#if CONFIG_NXDN
	if (radio_nxdn_running()) {
		return false;
	}
#endif
#if CONFIG_YSF
	if (radio_ysf_running()) {
		return false;
	}
#endif
	return sm->view.ch.mode == RADIO_MODE_M17;
}
#endif

#if CONFIG_DSTAR
static bool dstar_now(const radio_sm_t *sm)
{
	return radio_dstar_running() || sm->view.ch.mode == RADIO_MODE_DSTAR;
}
#endif

static const radio_air_ops_t *air_ops(const radio_sm_t *sm)
{
#if CONFIG_DSTAR
	if (dstar_now(sm))
		return &radio_dstar_air;
#endif
#if CONFIG_M17
	if (m17_now(sm)) {
		return &radio_m17_air;
	}
#endif
#if CONFIG_YSF
	if (ysf_now(sm)) {
		return &radio_ysf_air;
	}
#endif
#if CONFIG_NXDN && CONFIG_P25
	return nxdn_now(sm) ? &radio_nxdn_air : &radio_p25_air;
#elif CONFIG_NXDN
	(void)sm;
	return &radio_nxdn_air;
#elif CONFIG_P25
	(void)sm;
	return &radio_p25_air;
#else
	(void)sm;
	return &radio_ysf_air;
#endif
}

static bool air_running(void)
{
	bool on = false;
#if CONFIG_P25
	on = radio_p25_running();
#endif
#if CONFIG_NXDN
	on = on || radio_nxdn_running();
#endif
#if CONFIG_YSF
	on = on || radio_ysf_running();
#endif
#if CONFIG_M17
	on = on || radio_m17_running();
#endif
#if CONFIG_DSTAR
	on = on || radio_dstar_running();
#endif
	return on;
}

// The engine's view into the radio view. True when it changed
static bool air_poll(radio_sm_t *sm)
{
#if CONFIG_DSTAR
	if (dstar_now(sm))
		return radio_dstar_poll(&sm->view.dstar);
#endif
#if CONFIG_M17
	if (m17_now(sm)) {
		return radio_m17_poll(&sm->view.m17);
	}
#endif
#if CONFIG_YSF
	if (ysf_now(sm)) {
		return radio_ysf_poll(&sm->view.ysf);
	}
#endif
#if CONFIG_NXDN
	if (nxdn_now(sm)) {
		bool updated = radio_nxdn_poll(&sm->view.nxdn);
		if (updated)
			find_name(sm, sm->view.nxdn.src, false, sm->view.air_src_name);
		return updated;
	}
#endif
#if CONFIG_P25
	bool updated = radio_p25_poll(&sm->view.p25);
	if (updated)
		find_name(sm, sm->view.p25.src, false, sm->view.air_src_name);
	return updated;
#else
	return false;
#endif
}

// A call on the channel (our NAC, RAN or DG-ID): it shows as a reception, whether or not it plays
static bool air_rx(const radio_sm_t *sm)
{
#if CONFIG_DSTAR
	if (dstar_now(sm))
		return sm->view.dstar.rx || sm->view.dstar.played;
#endif
#if CONFIG_M17
	if (m17_now(sm)) {
		return (sm->view.m17.flags & RADIO_M17_RX) != 0;
	}
#endif
#if CONFIG_YSF
	if (ysf_now(sm)) {
		return (sm->view.ysf.flags & RADIO_YSF_RX) != 0;
	}
#endif
#if CONFIG_NXDN
	if (nxdn_now(sm)) {
		return (sm->view.nxdn.flags & RADIO_NXDN_RX) != 0;
	}
#endif
#if CONFIG_P25
	return (sm->view.p25.flags & RADIO_P25_RX) != 0;
#else
	return false;
#endif
}

#if CONFIG_SCAN
// What a scan stop hears of the engine's call (AIR_HEARD_*): a call of the channel's NAC, RAN or DG-ID is pending
// while its squelch waits for a field, a late entry's talk group (P25) or a call's VCALL (NXDN); played; or decided
// against
static uint8_t air_heard(const radio_sm_t *sm)
{
	bool rx = false, played = false, pending = false;
#if CONFIG_DSTAR
	if (dstar_now(sm)) {
		played = sm->view.dstar.played;
		rx = sm->view.dstar.rx || played;
		pending = !played;
	} else
#endif
#if CONFIG_M17
	if (m17_now(sm)) {
		const radio_m17_view_t *v = &sm->view.m17;
		rx = (v->flags & RADIO_M17_RX) != 0;
		played = (v->flags & RADIO_M17_PLAYED) != 0;
		pending = v->src[0] == '\0';	// no LSF yet (a late entry rebuilds it): nothing decided
	} else
#endif
#if CONFIG_YSF
	if (ysf_now(sm)) {
		const radio_ysf_view_t *v = &sm->view.ysf;
		rx = (v->flags & RADIO_YSF_RX) != 0;
		played = (v->flags & RADIO_YSF_PLAYED) != 0;
		pending = v->src[0] == '\0';	// no call sign yet: nothing decided
	} else
#endif
#if CONFIG_NXDN
	if (nxdn_now(sm)) {
		const radio_nxdn_view_t *v = &sm->view.nxdn;
		rx = (v->flags & RADIO_NXDN_RX) != 0;
		played = (v->flags & RADIO_NXDN_PLAYED) != 0;
		pending = (v->flags & RADIO_NXDN_ENC) == 0 && v->src == 0;	// no VCALL yet: nothing decided
	} else
#endif
	{
#if CONFIG_P25
		const radio_p25_view_t *v = &sm->view.p25;
		rx = (v->flags & RADIO_P25_RX) != 0;
		played = (v->flags & RADIO_P25_PLAYED) != 0;
		// Only a late entry waits (the header gives the talk group): its link control isn't in while src is 0
		pending = (v->flags & (RADIO_P25_ENC | RADIO_P25_LATE)) == RADIO_P25_LATE && v->src == 0;
#endif
	}
	return !rx ? AIR_HEARD_NONE : played ? AIR_HEARD_PLAYED : pending ? AIR_HEARD_PENDING : AIR_HEARD_OTHER;
}
#endif

// On an air mode's channel, the board in its digital mode and tuned: the engine starts (dmr_end stopped any before)
static void air_begin(radio_sm_t *sm)
{
	bool hear_all = hear_all_on(sm);
	sm->view.dmr.hear_all_latch = hear_all;
	sm->view.dmr.hear_all = hear_all;
#if CONFIG_DSTAR
	if (sm->view.ch.mode == RADIO_MODE_DSTAR) {
		radio_dstar_begin(&sm->view.ch, air_number(sm));
		radio_dstar_poll(&sm->view.dstar);
		return;
	}
#endif
#if CONFIG_M17
	radio_m17_monitor(hear_all);
	if (sm->view.ch.mode == RADIO_MODE_M17) {
		radio_m17_begin(&sm->view.ch, air_number(sm));
		radio_m17_poll(&sm->view.m17);
		return;
	}
#endif
#if CONFIG_YSF
	radio_ysf_monitor(hear_all);
	if (sm->view.ch.mode == RADIO_MODE_YSF) {
		radio_ysf_begin(&sm->view.ch, air_number(sm));
		radio_ysf_poll(&sm->view.ysf);
		return;
	}
#endif
#if CONFIG_NXDN
	radio_nxdn_monitor(hear_all);
	if (sm->view.ch.mode == RADIO_MODE_NXDN) {
		radio_nxdn_begin(&sm->view.ch, air_number(sm));
		radio_nxdn_poll(&sm->view.nxdn);
		return;
	}
#endif
#if CONFIG_P25
	radio_p25_monitor(hear_all);
	radio_p25_begin(&sm->view.ch, air_number(sm), p25_own_id(sm));
	radio_p25_poll(&sm->view.p25);
#endif
}

// The air modes stop (leaving them, or something else takes the modem): the engine closes, which cuts a
// transmission, and the transmitter goes off. Called from dmr_end, so every path that takes the modem stops them too
static void air_stop(radio_sm_t *sm)
{
	sm->air_permit_ms = 0;
#if CONFIG_P25
	radio_p25_end();
#endif
#if CONFIG_NXDN
	radio_nxdn_end();
#endif
#if CONFIG_YSF
	radio_ysf_end();
#endif
#if CONFIG_M17
	radio_m17_end();
#endif
#if CONFIG_DSTAR
	radio_dstar_end();
	memset(&sm->view.dstar, 0, sizeof(sm->view.dstar));
#endif
	if (sm->air_keyed) {
		sm->air_keyed = false;
		board.radio->tx_off();
	}
	sm->air_tx = false;
#if AIR_TRUNK
	sm->p25_req = sm->p25_talk = false;
#endif
#if CONFIG_P25
	sm->view.p25.flags = 0;
	sm->view.p25.tx = AIR_TX_IDLE;
	sm->view.p25.trunk = RADIO_P25_TRUNK_OFF;
#if CONFIG_P25_PHASE2
	sm->view.p25.phase2 = false;
#endif
#endif
#if CONFIG_NXDN
	sm->view.nxdn.flags &= (uint8_t)~(RADIO_NXDN_ON | RADIO_NXDN_RX | RADIO_NXDN_PLAYED);
	sm->view.nxdn.tx = AIR_TX_IDLE;
#endif
#if CONFIG_YSF
	sm->view.ysf.flags &= (uint8_t)~(RADIO_YSF_ON | RADIO_YSF_RX | RADIO_YSF_PLAYED);
	sm->view.ysf.tx = AIR_TX_IDLE;
	sm->view.ysf.wx_state = RADIO_WX_IDLE;
#endif
#if CONFIG_M17
	sm->view.m17.flags &= (uint8_t)~(RADIO_M17_ON | RADIO_M17_RX | RADIO_M17_PLAYED);
	sm->view.m17.tx = AIR_TX_IDLE;
#endif
}

// The talk permit before keying a P25, NXDN or YSF channel (BEEP_TX_PERMIT_DV, Motorola ASTRO 25 style): it plays while the
// channel still receives, then the engine keys. Not on trunked channels (there the permit is the system's grant). The
// hold also waits for the beep's own stream to stop: transmitting starts the microphone's, which beep_service would
// stop under it
static void air_key(radio_sm_t *sm, uint32_t now_ms, uint32_t hz);

// (no engine, or one that only receives: air_key refuses at once, no permit first)
static bool permit_on_air_mode(const radio_sm_t *sm)
{
	const radio_air_ops_t *o = air_ops(sm);

	return CONFIG_BEEP && permit_local(sm) && !sm->view.ch.no_beep && o->running() && (o->no_tx == NULL || !o->no_tx());
}

// Every tick: key once the talk permit is over (PTT let go during it: ptt_release dropped it)
static void air_permit_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->air_permit_ms == 0 || now_ms - sm->air_permit_ms < PERMIT_HOLD_MIN_MS) {
		return;
	}
#if CONFIG_BEEP
	if ((permit_busy() || beep_streaming()) && now_ms - sm->air_permit_ms < permit_hold_max(sm)) {
		return;
	}
#endif
	sm->air_permit_ms = 0;
	if (sm->ptt && !sm->air_tx) {
		air_key(sm, now_ms, sm->view.ch.tx_hz);
	}
}

// PTT on an air mode's channel, tx_check passed: the header queued, the transmitter keyed at the channel's power, the
// provider started (hal_air.h: it keys only inside that). A refusal after the engine began ends at its AIR_TX_DONE
// in air_tick, which switches off
static void air_key(radio_sm_t *sm, uint32_t now_ms, uint32_t hz)
{
	static const subtone_t none = { TONE_NONE, 0 };
	const radio_air_ops_t *o = air_ops(sm);

	if (!o->running()) {
		deny(sm, TXDENY_REFUSED);	// no engine on this board (no provider, no fit, no memory)
		return;
	}
	if (o->no_tx != NULL && o->no_tx()) {
		deny(sm, TXDENY_AIR_NO_TX);	// the provider receives this profile only
		return;
	}
	uint8_t fault = o->tx_fault != NULL ? o->tx_fault() : (uint8_t)TXDENY_NONE;
	if (fault != TXDENY_NONE) {
		deny(sm, fault);		// the mode knows it can't (M17: its codec is too slow for this core)
		return;
	}
	bool primed = o->tx_prepare();
	sm->air_tx = o->tx_state() != AIR_TX_IDLE;
	if (!primed) {
		o->tx_abort();
		deny(sm, TXDENY_REFUSED);
		return;
	}
	sm->view.state = RS_TX;		// speaker off, red LED on, before keying
	sm->view.tx_auto = false;
#if CONFIG_YSF
	if (o == &radio_ysf_air)
		sm->view.tx_auto = radio_ysf_wx_transmitting();	// a WIRES-X request is the radio's own transmission
#endif
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_deny = TXDENY_NONE;
	sm->view.tx_elapsed_ms = 0;
	sm->tx_start_ms = now_ms;
	outputs(sm);
	if (!key_tx(sm, hz, RADIO_BW_12K5, sm->view.power, &none)) {
		o->tx_abort();
		deny(sm, board_refusal());
		return;
	}
	sm->air_keyed = true;
	if (!o->tx_go()) {
		deny(sm, TXDENY_REFUSED);	// AIR_TX_DONE already: the tick switches off
		return;
	}
	air_poll(sm);			// the engine's transmit state in the view now, not at the next tick
	changed(sm);
}

// The settings sent while it transmitted (RREQ_P25_SET, RREQ_NXDN_SET, RREQ_YSF_SET): the engine takes them now
static void air_apply(radio_sm_t *sm)
{
#if CONFIG_DSTAR
	if (dstar_now(sm))
		return;
#endif
#if CONFIG_M17
	radio_m17_monitor(hear_all_on(sm));
	if (m17_now(sm)) {
		radio_m17_apply(&sm->view.ch, air_number(sm));
		return;
	}
#endif
#if CONFIG_YSF
	radio_ysf_monitor(hear_all_on(sm));
	if (ysf_now(sm)) {
		radio_ysf_apply(&sm->view.ch, air_number(sm));
		return;
	}
#endif
#if CONFIG_NXDN
	radio_nxdn_monitor(hear_all_on(sm));
	if (nxdn_now(sm)) {
		radio_nxdn_apply(&sm->view.ch, air_number(sm));
		return;
	}
#endif
#if CONFIG_P25
	radio_p25_monitor(hear_all_on(sm));
	radio_p25_apply(&sm->view.ch, air_number(sm), p25_own_id(sm));
#endif
}
#endif

#if AIR_TRUNK
// --- P25 and NXDN trunked (docs/spec/p25-trunking.md 7, nxdn-trunking.md 4): PTT asks the follower for a voice channel; it keys there on the grant.
// Between calls the follower's inbound bursts (registration, affiliation, requests) go out on the control channel's
// inbound frequency through the same engine and checks ---

// PTT on a trunked channel, tx_check passed
static void p25t_ptt(radio_sm_t *sm)
{
	const trunk_ops_t *tk = trunk_ops();
	uint8_t why = tk != NULL ? tk->ptt(true) : 1;
	if (why != 0) {
#if CONFIG_P25_TRUNK
		if (tk == &p25_trunk_ops) {
			sm->view.p25.twhy = why;	// (the next poll keeps it)
		}
#endif
		deny(sm, TXDENY_TRUNK);
		return;
	}
	sm->p25_req = true;
	changed(sm);
}

// A frequency the follower gives us to transmit on: the board's transmit bands, and no listen-only band
static bool p25t_tx_ok(uint32_t hz)
{
	return hz != 0 && board_in_band(hz, true) && !radio_listen_band(hz);
}

// One inbound block: the transmit checks a channel's PTT has (the inhibit, the battery, a hardware option, the band),
// then keyed for the burst alone. The view stays idle (no red LED, no TX timer); air_tick switches off at its end
static void p25t_burst(radio_sm_t *sm, const trunk_ops_t *tk, uint32_t hz)
{
	static const subtone_t none = { TONE_NONE, 0 };
	const radio_air_ops_t *o = air_ops(sm);

	if (sm->set.tx_inhibit || !p25t_tx_ok(hz) || board_hwopt_pending() != NULL || sm->batt.level == BATT_CRITICAL ||
	    sm->view.ch.rx_only) {
		tk->burst_drop();
		return;
	}
	if (!tk->burst_start()) {
		o->tx_abort();
		sm->air_tx = o->tx_state() != AIR_TX_IDLE;
		return;
	}
	sm->air_tx = true;
	if (!key_tx(sm, hz, RADIO_BW_12K5, sm->view.power, &none)) {
		o->tx_abort();			// AIR_TX_DONE follows: air_tick clears it
		return;
	}
	sm->air_keyed = true;
	o->tx_go();				// (false: AIR_TX_DONE already)
}

// Every tick on a trunked channel: a request's grant keys the transmitter, its failure denies; bursts between calls.
// noinline: inlined, its locals (the keying's) land in the tick's frame and, with link time optimization, in the radio
// task's own, which is under the task's deepest path
static void __attribute__((noinline)) p25t_tick(radio_sm_t *sm, const trunk_ops_t *tk, uint32_t now_ms)
{
	if (sm->p25_req && !sm->air_tx) {
		uint32_t hz = 0;
		uint8_t r = tk->talk(&hz);
		if (r == (uint8_t)TRUNK_GO) {
			sm->p25_req = false;
			if (!sm->ptt) {
				tk->talk_end();	// released meanwhile
			} else if (!p25t_tx_ok(hz)) {
				tk->talk_end();
				deny(sm, TXDENY_BAND);
			} else {
				sm->p25_talk = true;
				air_key(sm, now_ms, hz);
				if (!sm->air_tx) {
					sm->p25_talk = false;	// refused before the engine began: no AIR_TX_DONE to end it
					tk->talk_end();
				}
			}
			changed(sm);
		} else if (r == (uint8_t)TRUNK_FAIL) {
			sm->p25_req = false;
			tk->ptt(false);
#if CONFIG_P25_TRUNK
			if (tk == &p25_trunk_ops) {
				radio_p25_poll(&sm->view.p25);	// its twhy now
			}
#endif
			if (sm->ptt) {
				deny(sm, TXDENY_TRUNK);
			}
			changed(sm);
		}
	}
	if (!sm->air_tx && sm->view.state != RS_TX) {
		uint32_t hz = tk->burst_hz();
		if (hz != 0) {
			p25t_burst(sm, tk, hz);
		}
	}
}
#endif

#if CONFIG_AIR
// Every tick while an air mode's engine runs: its view, the end of a transmission, the receive state
// W2WFP (docs/spec/w2wfp.md 4): the P25 or NXDN caller's name, looked up once per new caller ID: a private contact with
// the unit's ID, as a Kenwood shows a unit from its ID list. Not the DMR ID database: its IDs aren't these
// One lookup per new ID: the contact's name (group or private) into name, "" if none. True if the ID changed
static bool w2_lookup(uint32_t id, bool group, uint8_t mode, uint32_t *have, char *name)
{
	if (id == *have) {
		return false;
	}
	*have = id;
	name[0] = '\0';
	contact_t c;
	if (id != 0 && w2_contact_find(id, group, mode, &c)) {
		memcpy(name, c.name, CODEPLUG_NAME_LEN);
		name[CODEPLUG_NAME_LEN] = '\0';
	} else if (id != 0 && !group) {
		(void)id_range_name(id, name);	// N2UGS: a unit no contact names: its ID range's name
	}
	return true;
}

// W2WFP (w2wfp.md 32): a group call's names from the channels, before the contacts. Its group is the channel's own
// talk group: that contact's name (contacts with the same ID name it otherwise by their order). In a trunked talk group
// scan, the scan's channel on that group: its name (air_dst_chan, the screen's title while it is heard) and its contact's
static void w2_dst_names(radio_sm_t *sm, uint32_t dst, bool group)
{
	sm->view.air_dst_chan[0] = '\0';
	if (!group || dst == 0 || sm->view.vfo) {
		return;
	}
#if CONFIG_P25_TRUNK && CONFIG_SCAN
	if (sm->tscan && sm->view.ch.kind == CODEPLUG_KIND_P25_TRUNK) {
		char name[CODEPLUG_NAME_LEN + 1];
		if (tscan_name(sm, dst, sm->view.air_dst_chan, name)) {
			if (strcmp(sm->view.air_dst_chan, sm->view.ch.name) == 0) {
				sm->view.air_dst_chan[0] = '\0';	// the channel the scan runs on: its title already
			}
			memcpy(sm->view.air_dst_name, name, sizeof name);
			return;
		}
	}
#endif
	contact_t c;
	uint16_t talk = codeplug_channel_talk_contact(&sm->view.ch);
	if (talk != 0 && codeplug_contact(talk, &c) && c.type != CONTACT_PRIVATE && c.id == dst) {
		memcpy(sm->view.air_dst_name, c.name, CODEPLUG_NAME_LEN);
		sm->view.air_dst_name[CODEPLUG_NAME_LEN] = '\0';
	}
}

static void w2_air_name(radio_sm_t *sm)
{
	uint32_t src = 0, dst = 0, talk = 0;
	bool dst_group = true, talk_group = true;
#if CONFIG_P25
	if (sm->view.ch.mode == RADIO_MODE_P25) {
		src = sm->view.p25.src;
		dst = sm->view.p25.dst;
		dst_group = (sm->view.p25.flags & RADIO_P25_UNIT) == 0;
		talk = sm->view.p25.talk;
		talk_group = (sm->view.p25.flags & RADIO_P25_TALK_UNIT) == 0;
	}
#endif
#if CONFIG_NXDN
	if (sm->view.ch.mode == RADIO_MODE_NXDN) {
		src = sm->view.nxdn.src;
		dst = sm->view.nxdn.dst;
		dst_group = (sm->view.nxdn.flags & RADIO_NXDN_UNIT) == 0;
		talk = sm->view.nxdn.talk;
		talk_group = (sm->view.nxdn.flags & RADIO_NXDN_TALK_UNIT) == 0;
	}
#endif
	uint8_t mode = sm->view.ch.mode == RADIO_MODE_NXDN ? W2_CONTACT_NXDN : W2_CONTACT_P25;
	// W2WFP (w2wfp.md 28): another system (or none) names the same IDs differently: look them up again
	uint8_t sys = w2_sys_of(&sm->view.ch);
	if (sys != w2_call_sys) {
		w2_call_sys = sys;
		sm->view.air_src_id = sm->view.air_dst_id = sm->view.air_talk_id = 0xFFFFFFFFu;
	}
	// The caller's name is find_name's (air_poll: the fork's cache, the Connect Plus rule, the ID database); W2WFP's
	// screens only need to know which ID it is for
	bool c = false;
	if (sm->view.air_src_id != src) {
		sm->view.air_src_id = src;
		c = true;
	}
	if (w2_lookup(dst, dst_group, mode, &sm->view.air_dst_id, sm->view.air_dst_name)) {
		c = true;
		w2_dst_names(sm, dst, dst_group);
	}
	c |= w2_lookup(talk, talk_group, mode, &sm->view.air_talk_id, sm->view.air_talk_name);
	if (c) {
		changed(sm);
	}
}

// W2WFP (w2wfp.md 24): the talk confirmation. After our NXDN call the repeater sends TX_REL frames with the talker's
// unit ID; ours, heard within W2_CONF_WAIT_MS of letting go, confirms the repeater took the call (as a Kenwood shows)
#define W2_CONF_WAIT_MS	3000u
static void w2_talk_confirm(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_NXDN
	if (!sm->w2_conf_wait)
		return;
	if (!nxdn_now(sm) || (int32_t)(now_ms - sm->w2_conf_until) >= 0) {
		sm->w2_conf_wait = false;
		return;
	}
	const radio_nxdn_view_t *n = &sm->view.nxdn;
	if (n->rel_seq == sm->w2_conf_seq)
		return;
	sm->w2_conf_seq = n->rel_seq;
	if (n->rel_src == 0 || n->rel_src != n->unit_id)
		return;		// another talker's release: keep waiting for ours
	sm->w2_conf_wait = false;
	// W2WFP (w2wfp.md 31): the green LED flashes, as a Kenwood's confirmation light; outside simple mode the screen
	// also says so, with the RANs. No tone
	sm->w2_conf_led = true;
	sm->w2_conf_led_ms = now_ms;
	if (!sm->w2_conf_led_only)
		sm->view.talk_confirm++;
	changed(sm);
#else
	(void)sm;
	(void)now_ms;
#endif
}

static void air_tick(radio_sm_t *sm, uint32_t now_ms)
{
	const radio_air_ops_t *o = air_ops(sm);

#if CONFIG_YSF
	if (o == &radio_ysf_air)
		radio_ysf_wx_tick(now_ms);
#endif

	if (air_poll(sm)) {
		changed(sm);
	}
	w2_air_name(sm);
	w2_talk_confirm(sm, now_ms);
	if (sm->air_tx && o->tx_state() == AIR_TX_DONE) {
		if (sm->air_keyed) {
			sm->air_keyed = false;
			board.radio->tx_off();
		}
		if (sm->air_end_tone) {
			sm->air_end_tone = false;
			sig_local(sm, SIG_EV_END);	// W2WFP: the release tone
		}
		o->tx_clear();
		sm->air_tx = false;
#if CONFIG_NXDN
		// W2WFP (w2wfp.md 24): a repeater that took our call releases it with our unit ID: wait for it a while
		if (nxdn_now(sm) && sm->w2_conf_mode != 0) {
			sm->w2_conf_wait = true;
			sm->w2_conf_until = now_ms + W2_CONF_WAIT_MS;
			sm->w2_conf_seq = sm->view.nxdn.rel_seq;
		}
#endif
#if AIR_TRUNK
		if (sm->p25_talk) {
			sm->p25_talk = false;
			if (trunk_ops() != NULL) {
				trunk_ops()->talk_end();	// back to the control channel
			}
		}
#endif
		air_apply(sm);
		if (sm->view.state == RS_TX) {
			fm_tx_end(sm, true, now_ms);	// (the transmitter is off already)
			if (sm->ptt) {
				sm->ptt = false;	// pressed again while the last one ended: a new transmission
				ptt_down(sm, now_ms);
			}
		}
		changed(sm);
	}
#if AIR_TRUNK
	if (trunk_ops() != NULL) {
		p25t_tick(sm, trunk_ops(), now_ms);
	}
#endif
	if (sm->air_tx || sm->view.state == RS_TX || sm->view.state == RS_TX_DENIED) {
		return;
	}
	// A call on our NAC or RAN shows as a reception; its voice plays only if it passes the squelch (PLAYED)
	bool rx = air_rx(sm);
	if (rx && sm->view.state == RS_IDLE) {
		sm->view.state = RS_RX;
		activity(sm, now_ms);
		changed(sm);
	} else if (!rx && sm->view.state == RS_RX) {
		end_reception(sm, now_ms);
		changed(sm);
	}
	outputs(sm);
}

// The TX timer and the time-out while an air mode's transmission runs (radio_sm_poll)
static void air_poll_tx(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->view.state != RS_TX || !sm->air_tx) {
		return;
	}
	tx_timer(sm, now_ms);
	const radio_air_ops_t *fo = air_ops(sm);
	uint8_t fault = fo->tx_fault != NULL ? fo->tx_fault() : (uint8_t)TXDENY_NONE;
	if (fault != TXDENY_NONE) {
		fo->tx_abort();	// cut at once, as the time-out: AIR_TX_DONE follows and air_tick switches off
		if (sm->ptt) {
			deny(sm, fault);	// until PTT is released
		}
		return;
	}
	if (sm->view.tot_s != 0 && sm->view.tx_elapsed_ms >= (uint32_t)sm->view.tot_s * 1000) {
		const radio_air_ops_t *o = air_ops(sm);	// a typed pointer: the stack check follows its calls
		o->tx_abort();	// cut at once; AIR_TX_DONE follows and air_tick switches off
		if (sm->ptt) {
			deny(sm, TXDENY_TIMEOUT);	// until PTT is released
		}
	}
}
#endif

static void fm_key(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_NET_USRP
	// The host's audio replaces the microphone: never key without a way to send it
	const hal_audio_tap_t *tap = board.audio_tap;
	if (sm->host_audio && (tap == NULL || tap->fm_tx_inject == NULL)) {
		deny(sm, TXDENY_MODE);
		return;
	}
#endif
#if RADIO_MDC_RX
	mdc_rx_stop(sm);		// the receive audio path goes back before the transmitter takes the modem
#endif
	sm->view.state = RS_TX;		// speaker off, red LED on, before keying
	sm->view.tx_auto = false;
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_deny = TXDENY_NONE;
	sm->view.tx_elapsed_ms = 0;
	sm->tx_start_ms = now_ms;
	outputs(sm);
	const channel_t *ch = &sm->view.ch;
#if CONFIG_APRS_RX
	aprs_rx_stop();
#endif
	if (!key_rf(sm, ch->tx_hz, (radio_bw_t)ch->bw, sm->view.power, &ch->tx_tone)) {
		deny(sm, board_refusal());
		return;
	}
#if CONFIG_NET_USRP
	// The board ends the injection itself at tx_off() / rx()
	if (sm->host_audio && !tap->fm_tx_inject(audio_mux_fm_pull, AUDIO_TAP_VOICE)) {
		board.radio->tx_off();
		deny(sm, TXDENY_MODE);
		return;
	}
#endif
#if CONFIG_MDC1200
	sm->mdc_phase = mdc_tx_id(sm, CODEPLUG_ANI_PRE) != 0 ? MDC_PRE_WAIT : MDC_OFF;	// mdc_poll sends it
#endif
#if CONFIG_DTMF_PTTID
	dtmf_seq_stop(&sm->pid);
	sm->pid_release = false;
	sm->pid_phase = pid_wants(sm, 1u) ? PID_PRE_WAIT : PID_OFF;	// pid_poll sends it
#endif
	bool side = false;
#if CONFIG_FM_TX_TONES && CONFIG_SIG_TONES
	fm_lead_start(sm, now_ms);
	side = sm->roger_lead && lead_side(sm);
#endif
	if (!sm->host_audio && !side && sig_local_on(sm, SIG_EV_BEGIN) && !fm_begin_early(sm)) {
		sig_local(sm, SIG_EV_BEGIN);
	}
	changed(sm);
}

#if CONFIG_FM && CONFIG_BEEP
static void fm_permit_poll(radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t elapsed = now_ms - sm->fm_permit_ms;
	if (sm->fm_permit_ms == 0 || elapsed < PERMIT_HOLD_MIN_MS ||
	    (elapsed < permit_hold_max(sm) && (permit_busy() || beep_streaming())))
		return;
	sm->fm_permit_ms = 0;
	if (!sm->ptt || sm->hotspot || sm->power_off_req || sm->view.ch.mode != RADIO_MODE_FM)
		return;
	uint8_t reason = tx_check(sm);
	if (reason == TXDENY_NONE)
		fm_key(sm, now_ms);
	else
		deny(sm, reason);
}
#endif

#if CONFIG_SCAN && CONFIG_DUAL_WATCH && (CONFIG_P25 || CONFIG_YSF)
// On same-frequency P25/FM or YSF/FM memory pairs, do not key the selected
// digital pane over an analog call the single receiver has already observed.
static bool mixed_dual_busy(const radio_sm_t *sm)
{
	if (!dual_running(sm) || sm->dual[sm->dual_sel].vfo || sm->dual[!sm->dual_sel].vfo)
		return false;
	static zone_t z;
	channel_t a, b;
	if (!dual_read(sm, &sm->dual[sm->dual_sel], &z, &a) ||
	    !dual_read(sm, &sm->dual[!sm->dual_sel], &z, &b) ||
	    (a.mode != RADIO_MODE_P25 && a.mode != RADIO_MODE_YSF) ||
	    b.mode != RADIO_MODE_FM || a.rx_hz != b.rx_hz)
		return false;
	if (sm->view.dual_busy & (1u << !sm->dual_sel))
		return true;
	if (dual_here(sm, !sm->dual_sel) && sm->view.ch.mode == RADIO_MODE_FM) {
		radio_status_t st;
		board.radio->status(&st);
		return st.carrier || (st.rssi_dbm < 0 && st.rssi_dbm >= -105 &&
				      st.noise < RADIO_SQL_OPEN_L1 - 12);
	}
	return false;
}
#endif

static void ptt_down(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->ptt) {
		return;
	}
#if CONFIG_SCAN && CONFIG_DUAL_WATCH && (CONFIG_P25 || CONFIG_YSF)
	if (mixed_dual_busy(sm)) {
		beep(sm, BEEP_TX_DENY);
		return;
	}
#endif
#if CONFIG_DMR_TRUNK
	if (sm->t3_fb == 2) {
		t3_to_fallback(sm, now_ms);	// looking for the TSCC from the fallback channel: PTT talks on the fallback
	}
#endif
	aprs_rf_abort(sm, now_ms);	// back on the channel first: PTT talks there
	activity(sm, now_ms);
	roam_cancel(sm, now_ms);	// PTT transmits on the site the user saw before a roaming search
#if CONFIG_FM_TX_TONES
	if (sm->roger_ms != 0 && sm->view.state == RS_TX) {
		sm->fm_end_tone_pending = false;
		roger_cancel(sm);	// pressed again during the roger beep: the transmission goes on
		sm->ptt = true;
		return;
	}
#endif
#if CONFIG_MDC1200
	if (sm->mdc_release && sm->view.state == RS_TX) {
		sm->mdc_release = false;	// N2UGS: pressed again before the start ID finished: nothing was let go
		sm->ptt = true;
		return;
	}
	if (sm->mdc_phase == MDC_POST && sm->view.state == RS_TX) {
		mdc_cancel(sm);		// pressed again during the ID at the end: the transmission goes on
		sm->ptt = true;
		return;
	}
#endif
#if CONFIG_DTMF_PTTID
	if (sm->pid_release && sm->view.state == RS_TX) {
		sm->pid_release = false;	// pressed again before the start ID finished: nothing was let go
		sm->ptt = true;
		return;
	}
	if (sm->pid_phase == PID_POST && sm->view.state == RS_TX) {
		pid_cancel(sm);		// pressed again during the ID at the end: the transmission goes on
		sm->ptt = true;
		return;
	}
#endif
#if CONFIG_SUBTONE
	if (sm->tail_ms != 0 && sm->view.state == RS_TX) {
		tail_cancel(sm);	// pressed again during the tail: the transmission goes on
		sm->ptt = true;
		return;
	}
	sm->tail_ms = 0;	// a transmission that ended some other way (tx_off() ended its tail)
#endif
#if CONFIG_SCAN
#if CONFIG_DUAL_WATCH
	if (dual_running(sm)) {
		dual_talk(sm, now_ms);
	} else
#endif
	if (scan_on(&sm->scan)) {
		// On a signal: talk back on it. Still searching: back to the start channel. W2WFP: a scan list's revert channel
		// decides instead, and the receiver goes there first (w2wfp.md 18.5)
		bool on_signal = sm->scan.phase == SCAN_PH_HOLD || sm->scan.phase == SCAN_PH_RESUME;
		uint16_t rev = scan_revert_channel(&sm->scan, sm->view.channel_number, on_signal);
		// W2WFP: a zone scan pauses for the conversation and resumes after it (w2wfp.md 19)
		if (sm->scan.kind == SCAN_ZONE && sm->w2_resume_ms != 0) {
			sm->w2_resume = 1;
			sm->view.scan_resume = 1;
		}
		scan_stop(sm, rev == 0 && !on_signal, now_ms);
		if (rev != 0 && rev != sm->view.channel_number) {
			scan_tune_number(sm, rev, now_ms);
		}
	}
#endif
	sm->ptt = true;
	sm->tot_warned = false;
	sm->view.tot_warning = false;
	if (sm->hotspot) {
		deny(sm, TXDENY_HOTSPOT);	// the host link transmits for the hotspot; PTT does nothing until it ends
		return;
	}
#if CONFIG_AIR_RAW || CONFIG_TETRA
	if (sm->air_bench) {
		deny(sm, TXDENY_BENCH);	// the air interface bench transmits; PTT does nothing until it ends
		return;
	}
#endif
#if CONFIG_DMR && CONFIG_SFR
	if (sm->sfr_rpt) {
		deny(sm, TXDENY_SFR_RPT);	// the repeater keys for the calls it repeats
		return;
	}
#endif
	bool was_rx = sm->view.state == RS_RX;
	end_reception(sm, now_ms);

	uint8_t reason = tx_check(sm);
	if (reason != TXDENY_NONE) {
		if (reason == TXDENY_INHIBIT && !sm->set.tx_inhibit
#if CONFIG_DTMF_PTTID
		    && dtmf_cfg()->inhibit == 0
#endif
		   ) {
			tx_limit_refused(sm->view.ch.tx_hz);	// counted here: tx_check is also a plain test elsewhere
		}
		sm->deny_rx = reason == TXDENY_BUSY && was_rx && sm->view.ch.mode == RADIO_MODE_FM;
		deny(sm, reason);
		return;
	}
#if CONFIG_DMR
#if CONFIG_DMR_TRUNK
	if (t3_ptt_down(sm, now_ms)) {
		return;
	}
#endif
	if (sm->view.ch.mode == RADIO_MODE_DMR) {
		dmr_ptt_down(sm, now_ms);
		return;
	}
#endif
#if CONFIG_NXDN
	if (w2_fm_ptt(sm, now_ms)) {
		return;		// W2WFP: NXDN 4800 through the FM path (w2wfp.md 14)
	}
	if (sm->view.ch.mode == RADIO_MODE_NXDN && !sm->codec) {
		deny(sm, TXDENY_NO_CODEC);	// its voice is the DMR vocoder's
		return;
	}
#endif
#if CONFIG_YSF
	if (sm->view.ch.mode == RADIO_MODE_YSF && !sm->codec) {
		deny(sm, TXDENY_NO_CODEC);	// its voice is the DMR vocoder's
		return;
	}
#endif
#if CONFIG_AIR
	if (air_mode(sm->view.ch.mode)) {
#if AIR_TRUNK
		if (trunk_ops() != NULL) {
			p25t_ptt(sm);		// the grant keys it (p25t_tick)
			return;
		}
#endif
		if (sm->air_tx) {
			return;		// the last transmission is still ending: air_tick keys again once it is done
		}
		if (permit_on_air_mode(sm)) {
			permit_play(sm, permit_sound(sm, BEEP_TX_PERMIT_DV));	// air_permit_poll keys once it has played
			sm->air_permit_ms = now_ms != 0 ? now_ms : 1;
			return;
		}
		air_key(sm, now_ms, sm->view.ch.tx_hz);
		return;
	}
#endif
#if CONFIG_FM && CONFIG_BEEP
	if (!sm->host_audio && sm->set.talk_permit && !sm->view.ch.no_beep &&
	    sig_out(sm, SIG_EV_BEGIN) == SIG_OUT_DEFAULT && sm->set.permit_style != RADIO_PERMIT_DEFAULT) {
		beep(sm, permit_sound(sm, BEEP_TX_PERMIT));
		sm->fm_permit_ms = now_ms != 0 ? now_ms : 1;
		return;
	}
	if (!sm->view.ch.no_beep && fm_begin_early(sm)) {
		sig_local(sm, SIG_EV_BEGIN);	// fm_permit_poll keys once it has played; fm_key doesn't play it again
		sm->fm_permit_ms = now_ms != 0 ? now_ms : 1;
		return;
	}
#endif
	fm_key(sm, now_ms);
}

// PTT is up and nothing else is on the air: the roger beep (roger, and the setting), then the tail and the carrier
// off
static void fm_released(radio_sm_t *sm, bool roger, bool keyed, uint32_t now_ms)
{
#if CONFIG_FM_TX_TONES
	if (roger && !keyed && sm->view.state == RS_TX && sm->view.ch.mode == RADIO_MODE_FM &&
	    (sig_out(sm, SIG_EV_END) == SIG_OUT_DEFAULT || !sm->view.ch.no_beep) && roger_start(sm, now_ms)) {
		sm->view.roger = true;
		changed(sm);
		return;		// roger_poll unkeys
	}
#else
	(void)roger;
#endif
	fm_unkey(sm, keyed, now_ms);
}

// roger: send the roger beep (if set) before unkeying
static void ptt_release(radio_sm_t *sm, bool roger, uint32_t now_ms)
{
	if (!sm->ptt) {
		return;
	}
	sm->ptt = false;
	activity(sm, now_ms);
#if CONFIG_FM && CONFIG_BEEP
	if (sm->fm_permit_ms != 0) {
		sm->fm_permit_ms = 0;
		return;
	}
#endif
	if (sm->host_audio) {
		roger = false;		// the host sends its own audio, tones included
	}
#if AIR_TRUNK
	if (trunk_ops() != NULL) {
		trunk_ops()->ptt(false);	// a request not granted yet is dropped
		sm->p25_req = false;
	}
#endif
#if CONFIG_AIR
	if (sm->air_permit_ms != 0) {
		sm->air_permit_ms = 0;	// let go during the talk permit: never keyed
		return;
	}
	if (sm->air_tx && sm->view.state == RS_TX) {
		const radio_air_ops_t *o = air_ops(sm);
		// W2WFP: the release tone once the transmission is off the air (air_tick), so the switch back doesn't cut it
		sm->air_end_tone = roger && sig_out(sm, SIG_EV_END) != SIG_OUT_DEFAULT && sig_local_on(sm, SIG_EV_END);
		o->tx_stop();	// the frame on air is finished and the end sent; air_tick ends it at done
		return;
	}
#endif
#if CONFIG_DMR
	if (sm->dmr_running) {

		bool voice = roger && !sm->view.tx_auto && dmr_call_view()->phase == DMR_CALL_PHASE_TX_VOICE;
#if CONFIG_BEEP
		sm->dmr_roger_pending = voice && !sm->view.ch.no_beep;
#endif
		if (voice) {
			sig_air_dmr(sm, SIG_EV_END);
#if CONFIG_SIG_TONES
		} else {
			ambeVoiceTxToneCancel();
#endif
		}
		dmr_call_ptt(false);
		dmr_call_poll(now_ms);
		if (sm->view.state == RS_TX) {
			dmr_follow(sm, now_ms);	// on air until the superframe ends and the modem reports TX done
			return;
		}
	}
	bool keyed = sm->dmr_keyed;	// the DMR keying stays armed until the stack lets go (dmr_follow)
#else
	bool keyed = false;
#endif
#if CONFIG_MDC1200
	// N2UGS: let go while the start ID is on the air: it finishes first (mdc_poll), so a blip on the PTT line or a
	// bounce doesn't cut it to a chirp. PTT down again meanwhile and the transmission just goes on (ptt_down)
	if (sm->mdc_phase == MDC_PRE && !keyed && sm->view.state == RS_TX) {
		sm->mdc_release = true;
		sm->mdc_release_roger = roger;
		return;
	}
#endif
#if CONFIG_DTMF_PTTID
	// Let go while the start ID is on the air: it finishes first (pid_poll)
	if (sm->pid_phase == PID_PRE && !keyed && sm->view.state == RS_TX) {
		sm->pid_release = true;
		sm->pid_release_roger = roger;
		return;
	}
#endif
#if RADIO_SELCALL
	sel_cancel(sm);
#endif
	dtmf_cancel(sm, now_ms);	// before the roger beep: the board never mixes the two
#if CONFIG_FM_TX_TONES
	roger_cancel(sm);	// let go during the start tone on air: it ends here (the end tone is next)
	sm->burst_timed = sm->burst_held = sm->burst_key_owned = false;
	sm->burst_ms = sm->burst_end_ms = 0;
	if (sm->view.tone_burst) {
		roger = false;	// releasing PTT during a burst ends the transmission
		tx_tone(0);
		sm->view.tone_burst = false;
	}
	sm->burst_keyed = false;
#endif
	sm->fm_end_tone_pending = roger && !keyed && sm->view.state == RS_TX &&
				  sm->view.ch.mode == RADIO_MODE_FM;
#if CONFIG_MDC1200
	// The user let go (not a time-out or a tone burst's end): the ID at the end goes out before the roger beep. An
	// ID at the start that hadn't finished is dropped
	mdc_cancel(sm);
	if (roger && !keyed && sm->view.state == RS_TX && mdc_send(sm, CODEPLUG_ANI_POST, MDC_POST, now_ms)) {
		return;		// mdc_poll goes on from here
	}
#endif
#if CONFIG_DTMF_PTTID
	// The user let go: the ANI at the end goes out before the roger beep, the carrier held for it. A start ID that
	// hadn't finished is dropped
	pid_cancel(sm);
	if (roger && !keyed && sm->view.state == RS_TX && pid_wants(sm, 2u) && pid_send(sm, PID_POST, now_ms)) {
		return;		// pid_poll goes on from here
	}
#endif
	fm_released(sm, roger, keyed, now_ms);
}

static void ptt_up(radio_sm_t *sm, uint32_t now_ms)
{
	if (w2_fm_release(sm)) {
		return;		// W2WFP: the FM path's call ends on its own (w2_fm_tick)
	}
#if CONFIG_DMR_TRUNK
	t3_ptt_up(sm, now_ms);
#endif
	ptt_release(sm, true, now_ms);
#if CONFIG_SCAN
	if (sm->w2_resume == 1) {	// W2WFP: the resume's wait starts when PTT is let go (w2wfp.md 19)
		sm->w2_resume = 2;
		sm->w2_resume_at = now_ms;
	}
#endif
}

// --- W2WFP: the PTT hold delay and the press tone before keying (docs/spec/w2wfp.md 2) ---

// The press tone before the radio keys (W2WFP), 0 ms: none. This fork already sounds the talk permit, or the channel
// mode's start tone set to the speaker, as the radio keys (permit_before_key, sig_local at the key), P25 and NXDN
// included, so a tone here would play twice; after a hold delay that tone is the "talk now" cue
static uint16_t press_tone(radio_sm_t *sm, bool delayed)
{
	(void)sm;
	(void)delayed;
	return 0;
}

// The rest of a PTT press, once any hold delay and press tone are over
static void ptt_go(radio_sm_t *sm, uint8_t arg, uint32_t now_ms)
{
	if (!sm->ptt) {
		sm->host_audio = arg == 2;	// a transmission keeps the source it started with
#if CONFIG_NET_USRP
		sm->host_pushes = audio_mux_host_pushes();
		sm->host_push_ms = now_ms;
#endif
	}
#if CONFIG_FM_TX_TONES
	bool was_tx = sm->view.state == RS_TX && !sm->view.tx_auto;	// the radio's own transmission is not the user's key-up
#endif
	ptt_down(sm, now_ms);
#if CONFIG_FM_TX_TONES
	if (!was_tx) {
		channel_burst(sm, now_ms);
	}
#endif
}

// The gate's tick: the hold delay over, the press tone; the tone over, the radio keys
static void ptt_gate_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->ptt_gate == 0 || (int32_t)(now_ms - sm->ptt_gate_ms) < 0) {
		return;
	}
	if (sm->ptt_gate == 1) {
		uint16_t t = tx_check(sm) == TXDENY_NONE ? press_tone(sm, true) : 0;
		if (t != 0) {
			sm->ptt_gate = 2;
			sm->ptt_gate_ms = now_ms + t;
			return;
		}
	}
	sm->ptt_gate = 0;
	ptt_go(sm, 1, now_ms);
}

// --- Hotspot mode (core/hotspot drives the modem; hotspot_radio_ops_t in radio_task.c posts these) ---

bool radio_sm_hotspot_freq_ok(uint32_t rx_hz, uint32_t tx_hz)
{
	if (board_nfm_rx_only(rx_hz))
		return false;
#if CONFIG_AM_RX
	if (radio_am_tx_refused(tx_hz)) {
		return false;	// never a transmitter in the air band
	}
#endif
#if CONFIG_BCAST_FM
	if (radio_bcast_tx_refused(tx_hz)) {
		return false;	// nor in the broadcast band
	}
#endif
	return rx_hz != 0 && tx_hz != 0 && board_in_band(rx_hz, false) &&
	       board_in_band(tx_hz, true) && !board_manual_fm_tx_only(tx_hz);
}

uint8_t radio_sm_hotspot_power(uint8_t rf_level)
{
	if (board.power_count == 0) {
		return 0;
	}
	return (uint8_t)(((uint32_t)rf_level * (board.power_count - 1u) + 127u) / 255u);
}

#if CONFIG_DMR
// Per-burst keying stays armed on the hotspot's TX frequency: the modem keys each burst the host sends
static void hotspot_arm(radio_sm_t *sm)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (!sm->hotspot || sm->hs_tx_hz == 0) {
		return;
	}
#if RADIO_SM_CW
	if (sm->cw_phase != 0) {
		return;		// armed again when the CW ID ends
	}
#endif
	sm->dmr_keyed = key_tx(sm, sm->hs_tx_hz, RADIO_BW_12K5, sm->hs_power, &none);
}

#if RADIO_SM_CW
// --- CW IDs: the hotspot's (SEND_CWID, docs/spec/mmdvm-protocol.md 2.11; the hotspot is idle, mmdvm.c accepts it only
// then) and the standalone SFR repeater's (CONFIG_SFR_CWID, docs/spec/sfr.md 4, CW ID). The DMR keying is released, the
// board goes to FM and keys a carrier on the TX frequency, the board's TX tone is keyed in Morse (core/radio/morse.c)
// at the settings' speed, then FM is left: set_mode(DMR) sets up the modem again (gotcha 8.13), the receiver goes
// back to the RX frequency and the hotspot's keying is armed again, or the repeater role starts again ---

#define CW_LEAD_MS		150	// carrier up before the first element
#define CW_TAIL_MS		150	// and after the last
#define CW_TONE_MIN_HZ		300
#define CW_TONE_MAX_HZ		3000
enum { CW_OFF = 0, CW_KEYING, CW_TAIL };

static void cw_key(radio_sm_t *sm, bool down)
{
	sm->cw_key = down;
	if (board.radio->tx_tone_key != NULL && board.radio->tx_tone_key(down)) {
		return;
	}
	board.radio->tx_tone(down ? sm->cw_tone_hz : 0);
}

static void cw_ended(radio_sm_t *sm, bool sent, uint32_t ms)
{
	(void)ms;
#if CONFIG_SFR_CWID
	if (sm->cw_sfr) {
		if (sent) {
			sm->view.dmr.sfr_cwid_sent++;
		} else {
			sm->view.dmr.sfr_cwid_cut++;
		}
		sm->cw_sfr = false;
		sm->view.dmr.sfr_cw = false;
		changed(sm);
		return;
	}
#endif
#if CONFIG_HOTSPOT
	radio_hs_cw_ended(sent, ms);
#endif
}

// FM off again, the hotspot's or the repeater's DMR set-up back
static void cw_restore(radio_sm_t *sm)
{
	static const subtone_t none = { TONE_NONE, 0 };
	board.radio->tx_tone(0);
	board.radio->tx_off();
	sm->cw_phase = CW_OFF;
	sm->cw_key = false;
	sm->board_mode = RADIO_MODE_DMR;
	board.radio->set_mode(RADIO_MODE_DMR);
#if CONFIG_SFR_CWID
	if (sm->cw_sfr) {
		board.radio->rx(sm->view.ch.rx_hz, RADIO_BW_12K5, &none);
		dmr_begin(sm);		// the role again (sfr_rpt still set; cw_sfr keeps the ID schedule), or the call
					// stack if the radio may not transmit now
		outputs(sm);
		return;
	}
#endif
	if (sm->hs_rx_hz != 0) {
		board.radio->rx(sm->hs_rx_hz, RADIO_BW_12K5, &none);
	}
	hotspot_arm(sm);
	outputs(sm);
}

// The carrier up in FM on hz and the text queued after the lead-in: the keying speed, 0 if the board refused
static uint8_t cw_begin(radio_sm_t *sm, uint32_t hz, uint8_t power, const char *text, uint8_t n, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	settings_t *st = &st_copy;
	settings_read(st);
	uint8_t wpm = st->cw_wpm != 0 ? st->cw_wpm : MORSE_WPM_DEFAULT;
	if (wpm < MORSE_WPM_MIN || wpm > MORSE_WPM_MAX) {
		wpm = MORSE_WPM_DEFAULT;
	}
	uint16_t tone_hz = st->cw_tone_hz;
	sm->cw_tone_hz = (tone_hz >= CW_TONE_MIN_HZ && tone_hz <= CW_TONE_MAX_HZ) ? tone_hz : MORSE_TONE_HZ_DEFAULT;

	if (sm->dmr_keyed) {
		sm->dmr_keyed = false;
		board.radio->tx_off();
	}
	sm->board_mode = RADIO_MODE_FM;
	board.radio->set_mode(RADIO_MODE_FM);
	sm->cw_phase = CW_KEYING;	// before tx(): cw_restore and outputs see it
	if (!key_tx(sm, hz, RADIO_BW_12K5, power, &none) || !board.radio->tx_tone(sm->cw_tone_hz)) {
		cw_restore(sm);
		cw_ended(sm, false, 0);
		return 0;
	}
	cw_key(sm, false);		// a silent carrier for the lead-in
	morse_start(&sm->cw, text, n, wpm, now_ms + CW_LEAD_MS);
	sm->cw_start_ms = now_ms;
	outputs(sm);
	changed(sm);
	return wpm;
}

#if CONFIG_HOTSPOT
// Leaving hotspot mode or retuning in the middle: the ID is cut
static void cw_abort(radio_sm_t *sm)
{
	if (sm->cw_phase != CW_OFF) {
		cw_restore(sm);
		cw_ended(sm, false, 0);
	}
}

static void cw_start(radio_sm_t *sm, uint32_t now_ms)
{
	char text[MORSE_TEXT_MAX];
	uint8_t n = radio_hs_cw_take(text, sizeof(text));
	if (n == 0) {
		return;
	}
	if (sm->cw_phase != CW_OFF || !sm->hotspot || sm->hs_tx_hz == 0 || board.radio->tx_tone == NULL ||
	    (board.dmr != NULL && board.dmr->is_transmitting())) {
		radio_hs_cw_ended(false, 0);
		return;
	}
	uint8_t wpm = cw_begin(sm, sm->hs_tx_hz, sm->hs_power, text, n, now_ms);
	if (wpm != 0) {
		radio_hs_cw_started(wpm);
	}
}
#endif

#if CONFIG_SFR_CWID
// The SFR repeater's ID, idle and due (sfr_rpt_tick): the runner lets go of the modem, sfr_rpt stays set (PTT stays
// refused, the poll leaves the state alone) and the callsign is keyed on the channel's frequency
static void cw_start_sfr(radio_sm_t *sm, uint32_t now_ms)
{
	char text[MORSE_TEXT_MAX];
	uint8_t n = radio_cwid_callsign(sm->radio_name, text, sizeof(text));
	radio_cwid_sent(&sm->cwid, now_ms);
	if (n == 0 || board.radio->tx_tone == NULL) {
		sm->view.dmr.sfr_cwid_cut++;	// nothing to send: no radio name
		return;
	}
	radio_sfr_stop();
	sm->view.dmr.sfr_keyed = false;
	sm->view.dmr.sfr_busy = false;
	sm->cw_sfr = true;
	sm->view.dmr.sfr_cw = true;
	(void)cw_begin(sm, sm->view.ch.tx_hz, sm->view.power, text, n, now_ms);
}

// A retune or hotspot mode in the middle of the repeater's ID: cut; the caller sets the board up for what follows
static void cw_cancel(radio_sm_t *sm)
{
	if (sm->cw_phase == CW_OFF || !sm->cw_sfr) {
		return;
	}
	board.radio->tx_tone(0);
	board.radio->tx_off();
	sm->cw_phase = CW_OFF;
	sm->cw_key = false;
	cw_ended(sm, false, 0);
	sfr_rpt_end(sm);
}
#endif

// Every RADIO_TICK_MS
static void cw_service(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->cw_phase == CW_KEYING) {
		bool key = morse_poll(&sm->cw, now_ms);
		if (key != sm->cw_key) {
			cw_key(sm, key);
		}
		if (sm->cw.done) {
			sm->cw_phase = CW_TAIL;
			sm->cw_ms = now_ms;
		}
	} else if (sm->cw_phase == CW_TAIL && (now_ms - sm->cw_ms) >= CW_TAIL_MS) {
		uint32_t ms = now_ms - sm->cw_start_ms;
		cw_restore(sm);
		cw_ended(sm, true, ms);
		changed(sm);
	}
}
#endif

static void hotspot_enter(radio_sm_t *sm, uint32_t rx_hz, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	bool keyed = sm->dmr_keyed;
#if CONFIG_SFR
	keyed = keyed && !sm->sfr_rpt;	// the repeater role's keying stays armed while it runs: dmr_end ends it
#endif
	if (sm->hotspot || sm->view.vfo_am || board.dmr == NULL || sm->ptt || sm->view.state == RS_TX || keyed ||
	    sm->dmr_killed) {
		return;		// refused for now: the hotspot asks again
	}
#if CONFIG_AIR_RAW || CONFIG_TETRA
	if (sm->air_bench) {
		return;		// the air interface bench has the modem
	}
#endif
#if CONFIG_SFR_CWID
	cw_cancel(sm);
#endif
	scan_stop(sm, false, now_ms);
	end_reception(sm, now_ms);
#if CONFIG_BCAST_FM
	bcast_power(sm, false);
	sm->view.bcast = sm->view.bcast_fault = false;
#endif
	if (sm->board_mode == RADIO_MODE_DMR) {
		dmr_end(sm);	// the modem is free for the hotspot
	}
	if (sm->board_mode != RADIO_MODE_DMR) {
		sm->board_mode = RADIO_MODE_DMR;
		board.radio->set_mode(RADIO_MODE_DMR);
	}
	uint32_t hz = (rx_hz != 0 && board_in_band(rx_hz, false)) ? rx_hz : sm->view.ch.rx_hz;
	if (hz != 0 && board_in_band(hz, false)) {
		board.radio->rx(hz, RADIO_BW_12K5, &none);
	}
	sm->hs_rx_hz = hz;
	sm->hs_tx_hz = 0;
	sm->hs_carrier = false;
	sm->hotspot = true;
	sm->view.hotspot = true;
	sm->view.state = RS_IDLE;
	outputs(sm);
	changed(sm);
}

static void hotspot_freq(radio_sm_t *sm, uint32_t rx_hz, uint32_t tx_hz)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (!sm->hotspot || !radio_sm_hotspot_freq_ok(rx_hz, tx_hz)) {
		return;
	}
#if CONFIG_HOTSPOT
	cw_abort(sm);
#endif
	board.radio->rx(rx_hz, RADIO_BW_12K5, &none);	// disarms; armed again below
	sm->dmr_keyed = false;
	sm->hs_rx_hz = rx_hz;
	sm->hs_tx_hz = tx_hz;
	hotspot_arm(sm);
	changed(sm);
}

static void hotspot_leave(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->hotspot) {
		return;
	}
#if CONFIG_HOTSPOT
	cw_abort(sm);
#endif
	if (sm->dmr_keyed) {
		sm->dmr_keyed = false;
		board.radio->tx_off();
	}
	sm->hotspot = false;
	sm->view.hotspot = false;
	sm->hs_carrier = false;
	tune(sm, now_ms);	// the channel again; on a DMR channel the call stack takes the modem back
}
#endif

#if CONFIG_AIR_RAW || CONFIG_TETRA
// --- The debug link's air interface bench (debuglink_air.h): it takes the modem as a hotspot does, and keys only
// through here ---

static void bench_unkey(radio_sm_t *sm)
{
	if (!sm->bench_keyed) {
		return;
	}
	sm->bench_keyed = false;
	board.radio->tx_off();
	sm->view.state = RS_IDLE;
	outputs(sm);
	changed(sm);
}

// The DMR stack and P25 stopped, the board receiving in its digital mode on the channel's frequency. Refused while
// transmitting or a hotspot (the bench asks again)
static void bench_enter(radio_sm_t *sm, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	bool keyed = false;
#if CONFIG_DMR
	keyed = sm->dmr_keyed;
#endif
	if (sm->air_bench || sm->hotspot || sm->ptt || sm->view.state == RS_TX || keyed) {
		return;
	}
#if CONFIG_SFR_CWID
	cw_cancel(sm);
#endif
	scan_stop(sm, false, now_ms);
	end_reception(sm, now_ms);
#if CONFIG_BCAST_FM
	bcast_power(sm, false);
	sm->view.bcast = sm->view.bcast_fault = false;
#endif
	if (sm->board_mode == RADIO_MODE_DMR) {
		dmr_end(sm);	// the call stack and P25 let go of the modem
	}
	if (sm->board_mode != RADIO_MODE_DMR) {
		sm->board_mode = RADIO_MODE_DMR;
		board.radio->set_mode(RADIO_MODE_DMR);
	}
	if (sm->view.ch.rx_hz != 0 && board_in_band(sm->view.ch.rx_hz, false)) {
		board.radio->rx(sm->view.ch.rx_hz, RADIO_BW_12K5, &none);
	}
	sm->air_bench = true;
	sm->view.state = RS_IDLE;
	outputs(sm);
	changed(sm);
}

static void bench_leave(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->air_bench) {
		return;
	}
#if CONFIG_TETRA
	radio_tetra_end();
#endif
	bench_unkey(sm);
	sm->air_bench = false;
	tune(sm, now_ms);	// the channel again: DMR or P25 take the modem back
}

#endif

#if CONFIG_AIR_RAW
// The core's transmit checks, the transmitter on the channel's TX frequency at the lowest power, then the provider's
// tx_begin (the bench queued its first chunk). Off again after max_ms at most, or at the channel's time-out
static void bench_key(radio_sm_t *sm, uint16_t max_ms, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (!sm->air_bench || sm->bench_keyed || board.air == NULL || max_ms == 0 || tx_check(sm) != TXDENY_NONE) {
		return;
	}
	if (!key_tx(sm, sm->view.ch.tx_hz, RADIO_BW_12K5, 0, &none)) {	// level 0: the board's lowest (bench signals)
		return;
	}
	if (!board.air->tx_begin()) {
		board.radio->tx_off();
		return;
	}
	sm->bench_keyed = true;
	sm->bench_max_ms = max_ms;
	sm->bench_key_ms = now_ms;
	sm->view.state = RS_TX;
	sm->view.tx_auto = true;
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_elapsed_ms = 0;
	sm->tx_start_ms = now_ms;
	outputs(sm);
	changed(sm);
}

// The hard cap: the provider stops at once (its AIR_EV_TX_DONE still reaches the bench) and the transmitter goes off
static void bench_tick(radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t cap = sm->bench_max_ms;
	if (sm->view.tot_s != 0 && (uint32_t)sm->view.tot_s * 1000u < cap) {
		cap = (uint32_t)sm->view.tot_s * 1000u;
	}
	sm->view.tx_elapsed_ms = now_ms - sm->bench_key_ms;
	if (sm->view.tx_elapsed_ms >= cap) {
		board.air->tx_abort();
		bench_unkey(sm);
	}
}
#endif

// --- Settings: what the radio was set to, back at power-on (core/settings), and saved when it changes ---

// A Tier III system may use the radio's DMR ID when its own is unset. Load it before selecting the channel.
static void load_own_id(radio_sm_t *sm)
{
#if CONFIG_DMR
	sm->own_id = codeplug_dmr_id();
	if (sm->own_id == 0) {
		sm->own_id = RADIO_DMR_ID_DEFAULT;
	}
	sm->view.dmr.own_id = sm->own_id;
#else
	(void)sm;
#endif
}

// The preferences the radio core uses: base squelch, master power, VFO step
static void apply_prefs(radio_sm_t *sm, const settings_t *st)
{
	master_power = st->master_power;
	sm->vol_step = radio_volume_step(st->volume);
	if (st->squelch <= RADIO_SQUELCH_MAX && sm->base_squelch != st->squelch) {
		sm->base_squelch = st->squelch;
		if (!sm->temp_squelch) {
			sm->view.squelch = channel_squelch(sm, &sm->view.ch);
		}
	}
	if (!sm->temp_power) {
		sm->view.power = channel_power(&sm->view.ch);
	}
	sm->vfo_step_set = st->vfo_step_hz >= 1000u && st->vfo_step_hz <= 1000000u ? st->vfo_step_hz : 0;
	step_update(sm);
#if CONFIG_DMR
	// The radio name (talker alias text): the settings' override, else the codeplug's; hang times from the codeplug
	codeplug_dmr_settings_t gs;
	codeplug_dmr_settings(&gs);
	if (st->radio_name[0] != '\0') {
		memset(gs.radio_name, 0, sizeof(gs.radio_name));
		memcpy(gs.radio_name, st->radio_name, CODEPLUG_RADIO_NAME_LEN);
	}
	memcpy(sm->radio_name, gs.radio_name, sizeof(sm->radio_name));
#if CONFIG_P25_ALIAS
	radio_p25_set_name(sm->radio_name);	// P25 sends the same name in its low speed data
#endif
	sm->group_hang_ms = gs.group_hang_ms;
	sm->private_hang_ms = gs.private_hang_ms;
#if CONFIG_DMR_PRIVACY
	// The privacy key in use, kept in the settings (slot 1 for now; per-channel choice: codeplug-native.md)
	uint8_t slot = st->privacy_active;
	if (slot >= 1 && slot <= SETTINGS_PRIVACY_KEYS && st->privacy_type[slot - 1] < DMR_PRIVACY_NUM_TYPES &&
	    st->privacy_type[slot - 1] != DMR_PRIVACY_OFF &&
	    dmrPrivacyKeyIsValid(st->privacy_type[slot - 1], (uint16_t)st->privacy_key[slot - 1])) {
		sm->privacy_type = st->privacy_type[slot - 1];
		sm->privacy_key = (uint16_t)st->privacy_key[slot - 1];
	} else {
		sm->privacy_type = DMR_PRIVACY_OFF;
		sm->privacy_key = 0;
	}
#endif
#endif
	set_temporary(sm);
}

// The VFO as saved, if its frequency still fits the board
static void vfo_defaults(channel_t *c)
{
	memset(c, 0, sizeof(*c));
	strcpy(c->name, "VFO");
	c->mode = VFO_MODE_DEFAULT;
	c->bw = RADIO_BW_12K5;
	c->power = CODEPLUG_POWER_DEFAULT;
	c->timeslot = 1;
	c->color_code = 1;	// the settings' default too: the usual repeater color code
}

// One saved VFO, whichever settings fields hold it: VFO 0 the first ones (packed), VFO 1 page 1's
typedef struct {
	uint32_t rx_hz, tx_hz;
	uint32_t talk;		// ID in bits 0-23, bit 31 private call
	uint16_t rx_tone, tx_tone;
	uint8_t mode, bw, power, cc, ts, rx_tone_type, tx_tone_type;
	uint8_t sfr_a;		// its SFR role: a channel's SFR byte A, role 0 none
} vfo_saved_t;

static void vfo_saved_get(const settings_t *st, uint8_t idx, vfo_saved_t *o)
{
#if CONFIG_DUAL_WATCH
	if (idx != 0) {
		*o = (vfo_saved_t){ st->vfo2_rx_hz, st->vfo2_tx_hz, st->vfo2_talk, st->vfo2_rx_tone, st->vfo2_tx_tone,
				    st->vfo2_mode, st->vfo2_bw, st->vfo2_power, st->vfo2_cc, st->vfo2_ts,
				    st->vfo2_rx_tone_type, st->vfo2_tx_tone_type, st->vfo2_sfr };
		return;
	}
#endif
	(void)idx;
	*o = (vfo_saved_t){ st->vfo_rx_hz, st->vfo_tx_hz,
			    settings_vfo_talk_id(st) | (settings_vfo_talk_private(st) ? 0x80000000u : 0),
			    st->vfo_rx_tone, st->vfo_tx_tone, settings_vfo_mode(st), settings_vfo_bw(st), st->vfo_power,
			    settings_vfo_cc(st), settings_vfo_ts(st), st->vfo_rx_tone_type, st->vfo_tx_tone_type,
			    st->vfo_sfr };
}

static void restore_vfo(radio_sm_t *sm, const settings_t *st, uint8_t idx)
{
	vfo_saved_t v;
	vfo_saved_get(st, idx, &v);
#if CONFIG_VFO_DMR
	uint32_t id = v.talk & 0xFFFFFFu;
	sm->vfo_talk_id = id <= DMR_ID_MAX ? id : 0;
	sm->vfo_talk_private = sm->vfo_talk_id != 0 && (v.talk & 0x80000000u) != 0;
#endif	// a build without the DMR VFO leaves the saved target alone (persist() doesn't write it)
	if (v.rx_hz == 0 || !board_in_band(v.rx_hz, false)) {
		return;
	}
	sm->vfo_ch.rx_hz = v.rx_hz;
	sm->vfo_ch.tx_hz = v.tx_hz != 0 ? v.tx_hz : v.rx_hz;
	// The saved mode if this build has that VFO (P25: and the board runs it); an older record holds FM
	sm->vfo_ch.mode = v.mode == RADIO_MODE_DMR && CONFIG_VFO_DMR ? RADIO_MODE_DMR :
		v.mode == RADIO_MODE_FM && CONFIG_VFO_FM ? RADIO_MODE_FM :
		v.mode == RADIO_MODE_P25 && p25_ok() ? RADIO_MODE_P25 :
		v.mode == RADIO_MODE_NXDN && nxdn_ok() ? RADIO_MODE_NXDN :
		v.mode == RADIO_MODE_YSF && ysf_ok() ? RADIO_MODE_YSF :
		v.mode == RADIO_MODE_M17 && m17_ok() ? RADIO_MODE_M17 :
		CONFIG_TETRA && radio_mode_tetra(v.mode) ? v.mode :
		v.mode == RADIO_MODE_AUTO && CONFIG_MONITOR_SCAN ? RADIO_MODE_AUTO :
		v.mode == RADIO_MODE_DSTAR && dstar_ok() ? RADIO_MODE_DSTAR : VFO_MODE_DEFAULT;
	if (sm->vfo_ch.mode != v.mode) {
		sm->view.vfo_drop = (uint8_t)(v.mode + 1u);	// the debug link's vfo_drop: why the VFO came back changed
	}
	sm->vfo_ch.bw = v.bw == RADIO_BW_25K ? RADIO_BW_25K : RADIO_BW_12K5;
	sm->vfo_ch.power = v.power < board.power_count ? v.power : CODEPLUG_POWER_DEFAULT;
	sm->vfo_ch.color_code = v.cc <= 15 ? v.cc : 1;
	sm->vfo_ch.timeslot = v.ts == 2 ? 2 : 1;
	subtone_t rx = { v.rx_tone_type, v.rx_tone }, tx = { v.tx_tone_type, v.tx_tone };
	sm->vfo_ch.rx_tone = tones_valid(&rx) ? rx : (subtone_t){ TONE_NONE, 0 };
	sm->vfo_ch.tx_tone = tones_valid(&tx) ? tx : (subtone_t){ TONE_NONE, 0 };
	vfo_sfr_set(&sm->vfo_ch, v.sfr_a);
	// Old front-panel YSF W/N selections must not override the current voice type.
	sm->vfo_ch.vfo_digital = (uint8_t)(st->vfo_digital[idx] & ~VFO_DIG_YSF_MASK);
	sm->vfo_ch.vfo_p25_kid = st->vfo_p25_kid[idx];
	sm->vfo_ch.vfo_nxdn_key = st->vfo_nxdn_key[idx];
	sm->vfo_ch.dmr_privacy_key = st->vfo_dmr_kid[idx];
	sm->vfo_seeded = true;
}

// The VFO in use (vfo_ch and its target) into VFO idx's settings fields
static void persist_vfo(const radio_sm_t *sm, settings_t *st, uint8_t idx)
{
	const channel_t *v = &sm->vfo_ch;
	uint8_t power = v->power == CODEPLUG_POWER_DEFAULT ? SETTINGS_UNSET8 : v->power;
	if (sm->vfo_seeded) {
		st->vfo_digital[idx] = v->vfo_digital;
		st->vfo_p25_kid[idx] = v->vfo_p25_kid;
		st->vfo_nxdn_key[idx] = v->vfo_nxdn_key;
		st->vfo_dmr_kid[idx] = v->dmr_privacy_key;
	}
#if CONFIG_DUAL_WATCH
	if (idx != 0) {
		if (sm->vfo_seeded) {
			st->vfo2_rx_hz = v->rx_hz;
			st->vfo2_tx_hz = v->tx_hz;
			st->vfo2_mode = v->mode;	// P25, NXDN and YSF too: a build without them reads its default
			st->vfo2_bw = v->bw;
			st->vfo2_power = power;
			st->vfo2_cc = v->color_code;
			st->vfo2_ts = v->timeslot;
			st->vfo2_rx_tone_type = v->rx_tone.type;
			st->vfo2_rx_tone = v->rx_tone.value;
			st->vfo2_tx_tone_type = v->tx_tone.type;
			st->vfo2_tx_tone = v->tx_tone.value;
			st->vfo2_sfr = v->sfr_a;
		}
#if CONFIG_VFO_DMR
		st->vfo2_talk = sm->vfo_talk_id | (sm->vfo_talk_private ? 0x80000000u : 0);
#endif
		return;
	}
#endif
	(void)idx;
	if (sm->vfo_seeded) {
		st->vfo_rx_hz = v->rx_hz;
		st->vfo_tx_hz = v->tx_hz;
		settings_set_vfo_mode_bw(st, v->mode, v->bw);
		st->vfo_power = power;
		settings_set_vfo_cc_ts(st, v->color_code, v->timeslot);
		st->vfo_rx_tone_type = v->rx_tone.type;
		st->vfo_rx_tone = v->rx_tone.value;
		st->vfo_tx_tone_type = v->tx_tone.type;
		st->vfo_tx_tone = v->tx_tone.value;
		st->vfo_sfr = v->sfr_a;
	}
#if CONFIG_VFO_DMR
	settings_set_vfo_talk(st, sm->vfo_talk_id, sm->vfo_talk_private);
#endif
}

// The position of channel number in z, or -1
static int zone_find(const zone_t *z, uint16_t number)
{
	for (uint16_t i = 0; number != 0 && i < z->count; i++) {
		if (z->channels[i] == number) {
			return i;
		}
	}
	return -1;
}

// Zone zi, on channel number (or else near pos); false if the zone has no readable channel
static bool select_in_zone(radio_sm_t *sm, uint16_t zi, uint16_t number, uint16_t pos)
{
	zone_t z;
	uint16_t p;
	channel_t ch;
	if (!read_zone(zi, &z)) {
		return false;
	}
	int at = zone_find(&z, number);
	if (at >= 0 && channel_read(number, &ch)) {
		p = (uint16_t)at;
	} else if (!find_channel(&z, pos < z.count ? pos : 0, 1, &p, &ch)) {
		return false;
	}
	set_zone(sm, zi, &z);
	set_channel(sm, p, &ch);
	sm->have_channels = true;
	return true;
}

// Zone and channel: the saved ones, else zone 0's first channel, else the first zone that has one
static void select_position(radio_sm_t *sm, uint16_t zi, uint16_t number, uint16_t pos)
{
	uint16_t zones = codeplug_zone_count();
	sm->have_channels = false;
	if (zi < zones && select_in_zone(sm, zi, number, pos)) {
		return;
	}
	for (uint16_t i = 0; i < zones; i++) {
		if (select_in_zone(sm, i, 0, 0)) {
			return;
		}
	}
	memset(&sm->zone, 0, sizeof(sm->zone));
}

// Note the position and the VFO in the settings (saved later, when they rest; settings_end only marks changes)
static void persist(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->hotspot) {
		return;		// the hotspot's frequencies are the host's, not the radio's
	}
	settings_t *st = settings_begin();
	bool vfo = sm->view.vfo;
	uint8_t vfo_index = sm->vfo_idx;
	uint16_t zone = sm->view.zone_index, pos = sm->view.zone_pos;
	const zone_t *z = sm->have_channels ? &sm->zone : NULL;
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
	zone_t buf;
	if (dual_running(sm) && !dual_here(sm, sm->dual_sel)) {
		// Dual watch on the other channel now: power up on the selected one
		const radio_dual_ref_t *r = &sm->dual[sm->dual_sel];
		vfo = r->vfo;
		if (r->vfo) {
			vfo_index = (uint8_t)r->pos;	// power up in the selected channel's VFO
		} else {
			if (r->zone != zone) {
				z = read_zone(r->zone, &buf) ? &buf : NULL;
			}
			zone = r->zone;
			pos = r->pos;
		}
	}
#endif
	st->vfo = vfo;
	// Zones moved and not followed yet: the indexes here are the old ones, and the zone write saved the new ones
	// (zone_settle.c). Checked under the settings lock, so a write can't come between
	if (z != NULL && !ZONES_MOVED(sm)) {
		st->zone_index = zone;
		st->zone_pos = pos;
		st->channel = pos < z->count ? z->channels[pos] : 0;
	}
	persist_vfo(sm, st, sm->vfo_idx);
	if (sm->squelch_save) {
		st->squelch = sm->base_squelch;
		sm->squelch_save = false;
	}
#if CONFIG_DUAL_WATCH
	uint8_t in_use = sm->vfo_idx;
	vfo_use(sm, (uint8_t)!in_use);		// the other VFO into its own fields: swap, write, swap back
	persist_vfo(sm, st, sm->vfo_idx);
	vfo_use(sm, in_use);
	st->vfo_index = vfo_index;
#else
	(void)vfo_index;
#endif
#if CONFIG_DMR_PRIVACY
	if (sm->privacy_type != DMR_PRIVACY_OFF) {
		st->privacy_active = 1;
		st->privacy_type[0] = sm->privacy_type;
		st->privacy_key[0] = sm->privacy_key;
	} else {
		st->privacy_active = 0;		// the key stays in its slot
	}
#endif
	settings_end(now_ms);
}

static void clamp_settings(radio_settings_t *s)
{
	if (s->zone_scan_dwell_ms != RADIO_ZONE_SCAN_FAST_MS && s->zone_scan_dwell_ms < RADIO_SCAN_ZONE_SETTLE_MS) {
		s->zone_scan_dwell_ms = RADIO_SCAN_ZONE_SETTLE_MS;
	} else if (s->zone_scan_dwell_ms > RADIO_ZONE_SCAN_DWELL_MAX_MS) {
		s->zone_scan_dwell_ms = RADIO_ZONE_SCAN_DWELL_MAX_MS;
	}
	if (s->beep_level > 100) {
		s->beep_level = 100;
	}
	if (s->vox_level > 10) {
		s->vox_level = 10;
	}
	if (s->rx_save > 3) {
		s->rx_save = 3;
	}
	if (s->reply_s > 30 && s->reply_s != RADIO_REPLY_CODEPLUG) {
		s->reply_s = 30;
	}
	if (s->dual_delay_ms > RADIO_DUAL_DELAY_MAX_MS) {
		s->dual_delay_ms = RADIO_DUAL_DELAY_MAX_MS;
	}
	if (s->bcast_step > RADIO_BCAST_STEP_100) {
		s->bcast_step = RADIO_BCAST_STEP_200_ODD;
	}
	if (s->rx_sens >= RX_SENS_LEVELS) {
		s->rx_sens = RX_SENS_NORMAL;
	}
	if (s->roam_rssi_dbm < -125) {
		s->roam_rssi_dbm = -125;
	} else if (s->roam_rssi_dbm > -60) {
		s->roam_rssi_dbm = -60;
	}
	if (s->roam_hyst_db < 1) {
		s->roam_hyst_db = 1;
	} else if (s->roam_hyst_db > 30) {
		s->roam_hyst_db = 30;
	}
	if (s->roam_probe > 1) {
		s->roam_probe = 1;
	}
	if (s->roam_check_s != 0 && s->roam_check_s < 30) {
		s->roam_check_s = 30;
	} else if (s->roam_check_s > 3600) {
		s->roam_check_s = 3600;
	}
	if (s->roam_beacon_s != 0 && s->roam_beacon_s < 10) {
		s->roam_beacon_s = 10;
	} else if (s->roam_beacon_s > 600) {
		s->roam_beacon_s = 600;
	}
	if (s->roam_beacon_len_s < 1) {
		s->roam_beacon_len_s = 1;
	} else if (s->roam_beacon_len_s > 10) {
		s->roam_beacon_len_s = 10;
	}
	if (s->roam_survey > 2) {
		s->roam_survey = 1;
	}
	// 0 repeat only, 1 both (first arrival), 2 both (dual-path RX, CONFIG_SFR_DUALPATH_RX; else first arrival)
	if (s->sfr_rx > 2) {
		s->sfr_rx = 0;
	} else if (s->sfr_rx == 2 && !CONFIG_SFR_DUALPATH_RX) {
		s->sfr_rx = 1;
	}
	if (s->sfr_cwid > 4 || !CONFIG_SFR_CWID) {
		s->sfr_cwid = 0;
	}
}

// The radio core's settings as kept in the settings store (docs/spec/settings-store.md 3); the defaults if never set
static void settings_to_radio(const settings_t *st, radio_settings_t *s)
{
	radio_settings_default(s);
	if (st->roam_stored == 1) {
		s->roam_rssi_dbm = st->roam_rssi_dbm;
		s->roam_hyst_db = st->roam_hyst_db;
		s->roam_probe = st->roam_probe;
		s->roam_check_s = st->roam_check_s;
		s->roam_beacon_s = st->roam_beacon_s;
		s->roam_beacon_len_s = st->roam_beacon_len_s;
		s->roam_survey = st->roam_survey;
		s->rpt_beacon = (st->rpt_beacon & SETTINGS_RPT_BEACON) != 0;
		s->sfr_rx = (uint8_t)((st->rpt_beacon & SETTINGS_RPT_SFR_RX) >> SETTINGS_RPT_SFR_RX_SHIFT);
		s->sfr_cwid = (uint8_t)((st->rpt_beacon & SETTINGS_RPT_SFR_CWID) >> SETTINGS_RPT_SFR_CWID_SHIFT);
		clamp_settings(s);
	}
	// 0 is unset and 1 the old 25 ms default: the fast default. Every other choice stays, the old 50 ms default too
	if (st->zone_scan_dwell_25ms == SETTINGS_ZONE_SCAN_25) {
		s->zone_scan_dwell_ms = 25u;
	} else if (st->zone_scan_dwell_25ms > 1u) {
		s->zone_scan_dwell_ms = (uint16_t)st->zone_scan_dwell_25ms * 25u;
		clamp_settings(s);
	}
	if (st->rs_dual_delay != 0) {
		s->dual_delay_ms = (uint16_t)((st->rs_dual_delay - 1u) * 100u);
		clamp_settings(s);
	}
	if (st->rs_bcast_step != 0) {
		s->bcast_step = (uint8_t)(st->rs_bcast_step - 1u);
		clamp_settings(s);
	}
	s->led_mode = st->rs_led_mode <= RADIO_LED_OFF ? st->rs_led_mode : RADIO_LED_NORMAL;
	s->scan_lo_hz = st->rs_scan_lo_hz;
	s->scan_hi_hz = st->rs_scan_hi_hz;
	s->permit_style = st->rs_permit_style <= RADIO_PERMIT_TRIPLE ? st->rs_permit_style : RADIO_PERMIT_DEFAULT;
	s->tones_off = settings_tones_off(st) & RADIO_TONES_MASK;	// 0, all on, in a record from before it
	s->mdc_level = st->rs_mdc_level >= 1 && st->rs_mdc_level <= RADIO_MDC_LEVEL_MAX ? st->rs_mdc_level :
		       RADIO_MDC_LEVEL_DEFAULT;
	if (st->rs_stored != 1) {
		return;
	}
	s->tot_s = st->rs_tot_s;
	s->tot_warn_s = st->rs_tot_warn_s;
	s->bcl = st->rs_bcl;
	s->roger_beep = st->rs_fm_roger_mdc == 1 ? RADIO_FM_ROGER_MDC :
		(st->rs_flags & SETTINGS_RS_ROGER_BEEP) != 0 ? RADIO_FM_ROGER_CLASSIC : RADIO_FM_ROGER_OFF;
	s->fm_roger_mdc_id = st->rs_fm_roger_mdc_id;
	s->mdc_tx_off = st->rs_mdc_tx_off == 1;
	s->dmr_roger = (st->rs_flags & SETTINGS_RS_DMR_ROGER) != 0;
	s->tx_inhibit = (st->rs_flags & SETTINGS_RS_TX_INHIBIT) != 0;
	s->scan_priority = (st->rs_flags & SETTINGS_RS_SCAN_PRIORITY) != 0;
	s->scan_beep = (st->rs_flags & SETTINGS_RS_SCAN_BEEP) != 0;
	s->key_beep = (st->rs_flags & SETTINGS_RS_KEY_BEEP) != 0;
	s->talk_permit = (st->rs_flags & SETTINGS_RS_NO_TALK_PERMIT) == 0;
	s->scan_resume = st->rs_scan_resume;
	s->scan_hold_s = st->rs_scan_hold_s;
	s->scan_delay_ms = st->rs_scan_delay_ms;
	s->scan_dwell_ms = st->rs_scan_dwell_ms;
	// Migrate the old 75 ms default to 25 ms, and a pre-marker 150 ms record too; slower choices stay as saved
	if (s->scan_dwell_ms == 75u || (!(st->rs_flags & SETTINGS_RS_SCAN_DWELL_SET) && s->scan_dwell_ms == 150u))
		s->scan_dwell_ms = RADIO_SCAN_DWELL_MS;
	s->beep_level = st->rs_beep_level;
	s->vox = st->rs_vox;
	s->vox_level = st->rs_vox_level;
	s->vox_tail_ms = st->rs_vox_tail_ms;
	s->rx_save = st->rs_rx_save;
	s->rx_save_idle_s = st->rs_rx_save_idle_s;
	s->battery_off_s = st->rs_battery_off_s;
	s->backlight_dim_s = st->rs_backlight_dim_s;
	s->backlight_off_s = st->rs_backlight_off_s;
	s->reply_s = st->rs_reply_s;
	clamp_settings(s);
}

static void radio_to_settings(const radio_settings_t *s, uint32_t now_ms)
{
	settings_t *st = settings_begin();
	st->rs_tot_s = s->tot_s;
	st->rs_tot_warn_s = s->tot_warn_s;
	st->rs_bcl = s->bcl;
	st->rs_flags = (uint8_t)((s->roger_beep == RADIO_FM_ROGER_CLASSIC ? SETTINGS_RS_ROGER_BEEP : 0) | (s->tx_inhibit ? SETTINGS_RS_TX_INHIBIT : 0) |
				 (s->scan_priority ? SETTINGS_RS_SCAN_PRIORITY : 0) |
				 (s->scan_beep ? SETTINGS_RS_SCAN_BEEP : 0) | (s->key_beep ? SETTINGS_RS_KEY_BEEP : 0) |
				 (s->talk_permit ? 0 : SETTINGS_RS_NO_TALK_PERMIT) | SETTINGS_RS_SCAN_DWELL_SET |
				 (s->dmr_roger ? SETTINGS_RS_DMR_ROGER : 0));
	st->rs_scan_resume = s->scan_resume;
	st->rs_scan_hold_s = s->scan_hold_s;
	st->rs_scan_delay_ms = s->scan_delay_ms;
	st->rs_scan_dwell_ms = s->scan_dwell_ms;
	st->zone_scan_dwell_25ms = s->zone_scan_dwell_ms == RADIO_ZONE_SCAN_FAST_MS ? 1u :
				   s->zone_scan_dwell_ms == 25u ? SETTINGS_ZONE_SCAN_25 : (uint8_t)(s->zone_scan_dwell_ms / 25u);
	st->rs_beep_level = s->beep_level;
	st->rs_led_mode = s->led_mode;
	st->rs_scan_lo_hz = s->scan_lo_hz;
	st->rs_scan_hi_hz = s->scan_hi_hz;
	st->rs_permit_style = s->permit_style;
	st->rs_fm_roger_mdc = s->roger_beep == RADIO_FM_ROGER_MDC;
	st->rs_fm_roger_mdc_id = s->fm_roger_mdc_id;
	st->rs_mdc_tx_off = s->mdc_tx_off ? 1u : 0u;
	st->rs_mdc_level = s->mdc_level;
	st->rs_vox = s->vox;
	st->rs_vox_level = s->vox_level;
	st->rs_vox_tail_ms = s->vox_tail_ms;
	st->rs_rx_save = s->rx_save;
	st->rs_rx_save_idle_s = s->rx_save_idle_s;
	st->rs_battery_off_s = s->battery_off_s;
	st->rs_backlight_dim_s = s->backlight_dim_s;
	st->rs_backlight_off_s = s->backlight_off_s;
	st->rs_reply_s = s->reply_s;
	st->rs_dual_delay = (uint8_t)(s->dual_delay_ms / 100u + 1u);
	st->rs_bcast_step = (uint8_t)(s->bcast_step + 1u);
	settings_set_tones_off(st, s->tones_off);
	st->rs_stored = 1;
	st->roam_rssi_dbm = s->roam_rssi_dbm;
	st->roam_hyst_db = s->roam_hyst_db;
	st->roam_probe = s->roam_probe;
	st->roam_check_s = s->roam_check_s;
	st->roam_beacon_s = s->roam_beacon_s;
	st->roam_beacon_len_s = s->roam_beacon_len_s;
	st->roam_survey = s->roam_survey;
	st->rpt_beacon = (uint8_t)((s->rpt_beacon ? SETTINGS_RPT_BEACON : 0) |
				   ((s->sfr_rx << SETTINGS_RPT_SFR_RX_SHIFT) & SETTINGS_RPT_SFR_RX) |
				   ((s->sfr_cwid << SETTINGS_RPT_SFR_CWID_SHIFT) & SETTINGS_RPT_SFR_CWID));
	st->roam_stored = 1;
	settings_end(now_ms);
}

static void use_settings(radio_sm_t *sm, const radio_settings_t *s, uint32_t now_ms)
{
#if CONFIG_DMR
	bool reply_changed = s->reply_s != sm->set.reply_s || s->sfr_rx != sm->set.sfr_rx ||
		s->talk_permit != sm->set.talk_permit;	// the permit hold (permit_before_key)
#endif
	sm->set = *s;
	clamp_settings(&sm->set);
	if (sm->set.led_mode > RADIO_LED_OFF)
		sm->set.led_mode = RADIO_LED_NORMAL;
	if (sm->set.permit_style > RADIO_PERMIT_TRIPLE)
		sm->set.permit_style = RADIO_PERMIT_DEFAULT;
	outputs(sm);
	apply_tot(sm);
#if CONFIG_SCAN
	if (sm->scan.kind == SCAN_ZONE && sm->scan.cfg.dwell_ms != sm->set.zone_scan_dwell_ms) {
		// Tools' zone dwell takes effect on this stop too; all signal probe and hold times stay unchanged
		sm->scan.cfg.dwell_ms = sm->set.zone_scan_dwell_ms < sm->scan.cfg.settle_ms ? sm->scan.cfg.settle_ms :
					       sm->set.zone_scan_dwell_ms;
	}
#endif
#if CONFIG_DMR_ROAMING
	roam_cfg_t rc;
	roam_cfg_of(&sm->set, &rc);
	roam_set_cfg(&sm->roam, &rc);
#endif
	activity(sm, now_ms);
#if CONFIG_DMR
	if (reply_changed && sm->dmr_running) {
		dmr_configure(sm);	// the reply window, an SFR user's copies, the talk permit
	}
#endif
#if CONFIG_VOX
	if (sm->vox_keyed && sm->set.vox == RADIO_VOX_OFF) {
		sm->vox_keyed = false;
		sm->view.vox_keyed = false;
		ptt_release(sm, false, now_ms);
	}
#endif
	changed(sm);
}

// From radio_set_settings (the settings screen, the debug link): in effect at once, saved by the settings store
void radio_sm_set_settings(radio_sm_t *sm, const radio_settings_t *s, uint32_t now_ms)
{
	use_settings(sm, s, now_ms);
	tones_apply(&sm->set);	// a tone's key that is present holds against the change (codeplug-settings.md 5.2)
	radio_to_settings(&sm->set, now_ms);
}

// The codeplug changed underneath (an edit, a CPS write) or the preferences did: read them again, keep the zone and
// the channel if they still exist
#if CONFIG_ZONE_WRITE
// A zone added ahead of others or a zone deleted moves the indexes after it (zone_edit.h). Followed here: the zone in
// use (in the VFO too: the zone it goes back to) and dual watch's two channels. The saved roaming zones were moved by
// the zone write itself (zone_settle.c; a deleted one loses its flag) and the reload reads them. Returns the zone in
// use's index now; *gone: it was deleted, and the index is the zone that took its place
static uint16_t follow_zones(radio_sm_t *sm, bool *gone, uint32_t now_ms)
{
	uint32_t from = sm->zone_shifts, to = zone_edit_shifts();
	uint16_t zi = sm->view.zone_index, out;
	sm->zone_shifts = to;
	*gone = false;
	if (from == to) {
		return zi;
	}
	zone_map_t m = zone_edit_map(from, to, zi, &out);
	if (m != ZONE_MAP_LOST) {
		zi = out;
		*gone = m == ZONE_MAP_GONE;
	}
#if CONFIG_SCAN
	for (uint8_t i = 0; i < 2; i++) {
		if (!sm->dual[i].vfo && zone_edit_map(from, to, sm->dual[i].zone, &out) != ZONE_MAP_LOST) {
			sm->dual[i].zone = out;		// a deleted one: the UI finds its channel again or ends the watch
		}
	}
#endif
	(void)now_ms;
	return zi;
}

#if CONFIG_SCAN
// A checksum of the zone in use and its channel list: an edit of it ends a zone scan (its skips are by position)
static uint32_t zone_sum(const radio_sm_t *sm)
{
	uint32_t h = sm->have_channels ? 2166136261u ^ sm->zone.count : 0;
	for (uint16_t i = 0; sm->have_channels && i < sm->zone.count; i++) {
		h = (h ^ sm->zone.channels[i]) * 16777619u;
	}
	return h ^ sm->view.zone_index;
}
#endif
#endif

static void reload(radio_sm_t *sm, uint32_t now_ms)
{
	settings_t *st = &st_copy;
	roam_cancel(sm, now_ms);	// back to the site the search started from first
	settings_read(st);
#if CONFIG_DMR_ROAMING
	memcpy(sm->roam_zones, st->roam_zones, sizeof(sm->roam_zones));
	sm->roam_dirty = true;
#endif
	sm->reload_pending = false;
	sm->codeplug_serial = codeplug_serial();
	sm->view.source = codeplug_source();
#if CONFIG_DMR
	// The cached names may be gone or new now ("" is cached too): a contact added after its ID was heard or called
	// would otherwise stay a bare ID on the screens until it fell out of the cache
	memset(sm->lookups, 0, sizeof(sm->lookups));
	sm->lookup_next = 0;
#endif
	uint16_t number = sm->have_channels && sm->view.zone_pos < sm->zone.count ? sm->zone.channels[sm->view.zone_pos] : 0;
	bool vfo = sm->view.vfo;
	uint16_t zi = sm->view.zone_index, pos = sm->view.zone_pos;
#if CONFIG_ZONE_WRITE && CONFIG_SCAN
	uint32_t sum = zone_sum(sm);	// read by the zone scan check below
#endif
#if CONFIG_ZONE_WRITE
	bool gone;
	zi = follow_zones(sm, &gone, now_ms);
	if (gone) {
		// The zone in use was deleted: the zone that took its place (the last one when it was the last), on the
		// same channel when that zone holds it, else its first channel
		uint16_t n = codeplug_zone_count();
		zi = n > 0 && zi >= n ? (uint16_t)(n - 1u) : zi;
		pos = 0;
	}
	sm->view.zone_index = zi;
#endif
	load_own_id(sm);
	select_position(sm, zi, number, pos);
#if CONFIG_ZONE_WRITE && CONFIG_SCAN
	if (sm->scan.kind == SCAN_ZONE && zone_sum(sm) != sum) {
		scan_stop(sm, false, now_ms);
	}
#endif
	apply_prefs(sm, st);
	radio_settings_t rs;
	settings_to_radio(st, &rs);
	use_settings(sm, &rs, now_ms);
	kv_load(sm, now_ms);	// after the settings: the keys hold over the radio's own copies
#if CONFIG_RX_EXT
	// A VFO left in the receive range past the table, now off, goes back to a band the next time it is used
	if (sm->vfo_seeded && !board_in_band(sm->vfo_ch.rx_hz, false)) {
		sm->vfo_seeded = false;
	}
#if CONFIG_DUAL_WATCH
	if (sm->vfo_other.seeded && !board_in_band(sm->vfo_other.ch.rx_hz, false)) {
		sm->vfo_other.seeded = false;
	}
#endif
#endif
	if (vfo || !sm->have_channels) {
		if (VFO_AVAILABLE) {
			enter_vfo(sm, now_ms);
		} else {
			strcpy(sm->view.ch.name, "No channels");
			changed(sm);
		}
	} else {
		tune(sm, now_ms);
	}
}

#if CONFIG_NET_USRP
// A host transmission whose audio stopped coming ends here too: the network service's own watchdog doesn't run while
// the USB link isn't in network mode (a personality switch mid-transmission)
static void host_audio_watch(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->ptt || !sm->host_audio) {
		return;
	}
	uint32_t p = audio_mux_host_pushes();
	if (p != sm->host_pushes) {
		sm->host_pushes = p;
		sm->host_push_ms = now_ms;
	} else if ((now_ms - sm->host_push_ms) >= AUDIO_MUX_HOST_STALE_MS) {
		ptt_release(sm, false, now_ms);
	}
}

#endif
#if CONFIG_BEEP || CONFIG_DMR || CONFIG_P25   // its only users; without them, it would be unused (a warning)
// The PCM stream the radio's own users (beeps, DMR voice) take: the board's, shared with a host audio session
static const hal_audio_t *pcm_audio(void)
{
#if CONFIG_NET_USRP || CONFIG_APRS_RX
	return audio_mux_wrap(board.audio);
#else
	return board.audio;
#endif
}
#endif

void radio_sm_init(radio_sm_t *sm, uint32_t now_ms)
{
	settings_t st;
	settings_read(&st);	// a zone add or delete a power cut interrupted is settled first (radio_core_start)
#if CONFIG_DIGITAL_RX_TRIM
	digital_rx_trim_set(st.digital_rx_trim);
#endif
#if CONFIG_POSITION
	position_init();
	position_load(&st);
#endif

	memset(sm, 0, sizeof(*sm));
#if CONFIG_FIRE_TONES
	sm->fire_ch = 0xFFFFu;	// nothing loaded: the first poll reads the channel's departments
#endif
#if CONFIG_CW
	sm->view.cw.wpm = MORSE_WPM_DEFAULT;
	sm->view.cw.pitch_hz = MORSE_TONE_HZ_DEFAULT;
#endif
	sm->audio_out = -1;
	sm->green_out = -1;
#if CONFIG_BCAST_FM
	sm->bcast_audio_out = -1;
	sm->bcast_volume_out = -1;
#endif
	sm->red_out = -1;
#if CONFIG_DUAL_WATCH
	sm->rx2_audio_out = -1;
#endif
	sm->volume_sent = -1;
	sm->vol_step = RADIO_VOLUME_DEFAULT;
	sm->vol_override = -1;
	sm->knob_seen = -1;
	sm->vol_hold = false;
	sm->view.volume = -1;
	sm->view.volume_knob = -1;
	sm->view.volume_override = -1;
	sm->view.volume_step = RADIO_VOLUME_DEFAULT;
	sm->base_squelch = RADIO_SQUELCH_DEFAULT;
	sm->view.squelch = RADIO_SQUELCH_DEFAULT;
	settings_to_radio(&st, &sm->set);	// as saved (docs/spec/settings-store.md 3)
#if CONFIG_DMR
	sm->dmr_killed = (st.t3_kill & SETTINGS_T3_KILLED) != 0;	// a kill holds in a build without trunking too
	sm->view.dmr.killed = sm->dmr_killed;
#endif
#if CONFIG_DMR_TRUNK
	t3m.killed = false;	// a start: the kill is the settings' (dmr_killed) from here on
#endif
#if CONFIG_DMR_ROAMING
	roam_cfg_t rc;
	roam_cfg_of(&sm->set, &rc);
	roam_init(&sm->roam, &rc);
	memcpy(sm->roam_zones, st.roam_zones, sizeof(sm->roam_zones));
	sm->roam_dirty = true;
#endif
	sm->view.tot_s = sm->set.tot_s;
	sm->activity_ms = now_ms;
	batt_init(&sm->batt);
#if CONFIG_BEEP
	beep_init(pcm_audio());
#endif
#if CONFIG_DSTAR
	radio_dstar_init(pcm_audio());
#endif
	step_update(sm);
	sm->view.source = codeplug_source();
	sm->codeplug_serial = codeplug_serial();
#if CONFIG_ZONE_WRITE
	sm->zone_shifts = zone_edit_shifts();
#endif

#if CONFIG_DUAL_WATCH
	vfo_defaults(&sm->vfo_ch);	// the second VFO first, then moved to vfo_other
	restore_vfo(sm, &st, 1);
	sm->vfo_other = (radio_vfo_t){ sm->vfo_ch, sm->vfo_seeded, sm->vfo_talk_id, sm->vfo_talk_private };
	sm->vfo_seeded = false;
	sm->vfo_talk_id = 0;
	sm->vfo_talk_private = false;
#endif
	vfo_defaults(&sm->vfo_ch);
	restore_vfo(sm, &st, 0);
#if CONFIG_DUAL_WATCH
	vfo_use(sm, st.vfo_index);
#endif

	sm->board_mode = RADIO_MODE_FM;
	board.radio->set_mode(RADIO_MODE_FM);

#if CONFIG_DMR
	sm->codec = board.vocoder != NULL && board.vocoder->present != NULL && board.vocoder->present();
	sm->view.dmr.codec = sm->codec;
	sm->hs_power = default_power();
	dmr_call_init(board.dmr);	// board.dmr NULL: DMR channels receive nothing and refuse PTT
	ambeVoiceInit(pcm_audio(), board.vocoder);
#if CONFIG_DMR_REPLAY
	ambeVoiceReplayInit(board.dmr_replay);
	dmr_call_set_voice(ambeVoiceDmrSink(), ambeVoiceSource());
#else
	dmr_call_set_voice(ambeVoiceSink(), ambeVoiceSource());
#endif
#if CONFIG_BEEP
	ambeVoiceSetMixer(beep_mix);	// beeps while the voice stream owns the PCM audio
#endif
#if CONFIG_DMR_DATA_CORE
	data_init(sm);
#endif
#endif
#if CONFIG_NXDN
	radio_nxdn_init();
#endif
#if CONFIG_YSF
	radio_ysf_init();
#endif
#if CONFIG_M17
	radio_m17_init(pcm_audio());
#if CONFIG_BEEP
	m17VoiceSetMixer(beep_mix);
#endif
#endif
#if CONFIG_P25
	radio_p25_init(pcm_audio());
#if CONFIG_IMBE && CONFIG_BEEP
	p25VoiceSetMixer(beep_mix);
#endif
#endif

	kv_load(sm, now_ms);

	// The saved zone and channel; else zone 0 and its first channel; if zone 0 has none, the first zone that has one
	load_own_id(sm);
	select_position(sm, st.zone_index, st.channel, st.zone_pos);
	apply_prefs(sm, &st);
#if CONFIG_DMR
	sm->hs_power = default_power();
#endif
	if (!sm->have_channels || (st.vfo && VFO_AVAILABLE)) {
		if (VFO_AVAILABLE) {
			enter_vfo(sm, now_ms);
		} else {
			strcpy(sm->view.ch.name, "No channels");	// built without a VFO and nothing programmed: nothing to tune
		}
	} else {
		tune(sm, now_ms);
	}
	sm->rssi_published = sm->view.rssi_dbm;
#if CONFIG_APRS
	aprs_init(now_ms);
#endif
}


#if CONFIG_FM_TX_TONES
// The 1750 Hz burst: on keys up (FM channel, the usual TX checks) if not transmitting yet
static void tone_burst(radio_sm_t *sm, bool on, uint32_t max_ms, uint32_t now_ms)
{
	if (on) {
		if (sm->view.tone_burst) {
			return;
		}
		sm->burst_timed = sm->burst_held = sm->burst_key_owned = false;
		sm->burst_ms = sm->burst_end_ms = 0;
		if (sm->view.ch.mode != RADIO_MODE_FM || sm->hotspot || board.radio->tx_tone == NULL) {
			beep(sm, BEEP_ERROR);
			return;
		}
		if (sm->view.state != RS_TX || !sm->ptt) {
			ptt_down(sm, now_ms);
			sm->burst_keyed = sm->ptt;	// held by the burst, even when refused (the deny shows until release)
			if (sm->view.state != RS_TX) {
				return;
			}
		}
		roger_cancel(sm);
		dtmf_cancel(sm, now_ms);
#if CONFIG_MDC1200
		mdc_cancel(sm);		// the burst has the transmitter: no ID before or over it
#endif
#if CONFIG_DTMF_PTTID
		pid_cancel(sm);
#endif
		if (tx_tone(RADIO_BURST_HZ)) {
			sm->view.tone_burst = true;
			sm->burst_end_ms = max_ms != 0 ? (now_ms + max_ms) | 1u : 0;	// | 1: never 0, "no limit"
			changed(sm);
		} else {
			beep(sm, BEEP_ERROR);
			if (sm->burst_keyed) {
				ptt_release(sm, false, now_ms);
			}
		}
		return;
	}
	sm->burst_timed = sm->burst_held = sm->burst_key_owned = false;
	sm->burst_ms = sm->burst_end_ms = 0;
	if (sm->view.tone_burst) {
		tx_tone(0);
		sm->view.tone_burst = false;
		changed(sm);
	}
	if (sm->burst_keyed) {
		sm->burst_keyed = false;
		ptt_release(sm, false, now_ms);
	}
}
#endif

#if CONFIG_FM_TX_TONES
// A channel with its tone burst on (channel_t.tone_burst): each PTT key-up opens with one timed burst, as the Tone
// burst key pressed during PTT does; the microphone follows. Nothing on a channel or board that can't send it
static void channel_burst(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->view.ch.tone_burst || sm->view.vfo || sm->view.ch.mode != RADIO_MODE_FM || sm->hotspot || sm->host_audio ||
	    board.radio->tx_tone == NULL || sm->view.state != RS_TX || sm->view.tone_burst) {
		return;
	}
	tone_burst(sm, true, 0, now_ms);
	sm->burst_timed = sm->view.tone_burst;
	sm->burst_held = false;
	sm->burst_ms = sm->burst_timed ? now_ms : 0;
}
#endif

#if RADIO_SELCALL
#define RADIO_SEL_SETTLE_MS		150u	// key-up to the first tone, however short the lead-in set
#define RADIO_SEL_SETTLE_TONE_MS	300u	// ... with a sub-audio tone: the receivers' squelch opens first
#define RADIO_SEL_DENY_MS		1500u	// a refused call shows why this long

// RREQ_SELCALL: key up and send a call. Refused while the radio is busy with something the call would cut
static void sel_start(radio_sm_t *sm, uint32_t digits, uint32_t rx_hz, uint32_t now_ms)
{
	char id[CCIR_ID_LEN + 1];
	for (unsigned i = 0; i < CCIR_ID_LEN; i++) {
		uint32_t d = digits >> (4u * (CCIR_ID_LEN - 1u - i)) & 0xFu;
		id[i] = d == 10u ? 'A' : (char)('0' + d);
	}
	id[CCIR_ID_LEN] = '\0';
	bool ok = sm->view.ch.sel_ccir && sm->view.ch.rx_hz == rx_hz && !sm->ptt && !sm->hotspot && !sm->standby &&
		  sm->view.state != RS_TX && sm->sel_phase == SEL_OFF && board.radio->tx_tone != NULL &&
		  ccir_encode(id, sm->sel_sym);
#if CONFIG_SCAN
	ok = ok && !scan_on(&sm->scan);
#if CONFIG_DUAL_WATCH
	ok = ok && (!dual_running(sm) || dual_here(sm, sm->dual_sel));	// PTT would go to the other channel
#endif
#endif
	if (!ok) {
		beep(sm, BEEP_ERROR);
		return;
	}
	ptt_down(sm, now_ms);
	if (!sm->ptt) {
		return;
	}
	sm->sel_keyed = true;
	sm->sel_phase = SEL_WAIT;
	sm->sel_ms = now_ms;
#if CONFIG_DTMF
	memcpy(sm->view.dtmf_digits, id, sizeof(id));	// the TX screen shows who is called
#endif
	changed(sm);
}

// Every tick while a call goes out: a silent carrier for the lead-in, then the five tones with no gap between them.
// Each tone's end is counted from the first one's start, so the ticks' jitter doesn't add up
static void sel_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->sel_phase == SEL_OFF) {
		return;
	}
	if (sm->view.state != RS_TX) {
		bool wait = sm->ptt && sm->view.state == RS_TX_DENIED && now_ms - sm->sel_ms < RADIO_SEL_DENY_MS;
#if CONFIG_FM && CONFIG_BEEP
		wait = wait || (sm->ptt && sm->fm_permit_ms != 0);	// the talk permit plays: it keys next
#endif
		if (wait) {
			return;
		}
		bool keyed = sm->sel_keyed;
		sm->sel_phase = SEL_OFF;
		sm->sel_keyed = false;
		if (keyed) {
			ptt_release(sm, false, now_ms);
		}
		return;
	}
	const ccir_cfg_t *c = ccir_cfg();
	if (sm->sel_phase == SEL_WAIT) {
		// On the air: the generator takes the transmitter from the microphone, keyed off, so the lead-in is a silent
		// carrier. A board that can't key it off sends the microphone until the first tone
		roger_cancel(sm);
		if (board.radio->tx_tone_key != NULL && (!tx_tone(ccir_hz(sm->sel_sym[0])) || !board.radio->tx_tone_key(false))) {
			tx_tone(0);
			sm->sel_phase = SEL_OFF;
			sm->sel_keyed = false;
			beep(sm, BEEP_ERROR);
			ptt_release(sm, false, now_ms);
			return;
		}
		sm->sel_phase = SEL_LEAD;
	}
	if (sm->sel_phase == SEL_LEAD) {
		uint32_t wait = sm->view.ch.tx_tone.type != TONE_NONE ? RADIO_SEL_SETTLE_TONE_MS : RADIO_SEL_SETTLE_MS;
		if (now_ms - sm->tx_start_ms < (c->lead_ms > wait ? c->lead_ms : wait)) {
			return;
		}
		sm->sel_phase = SEL_TONES;
		sm->sel_i = 0;
		sm->sel_ms = now_ms;
		tx_tone(ccir_hz(sm->sel_sym[0]));
		return;
	}
	if (now_ms - sm->sel_ms < (sm->sel_i + 1u) * c->tone_ms) {
		return;
	}
	if (++sm->sel_i < CCIR_ID_LEN) {
		tx_tone(ccir_hz(sm->sel_sym[sm->sel_i]));
		if (now_ms - sm->sel_ms >= (sm->sel_i + 1u) * c->tone_ms) {
			sm->sel_ms = now_ms - (uint32_t)sm->sel_i * c->tone_ms;	// a late tick: no tone is cut short
		}
		return;
	}
	bool keyed = sm->sel_keyed;
	sel_cancel(sm);
	if (keyed) {
		ptt_release(sm, false, now_ms);
	}
}
#endif

radio_talkaround_t radio_talkaround_check(const radio_view_t *v)
{
	const channel_t *ch = &v->ch;
	if (v->state == RS_TX || v->state == RS_TX_DENIED || v->scan != 0 || v->hotspot) {
		return RADIO_TALKAROUND_BUSY;
	}
	if (codeplug_kind_trunked(ch->kind)) {
		return RADIO_TALKAROUND_TRUNKED;
	}
#if CONFIG_DMR_TRUNK
	if (v->t3.sys != 0) {
		return RADIO_TALKAROUND_TRUNKED;	// its fallback channel too: the radio still looks for the system
	}
#endif
#if CONFIG_NXDN
	if (ch->mode == RADIO_MODE_NXDN && radio_nxdn_trunked()) {
		return RADIO_TALKAROUND_TRUNKED;
	}
#endif
	if (ch->rx_only || v->am || v->bcast) {
		return RADIO_TALKAROUND_RX_ONLY;
	}
	return ch->tx_hz == 0 || ch->tx_hz == ch->rx_hz || ch->dmo ? RADIO_TALKAROUND_SIMPLEX : RADIO_TALKAROUND_OK;
}

// Talkaround on or off. The view's channel is what every mode keys on, so its transmit frequency and direct mode are
// all it takes; tune() sets the digital engines up again (DMR direct sync, P25 status symbols)
static void talkaround_set(radio_sm_t *sm, bool on, uint32_t now_ms)
{
	if (on == sm->view.talkaround || (on && radio_talkaround_check(&sm->view) != RADIO_TALKAROUND_OK)) {
		return;
	}
	if (on) {
		sm->ta_tx_hz = sm->view.ch.tx_hz;
		sm->ta_dmo = sm->view.ch.dmo;
	}
	sm->view.ch.tx_hz = on ? sm->view.ch.rx_hz : sm->ta_tx_hz;
	sm->view.ch.dmo = on || sm->ta_dmo;
	sm->view.talkaround = on;
	tune(sm, now_ms);
	changed(sm);
}

// A request that changes what the receiver is tuned to ends a scan first (it stays where it is)
static bool retunes(uint8_t type)
{
	switch (type) {
	case RREQ_CH_STEP: case RREQ_ZONE_POS: case RREQ_ZONE: case RREQ_VFO: case RREQ_VFO_STEP: case RREQ_VFO_SET:
	case RREQ_VFO_TX: case RREQ_BANDWIDTH: case RREQ_TONE: case RREQ_MODE: case RREQ_DMR_TS: case RREQ_DMR_CC: case RREQ_VFO_COPY:
	case RREQ_VFO_SFR:
		return true;
	default:
		return false;
	}
}

// Soft off (radio_req_standby): auto power off couldn't cut the supply, so the radio goes quiet instead of
// nagging every period — the receiver asleep, the speaker off, no transmission. The GPS module is the UI's (it
// switches it off on entry, back on wake). Waking tunes back and restarts the modem's receive, as the trunked
// power save does (t3_rx_sleep)
static void standby_set(radio_sm_t *sm, bool on)
{
	if (on == sm->standby)
		return;
	sm->standby = on;
	if (on) {
		if (board.radio->rx_sleep != NULL)
			board.radio->rx_sleep(true);
		if (board.radio->audio != NULL)
			board.radio->audio(false);
		sm->view.rx_sleeping = true;
		changed(sm);
		return;
	}
	if (board.radio->rx_sleep != NULL)
		board.radio->rx_sleep(false);
#if CONFIG_DMR
	if (sm->dmr_running && board.dmr != NULL)
		board.dmr->rx_restart();
#endif
	sm->view.rx_sleeping = false;
	changed(sm);
}

static void set_subtone(radio_sm_t *sm, uint32_t arg, bool busy, uint32_t now_ms)
{
	uint8_t which = (uint8_t)((arg >> 24) & 3u);
	subtone_t t = { (uint8_t)((arg >> 16) & 0xFFu), (uint16_t)arg };
	if (t.type == TONE_NONE) {
		t.value = 0;
	}
	if (busy || sm->view.ch.mode != RADIO_MODE_FM || which == 0 || !tones_valid(&t)) {
		return;
	}
	bool rx_changed = (which & RADIO_TONE_RX) && !same_tone(&t, &sm->view.ch.rx_tone);
	bool tx_changed = (which & RADIO_TONE_TX) && !same_tone(&t, &sm->view.ch.tx_tone);
	if (which & RADIO_TONE_TX) {
		sm->view.ch.tx_tone = t;
	}
	if (which & RADIO_TONE_RX) {
		sm->view.ch.rx_tone = t;
	}
	if (sm->view.vfo) {
		sm->vfo_ch.tx_tone = sm->view.ch.tx_tone;
		sm->vfo_ch.rx_tone = sm->view.ch.rx_tone;
	}
	set_temporary(sm);
	if (rx_changed) {
		tune(sm, now_ms);	// the receiver's tone detector
	} else if (tx_changed) {
		changed(sm);		// used on the next PTT
	}
}

#if CONFIG_TONE_SCAN
static void tone_scan_request(radio_sm_t *sm, int32_t cmd, bool busy, uint32_t now_ms)
{
	if (cmd == RADIO_TSCAN_CANCEL) {
		tone_scan_end(sm, RADIO_TSCAN_IDLE);
		return;
	}
	if (busy || sm->ptt || sm->standby || sm->view.monitor || sm->view.ch.mode != RADIO_MODE_FM ||
	    sm->view.am || sm->view.bcast || parked(&sm->view.ch) || board.radio->rx_tone_test == NULL)
		return;
#if CONFIG_SCAN
	if (scan_on(&sm->scan))
		return;
#endif
	if (cmd == RADIO_TSCAN_APPLY) {
		if (sm->view.tone_scan_phase == RADIO_TSCAN_FOUND) {
			uint32_t arg = (uint32_t)radio_tone_arg(RADIO_TONE_RX, sm->view.tone_scan_tone);
			tone_scan_end(sm, RADIO_TSCAN_IDLE);
			set_subtone(sm, arg, false, now_ms);
		}
		return;
	}
	if (cmd != RADIO_TSCAN_CTCSS && cmd != RADIO_TSCAN_DCS)
		return;
	tone_scan_end(sm, RADIO_TSCAN_IDLE);
	end_reception(sm, now_ms);
	sm->tone_scan_dcs = cmd == RADIO_TSCAN_DCS;
	sm->tone_trial = sm->tone_scan_dcs ? TONES_CTCSS_COUNT + 1u : 1u;
	sm->tone_scan_ms = now_ms;
	sm->tone_matches = 0;
	sm->view.tone_scan_phase = RADIO_TSCAN_WAIT;
	outputs(sm);
	changed(sm);
}
#endif

#if CONFIG_DMR_REPLAY
static bool replay_idle(const radio_sm_t *sm, uint32_t now_ms)
{
	uint32_t heard_ms;
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF)
		return false;
#endif
	if (sm->ptt || sm->hotspot || sm->standby || sm->view.state != RS_IDLE || sm->view.scan != 0)
		return false;
#if CONFIG_NXDN
	if (sm->view.ch.mode == RADIO_MODE_NXDN)
		return radio_nxdn_running() && !(sm->view.nxdn.flags & RADIO_NXDN_RX);
#endif
	return sm->dmr_running && sm->view.dmr.state == RDMR_IDLE &&
	       (!dmr_call_last_activity(&heard_ms) || now_ms - heard_ms >= 150u);
}

static bool replay_carrier(const radio_sm_t *sm, const radio_status_t *status)
{
	uint8_t squelch = sm->view.squelch ? sm->view.squelch : RADIO_SQUELCH_DEFAULT;
	return carrier_heard(sm, status->noise) ||
	       (status->rssi_dbm != 0 && status->rssi_dbm > RADIO_DMR_SQL_L1_DBM + (squelch - 1) * RADIO_SQL_DB_PER_STEP);
}

static void replay_publish(radio_sm_t *sm)
{
	uint8_t flags = ambeVoiceReplayFlags();
	bool enabled = (flags & AMBE_REPLAY_ENABLED) != 0, ready = (flags & AMBE_REPLAY_READY) != 0;
	bool playing = (flags & AMBE_REPLAY_PLAYING) != 0;
	if (sm->view.dmr.replay_enabled != enabled || sm->view.dmr.replay_ready != ready ||
	    sm->view.dmr.replay_playing != playing) {
		sm->view.dmr.replay_enabled = enabled;
		sm->view.dmr.replay_ready = ready;
		sm->view.dmr.replay_playing = playing;
		changed(sm);
	}
}

static void replay_request(radio_sm_t *sm, int32_t cmd, uint32_t now_ms)
{
	if (cmd == RADIO_DMR_REPLAY_OFF || cmd == RADIO_DMR_REPLAY_ON) {
		ambeVoiceReplayEnable(cmd == RADIO_DMR_REPLAY_ON && sm->codec);
	} else if (cmd == RADIO_DMR_REPLAY_PLAY) {
		if (ambeVoiceReplayFlags() & AMBE_REPLAY_PLAYING) {
			ambeVoiceReplayCancel();
		} else if (replay_idle(sm, now_ms) && !sm->view.rx_sleeping) {
			radio_status_t st;
			board.radio->status(&st);
			if (!replay_carrier(sm, &st))
				ambeVoiceReplayStart(sm->view.ch.mode == RADIO_MODE_NXDN);
		}
	}
	replay_publish(sm);
}
#endif

#if CONFIG_MONITOR_SCAN
// The FD6818 reports the tuned channel's RSSI. A fast raster pass only dwells
// for protocol decoding after that RSSI crosses the user's threshold.
#define MONITOR_SETTLE_MS	25u
#define MONITOR_DWELL_MS	75u
#define MONITOR_ANALOG_MS	150u
#define AUTO_THRESHOLD_DBM	(-125)	// AUTO tries the modes from here up, or on a quiet discriminator
#define AUTO_DMR_PROBE_MS	660u

typedef struct {
	uint8_t mode, channel_mode, variant;
	uint16_t ms;
} monitor_probe_t;

static const monitor_probe_t monitor_probes[] = {
#if CONFIG_DMR
	{ MC_DMR, RADIO_MODE_DMR, VFO_VARIANT_FIRST, 1200 },
	{ MC_DMR, RADIO_MODE_DMR, VFO_VARIANT_SECOND, 660 },
#endif
#if CONFIG_P25
	{ MC_P25, RADIO_MODE_P25, 0, 420 },
#endif
#if CONFIG_NXDN
	{ MC_NXDN48, RADIO_MODE_NXDN, VFO_VARIANT_FIRST, 280 },
	{ MC_NXDN96, RADIO_MODE_NXDN, VFO_VARIANT_SECOND, 240 },
	{ MC_DPMR, RADIO_MODE_NXDN, 0, 360 },
#endif
#if CONFIG_YSF
	{ MC_YSF, RADIO_MODE_YSF, VFO_VARIANT_FIRST << 2, 240 },
	{ MC_YSF, RADIO_MODE_YSF, VFO_VARIANT_SECOND << 2, 240 },
#endif
#if CONFIG_M17
	{ MC_M17, RADIO_MODE_M17, 0, 260 },
#endif
#if CONFIG_DSTAR
	{ MC_DSTAR, RADIO_MODE_DSTAR, 0, 660 },
#endif
#if CONFIG_CW
	{ MC_CW, RADIO_MODE_FM, 0, 0 },
#endif
	{ MC_FM, RADIO_MODE_FM, 0, MONITOR_ANALOG_MS },
};
#define MONITOR_PROBES (sizeof monitor_probes / sizeof *monitor_probes)

static uint16_t monitor_probe_wait(const radio_sm_t *sm, const monitor_probe_t *p)
{
#if CONFIG_CW
	if (p->mode == MC_CW)
		return (uint16_t)(65u * mc_unit_ms(sm->monitor_wpm));
#else
	(void)sm;
#endif
	return p->ms;
}

// How long a profile is tried. AUTO leaves DMR early while its decoder hears no burst at all
static uint16_t monitor_probe_limit(const radio_sm_t *sm, const monitor_probe_t *probe)
{
	uint16_t wait = monitor_probe_wait(sm, probe);
#if CONFIG_DMR
	uint32_t last;
	if (sm->monitor_session.scan.cfg.auto_digital && probe->mode == MC_DMR && wait > AUTO_DMR_PROBE_MS &&
	    (!dmr_call_last_activity(&last) || (int32_t)(last - sm->monitor_probe_ms) < 0))
		return AUTO_DMR_PROBE_MS;
#endif
	return wait;
}

static bool auto_carrier(const radio_status_t *st)
{
	return st->carrier || st->noise < RADIO_SQL_OPEN_L1 - 12;
}

static bool monitor_allowed(uint32_t hz, void *ctx)
{
	(void)ctx;
	return board_in_band(hz, false) && board_tx_band(hz) >= 0 &&
	       !board_manual_fm_tx_only(hz) && !radio_listen_band(hz);
}

static uint32_t monitor_first(const struct mc_cfg *cfg, uint32_t from)
{
	uint32_t result = 0;
	for (uint8_t i = 0; i < board_band_count(); i++) {
		const band_t *band = &board.bands[i];
		if (!band->tx || band == board.manual_fm_tx_band)
			continue;
		uint32_t lo = band->lo_hz > from ? band->lo_hz : from;
		uint32_t hi = band->hi_hz < cfg->hi ? band->hi_hz : cfg->hi;
		if (lo > hi)
			continue;
		uint32_t rem = (lo - cfg->lo) % cfg->step;
		uint32_t bump = rem ? cfg->step - rem : 0;
		if (bump <= hi - lo && monitor_allowed(lo + bump, NULL) &&
		    (!result || lo + bump < result))
			result = lo + bump;
	}
	return result;
}

static uint32_t monitor_next(uint32_t old, const struct mc_cfg *cfg, void *ctx)
{
	(void)ctx;
	uint32_t following = 0;
	if (old >= cfg->lo && old <= cfg->hi && cfg->step <= cfg->hi - old)
		following = monitor_first(cfg, old + cfg->step);
	return following ? following : monitor_first(cfg, cfg->lo);
}

static bool monitor_mode_ready(const monitor_probe_t *p)
{
	switch (p->mode) {
#if CONFIG_DMR
	case MC_DMR: return board.dmr != NULL;
#endif
#if CONFIG_P25
	case MC_P25: return p25_ok();
#endif
#if CONFIG_NXDN
	case MC_DPMR: return radio_nxdn_receives(&(channel_t){ .kind = CODEPLUG_KIND_DPMR }, 0);
	case MC_NXDN48:
	case MC_NXDN96: return (radio_nxdn_fit(p->mode == MC_NXDN96) & AIR_FIT_RX) != 0;
#endif
#if CONFIG_YSF
	case MC_YSF: return (radio_ysf_fit(p->variant == (VFO_VARIANT_SECOND << 2)) & AIR_FIT_RX) != 0;
#endif
#if CONFIG_M17
	case MC_M17: return m17_ok();
#endif
#if CONFIG_DSTAR
	case MC_DSTAR: return dstar_ok();
#endif
#if CONFIG_CW
	case MC_CW: return true;
#endif
	case MC_FM: return true;
	default: return false;
	}
}

static void monitor_metadata_clear(radio_monitor_view_t *v)
{
	v->control = false;
	v->voice_hz = v->source_id = 0;
	v->network = UINT32_MAX;
	v->system_id = v->site = v->missing = UINT16_MAX;
	v->id = UINT16_MAX;
	v->cc = UINT8_MAX;
	v->ts = 0;
	v->tg = UINT32_MAX;
	v->narrow = false;
	v->dmr_control = MONITOR_DMR_NO_CONTROL;
	v->source[0] = '\0';
}

static void monitor_view_update(radio_sm_t *sm)
{
	const struct mc_session *s = &sm->monitor_session;
	const struct mc_scan *scan = &s->scan;
	radio_monitor_view_t *v = &sm->view.monitor_scan;
	v->state = scan->state;
	v->mode = scan->mode;
	v->hz = s->owns_rx ? scan->hz : 0;
	v->restore_fault = s->restore_fault;
	v->auto_digital = s->owns_rx && scan->cfg.auto_digital;
	if (scan->peak > -160)
		v->rssi_dbm = scan->peak;
	changed(sm);
}

static bool monitor_acquire(void *ctx)
{
	radio_sm_t *sm = ctx;
#if CONFIG_CW
	if (sm->view.cw.active || sm->view.cw.preview || sm->view.cw.key_armed || sm->view.cw.rf_tx || sm->cw_audio_guard)
		return false;
#endif
	if (sm->view.state != RS_IDLE || sm->ptt || sm->hotspot || sm->standby || sm->power_off_req ||
	    BENCH_HELD(sm) || radio_listen_band(sm->view.ch.rx_hz) || board.radio->monitor_rx_only == NULL)
		return false;
#if CONFIG_CW
	if (sm->view.cw.active || sm->view.cw.preview || sm->view.cw.key_armed)
		return false;
#endif
#if CONFIG_SCAN
	if (scan_on(&sm->scan))
		return false;
#endif
#if CONFIG_DMR
	if (sm->dmr_keyed || sm->sfr_rpt || sm->view.dmr.state != RDMR_IDLE || sm->view.dmr.reply_active)
		return false;
#endif
#if CONFIG_DMR_TRUNK
	if (sm->t3_on)
		return false;
#endif
#if AIR_TRUNK
	if (trunk_ops() != NULL)
		return false;
#endif
#if CONFIG_AIR
	if (sm->air_tx || sm->air_permit_ms)
		return false;
#endif
#if CONFIG_FM && CONFIG_BEEP
	if (sm->fm_permit_ms)
		return false;
#endif
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF)
		return false;
#endif
#if CONFIG_DMR_ROAMING
	// The roaming receiver may already be visiting a channel owned by its search.
	if (roam_searching(&sm->roam))
		return false;
#endif
	if (!board.radio->monitor_rx_only(true))
		return false;

	sm->monitor_saved_ch = sm->view.ch;
	sm->monitor_saved_number = sm->view.channel_number;
	sm->monitor_saved_vfo = sm->view.vfo;
	sm->monitor_saved_open = sm->view.monitor;
#if CONFIG_DMR
	sm->monitor_saved_hear_all = sm->hear_all_latch;
	sm->monitor_saved_manual = sm->manual;
	sm->monitor_saved_one_shot = sm->one_shot;
#endif
	sm->view.vfo = false;
	sm->view.channel_number = 0;
#if CONFIG_APRS_RX
	aprs_rx_stop();
#endif
#if RADIO_MDC_RX
	mdc_rx_stop(sm);
#endif
	return true;
}

#if CONFIG_DMR_TRUNK
static void auto_t3_stop(radio_sm_t *sm);
#endif
static bool monitor_restore(void *ctx)
{
	radio_sm_t *sm = ctx;
#if CONFIG_DMR
	dmr_call_set_rx_tap(NULL, NULL);
#if CONFIG_DMR_TRUNK
	auto_t3_stop(sm);
#endif
#endif
	dmr_end(sm);
	sm->view.ch = sm->monitor_saved_ch;
	sm->view.channel_number = sm->monitor_saved_number;
	sm->view.vfo = sm->monitor_saved_vfo;
	sm->view.monitor = sm->monitor_saved_open;
#if CONFIG_DMR
	sm->hear_all_latch = sm->monitor_saved_hear_all;
	sm->manual = sm->monitor_saved_manual;
	sm->one_shot = sm->monitor_saved_one_shot;
#endif
	return tune(sm, sm->monitor_clock);
}

static void monitor_release(void *ctx)
{
	radio_sm_t *sm = ctx;
	(void)board.radio->monitor_rx_only(false);
	activity(sm, sm->monitor_clock);
}

#if CONFIG_DMR
#if CONFIG_DMR_TRUNK
static void auto_t3_begin(radio_sm_t *sm, uint32_t hz, uint8_t cc, uint32_t now)
{
	bool matched = false;
	for (uint8_t n = 0; n < CODEPLUG_SYSTEMS_RUN && !matched; ++n) {
		if (radio_t3_load(n, &t3s)) {
			for (unsigned i = 0; i < t3s.cfg.nctrl; ++i)
				if (t3s.cfg.ctrl[i].rx_hz == hz) {
					matched = true;
					break;
				}
		}
	}
	if (!matched)
		radio_t3_reset(&t3s);
	// Retain a matching manual frequency table, never its subscriber or access settings.
	t3_plan_t plan = t3s.cfg.plan;
	memset(&t3s.cfg, 0, sizeof t3s.cfg);
	t3s.cfg.plan = plan;
	t3s.cfg.plan.learn = true;
	t3s.cfg.opts = T3_OPT_LISTEN_ONLY | T3_OPT_LEARN_SYSCODE | T3_OPT_MONITOR;
	t3s.cfg.auth.category = T3_PAR_A;
	t3s.cfg.ctrl[0] = (t3_chan_t){ .rx_hz = hz, .cc = cc };
	t3s.cfg.nctrl = 1;
	t3s.cc = cc;
	radio_t3_fix(&t3s);
	t3_ms_start(&t3m, &t3s.cfg, now);
	sm->t3_on = true;
	sm->t3_both = true;
}

static void auto_t3_stop(radio_sm_t *sm)
{
	if (sm->monitor_session.scan.cfg.auto_digital && sm->t3_on) {
		t3_ms_stop(&t3m);
		sm->t3_on = sm->t3_both = false;
	}
}

static void auto_t3_poll(radio_sm_t *sm, uint32_t now)
{
	t3_act_t action;
	while (t3_ms_poll(&t3m, now, &action)) {
		if (action.type == T3_ACT_TUNE && board_in_band(action.chan.rx_hz, false) &&
		    !radio_listen_band(action.chan.rx_hz))
			t3_retune(sm, &action.chan, action.slot, now);
	}
	radio_monitor_view_t *v = &sm->view.monitor_scan;
	v->control = t3m.confirmed;
	if (t3m.confirmed) {
		t3_syscode_t sys;
		t3_syscode_split(t3m.syscode, &sys);
		v->network = sys.net;
		v->site = sys.site;
		v->system_id = t3m.syscode;
		v->cc = t3s.cc;
	}
	v->voice_hz = t3m.state == T3_FOLLOW ? t3m.tuned.rx_hz : 0;
	if (v->voice_hz) {
		v->tg = t3m.call.dst;
		v->source_id = t3m.call.src;
		v->ts = t3m.call.slot;
	}
	v->missing = t3m.st.unmapped ? t3m.st.last_unmapped : UINT16_MAX;
}
#endif

// RX-only monitor tap. Ordinary voice still goes through the call receiver.
static bool monitor_control_burst(const dmr_burst_t *b, uint32_t now_ms, void *ctx)
{
	radio_sm_t *owner = ctx;
	if (owner->view.monitor_scan.auto_digital && b->kind == DMR_BURST_VOICE_LC_HEADER &&
	    b->sync != DMR_SYNC_NONE) {
		uint8_t lc[DMR_LC_BYTES];
		bool valid = b->len >= DMR_LC_FULL_BYTES ?
			dmr_lc_decode_full(b->payload, DMR_RS_MASK_VOICE_HEADER, lc) >= 0 && dmr_lc_is_voice(lc) :
			b->crc_ok && b->lc_valid && dmr_lc_is_voice(b->lc);
		if (valid) {
			owner->auto_voice_header = true;
			owner->auto_evidence_ms = now_ms;
		}
	}
#if CONFIG_DMR_TRUNK
	if (owner->view.monitor_scan.auto_digital && owner->t3_on && b->sync != DMR_SYNC_NONE &&
	    (b->ts == 1 || b->ts == 2)) {
		t3_ms_activity(&t3m, now_ms, (uint8_t)b->ts);
		if (b->kind == DMR_BURST_MBC_CONT && b->len == T3_CSBK_BYTES && b->sync == DMR_SYNC_BS) {
			t3_ms_rx(&t3m, now_ms, (uint8_t)b->ts, b->kind, b->cc, b->payload);
			return true;
		}
	}
#endif
	(void)now_ms;
	if (b->kind != DMR_BURST_CSBK && b->kind != DMR_BURST_MBC_HEADER)
		return false;
	if (b->len != T3_CSBK_BYTES)
		return true;
	uint16_t mask = b->kind == DMR_BURST_CSBK ? T3_CRC_MASK_CSBK : T3_CRC_MASK_MBC_HDR;
	uint16_t received = (uint16_t)((b->payload[10] << 8) | b->payload[11]);
	if ((owner->view.monitor_scan.auto_digital && b->sync == DMR_SYNC_NONE) ||
	    (dmr_crc_ccitt(b->payload, 10) ^ mask) != received)
		return true;
	radio_sm_t *sm = ctx;
	radio_monitor_view_t *out = &sm->view.monitor_scan;
	uint8_t op = b->payload[0] & 0x3fu;
	if (b->sync == DMR_SYNC_BS && b->payload[1] == 0 && !(b->payload[0] & 0x40u) &&
	    (op == T3_OP_C_ALOHA || op == T3_OP_C_BCAST))
		out->dmr_control = MONITOR_DMR_TSCC;
	else if (!out->dmr_control)
		out->dmr_control = MONITOR_DMR_CONTROL;
#if CONFIG_DMR_TRUNK
	if (out->auto_digital && b->sync == DMR_SYNC_BS && b->cc < 16u && (b->ts == 1 || b->ts == 2)) {
		if (!sm->t3_on && out->dmr_control == MONITOR_DMR_TSCC)
			auto_t3_begin(sm, sm->monitor_session.scan.hz, b->cc, now_ms);
		if (sm->t3_on)
			t3_ms_rx(&t3m, now_ms, (uint8_t)b->ts, b->kind, b->cc, b->payload);
	}
#endif
	if (b->crc_ok && b->cc < 16u)
		out->cc = b->cc;
	if ((b->ts == 1 || b->ts == 2) && b->sync != DMR_SYNC_MS && b->sync != DMR_SYNC_NONE)
		out->ts = (uint8_t)b->ts;
	sm->auto_evidence_ms = now_ms;
	sm->monitor_hold_clear_ms = 0;
	return true;
}
#endif

static bool monitor_tune_profile(radio_sm_t *sm, uint32_t hz, const monitor_probe_t *profile)
{
#if CONFIG_DMR_TRUNK
	auto_t3_stop(sm);
#endif
	dmr_end(sm); // each probe starts with a new receiver, never the preceding decoder's view
	sm->view.ch = (channel_t){ .rx_hz = hz, .tx_hz = hz, .bw = RADIO_BW_12K5,
		.mode = profile ? profile->channel_mode : RADIO_MODE_FM, .rx_only = true,
		.vfo_digital = CODEPLUG_MONITOR_PROBE | (profile ? profile->variant : 0),
		.no_beep = true };
	if (profile && sm->monitor_session.scan.cfg.auto_digital) {
		sm->view.ch.kind = profile->mode == MC_DPMR ? CODEPLUG_KIND_DPMR : CODEPLUG_KIND_AUTO;
		sm->view.ch.tx_hz = 0;
	}
	sm->auto_voice_header = false;
	sm->auto_evidence_ms = sm->monitor_clock;
	sm->auto_control_count = 0;
	sm->view.monitor = profile && profile->mode == MC_DMR;
#if CONFIG_DMR
	sm->hear_all_latch = profile && profile->channel_mode != RADIO_MODE_FM;
	bool dmr = profile && profile->mode == MC_DMR;
	sm->view.monitor_scan.dmr_control = MONITOR_DMR_NO_CONTROL;
	dmr_call_set_rx_tap(dmr ? monitor_control_burst : NULL, dmr ? sm : NULL);
	if (dmr) {
		uint32_t slc, bad;
		sm->monitor_slc_count = dmr_call_short_lc(&slc, &bad);
	}
#endif
	sm->monitor_fm_polls = 0;
	if (!tune(sm, sm->monitor_clock))
		return false;
	sm->monitor_probe_ms = hal_millis();
#if CONFIG_CW
	if (profile && profile->mode == MC_CW)
		cw_rx_init(&sm->monitor_cw, sm->monitor_wpm, sm->monitor_session.scan.cfg.threshold);
#endif
	return true;
}

static bool monitor_tune_rx(void *ctx, uint32_t hz, uint32_t generation)
{
	radio_sm_t *sm = ctx;
	(void)generation;
	monitor_metadata_clear(&sm->view.monitor_scan);
	sm->view.monitor_scan.rssi_dbm = -160;
	sm->monitor_hold_clear_ms = 0;
	if (!monitor_tune_profile(sm, hz, NULL))
		return false;
	sm->monitor_session.scan.since = sm->monitor_probe_ms;
	return true;
}

// Analog-only filtering still checks the available digital decoders, so a
// verified digital burst cannot become an FM candidate.
static bool monitor_pick_probe(radio_sm_t *sm)
{
	const struct mc_cfg *cfg = &sm->monitor_session.scan.cfg;
	for (; sm->monitor_probe < MONITOR_PROBES; sm->monitor_probe++) {
		const monitor_probe_t *p = &monitor_probes[sm->monitor_probe];
		if (cfg->auto_digital && (p->mode == MC_CW || p->mode == MC_FM))
			continue;
		if (!cfg->auto_digital && p->mode == MC_DPMR)
			continue;
		if (!monitor_mode_ready(p) || (cfg->probe_mask && !(cfg->probe_mask & (1u << p->mode))))
			continue;
		if (p->mode == MC_CW && !(cfg->filter & MC_MORSE))
			continue;
		if (p->mode != MC_CW && p->mode != MC_FM && !(cfg->filter & MC_BOTH))
			continue;
		return monitor_tune_profile(sm, sm->monitor_session.scan.hz, p);
	}
	return true;
}

static bool monitor_probe_rx(void *ctx, uint32_t generation, uint16_t enabled)
{
	radio_sm_t *sm = ctx;
	(void)generation;
	(void)enabled;
	sm->monitor_probe = 0;
	return monitor_pick_probe(sm);
}

static const struct mc_radio_ops monitor_ops = {
	.acquire_rx = monitor_acquire, .restore_rx = monitor_restore, .release_rx = monitor_release,
	.tune_rx = monitor_tune_rx, .probe_rx = monitor_probe_rx, .allowed = monitor_allowed,
	.next_allowed = monitor_next,
};

bool radio_sm_monitor_start(radio_sm_t *sm, const struct mc_cfg *requested, uint32_t now_ms)
{
	if (!requested || sm->monitor_session.owns_rx)
		return false;
	struct mc_cfg cfg = *requested;
#if CONFIG_CW
	sm->monitor_wpm = mc_unit_ms(sm->view.cw.wpm) ? sm->view.cw.wpm : 20u;
#endif
	cfg.settle = MONITOR_SETTLE_MS;
	cfg.dwell = MONITOR_DWELL_MS;
	cfg.verify = 0;
	cfg.enabled = 0;
	for (uint8_t i = 0; i < MONITOR_PROBES; i++) {
		const monitor_probe_t *p = &monitor_probes[i];
		if (!monitor_mode_ready(p) || (p->mode == MC_CW && !(cfg.filter & MC_MORSE)) ||
		    (cfg.auto_digital && (p->mode == MC_CW || p->mode == MC_FM)) ||
		    (!cfg.auto_digital && p->mode == MC_DPMR) ||
		    (cfg.probe_mask && !(cfg.probe_mask & (1u << p->mode))))
			continue;
		cfg.enabled |= (uint16_t)(1u << p->mode);
		cfg.verify += monitor_probe_wait(sm, p) + MONITOR_SETTLE_MS + 2u * RADIO_TICK_MS;
	}
	if ((cfg.auto_digital && !cfg.enabled) || (!(cfg.filter & MC_BOTH) && !(cfg.enabled & (1u << MC_CW))))
		return false;
	sm->monitor_clock = now_ms;
	enum mc_action action = mc_session_start(&sm->monitor_session, &cfg, now_ms, &monitor_ops, sm);
	monitor_view_update(sm);
	return action == MC_TUNE;
}

static bool monitor_stop(radio_sm_t *sm, uint32_t now_ms)
{
	sm->monitor_clock = now_ms;
	bool ok = mc_session_stop(&sm->monitor_session, &monitor_ops, sm);
	monitor_view_update(sm);
	return ok;
}

static void monitor_command(radio_sm_t *sm, int32_t cmd, uint32_t now_ms)
{
	if (cmd == RADIO_MONITOR_STOP) {
		sm->auto_suspended = sm->view.monitor_scan.auto_digital;
		(void)monitor_stop(sm, now_ms);
		return;
	}
	struct mc_session *s = &sm->monitor_session;
	if (!s->owns_rx || s->restore_fault)
		return;
	sm->monitor_clock = now_ms;
	if (cmd == RADIO_MONITOR_PAUSE && s->scan.state != MC_HELD) {
		mc_session_pause(s);
		board.radio->audio(false);
		dmr_end(sm);
	} else if (cmd == RADIO_MONITOR_SKIP || cmd == RADIO_MONITOR_RESUME) {
		if (cmd == RADIO_MONITOR_SKIP)
			mc_session_pause(s);
		(void)mc_session_resume(s, now_ms, &monitor_ops, sm);
	}
	monitor_view_update(sm);
}

static uint8_t monitor_evidence(radio_sm_t *sm, const radio_status_t *st, uint32_t now_ms)
{
	radio_monitor_view_t *out = &sm->view.monitor_scan;
	(void)out;
	(void)now_ms;
	switch (monitor_probes[sm->monitor_probe].mode) {
#if CONFIG_DMR
	case MC_DMR: {
		uint32_t slc, bad;
		uint32_t count = dmr_call_short_lc(&slc, &bad);
		if (count != sm->monitor_slc_count) {
			sm->auto_evidence_ms = now_ms;
			sm->monitor_slc_count = count;
#if CONFIG_DMR_TRUNK
			if (out->auto_digital && sm->t3_on)
				t3_ms_slc(&t3m, now_ms, slc);
#endif
			if ((slc >> 24) == T3_SLCO_C_SYS_PARMS) {
				out->dmr_control = MONITOR_DMR_TSCC;
				sm->monitor_hold_clear_ms = 0;
			}
		}
		const dmr_call_view_t *v = dmr_call_view();
		if (out->auto_digital) {
			// AUTO: a voice header, a checked control block or a complete superframe proves DMR (a late entry too)
			if (v->phase != DMR_CALL_PHASE_RX_VOICE &&
			    (!sm->auto_voice_header || v->phase != DMR_CALL_PHASE_RX_BUSY || !v->caller.src))
				return out->dmr_control ? MC_DMR : MC_UNKNOWN;
		} else if ((v->phase != DMR_CALL_PHASE_RX_VOICE && v->phase != DMR_CALL_PHASE_RX_BUSY) || !v->caller.src) {
			return out->dmr_control ? MC_DMR : MC_UNKNOWN;
		}
		if (dmr_call_rx_cc_known())
			out->cc = v->rx_cc;
		out->ts = v->rx_ts;
		out->source_id = v->caller.src;
		if (v->caller.group)
			out->tg = v->caller.dst;
		if (v->caller.alias[0]) {
			memcpy(out->source, v->caller.alias, sizeof out->source - 1u);
			out->source[sizeof out->source - 1u] = '\0';
		} else {
			uint32_t id = v->caller.src;
			char reversed[10];
			unsigned n = 0;
			do {
				reversed[n++] = (char)('0' + id % 10u);
				id /= 10u;
			} while (id && n < sizeof reversed && n < sizeof out->source - 1u);
			for (unsigned j = 0; j < n; ++j)
				out->source[j] = reversed[n - 1u - j];
			out->source[n] = '\0';
		}
		return MC_DMR;
	}
#endif
#if CONFIG_P25
	case MC_P25:
#if CONFIG_P25_TRUNK
		if (out->auto_digital && (sm->view.p25.trunk == RADIO_P25_TRUNK_CONTROL ||
		    sm->view.p25.trunk == RADIO_P25_TRUNK_VOICE)) {
			radio_p25_trunk_view_t pv;
			radio_p25_trunk_view(&pv);
			out->control = true;
			if (pv.v.blocks != sm->auto_control_count || sm->view.p25.flags & RADIO_P25_RX) {
				sm->auto_control_count = pv.v.blocks;
				sm->auto_evidence_ms = now_ms;
			}
			out->id = pv.v.nac;
			out->network = pv.v.wacn;
			out->system_id = pv.v.sysid;
			out->site = (uint16_t)((pv.v.rfss << 8) | pv.v.site);
			out->voice_hz = pv.v.state == P25_FOLLOW_VOICE ? pv.v.voice_hz : 0;
			out->tg = pv.v.tg ? pv.v.tg : UINT32_MAX;
			out->source_id = sm->view.p25.src ? sm->view.p25.src : pv.v.src;
			out->missing = pv.v.refused == P25_REFUSE_NO_IDEN ? pv.v.refused_channel : UINT16_MAX;
			return MC_P25;
		}
#endif
		if ((sm->view.p25.flags & RADIO_P25_RX) && (!out->auto_digital || sm->view.p25.src)) {
			out->source_id = sm->view.p25.src;
			out->id = sm->view.p25.nac;
			if (sm->view.p25.dst && !(sm->view.p25.flags & RADIO_P25_UNIT))
				out->tg = sm->view.p25.dst;
			return MC_P25;
		}
		break;
#endif
#if CONFIG_NXDN
	case MC_DPMR:
		return (sm->view.nxdn.flags & RADIO_NXDN_RX) ? MC_DPMR : MC_UNKNOWN;
	case MC_NXDN48:
	case MC_NXDN96:
		if (out->auto_digital) {
			radio_nxdn_trunk_diag_t d;
			if (radio_nxdn_trunk_diag(&d) && (d.site_known || d.assigns)) {
				out->control = true;
				if (sm->auto_control_count != d.cac_ok || sm->view.nxdn.flags & RADIO_NXDN_RX) {
					sm->auto_control_count = d.cac_ok;
					sm->auto_evidence_ms = now_ms;
				}
				out->network = d.location;
				out->voice_hz = d.listen_hz != d.control_hz ? d.listen_hz : 0;
				out->missing = d.refusals && !d.assigned_hz ? d.assigned_chan : UINT16_MAX;
				out->source_id = sm->view.nxdn.src;
				if (sm->view.nxdn.dst) out->tg = sm->view.nxdn.dst;
				return monitor_probes[sm->monitor_probe].mode;
			}
		}
		if ((sm->view.nxdn.flags & RADIO_NXDN_RX) && sm->view.nxdn.src) {
			out->source_id = sm->view.nxdn.src;
			out->id = sm->view.nxdn.ran;
			if (!(sm->view.nxdn.flags & RADIO_NXDN_UNIT))
				out->tg = sm->view.nxdn.dst;
			return (sm->view.nxdn.flags & RADIO_NXDN_9600) ? MC_NXDN96 : MC_NXDN48;
		}
		break;
#endif
#if CONFIG_YSF
	case MC_YSF:
		if (sm->view.ysf.flags & RADIO_YSF_RX) {
			out->id = sm->view.ysf.dgid;
			out->narrow = (sm->view.ysf.flags & RADIO_YSF_NARROW) != 0;
			memcpy(out->source, sm->view.ysf.src, sizeof sm->view.ysf.src);
			return MC_YSF;
		}
		break;
#endif
#if CONFIG_M17
	case MC_M17:
		if ((sm->view.m17.flags & RADIO_M17_RX) && sm->view.m17.src[0]) {
			out->id = sm->view.m17.can;
			memcpy(out->source, sm->view.m17.src, sizeof sm->view.m17.src);
			return MC_M17;
		}
		break;
#endif
#if CONFIG_DSTAR
	case MC_DSTAR:
		if (sm->view.dstar.rx && sm->view.dstar.source[0]) {
			memcpy(out->source, sm->view.dstar.source, sizeof sm->view.dstar.source);
			return MC_DSTAR;
		}
		break;
#endif
#if CONFIG_CW
	case MC_CW:
		cw_rx_sample(&sm->monitor_cw, now_ms, st->rssi_dbm, st->rssi_dbm < 0);
		if (cw_rx_evidence(&sm->monitor_cw))
			return MC_CW;
		break;
#endif
	case MC_FM:
		// Sustained RF and a quiet discriminator indicate an analog candidate.
		if (st->rssi_dbm < 0 && st->rssi_dbm >= sm->monitor_session.scan.cfg.threshold &&
		    (st->carrier || st->noise < RADIO_SQL_OPEN_L1 - 12)) {
			if (sm->monitor_fm_polls < 8u)
				sm->monitor_fm_polls++;
			if (sm->monitor_fm_polls >= 8u)
				return MC_FM;
		} else {
			sm->monitor_fm_polls = 0;
		}
		break;
	default:
		break;
	}
	return MC_UNKNOWN;
}

static void monitor_tick(radio_sm_t *sm, uint32_t now_ms)
{
	struct mc_session *session = &sm->monitor_session;
	struct mc_scan *scan = &session->scan;
	if (session->restore_fault || scan->state == MC_PAUSED)
		return;
#if CONFIG_DMR
	if (sm->dmr_running)
		dmr_call_poll(now_ms);
#if CONFIG_DMR_TRUNK
	if (session->scan.cfg.auto_digital && sm->t3_on)
		auto_t3_poll(sm, now_ms);
#endif
#endif
#if CONFIG_AIR
	if (air_running())
		air_poll(sm);
#endif
	radio_status_t st;
	board.radio->status(&st);
	if (scan->state == MC_HELD) {
		if (scan->cfg.auto_digital && sm->monitor_probe < MONITOR_PROBES) {
			uint8_t e = monitor_evidence(sm, &st, now_ms);
			if (e != MC_UNKNOWN && !sm->view.monitor_scan.control &&
			    e != MC_DMR)
				sm->auto_evidence_ms = now_ms;
#if CONFIG_DMR
			if (e == MC_DMR && dmr_call_view()->phase == DMR_CALL_PHASE_RX_VOICE)
				sm->auto_evidence_ms = now_ms;
#endif
			if (now_ms - sm->auto_evidence_ms >= 3200u) {
				monitor_command(sm, RADIO_MONITOR_RESUME, now_ms);
				return;
			}
		}
		if (scan->cfg.auto_resume) {
			bool present = (st.rssi_dbm < 0 && st.rssi_dbm >= scan->cfg.threshold) ||
				       (scan->cfg.auto_digital && auto_carrier(&st));
			if (present)
				sm->monitor_hold_clear_ms = 0;
			else if (!sm->monitor_hold_clear_ms)
				sm->monitor_hold_clear_ms = now_ms ? now_ms : UINT32_MAX;
			else if (now_ms - sm->monitor_hold_clear_ms >= 1500u) {
				monitor_command(sm, RADIO_MONITOR_RESUME, now_ms);
				return;
			}
		}
		if (sm->view.ch.mode == RADIO_MODE_FM)
			board.radio->audio(scan->mode != MC_CW && st.rssi_dbm < 0 && st.rssi_dbm >= scan->cfg.threshold);
		if (now_ms - sm->monitor_clock >= 100u && scan->mode != MC_UNKNOWN && scan->mode != MC_FM &&
		    scan->mode != MC_CW) {
			sm->monitor_clock = now_ms;
			if (monitor_evidence(sm, &st, now_ms) != MC_UNKNOWN)
				changed(sm);
		}
		return;
	}

	sm->monitor_clock = now_ms;
	struct mc_sample sample = { .tune_id = scan->tune_id, .rssi = st.rssi_dbm, .valid = st.rssi_dbm < 0,
		.carrier = scan->cfg.auto_digital && auto_carrier(&st) };
	if (scan->state == MC_VERIFY && sm->monitor_probe < MONITOR_PROBES &&
	    now_ms - sm->monitor_probe_ms >= MONITOR_SETTLE_MS) {
		sample.evidence = monitor_evidence(sm, &st, now_ms);
		if (sample.evidence != MC_UNKNOWN) {
			if (!mc_match(&scan->cfg, sample.evidence)) {
				monitor_command(sm, RADIO_MONITOR_SKIP, now_ms);
				return;
			}
			// Valid synchronization or an already decoded header can arrive during a TDMA idle slot.
			if (!scan->cfg.auto_digital) {
				if (sample.rssi < scan->peak || !sample.valid)
					sample.rssi = scan->peak;
				sample.valid = true;
			}
		} else if (now_ms - sm->monitor_probe_ms >= MONITOR_SETTLE_MS +
			   monitor_probe_limit(sm, &monitor_probes[sm->monitor_probe])) {
			sm->monitor_probe++;
			if (!monitor_pick_probe(sm)) {
				monitor_stop(sm, now_ms);
				return;
			}
			// No more probes. The last profile was FM, so an unidentified hit can listen here.
			if (sm->monitor_probe == MONITOR_PROBES)
				scan->since = now_ms - scan->cfg.verify;
		}
	}
	uint8_t before = scan->state;
	enum mc_action action = mc_session_poll(session, now_ms, sample, &monitor_ops, sm);
	if (action != MC_IDLE || before != scan->state)
		monitor_view_update(sm);
}
#endif

#if CONFIG_CW
#define CW_ENVELOPE_DBM (-105)

static bool cw_tool_available(const radio_sm_t *sm)
{
#if CONFIG_MONITOR_SCAN
	if (sm->monitor_session.owns_rx)
		return false;
#endif
	if (sm->standby || sm->hotspot || BENCH_HELD(sm) || sm->ptt || sm->view.scan ||
	    sm->view.bcast || sm->view.am || sm->view.ch.mode != RADIO_MODE_FM ||
	    (sm->view.ch.bw != RADIO_BW_12K5 && sm->view.ch.bw != RADIO_BW_25K) ||
	    (sm->view.state != RS_IDLE && sm->view.state != RS_RX))
		return false;
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF)
		return false;
#endif
	return true;
}

static bool cw_tool_in_use(const radio_sm_t *sm)
{
	return sm->view.cw.active || sm->view.cw.preview || sm->view.cw.key_armed || sm->view.cw.rf_tx;
}

static void cw_rf_stop(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->view.cw.rf_tx)
		return;
	// Never switch back to the live microphone while a carrier is up.
	if (sm->view.state == RS_TX) {
		(void)board.radio->tx_tone_key(false);
		fm_tx_end(sm, false, now_ms);
	}
	sm->view.cw.rf_tx = false;
	sm->cw_rf_key = false;
	changed(sm);
}

static void cw_tool_stop(radio_sm_t *sm, uint32_t now_ms)
{
	cw_rf_stop(sm, now_ms);
	beep_morse_cancel();
	sm->view.cw.active = false;
	sm->view.cw.preview = false;
	sm->view.cw.key_armed = false;
	sm->view.cw.evidence = false;
	changed(sm);
}

static void cw_tool_config(radio_sm_t *sm, uint32_t control)
{
	uint8_t wpm = (uint8_t)(control >> 8);
	uint16_t pitch = (uint16_t)(control >> 16);
	if (wpm >= MORSE_WPM_MIN && wpm <= MORSE_WPM_MAX && wpm != sm->view.cw.wpm) {
		sm->view.cw.wpm = wpm;
		cw_rx_init(&sm->cw_envelope, wpm, CW_ENVELOPE_DBM);
		sm->view.cw.evidence = false;
	}
	if (pitch >= 400u && pitch <= 1000u)
		sm->view.cw.pitch_hz = pitch;
}

static void cw_tool_preview(radio_sm_t *sm, const char *text, uint8_t len)
{
	if (!cw_tool_available(sm) || voice_streaming() || beep_morse_busy() ||
	    (len != 0 && morse_units(text, len) == 0) || beep_level_now(sm) == 0) {
		sm->view.cw.refused = true;
		return;
	}
	beep_morse(text, len, sm->view.cw.wpm, sm->view.cw.pitch_hz, beep_level_now(sm));
	sm->view.cw.preview = beep_morse_busy();
	sm->cw_audio_guard = sm->cw_audio_guard || sm->view.cw.preview;
	sm->view.cw.refused = !sm->view.cw.preview;
}

void radio_sm_cw_text(radio_sm_t *sm, const char *text, uint8_t len, uint32_t control)
{
	if (sm->view.cw.rf_tx)
		return;
#if CONFIG_MONITOR_SCAN
	if (sm->monitor_session.owns_rx)
		return;
#endif
	cw_tool_config(sm, control);
	if (text != NULL && len != 0 && len <= MORSE_TEXT_MAX)
		cw_tool_preview(sm, text, len);
	else
		sm->view.cw.refused = true;
	changed(sm);
}

// F2A: use the existing FM tone generator, with silent carrier in gaps.
// This is not A1A and must never fall back to a live microphone.
static void cw_rf_begin(radio_sm_t *sm, const char *text, uint8_t len, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (!cw_tool_available(sm) || cw_tool_in_use(sm) || sm->cw_audio_guard || sm->power_off_req ||
	    voice_streaming() || beep_morse_busy() || permit_busy() ||
	    board.radio->tx_tone == NULL || board.radio->tx_tone_key == NULL ||
	    text == NULL || len == 0 || len > MORSE_TEXT_MAX || morse_units(text, len) == 0 ||
	    tx_check(sm) != TXDENY_NONE) {
		sm->view.cw.refused = true;
		changed(sm);
		return;
	}
	activity(sm, now_ms);
	end_reception(sm, now_ms);
	sm->view.state = RS_TX;
	sm->view.tx_auto = true;
	sm->view.last_tx_ms = now_ms != 0 ? now_ms : 1;
	sm->view.tx_deny = TXDENY_NONE;
	sm->view.tx_elapsed_ms = 0;
	sm->view.tot_warning = false;
	sm->tot_warned = false;
	sm->tx_start_ms = now_ms;
	sm->view.cw.rf_tx = true;
	sm->cw_rf_key = false;
	sm->cw_rf_start_ms = now_ms;
	outputs(sm);
	const channel_t *ch = &sm->view.ch;
	if (!key_tx(sm, ch->tx_hz, (radio_bw_t)ch->bw, sm->view.power, &none) ||
	    !board.radio->tx_tone(sm->view.cw.pitch_hz) ||
	    !board.radio->tx_tone_key(false)) {
		cw_rf_stop(sm, now_ms);
		sm->view.cw.refused = true;
		changed(sm);
		return;
	}
	morse_start(&sm->cw_rf, text, len, sm->view.cw.wpm, now_ms + 150u);
	sm->view.cw.refused = false;
	changed(sm);
}

void radio_sm_cw_send_text(radio_sm_t *sm, const char *text, uint8_t len, uint32_t control, uint32_t now_ms)
{
	if (sm->view.cw.rf_tx)
		return;
	cw_tool_config(sm, control);
	cw_rf_begin(sm, text, len, now_ms);
}

static void cw_tool_request(radio_sm_t *sm, uint32_t control, uint32_t now_ms)
{
	if (sm->view.cw.rf_tx && (uint8_t)control != CW_CANCEL)
		return;
	cw_tool_config(sm, control);
	sm->view.cw.refused = false;
	switch ((uint8_t)control) {
	case CW_CONFIG:
		break;
	case CW_RX_START:
		if (cw_tool_available(sm)) {
			sm->cw_hz = sm->view.ch.rx_hz;
			cw_rx_init(&sm->cw_envelope, sm->view.cw.wpm, CW_ENVELOPE_DBM);
			sm->view.cw.text[0] = '\0';
			sm->view.cw.evidence = false;
			sm->view.cw.active = true;
		} else {
			sm->view.cw.refused = true;
		}
		break;
	case CW_RX_STOP:
		sm->view.cw.active = false;
		sm->view.cw.evidence = false;
		break;
	case CW_CANCEL:
		cw_tool_stop(sm, now_ms);
		return;
	case CW_KEY_ARM:
		if (sm->view.cw.key_armed) {
			sm->view.cw.key_armed = false;
			beep_morse_cancel();
			sm->view.cw.preview = false;
		} else if (cw_tool_available(sm)) {
			sm->view.cw.key_armed = true;
		} else {
			sm->view.cw.refused = true;
		}
		break;
	case CW_KEY_DOWN:
		cw_tool_preview(sm, "", 0);
		break;
	case CW_KEY_UP:
		beep_morse_cancel();
		sm->view.cw.preview = false;
		break;
	case CW_SEND_CQ:
		cw_rf_begin(sm, "CQ CQ", 5, now_ms);
		break;
	case CW_SEND_73:
		cw_rf_begin(sm, "73", 2, now_ms);
		break;
	case CW_PREVIEW_CQ:
		cw_tool_preview(sm, "CQ CQ", 5);
		break;
	case CW_PREVIEW_73:
		cw_tool_preview(sm, "73", 2);
		break;
	case CW_SEND_CALL:
	case CW_PREVIEW_CALL: {
		char name[CODEPLUG_NAME_LEN + 1u];
		codeplug_radio_name(name);
		uint8_t len = 0;
		while (len < CODEPLUG_NAME_LEN && name[len] != '\0')
			len++;
		if (len != 0) {
			if ((uint8_t)control == CW_SEND_CALL)
				cw_rf_begin(sm, name, len, now_ms);
			else
				cw_tool_preview(sm, name, len);
		}
		else
			sm->view.cw.refused = true;
		break;
	}
	default:
		sm->view.cw.refused = true;
		break;
	}
	changed(sm);
}

static void cw_tool_tick(radio_sm_t *sm, uint32_t now_ms)
{
	if (sm->cw_audio_guard && !permit_busy() && !beep_streaming())
		sm->cw_audio_guard = false;
	if (!cw_tool_in_use(sm))
		return;
	if (sm->view.cw.rf_tx) {
		uint32_t elapsed = now_ms - sm->cw_rf_start_ms;
		// A separate hard cap applies even when the ordinary channel TOT is disabled.
		if (sm->view.state != RS_TX || sm->standby || sm->hotspot || sm->power_off_req ||
		    sm->set.tx_inhibit || sm->batt.level == BATT_CRITICAL ||
		    elapsed >= 120000u ||
		    (sm->view.tot_s && elapsed >= (uint32_t)sm->view.tot_s * 1000u)) {
			cw_rf_stop(sm, now_ms);
			return;
		}
		bool key = morse_poll(&sm->cw_rf, now_ms);
		if (key != sm->cw_rf_key) {
			if (!board.radio->tx_tone_key(key)) {
				cw_rf_stop(sm, now_ms);
				sm->view.cw.refused = true;
				changed(sm);
				return;
			}
			sm->cw_rf_key = key;
		}
		if (sm->cw_rf.done)
			cw_rf_stop(sm, now_ms);
		return;
	}
	if (!cw_tool_available(sm) || (sm->view.cw.active && sm->cw_hz != sm->view.ch.rx_hz)) {
		cw_tool_stop(sm, now_ms);
		return;
	}
	if (sm->view.cw.preview && !beep_morse_busy()) {
		sm->view.cw.preview = false;
		changed(sm);
	}
	if (!sm->view.cw.active || sm->view.rx_sleeping)
		return;
	radio_status_t status;
	board.radio->status(&status);
	sm->view.cw.rssi_dbm = status.rssi_dbm;
	char c = cw_rx_sample(&sm->cw_envelope, now_ms, status.rssi_dbm, status.rssi_dbm < 0);
	sm->view.cw.evidence = cw_rx_evidence(&sm->cw_envelope);
	if (c != 0) {
		char *text = sm->view.cw.text;
		unsigned len = strlen(text);
		if (len == CW_RX_TEXT_MAX)
			memmove(text, text + 1, --len);
		text[len] = c;
		text[len + 1u] = '\0';
		changed(sm);
	}
}
#endif

#if CONFIG_TETRA
// RX ownership is level-triggered: neither a full queue nor a fast Back can strand a session.
static void tetra_tick(radio_sm_t *sm, uint32_t now_ms)
{
	static const subtone_t none = { TONE_NONE, 0 };
	if (radio_mode_tetra(sm->view.ch.mode) && !sm->air_bench) {
		if (sm->standby || sm->power_off_req || sm->hotspot || sm->view.state == RS_TX || !sm->tetra_tuned)
			return;
		// The Tools screen may temporarily change protocol, frequency or scan state.
		if (radio_tetra_requested()) {
			sm->tetra_restore = true;
		} else if (sm->tetra_restore) {
			radio_tetra_select(sm->view.ch.rx_hz, sm->view.ch.mode == RADIO_MODE_TETRA_DMO);
			sm->tetra_restore = false;
		}
		if (!radio_tetra_running() && !radio_tetra_begin())
			return;
	} else if (!radio_tetra_requested()) {
		if (radio_tetra_running())
			bench_leave(sm, now_ms);
		return;
	}
	if (!radio_tetra_running()) {
		if (radio_tetra_unavailable() || sm->standby || sm->air_bench || sm->ptt || sm->hotspot || sm->view.state == RS_TX)
			return;
#if CONFIG_MONITOR_SCAN
		if (sm->monitor_session.owns_rx && !monitor_stop(sm, now_ms))
			return;
#endif
#if CONFIG_CW
		if (cw_tool_in_use(sm))
			cw_tool_stop(sm, now_ms);
#endif
		aprs_rf_abort(sm, now_ms);
		bench_enter(sm, now_ms);
		if (!sm->air_bench)
			return;
		if (!radio_tetra_begin()) {
			bench_leave(sm, now_ms);
			return;
		}
		sm->tetra_tuned = 0;
	}
	uint32_t hz = radio_tetra_hz();
	if (hz != sm->tetra_tuned && board_in_band(hz, false) && board.radio->rx(hz, RADIO_BW_12K5, &none))
		sm->tetra_tuned = hz;
}
#endif

void radio_sm_request(radio_sm_t *sm, const radio_req_t *req, uint32_t now_ms)
{
#if CONFIG_TETRA
	if (radio_mode_tetra(sm->view.ch.mode) && !sm->air_bench) {
		if (req->type == RREQ_POWER_OFF || req->type == RREQ_STANDBY) {
			radio_tetra_end();
		} else if (req->type != RREQ_VOLUME && req->type != RREQ_VOLUME_HOLD && req->type != RREQ_VOLUME_OVERRIDE) {
			if (radio_tetra_requested())
				return;
			switch (req->type) {
			case RREQ_CH_STEP: case RREQ_ZONE_POS: case RREQ_ZONE: case RREQ_VFO:
			case RREQ_VFO_STEP: case RREQ_VFO_SET: case RREQ_VFO_COPY: case RREQ_MODE:
			case RREQ_VFO_STEP_SIZE: case RREQ_RETUNE: case RREQ_RELOAD: case RREQ_CLEAR_TEMP:
			case RREQ_SETTINGS: case RREQ_BEEP:
				break;
			default: return;
			}
		}
	} else if (radio_tetra_requested() || radio_tetra_running()) {
		if (req->type == RREQ_POWER_OFF || req->type == RREQ_STANDBY) {
			if (radio_tetra_running())
				bench_leave(sm, now_ms);
		} else if (req->type != RREQ_VOLUME && req->type != RREQ_VOLUME_HOLD &&
		           req->type != RREQ_VOLUME_OVERRIDE && !(req->type == RREQ_PTT && !req->arg && sm->ptt)) {
			return;
		}
	}
#endif
#if CONFIG_MONITOR_SCAN
	if (req->type == RREQ_MONITOR_SCAN) {
		monitor_command(sm, req->arg, now_ms);
		return;
	}
	if (sm->monitor_session.owns_rx && !(sm->view.monitor_scan.auto_digital && radio_auto_alert(req->type))) {
		bool navigate = sm->view.monitor_scan.auto_digital && radio_auto_navigation(req->type);
		if (!navigate && req->type != RREQ_POWER_OFF && req->type != RREQ_STANDBY)
			return; // discard retunes and every pending TX producer under RX ownership
		if (!monitor_stop(sm, now_ms))
			return;
	}
#endif
	sm->led_now = now_ms;
#if CONFIG_DMR_REPLAY
	if (req->type == RREQ_DMR_REPLAY) {
		replay_request(sm, req->arg, now_ms);
		return;
	}
	if (req->type == RREQ_POWER_OFF || (req->type == RREQ_STANDBY && req->arg != 0)) {
		ambeVoiceReplayEnable(false);
		replay_publish(sm);
	} else if (req->type == RREQ_PTT || req->type == RREQ_SCAN || req->type == RREQ_DUAL) {
		ambeVoiceReplayCancel();
	}
#endif
	// A beep or a vibration is an alert, not the user doing something; the volume changes nothing on air or on the
	// channel, so it neither gives way to nor cancels anything either
	bool alert = req->type == RREQ_BEEP || req->type == RREQ_VIBRATE || req->type == RREQ_VOLUME ||
		     req->type == RREQ_VOLUME_OVERRIDE || req->type == RREQ_VOLUME_HOLD;
#if CONFIG_FIRE_TONES
	// N2UGS: after a page heard with the volume all the way down, a key, PTT or a volume change gives the volume set
	// back (radio/fire_loud.h)
	if (sm->fire_loud.on && (req->type == RREQ_FIRE_QUIET || req->type == RREQ_VOLUME ||
				 req->type == RREQ_VOLUME_OVERRIDE || (req->type == RREQ_PTT && req->arg != 0))) {
		fire_loud_end(sm);
	}
#endif
	if (req->type == RREQ_FIRE_QUIET) {
		return;
	}
#if CONFIG_CW
	if (req->type == RREQ_CW_TOOL) {
		cw_tool_request(sm, (uint32_t)req->arg, now_ms);
		return;
	}
	if (cw_tool_in_use(sm) && !alert) {
		if (req->type == RREQ_MONITOR && sm->view.cw.key_armed) {
			cw_tool_request(sm, req->arg == 1 ? CW_KEY_DOWN : CW_KEY_UP, now_ms);
			return;
		}
		cw_tool_stop(sm, now_ms);
		if (req->type == RREQ_PTT && req->arg != 0)
			return;	// the first press exits receive/practice only
	}
	if (sm->cw_audio_guard && req->type == RREQ_PTT && req->arg != 0)
		return;	// a rapid re-key waits until no practice PCM is queued
#endif
#if CONFIG_TONE_SCAN
	if (!alert && req->type != RREQ_TONE_SCAN && req->type != RREQ_DMR_FOCUS && req->type != RREQ_SETTINGS &&
	    sm->view.tone_scan_phase != RADIO_TSCAN_IDLE) {
		bool stop_ptt = tone_scan_active(sm) && req->type == RREQ_PTT && req->arg != 0;
		tone_scan_end(sm, RADIO_TSCAN_IDLE);
		if (stop_ptt)
			return;
	}
#endif
	if (!alert && req->type != RREQ_DMR_FOCUS && req->type != RREQ_SETTINGS && req->type != RREQ_RETUNE) {
		aprs_rf_abort(sm, now_ms);	// the user does something: an APRS transmission gives way
	}
	bool busy = sm->view.state == RS_TX || sm->hotspot;	// no retuning while transmitting or a hotspot
#if CONFIG_SCAN
	// W2WFP: the user moving the radio, or asking anything of the scan, ends a paused scan's wait (w2wfp.md 19)
	if (sm->w2_resume != 0 && (req->type == RREQ_CH_STEP || req->type == RREQ_ZONE_POS || req->type == RREQ_ZONE ||
	    req->type == RREQ_VFO || req->type == RREQ_VFO_STEP || req->type == RREQ_VFO_SET || req->type == RREQ_SCAN ||
	    req->type == RREQ_SCAN_VFO || req->type == RREQ_HS_ENTER || req->type == RREQ_DUAL)) {
		sm->w2_resume = 0;
		sm->view.scan_resume = 0;
		changed(sm);
	}
#endif
#if CONFIG_FM && CONFIG_BEEP
	busy = busy || sm->fm_permit_ms != 0;
#endif
#if CONFIG_AIR_RAW || CONFIG_TETRA
	busy = busy || sm->air_bench;				// ... or while the air interface bench has the modem
#endif
	int dir = req->arg > 0 ? 1 : -1;
	// (RREQ_DUAL packs a channel into arg, RADIO_DUAL_VFO in bit 31: INT32_MIN can't be negated, and isn't a step)
	int steps = req->arg > 0 ? req->arg : req->arg != INT32_MIN ? -req->arg : INT32_MAX;

	if (!alert) {
		activity(sm, now_ms);
	}
	if (!alert && req->type != RREQ_DMR_FOCUS && req->type != RREQ_SETTINGS && req->type != RREQ_ROAM) {
		roam_cancel(sm, now_ms);	// the user does something: back to the site a roaming search started from
	}
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
	// The selected channel goes into a VFO the other channel isn't on: the one last used, else the other one. Chosen
	// while the pair is known, used once the stop has the receiver back on the selected channel
	bool to_vfo = req->type == RREQ_VFO_COPY || req->type == RREQ_VFO_SET || (req->type == RREQ_VFO && req->arg != 0);
	int vfo_pick = -1;
	if (to_vfo && dual_running(sm) && !sm->dual[sm->dual_sel].vfo) {
		const radio_dual_ref_t *o = &sm->dual[!sm->dual_sel];
		vfo_pick = o->vfo && o->pos == sm->vfo_idx ? !sm->vfo_idx : sm->vfo_idx;
	}
#endif
	if (retunes(req->type)) {
		scan_stop(sm, dual_running(sm), now_ms);	// dual watch: the change starts from the selected one
	}
	if (!busy && !sm->ptt && (req->type == RREQ_SCAN || req->type == RREQ_SCAN_VFO || req->type == RREQ_DUAL)) {
		talkaround_set(sm, false, now_ms);	// a scan moves between channels: each transmits as it is stored
	}
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
	if (vfo_pick >= 0) {
		vfo_use(sm, (uint8_t)vfo_pick);
	}
#endif
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
	if (for_selected(req->type) && dual_running(sm)) {
		dual_to_selected(sm, now_ms);
	}
#endif
	switch (req->type) {
	case RREQ_CH_STEP:
		if (busy || steps == 0) {
			break;
		}
		for (int i = 0; i < steps; i++) {
			if (sm->view.vfo) {
				vfo_step(sm, dir, now_ms);
			} else {
				channel_step(sm, dir, now_ms);
			}
		}
		break;
	case RREQ_VFO_STEP:
		if (busy || !sm->view.vfo) {
			break;
		}
		for (int i = 0; i < steps; i++) {
			vfo_step(sm, dir, now_ms);
		}
		break;
	case RREQ_ZONE_POS: {
		uint16_t pos;
		channel_t ch;
		if (busy || !sm->have_channels || req->arg < 0 || req->arg >= sm->zone.count) {
			break;
		}
		pos = (uint16_t)req->arg;
		if (channel_read(sm->zone.channels[pos], &ch)) {
			set_channel(sm, pos, &ch);
			tune(sm, now_ms);
		}
		break;
	}
	case RREQ_ZONE: {
		zone_t z;
		uint16_t pos;
		channel_t ch;
		if (busy || req->arg < 0 || req->arg >= codeplug_zone_count()) {
			break;
		}
		if (read_zone((uint16_t)req->arg, &z) && find_channel(&z, 0, 1, &pos, &ch)) {
			set_zone(sm, (uint16_t)req->arg, &z);
			set_channel(sm, pos, &ch);
			sm->have_channels = true;
			tune(sm, now_ms);
		}
		break;
	}
	case RREQ_VFO:
		if (busy || !VFO_AVAILABLE || (req->arg != 0) == sm->view.vfo) {
			break;
		}
		if (req->arg != 0) {
			enter_vfo(sm, now_ms);
		} else {
			leave_vfo(sm, now_ms);
		}
		break;
	case RREQ_TALKAROUND:
		if (!busy && !sm->ptt) {
			talkaround_set(sm, req->arg != 0, now_ms);
		}
		break;
	case RREQ_VFO_COPY:
		if (!busy) {
			vfo_copy(sm, now_ms);
		}
		break;
	case RREQ_VFO_SET:
		if (busy || !VFO_AVAILABLE || req->arg <= 0 || !board_in_band((uint32_t)req->arg, false)) {
			break;
		}
		vfo_set_hz(sm, (uint32_t)req->arg);
		if (sm->view.vfo) {
			tune(sm, now_ms);
		} else {
			enter_vfo(sm, now_ms);
		}
		break;
	case RREQ_VFO_TX: {
		// The receiver stays as it is: TX is set up at the next key-up. DMR works out repeater or direct from the
		// split, so the call stack is set up again (it publishes the view)
		uint32_t tx = req->arg > 0 ? (uint32_t)req->arg : sm->vfo_ch.rx_hz;
		if (busy || !sm->view.vfo || sm->view.vfo_am || req->arg < 0 || board_nfm_rx_only(sm->view.ch.rx_hz) ||
		    !board_in_band(tx, true)) {
			break;
		}
		sm->vfo_ch.tx_hz = tx;
		sm->view.ch.tx_hz = tx;
		sm->view.ch.dmo = sm->vfo_ch.dmo;
		sm->view.talkaround = false;
#if CONFIG_DMR
		dmr_reconfigure_sfr(sm);
#else
		changed(sm);
#endif
		break;
	}
#if CONFIG_AM_RX
	case RREQ_VFO_STEP_SIZE:
		if ((req->arg == 0 || (req->arg >= 1000 && req->arg <= 1000000)) && (uint32_t)req->arg != sm->vfo_step_set) {
			sm->vfo_step_set = (uint32_t)req->arg;
			settings_t *st = settings_begin();
			st->vfo_step_hz = sm->vfo_step_set;
			settings_end(now_ms);
			changed(sm);
		}
		break;
#endif
	case RREQ_PTT:
		if (sm->standby && req->arg != 0)
			break;	// soft off: no transmission until the UI wakes it (a PTT release still goes through)
#if RADIO_SELCALL
		if (sm->sel_keyed) {
			sm->sel_keyed = req->arg == 0;	// PTT pressed during a SelCall takes the transmission over
			break;
		}
#endif
#if CONFIG_FM_TX_TONES
		if (sm->burst_keyed) {
			sm->burst_keyed = req->arg == 0;	// PTT pressed during a burst takes the transmission over
			break;
		}
#endif
#if CONFIG_DMR_EMERGENCY
		if (sm->em_keyed) {
			sm->em_keyed = req->arg == 0;	// PTT pressed during the hot mic takes the transmission over
			break;
		}
#endif
#if CONFIG_VOX
		if (sm->vox_keyed) {
			if (req->arg != 0) {
				sm->vox_keyed = false;		// PTT takes a VOX transmission over
				sm->view.vox_keyed = false;
				changed(sm);
			}
			break;
		}
#endif
		// W2WFP (docs/spec/w2wfp.md 2): the PTT hold delay and the press tone go before the radio keys
		if (req->arg == 0) {
			if (sm->ptt_gate != 0) {
				sm->ptt_gate = 0;	// let go during the hold delay or the press tone: nothing is sent
				changed(sm);
				break;
			}
			ptt_up(sm, now_ms);
			break;
		}
		if (sm->ptt_gate != 0) {
			break;		// held already: the gate keys when it ends
		}
		if (req->arg == 1 && !sm->ptt && sm->view.state != RS_TX && tx_check(sm) == TXDENY_NONE) {
			if (sm->ptt_delay_ms != 0) {
				sm->ptt_gate = 1;
				sm->ptt_gate_ms = now_ms + sm->ptt_delay_ms;
				changed(sm);
				break;
			}
			uint16_t t = press_tone(sm, false);
			if (t != 0) {
				sm->ptt_gate = 2;
				sm->ptt_gate_ms = now_ms + t;
				break;
			}
		}
		ptt_go(sm, (uint8_t)req->arg, now_ms);
		break;
	case RREQ_MONITOR:
		if (sm->standby)
			break;	// soft off: a monitor press that wakes the radio must not toggle digital monitor too
#if CONFIG_SCAN && CONFIG_DUAL_WATCH
		// Before the DMR test: the receiver may be on the other channel, of the other mode
		if (dual_running(sm)) {
			dual_to_selected(sm, now_ms);	// the command belongs to the selected slot on both press and release
		}
#endif
#if CONFIG_DMR
		// arg 1 down, 0 up, 2 up after the key's hold function ran. DMR: a short press toggles digital monitor (the
		// hear all latch) on its release, so a hold can do something else (#19); FM: the squelch is open while
		// the key is held. A key held across a change to DMR is still released here
		if ((sm->view.ch.mode == RADIO_MODE_DMR || air_mode(sm->view.ch.mode)) && !sm->view.monitor) {
			if (req->arg == 0) {
				set_hear_all_latch(sm, !hear_all_on(sm));
			}
			break;
		}
#endif
		if (sm->view.monitor != (req->arg == 1)) {
			sm->view.monitor = req->arg == 1;
#if CONFIG_DMR
			if (sm->dmr_running) {
				dmr_configure(sm);	// DMR: hear all while held
			}
#endif
			outputs(sm);
			changed(sm);
		}
		break;
	case RREQ_POWER: {
		int n = board.power_count;
		if (n == 0 || steps == 0) {
			break;
		}
		int p = ((sm->view.power + req->arg) % n + n) % n;
		sm->view.power = (uint8_t)p;
		if (sm->view.vfo) {	// the VFO's own power, kept like its other settings (#486)
			sm->view.ch.power = sm->vfo_ch.power = (uint8_t)p;
		}
		sm->temp_power = sm->view.power != channel_power(&sm->view.ch);
		set_temporary(sm);
		changed(sm);
		break;
	}
	case RREQ_VOLUME:
		sm->vol_step = (uint8_t)(req->arg < 0 ? 0 : req->arg > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : req->arg);
		break;
	case RREQ_VOLUME_OVERRIDE:
		sm->vol_override = (int8_t)(req->arg < 0 ? -1 : req->arg > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : req->arg);
		break;
	case RREQ_VOLUME_HOLD:
		sm->vol_hold = req->arg != 0;
		break;
	case RREQ_SQUELCH: {
		int s = sm->view.squelch + req->arg;
		if (s < 0) {
			s = 0;
		} else if (s > RADIO_SQUELCH_MAX) {
			s = RADIO_SQUELCH_MAX;
		}
		if (s != sm->view.squelch) {
			sm->view.squelch = (uint8_t)s;
			if (sm->view.vfo) {	// squelch is radio-wide: in the VFO it becomes the default, as a channel save does
				sm->base_squelch = sm->view.squelch;
				sm->squelch_save = true;
			}
			sm->temp_squelch = sm->view.squelch != channel_squelch(sm, &sm->view.ch);
			set_temporary(sm);
			changed(sm);
		}
		break;
	}
	case RREQ_CLEAR_TEMP:
		if (sm->view.temporary) {
			if (clear_temporary(sm)) {
				if (busy) {
					sm->retune_pending = true;
				} else {
					tune(sm, now_ms);
				}
			}
			changed(sm);
		}
		break;
	case RREQ_RETUNE:	// a board that applies its reference trim when it tunes (hal_radio_t.ref_trim)
		sm->retune_due = true;	// radio_sm_poll: once the trim stops changing
		sm->retune_due_ms = now_ms + RADIO_RETUNE_SETTLE_MS;
		break;
	case RREQ_BANDWIDTH:
		if (busy || sm->view.ch.mode != RADIO_MODE_FM ||
				(req->arg != RADIO_BW_12K5 && req->arg != RADIO_BW_25K) ||
				req->arg == sm->view.ch.bw) {
			break;
		}
		sm->view.ch.bw = (uint8_t)req->arg;
		if (sm->view.vfo) {
			sm->vfo_ch.bw = sm->view.ch.bw;
		}
		set_temporary(sm);
		tune(sm, now_ms);
		break;
	case RREQ_TONE:
		set_subtone(sm, (uint32_t)req->arg, busy, now_ms);
		break;
#if CONFIG_TONE_SCAN
	case RREQ_TONE_SCAN:
		tone_scan_request(sm, req->arg, busy, now_ms);
		break;
#endif
#if CONFIG_DMR
	case RREQ_REPLY_CANCEL:
		dmr_call_reply_cancel();
		one_shot_end(sm);
		break;
	case RREQ_DMR_TARGET:
		dmr_set_manual(sm, (uint32_t)req->arg & DMR_ID_MAX, ((uint32_t)req->arg >> 24) & 1u, 0, true);
		break;
	case RREQ_DMR_CONTACT: {
		contact_t c;
		if (req->arg > 0 && req->arg <= 0xFFFF && codeplug_contact((uint16_t)req->arg, &c)) {
			dmr_set_manual(sm, c.id, c.type == CONTACT_PRIVATE, c.timeslot, true);
		}
		break;
	}
	case RREQ_DMR_CALL_BACK: {
		const dmr_call_view_t *cv = dmr_call_view();
		if (sm->dmr_running && cv->last_heard_ms != 0) {
			const dmr_caller_t *l = &cv->last_heard;
			dmr_set_manual(sm, l->group ? l->dst : l->src, !l->group, 0, false);
		}
		break;
	}
	case RREQ_DMR_TARGET_CLEAR:
		if (sm->manual || sm->one_shot) {
			sm->manual = false;
			sm->one_shot = false;
			if (sm->dmr_running) {
				dmr_configure(sm);
				sm->dmr_serial = dmr_call_view()->serial - 1u;
			}
#if CONFIG_DMR_TRUNK
			t3_follow(sm);	// N2UGS: the channel's whole RX group list again
#endif
			changed(sm);
		}
		break;
	case RREQ_DMR_TS:
		dmr_set_timeslot(sm, req->arg, busy);
		break;
	case RREQ_DMR_CC:
		if (busy || sm->view.ch.mode != RADIO_MODE_DMR || req->arg < 0 || req->arg > 15 ||
				req->arg == sm->view.ch.color_code) {
			break;
		}
		sm->view.ch.color_code = (uint8_t)req->arg;
		if (sm->view.vfo) {
			sm->vfo_ch.color_code = sm->view.ch.color_code;	// the VFO's own, not a temporary change
		}
		set_temporary(sm);
		dmr_reconfigure_sfr(sm);
		break;
#if CONFIG_SFR
	case RREQ_VFO_SFR: {
		// The VFO's SFR role (sfr.md 4): byte A as a channel's, taken as a channel's at a tune (a repeater role takes
		// the modem, a user role the inbound slot). Kept in DMR and FM alike: it acts only in DMR
		uint8_t a = (uint8_t)req->arg;
		if (busy || !sm->view.vfo || req->arg < 0 || req->arg > 0xFF || (a & 0x07u) >= SFR_ROLE_NUM_STORED) {
			break;
		}
		if (((a & 0x07u) != 0 ? a : 0) == sm->vfo_ch.sfr_a) {
			break;		// the same role again: a retune would only interrupt a running repeater
		}
		vfo_sfr_set(&sm->vfo_ch, a);
		vfo_sfr_set(&sm->view.ch, a);
		tune(sm, now_ms);
		break;
	}
#endif
#if CONFIG_AIR_AES
	case RREQ_VFO_AES: {
		if (busy || !sm->view.vfo || req->arg2 != sm->view.ch.mode || req->arg < -2 ||
		    (req->arg == -2 && sm->view.ch.mode != RADIO_MODE_DMR))
			break;
		channel_t *v = &sm->vfo_ch;
		switch (sm->view.ch.mode) {
#if CONFIG_P25
		case RADIO_MODE_P25:
			if (req->arg > UINT16_MAX)
				break;
			v->vfo_digital &= ~VFO_DIG_P25_AES;
			if (req->arg >= 0) {
				v->vfo_digital |= VFO_DIG_P25_AES;
				v->vfo_p25_kid = (uint16_t)req->arg;
			}
			break;
#endif
#if CONFIG_NXDN
		case RADIO_MODE_NXDN:
			if (req->arg <= (int32_t)NXDN_CP_KID_MAX)
				v->vfo_nxdn_key = (uint8_t)(req->arg + 1);
			break;
#endif
#if CONFIG_DMR_PRIVACY
		case RADIO_MODE_DMR:
			if (req->arg > VFO_DMR_AES128_ID_BASE + UINT8_MAX ||
			    (req->arg >= 0 && (uint8_t)req->arg == 0))
				break;
			v->dmr_privacy_key = req->arg < 0 ? 0 : (uint8_t)req->arg;
			v->vfo_digital &= (uint8_t)~(VFO_DIG_DMR_OFF | VFO_DIG_DMR_AES128);
			if (req->arg == -1)
				v->vfo_digital |= VFO_DIG_DMR_OFF;
			else if (req->arg >= VFO_DMR_AES128_ID_BASE)
				v->vfo_digital |= VFO_DIG_DMR_AES128;
			break;
#endif
		default:
			break;
		}
		sm->view.ch.vfo_digital = v->vfo_digital;
		sm->view.ch.vfo_p25_kid = v->vfo_p25_kid;
		sm->view.ch.vfo_nxdn_key = v->vfo_nxdn_key;
		sm->view.ch.dmr_privacy_key = v->dmr_privacy_key;
		tune(sm, now_ms);
		break;
	}
#endif
	case RREQ_MODE:
#if CONFIG_AM_RX
		if (sm->view.vfo_am && sm->ptt)
			break;
		if (req->arg2 == VFO_VARIANT_AM ||
		    (sm->view.vfo_am && req->arg == RADIO_MODE_FM && req->arg2 == VFO_VARIANT_DEFAULT)) {
			bool manual = req->arg2 == VFO_VARIANT_AM;
			if (!busy && !sm->ptt && sm->view.vfo && req->arg == RADIO_MODE_FM &&
			    (!manual || (!sm->view.vfo_am && radio_am_vfo_allowed(sm->view.ch.rx_hz)))) {
				sm->vfo_am_mask ^= (uint8_t)(1u << sm->view.vfo_index);
				sm->view.ch.mode = sm->vfo_ch.mode = RADIO_MODE_FM;
				set_temporary(sm);
				tune(sm, now_ms);
			}
			break;
		}
#endif
#if CONFIG_MONITOR_SCAN
		sm->auto_suspended = false;
#endif
		// Not on a channel of a kind: its mode is the kind's (channel-modes.md 6)
		if (busy || sm->view.ch.kind != CODEPLUG_KIND_NONE ||
				(req->arg != RADIO_MODE_FM && req->arg != RADIO_MODE_DMR && req->arg != RADIO_MODE_P25 &&
				 req->arg != RADIO_MODE_NXDN && req->arg != RADIO_MODE_YSF && req->arg != RADIO_MODE_M17 &&
				 req->arg != RADIO_MODE_DSTAR && !(CONFIG_TETRA && radio_mode_tetra(req->arg)) && !(CONFIG_MONITOR_SCAN && req->arg == RADIO_MODE_AUTO)) ||
				(req->arg == sm->view.ch.mode && req->arg2 == VFO_VARIANT_DEFAULT) ||
				(req->arg == RADIO_MODE_FM && !(sm->view.vfo ? CONFIG_VFO_FM : CONFIG_FM)) ||
				(req->arg == RADIO_MODE_DMR && (radio_listen_band(sm->view.ch.rx_hz) ||
								(sm->view.vfo && !CONFIG_VFO_DMR))) ||
				(req->arg == RADIO_MODE_P25 && (!p25_ok() || radio_listen_band(sm->view.ch.rx_hz))) ||
				(req->arg == RADIO_MODE_NXDN && (!nxdn_ok() || radio_listen_band(sm->view.ch.rx_hz))) ||
				(req->arg == RADIO_MODE_YSF && (!ysf_ok() || radio_listen_band(sm->view.ch.rx_hz))) ||
				(req->arg == RADIO_MODE_M17 && (!m17_ok() || radio_listen_band(sm->view.ch.rx_hz))) ||
				(radio_mode_tetra(req->arg) && (!sm->view.vfo || radio_listen_band(sm->view.ch.rx_hz) ||
				                               board_nfm_rx_only(sm->view.ch.rx_hz))) ||
				(req->arg == RADIO_MODE_DSTAR && (!sm->view.vfo || !dstar_ok() || radio_listen_band(sm->view.ch.rx_hz)))) {
			break;
		}
		if (sm->view.vfo && req->arg == RADIO_MODE_YSF && req->arg2 == VFO_VARIANT_DEFAULT) {
			sm->vfo_ch.vfo_digital &= (uint8_t)~VFO_DIG_YSF_MASK;
			sm->view.ch.vfo_digital = sm->vfo_ch.vfo_digital;
		}
		if (req->arg2 != VFO_VARIANT_DEFAULT) {
			if (!sm->view.vfo || req->arg2 > VFO_VARIANT_SECOND)
				break;
#if CONFIG_NXDN
			if (req->arg == RADIO_MODE_NXDN && radio_nxdn_fit(req->arg2 == VFO_VARIANT_SECOND))
				sm->vfo_ch.vfo_digital = (uint8_t)((sm->vfo_ch.vfo_digital & ~VFO_DIG_NXDN_MASK) | req->arg2);
#endif
#if CONFIG_YSF
			if (req->arg == RADIO_MODE_YSF && radio_ysf_fit(req->arg2 == VFO_VARIANT_SECOND))
				sm->vfo_ch.vfo_digital = (uint8_t)((sm->vfo_ch.vfo_digital & ~VFO_DIG_YSF_MASK) | (req->arg2 << 2));
#endif
			sm->view.ch.vfo_digital = sm->vfo_ch.vfo_digital;
		}
		sm->view.ch.mode = (uint8_t)req->arg;
		if (sm->view.ch.mode == RADIO_MODE_DMR && sm->view.ch.timeslot != 2) {
			sm->view.ch.timeslot = 1;
		}
		if (sm->view.vfo) {
#if CONFIG_AM_RX
			sm->vfo_am_mask &= (uint8_t)~(1u << sm->view.vfo_index);
#endif
			sm->vfo_ch.mode = sm->view.ch.mode;	// the VFO's own mode, not a temporary change
			sm->vfo_ch.timeslot = sm->view.ch.timeslot;
		}
		set_temporary(sm);
		tune(sm, now_ms);	// the call stack starts or stops with the mode
		break;
	case RREQ_DMR_HEAR_ALL:
		set_hear_all_latch(sm, req->arg != 0);
		break;
	case RREQ_DMR_FOCUS: {
		uint32_t id = (uint32_t)req->arg & DMR_ID_MAX;
		bool priv = (((uint32_t)req->arg >> 24) & 1u) != 0;
		if (id != sm->focus_id || priv != sm->focus_private) {
			sm->focus_id = id;
			sm->focus_private = id != 0 && priv;
			sm->view.dmr.focus_id = id;
			sm->view.dmr.focus_private = sm->focus_private;
			changed(sm);
		}
		break;
	}
#if CONFIG_DMR_PRIVACY
	case RREQ_DMR_PRIVACY: {
		uint8_t type = (uint8_t)(((uint32_t)req->arg >> 16) & 0xFFu);
		uint16_t key = (uint16_t)req->arg;
		if (type >= DMR_PRIVACY_NUM_TYPES || (type != DMR_PRIVACY_OFF && !dmrPrivacyKeyIsValid(type, key))) {
			break;
		}
		sm->privacy_type = type;
		sm->privacy_key = type != DMR_PRIVACY_OFF ? key : 0;
		if (sm->dmr_running) {
			dmr_configure(sm);
		}
		changed(sm);
		break;
	}
#endif
	case RREQ_HS_ENTER:
		if (sm->standby)
			standby_set(sm, false);	// the host starts hotspot mode: wake first, the receiver has to work
		hotspot_enter(sm, (uint32_t)req->arg, now_ms);
		break;
	case RREQ_HS_FREQ:
		hotspot_freq(sm, (uint32_t)req->arg, req->arg2);
		break;
	case RREQ_HS_POWER:
		sm->hs_power = radio_sm_hotspot_power((uint8_t)req->arg);
		hotspot_arm(sm);
		break;
	case RREQ_HS_LEAVE:
		hotspot_leave(sm, now_ms);
		break;
#if CONFIG_HOTSPOT
	case RREQ_HS_CWID:
		cw_start(sm, now_ms);
		break;
#endif
#endif
#if CONFIG_DMR_ROAMING
	case RREQ_ROAM:
		roam_request(sm, (uint8_t)req->arg, now_ms);
		break;
#endif
#if CONFIG_DMR_TRUNK
	case RREQ_T3:
		t3_request(sm, (uint8_t)req->arg, now_ms);
		break;
	case RREQ_T3_POLL:
		t3_poll(sm, req->arg2, now_ms);
		break;
	case RREQ_T3_DIAL:
#if CONFIG_DMR_TRUNK_GW
		t3_dial(req->arg, req->arg2);
#endif
		break;
#endif
	case RREQ_POWER_OFF:
		if (req->arg != 0) {
			// Still running after all (auto power off with the knob on): back to normal, registration kept
			sm->power_off_req = false;
			sm->power_off_busy = false;
#if CONFIG_DMR_DATA_CORE
			dmrDataServicePowerOffCanceled();
#endif
			break;
		}
#if CONFIG_FM_TX_TONES
		if (sm->view.tone_burst || sm->burst_keyed) {
#if CONFIG_VOX
			sm->vox_keyed = sm->view.vox_keyed = false;
#endif
			ptt_release(sm, false, now_ms);
			fm_tx_end(sm, false, now_ms);	// shutdown does not wait for a sub-audio tail
		}
#endif
		sm->power_off_req = true;
		sm->power_off_busy = CONFIG_DMR_DATA_CORE && !radio_mode_tetra(sm->view.ch.mode);	// data_tick clears it once the deregistration is out
		break;
	case RREQ_STANDBY:
		standby_set(sm, req->arg != 0);
		break;
	case RREQ_RELOAD:
#if CONFIG_POSITION
		settings_read(&st_copy);	// the task's scratch copy: a settings_t is too big for this frame
		position_load(&st_copy);	// the settings may have been replaced
#endif
#if CONFIG_APRS
		aprs_reload();
#endif
		if (busy || sm->ptt || ZONE_WRITE_BUSY()) {
			sm->reload_pending = true;	// after the transmission or the hotspot (radio_sm_poll)
		} else {
			reload(sm, now_ms);
		}
		break;
#if CONFIG_SCAN
	case RREQ_SCAN:
		scan_request(sm, req, now_ms);
		break;
#if CONFIG_DUAL_WATCH
	case RREQ_DUAL:
		dual_request(sm, req, now_ms);
		break;
#endif
	case RREQ_SCAN_VFO:
		if (!busy && !sm->ptt) {
			scan_start(sm, SCAN_VFO, (uint32_t)req->arg, req->arg2, now_ms);
		}
		break;
#endif
	case RREQ_BEEP:
		if (req->arg == BEEP_KEY && !sm->set.key_beep) {
			break;
		}
#if CONFIG_BEEP
		if (req->arg2 != 0) {	// later (a speaker test on a radio whose cable mutes the speaker): one at a time
			sm->beep_due = (uint8_t)req->arg;
			sm->beep_due_ms = now_ms + req->arg2;
			break;
		}
		sm->beep_due = BEEP_NONE;
#endif
		beep(sm, (uint8_t)req->arg);
		break;
#if CONFIG_VIBRATE
	case RREQ_VIBRATE:
		vibe_play((vibe_t)req->arg);	// dropped at the next poll on a radio without a motor
		break;
#endif
#if CONFIG_FM_TX_TONES
	case RREQ_TONE_BURST_KEY:
		if (req->arg != 0) {
			if (!sm->view.tone_burst) {
				tone_burst(sm, true, 0, now_ms);
				sm->burst_timed = sm->view.tone_burst;
				sm->burst_key_owned = sm->burst_timed || sm->burst_keyed;
				sm->burst_ms = sm->burst_timed ? now_ms : 0;
			}
			sm->burst_held = sm->burst_timed;
		} else if (sm->burst_key_owned) {
			sm->burst_held = false;
			if (!sm->burst_timed || now_ms - sm->burst_ms >= RADIO_BURST_MIN_MS) {
				tone_burst(sm, false, 0, now_ms);
			}
		}
		break;
	case RREQ_TONE_BURST:
		tone_burst(sm, req->arg != 0, req->arg2, now_ms);
		break;
#endif
#if RADIO_DTMF_RX
#if CONFIG_FIRE_TONES
	case RREQ_FIRE_RESET:
		if (sm->fire_open) {
			sm->fire_open = false;
			sm->view.fire.latched = false;
			sm->view.fire.mute = fire_mutes(sm) != FIRETONE_MUTE_OFF ? RADIO_FIRE_MUTE_WAIT : RADIO_FIRE_MUTE_OFF;
			outputs(sm);
			changed(sm);
		}
		break;
#endif
	case RREQ_DTMF_SEL:
		dtmf_sel_req(sm, req->arg);
		break;
#endif
#if RADIO_SELCALL
	case RREQ_SELCALL:
		sel_start(sm, (uint32_t)req->arg, req->arg2, now_ms);
		break;
#endif
#if CONFIG_DTMF
	case RREQ_DTMF:
		dtmf_key(sm, (char)(req->arg & 0xFF), (req->arg & 0x100) != 0, now_ms);
		break;
#endif
#if CONFIG_P25
	case RREQ_P25_SET:
		// radio_task.c copied the settings in: the engine takes them now, or when its transmission is done (air_tick)
		if (req->arg != 0 && !sm->view.vfo && sm->view.ch.mode == RADIO_MODE_P25) {
			sm->temp_air = true;
			set_temporary(sm);
		}
		if (radio_p25_running()) {
			radio_p25_apply(&sm->view.ch, air_number(sm), p25_own_id(sm));
		}
		changed(sm);
		break;
#endif
#if CONFIG_NXDN
	case RREQ_NXDN_SET:
		// The same for NXDN; a new rate starts the engine over (radio_nxdn_apply)
		if (req->arg != 0 && !sm->view.vfo && sm->view.ch.mode == RADIO_MODE_NXDN) {
			sm->temp_air = true;
			set_temporary(sm);
		}
		if (radio_nxdn_running()) {
			radio_nxdn_apply(&sm->view.ch, air_number(sm));
		} else if (sm->view.ch.mode == RADIO_MODE_NXDN && sm->board_mode == RADIO_MODE_DMR && !BENCH_HELD(sm) &&
			   radio_nxdn_fits()) {
			air_begin(sm);		// not running at the old rate: perhaps at the new one
		}
		radio_nxdn_poll(&sm->view.nxdn);	// the settings in the view now, running or not
		changed(sm);
		break;
#endif
#if CONFIG_M17_PACKET
	case RREQ_M17_SMS:
		// N2UGS: an M17 text message: only on the M17 channel it was asked on, idle (not receiving: the channel is
		// clear), allowed to transmit; keyed once for the packet, which ends by itself. Filed as sent or as failed
		if (sm->view.ch.mode != RADIO_MODE_M17 || req->arg2 != sm->view.ch.rx_hz || !radio_m17_running() ||
		    sm->ptt || sm->standby || sm->power_off_req || sm->air_tx || sm->view.state != RS_IDLE || sm->view.scan ||
		    dual_running(sm) || tx_check(sm) != TXDENY_NONE) {
			(void)radio_m17_sms_take(false, now_ms);
		} else if (radio_m17_sms_take(true, now_ms)) {
			air_key(sm, now_ms, sm->view.ch.tx_hz);
			if (sm->view.state != RS_TX)
				aprs_msg_sent_failed();	// refused at keying (air_key dropped the packet)
			else
				sm->view.tx_auto = true;	// the radio's own transmission, as a WIRES-X request
		}
		changed(sm);
		break;
#endif
#if CONFIG_YSF
	case RREQ_YSF_WX:
		// a WIRES-X request: only on the YSF channel it was asked on, idle, allowed to transmit; it keys the radio
		// once for the request's short Data FR burst, which ends by itself
		if (sm->view.ch.mode != RADIO_MODE_YSF || req->arg2 != sm->view.ch.rx_hz)
			break;
		if (sm->ptt || sm->standby || sm->power_off_req || sm->air_tx ||
		    sm->view.state != RS_IDLE || sm->view.scan || dual_running(sm) ||
		    tx_check(sm) != TXDENY_NONE ||
		    !radio_ysf_wx_stage((uint8_t)req->arg, (uint32_t)req->arg >> 8, now_ms)) {
			if (sm->view.ysf.wx_state != RADIO_WX_WAITING)
				radio_ysf_wx_refused();
		} else {
			air_key(sm, now_ms, sm->view.ch.tx_hz);
			if (sm->view.state != RS_TX)
				radio_ysf_wx_refused();
		}
		radio_ysf_poll(&sm->view.ysf);
		changed(sm);
		break;
	case RREQ_YSF_SET:
		// The same for YSF; a new data type or deviation starts the engine over (radio_ysf_apply)
		if (sm->view.vfo && sm->view.ch.mode == RADIO_MODE_YSF && (req->arg & RADIO_YSF_QUICK_DT)) {
			sm->vfo_ch.vfo_digital &= (uint8_t)~VFO_DIG_YSF_MASK;
			sm->view.ch.vfo_digital = sm->vfo_ch.vfo_digital;
		}
		if (req->arg != 0 && !sm->view.vfo && sm->view.ch.mode == RADIO_MODE_YSF) {
			sm->temp_air = true;
			set_temporary(sm);
		}
		if (radio_ysf_running()) {
			radio_ysf_apply(&sm->view.ch, air_number(sm));
		} else if (sm->view.ch.mode == RADIO_MODE_YSF && sm->board_mode == RADIO_MODE_DMR && !BENCH_HELD(sm) &&
			   radio_ysf_fits()) {
			air_begin(sm);		// not running at the old deviation: perhaps at the new one
		}
		radio_ysf_poll(&sm->view.ysf);	// the settings in the view now, running or not
		changed(sm);
		break;
#endif
#if CONFIG_AIR_RAW
	case RREQ_AIR_BENCH:
		if ((req->arg & 0xFF) != 0) {
			bench_enter(sm, now_ms);
		} else {
			bench_leave(sm, now_ms);
		}
		if ((req->arg >> 8) != 0) {
			sm->bench_seq = (uint8_t)(req->arg >> 8);
		}
		break;
	case RREQ_AIR_TX:
		if ((req->arg & 0xFF) != 0) {
			bench_key(sm, (uint16_t)(req->arg2 > 0xFFFFu ? 0xFFFFu : req->arg2), now_ms);
		} else {
			bench_unkey(sm);
		}
		if ((req->arg >> 8) != 0) {
			sm->bench_seq = (uint8_t)(req->arg >> 8);
		}
		break;
#endif
	default:
		break;
	}
	persist(sm, now_ms);
}

bool radio_volume_soft(void)
{
	return board.radio != NULL && board.radio->volume != NULL && board.power != NULL &&
	       board.power->volume != NULL && board.power->volume() < 0;
}

bool radio_volume_knob(void)
{
	return board.radio != NULL && board.radio->volume != NULL && board.power != NULL &&
	       board.power->volume != NULL && board.power->volume() >= 0;
}

bool radio_volume_settable(void)
{
	return board.radio != NULL && board.radio->volume != NULL;
}

uint8_t radio_volume_percent(uint8_t step)
{
	return (uint8_t)((step * 100u + RADIO_VOLUME_MAX / 2u) / RADIO_VOLUME_MAX);
}

// The stored byte: 0 = the default; bit 7 set = step + 1 on this scale; 1..11 = a step 0..10 stored by the first
// version, scaled to this range (docs/spec/settings-store.md 3)
uint8_t radio_volume_step(uint8_t stored)
{
	if (stored == 0) {
		return RADIO_VOLUME_DEFAULT;
	}
	if (stored & 0x80u) {
		unsigned n = stored & 0x7Fu;
		return (uint8_t)(n == 0 || n - 1u > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : n - 1u);
	}
	unsigned old = stored > 11 ? 10u : stored - 1u;
	return (uint8_t)((old * RADIO_VOLUME_MAX + 5u) / 10u);
}

uint8_t radio_beep_level(uint8_t cap, int16_t volume_percent)
{
	if (volume_percent < 0 || volume_percent >= cap) {
		return cap;
	}
	return (uint8_t)volume_percent;
}

uint8_t radio_volume_stored(uint8_t step)
{
	return (uint8_t)(0x80u | ((step > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : step) + 1u));
}

// Follow a volume knob the MCU reads (soft volume): pass changes of 2 % or more, and the ends exactly. A radio with
// no knob (volume() = -1) gets the stored step instead, and a knob radio the debug link's override
// (radio-features.md 4.2)
static void follow_volume(radio_sm_t *sm)
{
	if (board.radio->volume == NULL || board.power == NULL || board.power->volume == NULL) {
		return;
	}
	int v = board.power->volume();
	uint8_t src = RVOL_KNOB;
	if (v >= 0) {
		// The knob's own position, with the same 2 % filter as the level below, in force or not: the UI shows the
		// unlock hint when a held knob turns
		int dk = v - sm->knob_seen;
		if (sm->knob_seen < 0 || dk >= 2 || dk <= -2 || ((v == 0 || v == 100) && v != sm->knob_seen)) {
#if CONFIG_FIRE_TONES
			if (sm->knob_seen >= 0 && sm->fire_loud.on) {
				fire_loud_end(sm);	// the knob turned after a page: its level again
			}
#endif
			sm->knob_seen = (int16_t)v;
			sm->view.volume_knob = (int8_t)v;
			changed(sm);
		}
	}
	if (v < 0) {
		v = radio_volume_percent(sm->vol_step);
		src = RVOL_SOFT;
	} else if (sm->vol_override >= 0) {
		v = radio_volume_percent((uint8_t)sm->vol_override);
		src = RVOL_OVERRIDE;
	}
	else if (sm->vol_hold && sm->volume_sent >= 0) {
		// Keys locked with the knob lock on: the level in force stays. Let go, the knob's level goes out at once
		v = sm->volume_sent;
		src = RVOL_HOLD;
	}
#if CONFIG_FIRE_TONES
	if (sm->fire_loud.on) {
		uint8_t loud = radio_volume_percent(FIRE_ALERT_VOLUME_STEP);
		if (v < loud) {
			v = loud;	// a page heard with the volume all the way down: the alert volume (fire_loud.h)
		}
	}
#endif
	if (src != sm->view.volume_src || sm->vol_step != sm->view.volume_step ||
	    sm->vol_override != sm->view.volume_override) {
		sm->view.volume_src = src;
		sm->view.volume_step = sm->vol_step;
		sm->view.volume_override = sm->vol_override;
		changed(sm);
	}
	int d = v - sm->volume_sent;
	if (sm->volume_sent < 0 || d >= 2 || d <= -2 || ((v == 0 || v == 100) && v != sm->volume_sent)) {
		sm->volume_sent = (int16_t)v;
		sm->view.volume = (int8_t)v;
		changed(sm);
		board.radio->volume((uint8_t)v);
	}
}

// Battery monitor: a reading a second, none during or just after a transmission. A radio that measures its supply
// instead gets the reading a second for display, and nothing acts on it: no thresholds are defined for a supply
static void battery_poll(radio_sm_t *sm, uint32_t now_ms)
{
	bool tx = sm->view.state == RS_TX;
#if CONFIG_DMR
	tx = tx || sm->dmr_keyed;
#endif
	if (tx) {
		sm->tx_end_ms = now_ms;
		return;
	}
	if (board_volts() == BOARD_VOLTS_SUPPLY) {
		if (now_ms - sm->batt_ms >= RADIO_BATT_PERIOD_MS) {
			sm->batt_ms = now_ms;
			sm->view.supply_mv = board.power->supply_mv();
		}
		return;
	}
	if (!board_has_battery() || board.power == NULL || board.power->battery_mv == NULL || now_ms - sm->batt_ms < RADIO_BATT_PERIOD_MS ||
			(sm->tx_end_ms != 0 && now_ms - sm->tx_end_ms < RADIO_BATT_TX_QUIET_MS)) {
		return;
	}
	sm->batt_ms = now_ms;
	uint16_t mv = board.power->battery_mv();
	uint8_t pct = board.power->battery_pct != NULL ? board.power->battery_pct() : 0;
	batt_event_t ev = batt_update(&sm->batt, mv, board.battery_low_mv, board.battery_critical_mv, now_ms);
	// Publish changes large enough to change the Battery page's displayed tenth of a volt.
	bool voltage_changed = (sm->view.battery_mv + 50u) / 100u != (mv + 50u) / 100u;
	sm->view.battery_mv = mv;
	if (voltage_changed || sm->view.battery != sm->batt.level || sm->view.battery_pct != pct) {
		sm->view.battery = sm->batt.level;
		sm->view.battery_pct = pct;
		changed(sm);
	}
	if (ev == BATT_EV_LOW) {
		beep(sm, BEEP_BATTERY_LOW);
	} else if (ev == BATT_EV_CRITICAL) {
		beep(sm, BEEP_BATTERY_CRIT);
	}
	bool off = sm->set.battery_off_s != 0 &&
		batt_critical_for(&sm->batt, now_ms) >= (uint32_t)sm->set.battery_off_s * 1000u;
	if (off != sm->view.power_off) {
		sm->view.power_off = off;
		changed(sm);
	}
}

#if CONFIG_BATTERY_SAVE
static bool save_allowed(const radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_CW
	if (cw_tool_in_use(sm))
		return false;
#endif
#if CONFIG_TONE_SCAN
	if (tone_scan_active(sm))
		return false;
#endif
	if (sm->set.rx_save == 0 || board.radio->rx_sleep == NULL || sm->view.ch.mode != RADIO_MODE_FM || sm->hotspot ||
			sm->view.state != RS_IDLE || sm->view.monitor || sm->ptt || sm->view.ch.no_eco || sm->view.bcast) {
		return false;
	}
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF || aprs_rf_pending() || aprs_rx_listening()) {
		return false;	// a sleeping receiver misses packets
	}
#endif
#if RADIO_MDC_RX
	if (sm->mdc_rx) {
		return false;	// ... and the ID at the start of a transmission
	}
#endif
#if CONFIG_SCAN
	if (scan_on(&sm->scan)) {
		return false;
	}
#endif
#if CONFIG_VOX
	if (sm->set.vox != RADIO_VOX_OFF) {
		return false;	// VOX listens to the microphone; keep the radio fully awake
	}
#endif
	return now_ms - sm->activity_ms >= (uint32_t)sm->set.rx_save_idle_s * 1000u;
}

// Receiver duty cycling while idle on an FM channel. True: skip this poll's status and squelch (asleep, or the
// readings right after waking)
static bool save_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (!save_allowed(sm, now_ms)) {
		if (sm->save_on) {
			if (sm->save_asleep) {
				board.radio->rx_sleep(false);
			}
			sm->save_on = sm->save_asleep = false;
			sm->view.rx_sleeping = false;
			changed(sm);
		}
		return false;
	}
	if (!sm->save_on) {
		sm->save_on = true;
		sm->save_asleep = false;
		sm->save_ms = now_ms;
	}
	uint32_t t = now_ms - sm->save_ms;
	if (sm->save_asleep) {
		uint32_t sleep_ms = (uint32_t)RADIO_SAVE_SLEEP_MS << (sm->set.rx_save - 1u);	// x1, x2, x4
		if (t >= sleep_ms) {
			board.radio->rx_sleep(false);
			sm->save_asleep = false;
			sm->save_ms = now_ms;
			sm->view.rx_sleeping = false;
			changed(sm);
		}
		return true;
	}
	if (t < RADIO_SAVE_SETTLE_MS) {
		return true;
	}
	if (t >= RADIO_SAVE_WAKE_MS) {
		board.radio->rx_sleep(true);
		sm->save_asleep = true;
		sm->save_ms = now_ms;
		sm->view.rx_sleeping = true;
		changed(sm);
		return true;
	}
	return false;
}
#endif

// Polls of noise above the line before the squelch closes
static uint8_t close_polls(void)
{
#if CONFIG_APRS_RX
	if (aprs_rx_listening()) {
		return RADIO_SQL_CLOSE_POLLS_APRS;
	}
#endif
	return RADIO_SQL_CLOSE_POLLS;
}

#if CONFIG_VOX
static bool vox_enabled(const radio_sm_t *sm)
{
#if CONFIG_CW
	if (cw_tool_in_use(sm) || sm->cw_audio_guard)
		return false;
#endif
	if (sm->set.vox == RADIO_VOX_OFF || sm->set.vox_level == 0 || sm->view.ch.mode != RADIO_MODE_FM || sm->hotspot ||
			board.power == NULL || board.power->mic_level == NULL) {
		return false;
	}
	return sm->set.vox == RADIO_VOX_ALL || sm->view.ch.vox;
}

// Key on voice, unkey vox_tail_ms after it stops. Never keyed by received audio (squelch open, monitor, just after)

static void vox_poll(radio_sm_t *sm, uint32_t now_ms)
{
	if (!sm->vox_keyed) {
		if (sm->ptt || !vox_enabled(sm)) {
			sm->vox_count = 0;
			return;
		}
		bool rx_audio = sm->view.state == RS_RX || sm->view.monitor ||
			(sm->view.last_rx_ms != 0 && now_ms - sm->view.last_rx_ms < RADIO_VOX_RX_GUARD_MS);
		uint8_t level = board.power->mic_level();
		if (rx_audio || level < 100u - 8u * sm->set.vox_level) {
			sm->vox_count = 0;
			return;
		}
		if (++sm->vox_count < RADIO_VOX_ATTACK_POLLS) {
			return;
		}
		sm->vox_count = 0;
		sm->vox_quiet_ms = 0;
		ptt_down(sm, now_ms);
		sm->vox_keyed = sm->ptt;
		sm->view.vox_keyed = sm->vox_keyed;
		changed(sm);
		return;
	}
#if CONFIG_FM_TX_TONES
	if (sm->view.tone_burst) {
		sm->vox_quiet_ms = 0;	// the quiet tail starts after the burst restores the microphone
		return;
	}
#endif
	uint8_t level = vox_enabled(sm) ? board.power->mic_level() : 0;
	if (level >= 100u - 8u * sm->set.vox_level) {
		sm->vox_quiet_ms = 0;
		return;
	}
	if (sm->vox_quiet_ms == 0) {
		sm->vox_quiet_ms = now_ms != 0 ? now_ms : 1;
	} else if (now_ms - sm->vox_quiet_ms >= sm->set.vox_tail_ms) {
		sm->vox_keyed = false;
		sm->view.vox_keyed = false;
		ptt_release(sm, true, now_ms);
		changed(sm);
	}
}
#endif

#if CONFIG_DMR
// The RSSI to publish for this poll's reading: the peak of the last RADIO_RSSI_HOLD_MS while the DMR path runs (the
// call stack, or an SFR repeater role: a reading in an empty slot, or one of the repeater's own, is the floor), the
// reading itself otherwise (FM, idle, hotspot). The squelch and scan keep using the raw reading.
static int16_t rssi_held(radio_sm_t *sm, int16_t rssi_dbm)
{
	if (!sm->dmr_running && !sm->sfr_rpt) {
		sm->rssi_ring_n = 0;
		return rssi_dbm;
	}
	sm->rssi_ring[sm->rssi_ring_pos] = rssi_dbm;
	sm->rssi_ring_pos = (uint8_t)((sm->rssi_ring_pos + 1u) % RADIO_RSSI_HOLD_POLLS);
	if (sm->rssi_ring_n < RADIO_RSSI_HOLD_POLLS) {
		sm->rssi_ring_n++;
	}
	int16_t peak = sm->rssi_ring[0];
	for (uint8_t i = 1; i < sm->rssi_ring_n; i++) {
		if (sm->rssi_ring[i] > peak) {
			peak = sm->rssi_ring[i];
		}
	}
	return sm->rssi_ring_n > 0 ? peak : rssi_dbm;
}
#else
static int16_t rssi_held(radio_sm_t *sm, int16_t rssi_dbm)
{
	(void)sm;
	return rssi_dbm;
}
#endif

void radio_sm_poll(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_MONITOR_SCAN
	if (sm->monitor_session.owns_rx) {
		sm->led_now = now_ms;
		follow_volume(sm);
		battery_poll(sm, now_ms);
		return;
	}
#endif
	radio_status_t st;
#if CONFIG_RSSI_GRAPH
	sm->view.rssi_sample_hz = 0;
#endif
	sm->led_now = now_ms;
	if (sm->led_timed || sm->deny_led || ptt_line_stuck()) {
		outputs(sm);	// as in radio_sm_tick: some paths below return before their outputs()
	}
	// codeplug_serial() before zone_edit_busy(): a zone write that moved indexes has its log entry by then
	if ((sm->reload_pending || codeplug_serial() != sm->codeplug_serial || ZONES_MOVED(sm)) && !ZONE_WRITE_BUSY() &&
	    !sm->hotspot && !BENCH_HELD(sm) && !sm->ptt && sm->view.state != RS_TX && !sm->standby) {
		reload(sm, now_ms);
		persist(sm, now_ms);
	}
#if CONFIG_FIRE_TONES
	fire_loud_service(sm, now_ms);
#endif
	follow_volume(sm);
	battery_poll(sm, now_ms);
#if CONFIG_BEEP
	bool shared = voice_streaming();
	if (sm->beep_due != BEEP_NONE && (int32_t)(now_ms - sm->beep_due_ms) >= 0) {
		uint8_t b = sm->beep_due;
		sm->beep_due = BEEP_NONE;
		beep(sm, b);
	}
	beep_service(shared, now_ms);
#endif
#if CONFIG_VIBRATE
	vibe_service(now_ms, board.power != NULL ? board.power->vibrate : NULL);
#endif
#if CONFIG_NET_USRP || CONFIG_APRS_RX
	audio_mux_service(now_ms);	// the stream for a host audio session or APRS (after the beep: it may have stopped it)
#endif
#if CONFIG_NET_USRP
	host_audio_watch(sm, now_ms);
#endif
#if RADIO_MDC_RX
	mdc_rx_service(sm, now_ms);	// before APRS: it lets go of the receive audio first where APRS listens
#endif
	// Soft off: the receiver is asleep and nothing may transmit (an APRS beacon included). Battery monitoring and
	// the beeps above already ran; the rest of the poll (squelch, scan, time-out) has nothing to do while asleep
	if (sm->standby) {
		outputs(sm);
		return;
	}
#if CONFIG_APRS
#if CONFIG_CW
	if (!cw_tool_in_use(sm) && !sm->cw_audio_guard)
#endif
		aprs_poll(sm, now_ms);	// before battery saving: beacons are due while the receiver sleeps too
#endif
#if CONFIG_FM && CONFIG_BEEP
	fm_permit_poll(sm, now_ms);
#endif
	// The reference trim changed (RREQ_RETUNE): one tune once it has held still, so stepping it drops a reception once,
	// not at every step. It waits for an APRS job; while transmitting or a hotspot, for the end of it
	if (sm->retune_due && (int32_t)(now_ms - sm->retune_due_ms) >= 0) {
		bool aprs = false;
#if CONFIG_APRS_AFSK
		aprs = sm->aprs_phase != APRS_RF_OFF;
#endif
		if (sm->view.state == RS_TX || sm->hotspot || BENCH_HELD(sm)) {
			sm->retune_due = false;
			sm->retune_pending = true;
		} else if (!aprs) {
			tune(sm, now_ms);
		}
	}
#if CONFIG_BATTERY_SAVE
	if (save_poll(sm, now_ms)) {
		outputs(sm);
		return;
	}
#endif
	// An APRS job has the channel receiver on its own frequency in FM: its carrier sense reads that receiver as is
	bool own_rx = true;
#if CONFIG_APRS_AFSK
	own_rx = sm->aprs_phase == APRS_RF_OFF;
#endif
	(void)own_rx;
#if CONFIG_AIR_RAW || CONFIG_TETRA
	if (sm->air_bench || radio_mode_tetra(sm->view.ch.mode)) {
#if CONFIG_TETRA
		if (radio_tetra_running()) {
			board.radio->status(&st);
			sm->view.rssi_dbm = st.rssi_dbm;
			radio_tetra_level(st.rssi_dbm);
		}
#endif
		outputs(sm);
		return;		// the bench has the modem: no squelch, scan or time-out here (bench_tick caps a keying)
	}
#endif
	st.pll = RADIO_PLL_UNKNOWN;	// boards that don't read the lock leave it
#if CONFIG_BCAST_FM
	if (sm->view.bcast && own_rx)
		bcast_status(sm, &st);
	else
#endif
	board.radio->status(&st);
#if CONFIG_AM_RX
	if (sm->view.am && own_rx) {
		st.tone_ok = true;	// no sub-audio in AM; the board gives the AM squelch value (hal_radio.h rx_am)
	}
#endif
#if CONFIG_DMR_REPLAY
	if ((ambeVoiceReplayFlags() & AMBE_REPLAY_PLAYING) && replay_carrier(sm, &st))
		ambeVoiceReplayCancel();
#endif
	sm->view.rssi_dbm = rssi_held(sm, st.rssi_dbm);
#if CONFIG_RSSI_GRAPH
	if (own_rx && !sm->hotspot && !sm->view.scan && sm->view.state != RS_TX && st.rssi_dbm < 0) {
		sm->view.rssi_sample_hz = sm->view.ch.rx_hz;
		sm->view.rssi_sample_ms = now_ms;
		sm->view.rssi_sample_dbm = st.rssi_dbm;
	}
#endif
	sm->view.noise = st.noise;
	sm->view.pll = st.pll;
#if CONFIG_TONE_SCAN
	if (tone_scan_active(sm)) {
		activity(sm, now_ms);
		tone_scan_poll(sm, &st, now_ms);
		return;
	}
#endif
#if CONFIG_DMR
	// The modem may not report a level per burst: then the call's level is the held one while a call is heard. A
	// finished call keeps its last value (dmr_publish leaves it alone once the stack's own is 0 and the state is idle).
	if (sm->view.dmr.state == RDMR_RX || sm->view.dmr.state == RDMR_RX_OTHER) {
		const dmr_call_view_t *cv = dmr_call_view();
		int16_t level = cv->rssi_dbm != 0 ? cv->rssi_dbm : sm->view.rssi_dbm;
		int move = level - sm->view.dmr.rssi_dbm;
		if (sm->view.dmr.rssi_dbm == 0 || move >= RADIO_RSSI_DEADBAND_DB || move <= -RADIO_RSSI_DEADBAND_DB) {
			sm->view.dmr.rssi_dbm = level;
			changed(sm);
		}
	}
#endif
	rx_sens_gate(sm, now_ms);
	int drift = sm->view.rssi_dbm - sm->rssi_published;
	if (drift >= RADIO_RSSI_DEADBAND_DB || drift <= -RADIO_RSSI_DEADBAND_DB) {
		sm->rssi_published = sm->view.rssi_dbm;
		changed(sm);
	}
#if CONFIG_APRS_AFSK
	if (sm->aprs_phase != APRS_RF_OFF) {
		aprs_rf_service(sm, &st, now_ms);	// on the APRS frequency: no squelch, scan or time-out here
		outputs(sm);
		return;
	}
#endif
#if CONFIG_SCAN
#if CONFIG_P25_TRUNK && CONFIG_SCAN
	// W2WFP (w2wfp.md 26): the trunked talk group scan belongs to the channel it started on
	if (sm->tscan && (sm->view.vfo || sm->view.channel_number != sm->tscan_ch || !radio_p25_trunked())) {
		tscan_stop(sm);
	}
#endif
	// W2WFP: the paused scan resumes once the conversation is over: no PTT and no signal for w2_resume_ms; a reply
	// restarts the wait (w2wfp.md 19)
	if (sm->w2_resume == 2 && !scan_on(&sm->scan) && !sm->ptt && !sm->hotspot) {
		if (sm->view.state == RS_TX || sm->view.state == RS_RX) {
			sm->w2_resume_at = now_ms;
		} else if (now_ms - sm->w2_resume_at >= sm->w2_resume_ms) {
			sm->w2_resume = 0;
			sm->view.scan_resume = 0;
			scan_start(sm, SCAN_ZONE, 0, 0, now_ms);
			changed(sm);
		}
	}
	if (scan_on(&sm->scan) && !sm->ptt && sm->view.state != RS_TX && sm->view.state != RS_TX_DENIED && !sm->hotspot) {
		uint32_t steps = sm->scan.steps;
		scan_service(sm, &st, now_ms);
		if (sm->scan.steps != steps) {
			outputs(sm);
			return;		// retuned: this poll's readings belong to the last stop
		}
	}
#if CONFIG_DUAL_WATCH
	else if (dual_running(sm) && !sm->hotspot) {
		scan_talked(&sm->scan, now_ms);	// transmitting: the wait after it starts when it ends
	}
#endif
#endif
#if CONFIG_VOX
	vox_poll(sm, now_ms);
	if (vox_enabled(sm) != sm->view.vox_on) {
		sm->view.vox_on = !sm->view.vox_on;
		changed(sm);
	}
#endif
#if CONFIG_DMR
	if (sm->hotspot) {
		// Carrier for the host's listen before talk: the noise reading against the squelch level's threshold
		uint8_t sq = sm->view.squelch != 0 ? sm->view.squelch : RADIO_SQUELCH_DEFAULT;
		sm->hs_carrier = st.noise < radio_sm_squelch_open_below(sq);
		outputs(sm);
		return;
	}
#if CONFIG_DMR_ROAMING
	roam_service(sm, &st, now_ms);
#endif
	if (sm->dmr_running) {
		return;		// the state follows the call stack (radio_sm_tick), and the stack keeps its own TX time-out
	}
#if CONFIG_SFR
	if (sm->sfr_rpt) {
		return;		// the state follows the repeater (sfr_rpt_tick)
	}
#endif
#endif
#if CONFIG_AIR
	if (air_running() || air_mode(sm->view.ch.mode)) {
		air_poll_tx(sm, now_ms);
		outputs(sm);
		return;		// the state follows the engine (air_tick)
	}
#endif

	if (sm->view.state == RS_TX) {
#if CONFIG_FM_TX_TONES
		if (sm->burst_end_ms != 0 && sm->view.tone_burst && (int32_t)(now_ms - sm->burst_end_ms) >= 0) {
			tone_burst(sm, false, 0, now_ms);	// its "off" never came: unkey as the off would
			if (sm->view.state != RS_TX) {
				return;
			}
		}
		if (sm->roger_ms != 0) {
			roger_poll(sm, now_ms);
			if (sm->view.state != RS_TX) {
				return;
			}
		}
#endif
#if CONFIG_MDC1200
		if (sm->mdc_phase != MDC_OFF
#if CONFIG_FM_TX_TONES && CONFIG_SIG_TONES
		    && !sm->roger_lead
#endif
		   ) {
			mdc_poll(sm, now_ms);
			if (sm->view.state != RS_TX) {
				return;
			}
		}
#endif
#if CONFIG_SUBTONE
		if (sm->tail_ms != 0) {
			tail_poll(sm, now_ms);
			if (sm->view.state != RS_TX) {
				return;
			}
		}
#endif
#if CONFIG_DTMF_PTTID
		if (sm->pid_phase != PID_OFF) {
			pid_poll(sm, now_ms);
			if (sm->view.state != RS_TX) {
				return;
			}
		}
#endif
#if CONFIG_DTMF
#if CONFIG_DTMF_PTTID
		if (sm->pid_phase == PID_OFF)	// the PTT ID owns the pairs while it goes out
#endif
			dtmf_poll(sm, now_ms);	// PTT is up during the tail: no digit sounds over it
#endif
		tx_timer(sm, now_ms);
		if (sm->view.tot_s != 0 && sm->view.tx_elapsed_ms >= (uint32_t)sm->view.tot_s * 1000) {
			dtmf_cancel(sm, now_ms);
#if CONFIG_FM_TX_TONES
			// Keep side-key ownership so its release clears the time-out denial.
			sm->burst_timed = sm->burst_held = false;
			sm->burst_ms = sm->burst_end_ms = 0;
			if (sm->roger_ms != 0 || sm->view.tone_burst) {
				roger_cancel(sm);
				if (sm->view.tone_burst)
					tx_tone(0);
				sm->fm_end_tone_pending = false;
				sm->view.tone_burst = false;
			}
#endif
#if CONFIG_SUBTONE
			tail_cancel(sm);
#endif
#if CONFIG_MDC1200
			mdc_cancel(sm);
#endif
#if CONFIG_DTMF_PTTID
			pid_cancel(sm);
#endif
			board.radio->tx_off();
			deny(sm, TXDENY_TIMEOUT);	// until PTT is released
			if (!sm->ptt) {
				fm_tx_end(sm, true, now_ms);	// the roger beep ran into the time-out: nothing holds the deny
			}
		}
		return;
	}
	if (sm->view.state == RS_TX_DENIED && !sm->deny_rx) {
		return;
	}

	// Open on carrier (noise below the level's threshold) and the RX tone, both; the monitor overrides (outputs())
	follow_tone(sm, st.tone_ok);
	uint8_t sq = sm->view.squelch;
	uint8_t threshold = radio_sm_squelch_open_below(sq);
	unsigned open_below = threshold + fm_squelch_open_margin(sm, sq);
	unsigned close_below = threshold + RADIO_SQL_HYST_DB;
	bool listening = bcast_listening(sm);
	// W2WFP (w2wfp.md 36): with the squelch set, a carrier under the receive sensitivity's level doesn't open it
	bool sens_ok = sq == 0 || st.rssi_dbm >= rx_sens_floor_dbm(sm->set.rx_sens);
	bool opens = (listening || (sm->view.tone_ok && sens_ok && (sq == 0 || st.noise < open_below))) &&
		     !dual_peeking(sm) && !parked(&sm->view.ch);
	bool holds = listening || (sm->view.tone_ok && (sq == 0 || st.noise < close_below));

	if (sm->view.state == RS_IDLE) {
		if (opens) {
			sm->view.state = RS_RX;
			sm->close_count = 0;
#if RADIO_MDC_RX
			// A new reception: an MDC-1200 ID heard a moment before the squelch opened is its start burst, an older
			// one (heard with the squelch closed) is not this caller's
			if (sm->view.ch.mode == RADIO_MODE_FM && now_ms - sm->view.mdc.last_ms > RADIO_MDC_RX_LEAD_MS) {
				sm->view.mdc.source = 0;
			}
#endif
			changed(sm);
		}
	} else if (holds) {
		activity(sm, now_ms);
		sm->close_count = 0;
	} else if (++sm->close_count >= close_polls() || (sq != 0 && close_polls() == RADIO_SQL_CLOSE_POLLS &&
			   st.noise >= close_below + RADIO_SQL_FAST_CLOSE_DB)) {
		bool was_rx = sm->view.state == RS_RX;
		if (sm->view.state == RS_TX_DENIED) {
			// A busy refusal over a reception (deny_rx): its audio stops where the squelch closes; the refusal
			// stays until PTT is released
			sm->deny_rx = false;
			sm->close_count = 0;
		} else {
			end_reception(sm, now_ms);
		}
		changed(sm);
		// The channel is free again: the idle tone (a scan landing or a broadcast listen has none)
		// (not within a second of our own transmission: the end tone just played and the squelch tail is not a call)
		if (was_rx && !listening && sm->view.ch.mode == RADIO_MODE_FM && now_ms - sm->tx_end_ms > 1000u &&
		    sig_local_on(sm, SIG_EV_IDLE)) {
			sig_local(sm, SIG_EV_IDLE);
		}
	}
	outputs(sm);
}

#if CONFIG_SFR
// The repeater role: its runner, the state shown (receiving while it repeats a call), and back to an ordinary channel
// once the radio may not transmit any more (TX inhibit set, the battery critical)
static void sfr_rpt_tick(radio_sm_t *sm, uint32_t now_ms)
{
	radio_sfr_view_t v;

#if CONFIG_SFR_CWID
	if (sm->cw_phase != 0) {
		return;		// the ID is being keyed (cw_service); the role starts again after it
	}
#endif
	if (sfr_rpt_wait(sm)) {
		sfr_rpt_end(sm);
		dmr_begin(sm);
		changed(sm);
		return;
	}
	radio_sfr_poll(now_ms);
	radio_sfr_get_view(&v);
#if CONFIG_SFR_CWID
	if (radio_cwid_due(&sm->cwid, radio_cwid_interval_ms(sm->set.sfr_cwid), v.keyed || v.inbound_busy, now_ms)) {
		cw_start_sfr(sm, now_ms);
		return;
	}
#endif
	uint8_t state = v.inbound_busy ? RS_RX : RS_IDLE;
	if (v.keyed != sm->view.dmr.sfr_keyed || v.inbound_busy != sm->view.dmr.sfr_busy || state != sm->view.state) {
		sm->view.dmr.sfr_keyed = v.keyed;
		sm->view.dmr.sfr_busy = v.inbound_busy;
		if (state == RS_IDLE && sm->view.state == RS_RX) {
			end_reception(sm, now_ms);
		}
		sm->view.state = state;
		changed(sm);
	}
	outputs(sm);
}
#endif

// N2UGS: a channel with an RX tone shuts its speaker when the tone goes, not only when the squelch closes, so the noise
// after the other station's carrier isn't heard (radio-features.md 3.5). The speaker alone: the reception, a scan's hold
// and the page decoders follow the poll as before, and a tone that comes back is heard again at once
static void tone_tail_tick(radio_sm_t *sm)
{
	bool mute = false;
	radio_status_t st;
	if (sm->view.state == RS_RX && tone_needed(sm) && !sm->view.monitor && board.radio->tail_status != NULL
#if CONFIG_APRS_AFSK
	    && sm->aprs_phase == APRS_RF_OFF
#endif
	    ) {
		if (!board.radio->tail_status(sm->view.ch.rx_hz, &st)) {
			return;
		}
		uint8_t sq = sm->view.squelch != 0 ? sm->view.squelch : RADIO_SQUELCH_DEFAULT;
		if (st.noise >= radio_sm_squelch_open_below(sq) + RADIO_SQL_HYST_DB + RADIO_SQL_FAST_CLOSE_DB) {
			sm->tail_count = RADIO_TAIL_TICKS;
		} else if (st.tone_ok) {
			sm->tail_count = 0;
		} else if (st.noise <= RADIO_TAIL_STRONG && sm->tail_count < RADIO_TAIL_TICKS) {
			sm->tail_count++;
		}
		mute = sm->tail_count >= RADIO_TAIL_TICKS;
	} else {
		sm->tail_count = 0;
	}
	if (mute != sm->tail_mute) {
		sm->tail_mute = mute;
		outputs(sm);
	}
}

void radio_sm_tick(radio_sm_t *sm, uint32_t now_ms)
{
#if CONFIG_TETRA
	tetra_tick(sm, now_ms);
	if (radio_tetra_running() || radio_mode_tetra(sm->view.ch.mode))
		return;
#endif
#if CONFIG_MONITOR_SCAN
	if (sm->monitor_session.owns_rx) {
		monitor_tick(sm, now_ms);
		return;
	}
	if (sm->view.ch.mode == RADIO_MODE_AUTO && !sm->auto_suspended && !sm->view.scan &&
	    !radio_listen_band(sm->view.ch.rx_hz) && !sm->standby && !sm->hotspot && !sm->ptt) {
		uint32_t hz = sm->view.ch.rx_hz;
		struct mc_cfg cfg = { .lo = hz, .hi = hz, .step = 10, .threshold = AUTO_THRESHOLD_DBM,
			.filter = MC_DIGITAL, .auto_resume = true, .auto_digital = true };
		if (radio_sm_monitor_start(sm, &cfg, now_ms))
			return;
	}
#endif
	sm->led_now = now_ms;
	ptt_gate_tick(sm, now_ms);
	w2_fm_tick(sm, now_ms);
	tone_tail_tick(sm);
	if (codeplug_kv_serial() != kv_seen) {
		kv_load(sm, now_ms);	// a key written (menu, debug link): its value only, without a codeplug reload
	}
#if RADIO_SELCALL
	sel_tick(sm, now_ms);
#endif
#if CONFIG_FM_TX_TONES
	if (sm->burst_timed && !sm->burst_held && now_ms - sm->burst_ms >= RADIO_BURST_MIN_MS) {
		tone_burst(sm, false, 0, now_ms);
	}
#endif
#if RADIO_SM_CW
	cw_service(sm, now_ms);
#endif
#if CONFIG_CW
	cw_tool_tick(sm, now_ms);
#endif
#if CONFIG_DMR
	if (sm->dmr_running) {
		dmr_call_poll(now_ms);
		dmr_follow(sm, now_ms);
		one_shot_follow(sm, now_ms);
#if CONFIG_SCAN
		scan_dmr_early_sample(sm, now_ms);
#endif
	}
#if CONFIG_SFR
	if (sm->sfr_rpt) {
		sfr_rpt_tick(sm, now_ms);
	} else if (sm->sfr_denied && sm->dmr_running && !sm->ptt && sm->view.state == RS_IDLE && !sfr_rpt_wait(sm)) {
		dmr_begin(sm);		// the repeater role back, between calls
		changed(sm);
	}
#endif
#if CONFIG_DMR_DATA_CORE
	data_tick(sm, now_ms);	// also off DMR: requests fail at once, ARS keeps its state. A list it starts is queued
				// to the modem at once (dmr_call_data_tx)
#endif
#if CONFIG_DMR_EMERGENCY
	emergency_tick(sm, now_ms);
#endif
#if CONFIG_DMR_TRUNK
	t3_tick(sm, now_ms);
#endif
#endif
#if CONFIG_AIR
	if (air_running()) {
		air_permit_poll(sm, now_ms);
		air_tick(sm, now_ms);
	}
#endif
#if CONFIG_SCAN
	scan_fast_tick(sm, now_ms);
#endif
#if CONFIG_AIR_RAW
	if (sm->bench_keyed) {
		bench_tick(sm, now_ms);
	}
#endif
#if CONFIG_DMR_REPLAY
	if (ambeVoiceReplayFlags() & AMBE_REPLAY_PLAYING) {
		if (replay_idle(sm, now_ms)) {
			activity(sm, now_ms);
			ambeVoiceReplayService();
		} else
			ambeVoiceReplayCancel();
	}
	replay_publish(sm);
#endif
	if (sm->led_timed || sm->deny_led || ptt_line_stuck()) {
		outputs(sm);	// a blink or the deny flash runs on time, not only when the state changes
	}
}
