// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The ui_svc.h calls the radio core answers: the talk target and the one-shot target of the focused row
// (docs/spec/dmr-voice.md), the temporary channel changes (timeslot, color code, mode), the hear all, monitor and VOX
// latches, privacy with the stored key, scan, key beeps and the radio's settings (docs/spec/radio-features.md).
// These are the strong definitions; ui_svc_stub.c keeps the weak ones for what other packages still have to provide.
#include "ui_svc.h"
#include "board.h"
#include "radio/radio.h"
#include "radio/radio_bands.h"
#include "radio/radio_sm.h"	// radio_sm_scan_list_of
#include "radio/beep.h"
#include "radio/vibe.h"
#include "radio/mic_gain.h"
#include "radio/voice_audio.h"
#include "radio/ref_trim.h"
#include "radio/radio_cwid.h"
#include "radio/radio_bcast.h"
#include "codeplug/codeplug_modes.h"	// channel kinds: a trunked one is never watched
#include "codeplug/codeplug_kv.h"	// the strip's scan list name (ui_svc_scan_list_name)
#include "input/input.h"
#include "settings/settings.h"
#include <string.h>
#include "config.h"
#if CONFIG_POSITION
#include "position/position.h"
#endif
#if CONFIG_DMR_PRIVACY
#include "dmr/dmrPrivacy.h"
#endif
#if CONFIG_DMR
#include "dmr/ambe/ambeVoice.h"
#endif
#if CONFIG_NXDN
#include "radio/radio_nxdn.h"
#endif
#if CONFIG_YSF
#include "radio/radio_ysf.h"
#endif
#if CONFIG_M17
#include "radio/radio_m17.h"
#endif
#if CONFIG_P25
#include "radio/radio_p25.h"
#endif


uint32_t ui_svc_feat_voice(void)
{
	uint32_t f = CONFIG_FM ? UI_FEAT_MONITOR_LATCH : 0;
	if (CONFIG_VOX) {
		f |= UI_FEAT_VOX;
	}
	if (CONFIG_DMR) {
		f |= UI_FEAT_TALK_TARGET | UI_FEAT_TIMESLOT | UI_FEAT_COLOR_CODE | UI_FEAT_HEAR_ALL;
		if (CONFIG_FM) {
			f |= UI_FEAT_MODE;
		}
		if (CONFIG_DMR_PRIVACY) {
			f |= UI_FEAT_PRIVACY;
		}
	}
	return f;
}

// The radio core's settings, read again for every change so one made elsewhere (the debug link, a host, the radio
// core) is kept. radio_get_settings answers with the last ones set until the radio task has taken them in, so a run
// of changes (ui_svc_apply, ui_svc_vox) never reads back a value from before its own last one. Static: off the UI
// task's stack
static radio_settings_t rs;

static radio_settings_t *rs_copy(void)
{
	radio_get_settings(&rs);
	return &rs;
}

static void rs_send(const radio_settings_t *was)
{
	if (memcmp(was, &rs, sizeof rs) != 0) {
		radio_set_settings(&rs);
	}
}

#if CONFIG_FM
// FM monitor latch: the squelch held open until off (a press of the MONITOR key ends it too)
bool ui_svc_monitor(bool on)
{
	radio_req_monitor(on);
	return true;
}
#endif

#if CONFIG_VOX
// VOX on every FM channel, or off (radio_settings_t.vox; saved by the radio core). view.vox_on says whether it listens.
// False on a radio that can't measure the mic (no mic_level): the radio core would never key, so "VOX on" would be wrong
bool ui_svc_vox(bool on)
{
	if (on && (board.power == NULL || board.power->mic_level == NULL)) {
		return false;
	}
	radio_settings_t was = *rs_copy();
	rs.vox = on ? RADIO_VOX_ALL : RADIO_VOX_OFF;
	if (on && rs.vox_level == 0) {
		rs.vox_level = 5;
	}
	rs_send(&was);
	return true;
}
#endif

uint8_t ui_svc_talkaround(const radio_view_t *v, bool on)
{
	radio_talkaround_t r = on ? radio_talkaround_check(v) : RADIO_TALKAROUND_OK;
	if (r == RADIO_TALKAROUND_OK) {
		radio_req_talkaround(on);
	}
	return (uint8_t)r;
}

// Outside the DMR block: an FM-only build has a VFO too, and the weak stub would refuse every copy as "no VFO"
uint8_t ui_svc_vfo_copy(const radio_view_t *v)
{
	radio_vfo_copy_t r = radio_vfo_copy_check(&v->ch, v->vfo);
	if (r == VFO_COPY_OK) {
		radio_req_vfo_copy();
	}
	return (uint8_t)r;
}

#if CONFIG_DMR
// Only changes go to the radio core (the UI calls this on every redraw of a list's focus)
void ui_svc_focus_target(uint32_t id, bool private_call)
{
	static uint32_t last_id;
	static bool last_private, sent;
	if (sent && id == last_id && private_call == last_private) {
		return;
	}
	sent = true;
	last_id = id;
	last_private = private_call;
	radio_req_dmr_focus(id, private_call);
}

bool ui_svc_dmr_timeslot(uint8_t ts)
{
	if (ts != 1 && ts != 2) {
		return false;
	}
	radio_req_dmr_timeslot(ts);
	return true;
}

bool ui_svc_dmr_color_code(uint8_t cc)
{
	if (cc > 15) {
		return false;
	}
	radio_req_dmr_color_code(cc);
	return true;
}

bool ui_svc_air_code(uint32_t code)
{
	radio_get_view(&ui_svc_view);
	if (ui_svc_view.hotspot)
		return false;
#if CONFIG_P25
	if (ui_svc_view.ch.mode == RADIO_MODE_P25) {
		if (code > 0xFFFu || code == P25_NAC_REPEAT_ANY || ui_svc_view.ch.kind == CODEPLUG_KIND_P25_TRUNK)
			return false;
		radio_p25_settings_t s;
		if (!radio_p25_in_force(&s)) {
			if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
				return false;
			radio_p25_settings(&s);
		}
		s.rx_nac = (uint16_t)code;
		if (code != P25_NAC_ANY)
			s.tx_nac = (uint16_t)code;
		radio_req_p25_quick(&s, RADIO_P25_QUICK_NAC);
		return true;
	}
#endif
#if CONFIG_NXDN
	if (ui_svc_view.ch.mode == RADIO_MODE_NXDN) {
		if (code > RADIO_NXDN_RAN_MAX)
			return false;
		radio_nxdn_settings_t s;
		if (!radio_nxdn_in_force(&s)) {
			if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
				return false;
			radio_nxdn_settings(&s);
		}
		s.rx_ran = (uint8_t)code;
		if (code != 0)
			s.tx_ran = (uint8_t)code;
		radio_req_nxdn_quick(&s, RADIO_NXDN_QUICK_RAN);
		return true;
	}
#endif
#if CONFIG_YSF
	if (ui_svc_view.ch.mode == RADIO_MODE_YSF) {
		if (code > RADIO_YSF_DGID_USER_MAX)
			return false;
		radio_ysf_settings_t s;
		if (!radio_ysf_in_force(&s)) {
			if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
				return false;
			radio_ysf_settings(&s);
		}
		s.rx_dgid = (uint8_t)code;
		if (code != 0)
			s.tx_dgid = (uint8_t)code;
		radio_req_ysf_quick(&s, RADIO_YSF_QUICK_DGID);
		return true;
	}
#endif
	(void)code;
	return false;
}

bool ui_svc_air_target(uint32_t id)
{
	if (id == 0 || id > 0xFFFFu)
		return false;
	radio_get_view(&ui_svc_view);
	if (ui_svc_view.hotspot)
		return false;
#if CONFIG_P25
	if (ui_svc_view.ch.mode == RADIO_MODE_P25) {
		if (ui_svc_view.ch.kind == CODEPLUG_KIND_P25_TRUNK)
			return false;
		radio_p25_settings_t s;
		if (!radio_p25_in_force(&s)) {
			if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
				return false;
			radio_p25_settings(&s);
		}
		s.unit_call = false;
		s.tx_dst = id;
		radio_req_p25_quick(&s, RADIO_P25_QUICK_TG);
		return true;
	}
#endif
#if CONFIG_NXDN
	if (ui_svc_view.ch.mode == RADIO_MODE_NXDN) {
		radio_nxdn_settings_t s;
		if (!radio_nxdn_in_force(&s)) {
			if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
				return false;
			radio_nxdn_settings(&s);
		}
		s.unit_call = false;
		s.tx_dst = (uint16_t)id;
		radio_req_nxdn_quick(&s, RADIO_NXDN_QUICK_TG);
		return true;
	}
#endif
	return false;
}

bool ui_svc_nxdn_trunk(uint8_t mode)
{
#if CONFIG_NXDN
	radio_get_view(&ui_svc_view);
	if (ui_svc_view.hotspot || !ui_svc_view.vfo || ui_svc_view.ch.mode != RADIO_MODE_NXDN)
		return false;
	radio_nxdn_settings_t s;
	radio_nxdn_settings(&s);
	s.trunk = mode;
	radio_req_nxdn_quick(&s, RADIO_NXDN_QUICK_TRUNK);
	return true;
#else
	(void)mode;
	return false;
#endif
}

bool ui_svc_ysf_destination(const char *dest)
{
#if CONFIG_YSF
	if (dest == NULL)
		return false;
	radio_get_view(&ui_svc_view);
	if (ui_svc_view.hotspot || ui_svc_view.ch.mode != RADIO_MODE_YSF)
		return false;
	radio_ysf_settings_t s;
	if (!radio_ysf_in_force(&s)) {
		if (ui_svc_view.ch.kind != CODEPLUG_KIND_NONE)
			return false;
		radio_ysf_settings(&s);
	}
	strncpy(s.dest, dest, YSF_CALLSIGN_LEN);
	s.dest[YSF_CALLSIGN_LEN] = 0;
	if (s.dest[0] == '\0')
		strcpy(s.dest, YSF_CP_DEST_ALL);
	radio_req_ysf_quick(&s, RADIO_YSF_QUICK_DEST);
	return true;
#else
	(void)dest;
	return false;
#endif
}

#if CONFIG_YSF
void ui_svc_ysf_wx_info(radio_ysf_wx_view_t *out) { radio_get_ysf_wx(out); }
#endif

bool ui_svc_ysf_wx(uint8_t command, uint32_t room, uint32_t rx_hz)
{
#if CONFIG_YSF
	return radio_req_ysf_wx(command, room, rx_hz);
#else
	(void)command;
	(void)room;
	(void)rx_hz;
	return false;
#endif
}

bool ui_svc_ysf_dt(uint8_t dt)
{
#if CONFIG_YSF
	radio_get_view(&ui_svc_view);
	if (!ui_svc_view.vfo || ui_svc_view.hotspot || ui_svc_view.ch.mode != RADIO_MODE_YSF ||
	    (dt != YSF_DT_VD_MODE1 && dt != YSF_DT_VD_MODE2 &&
	     !(CONFIG_P25 && CONFIG_IMBE && dt == YSF_DT_VOICE_FR)))
		return false;
	radio_ysf_settings_t s = { .dt = dt };
	radio_req_ysf_quick(&s, RADIO_YSF_QUICK_DT);
	return true;
#else
	(void)dt;
	return false;
#endif
}

bool ui_svc_vfo_sfr(uint8_t a)
{
#if CONFIG_SFR
	radio_req_vfo_sfr(a);
	return true;
#else
	(void)a;
	return false;
#endif
}

#if CONFIG_FM
bool ui_svc_mode(uint8_t mode)
{
	if (mode != RADIO_MODE_FM && mode != RADIO_MODE_DMR && !(mode == RADIO_MODE_P25 && CONFIG_P25) &&
	    !(mode == RADIO_MODE_NXDN && CONFIG_NXDN) && !(mode == RADIO_MODE_YSF && CONFIG_YSF) &&
	    !(mode == RADIO_MODE_M17 && CONFIG_M17) && !(mode == RADIO_MODE_DSTAR && CONFIG_DSTAR) &&
	    !(mode == RADIO_MODE_AUTO && CONFIG_MONITOR_SCAN) && !(CONFIG_TETRA && radio_mode_tetra(mode))) {
		return false;
	}
	radio_req_mode(mode);
	return true;
}

bool ui_svc_vfo_mode(uint8_t mode, uint8_t variant)
{
#if CONFIG_AM_RX
	if (mode == RADIO_MODE_FM && variant == VFO_VARIANT_AM) {
		radio_req_vfo_mode(mode, variant);
		return true;
	}
#endif
#if CONFIG_NXDN
	if (mode == RADIO_MODE_NXDN && radio_nxdn_fit(variant == VFO_VARIANT_SECOND) != 0) {
		radio_req_vfo_mode(mode, variant);
		return true;
	}
#endif
#if CONFIG_YSF
	if (mode == RADIO_MODE_YSF && (variant == VFO_VARIANT_DEFAULT ? radio_ysf_fits() :
				      radio_ysf_fit(variant == VFO_VARIANT_SECOND) != 0)) {
		radio_req_vfo_mode(mode, variant);
		return true;
	}
#endif
	return variant == VFO_VARIANT_DEFAULT && ui_svc_mode(mode);
}
#endif

#if CONFIG_AIR_AES
bool ui_svc_vfo_aes(uint8_t mode, int32_t kid)
{
	radio_req_vfo_aes(mode, kid);
	return true;
}
#endif

bool ui_svc_hear_all(bool on)
{
	radio_req_dmr_hear_all(on);
	return true;
}

#if CONFIG_DMR_PRIVACY
// On: the key slot in use (settings_t.privacy_active), else the first slot holding a valid key. False when no slot
// does (the UI says to add one). Off keeps the key in its slot (settings-store.md 3.1)
bool ui_svc_privacy(bool on)
{
	if (!on) {
		radio_req_dmr_privacy(DMR_PRIVACY_OFF, 0);
		return true;
	}
	static settings_t st;	// too big for the UI task's stack
	settings_read(&st);
	for (int pass = 0; pass < 2; pass++) {
		for (uint8_t i = 0; i < SETTINGS_PRIVACY_KEYS; i++) {
			if (pass == 0 && i + 1u != st.privacy_active) {
				continue;
			}
			uint8_t type = st.privacy_type[i];
			uint16_t key = (uint16_t)st.privacy_key[i];
			if (type != DMR_PRIVACY_OFF && type < DMR_PRIVACY_NUM_TYPES && st.privacy_key[i] <= 0xFFFFu &&
					dmrPrivacyKeyIsValid((dmrPrivacyType_t)type, key)) {
				radio_req_dmr_privacy(type, key);
				return true;
			}
		}
	}
	return false;
}
#endif
#endif

#if CONFIG_DMR_ROAMING
bool ui_svc_roam(uint8_t cmd)
{
	radio_req_roam(cmd);
	return true;
}
#endif

uint32_t ui_svc_feat_radio(void)
{
	bool motor = CONFIG_VIBRATE && board.power != NULL && board.power->vibrate != NULL;
	bool knob = radio_volume_knob();
	return (CONFIG_SCAN ? UI_FEAT_SCAN : 0) | (CONFIG_DMR_ROAMING ? UI_FEAT_ROAMING : 0) |
	       (motor ? UI_FEAT_VIBRATE : 0) | (radio_volume_soft() ? UI_FEAT_VOLUME : 0) |
	       (knob ? UI_FEAT_VOLUME_KNOB : 0) |
	       (radio_bcast_capable() ? UI_FEAT_BCAST : 0) | (CONFIG_POSITION && board_has_gps() ? UI_FEAT_GPS : 0) |
	       (ref_trim_available() ? UI_FEAT_REF_TRIM : 0) |
#if CONFIG_P25
	       (radio_p25_fits() ? UI_FEAT_P25 : 0) |
#endif
#if CONFIG_NXDN
	       (radio_nxdn_fits() ? UI_FEAT_NXDN : 0) |
#endif
#if CONFIG_YSF
	       (radio_ysf_fits() ? UI_FEAT_YSF : 0) |
#endif
#if CONFIG_M17
	       (radio_m17_fits() ? UI_FEAT_M17 : 0) |
#endif
#if CONFIG_DSTAR
	       (radio_dstar_fits() ? UI_FEAT_DSTAR : 0) |
#endif
	       0;
}

#if CONFIG_DMR
bool ui_svc_talk_to(uint32_t id, bool private_call, uint8_t life)
{
	switch (life) {
	case UI_TALK_TEMPORARY:
		radio_req_dmr_target(id, private_call);
		return true;
	case UI_TALK_DEFAULT:
		radio_req_dmr_target_clear();
		return true;
	case UI_TALK_PERMANENT:
		// In effect at once as a temporary target; the housekeeping job writes it into the channel and then
		// clears the temporary one (or tells the UI it stays for now only)
		return ui_svc_save_talk_target(id, private_call);
	default:
		return false;
	}
}
#endif

#if CONFIG_SCAN
// The UI only asks for "on" when its copy of view.scan says the radio isn't scanning, so TOGGLE starts the zone
// scan (or the VFO band scan in the VFO) the way the radio core chooses
static bool scan_zone_only;	// W2WFP: the zone's own channels, not its scan list (w2wfp.md 19)

bool ui_svc_scan(bool on)
{
	radio_req_scan_w2(on ? RSCAN_TOGGLE : RSCAN_STOP, scan_zone_only);
	return true;
}

bool ui_svc_scan_end(void)
{
	radio_req_scan(RSCAN_END);
	return true;
}

void ui_svc_scan_zone_only(bool zone_only)
{
	scan_zone_only = zone_only;
}

bool ui_svc_scan_skip(void)
{
	radio_req_scan(RSCAN_NUISANCE);
	return true;
}
#endif

// N2UGS: the scan list a zone scan from this channel uses (radio_sm_scan_list_of); 0: the zone's channels
uint8_t ui_svc_scan_list_for(uint16_t channel)
{
	return radio_sm_scan_list_of(channel);
}

// The strip's scan list name (w2wfp.md 18.6). Reading it walks the flash, and the strip asks on every draw, so the one
// read is kept until another list is named; a draw with no list clears it, so a name edited between two scans is read
// again. The list's own key holds its name at CODEPLUG_SCANLIST_HDR, its length a byte before
const char *ui_svc_scan_list_name(uint8_t list)
{
	static uint8_t read_list;	// the list name holds (0: none)
	static char name[CODEPLUG_NAME_LEN + 1];
	if (list == 0) {
		read_list = 0;
		return "";
	}
	if (list != read_list) {
		uint8_t b[CODEPLUG_SCANLIST_HDR + CODEPLUG_NAME_LEN];
		name[0] = '\0';
		int len = codeplug_kv_get_at((uint16_t)(CODEPLUG_KEY_W2_SCANLIST + list - 1u), 0, b, sizeof b);
		if (len >= (int)CODEPLUG_SCANLIST_HDR) {
			uint8_t n = b[CODEPLUG_SCANLIST_HDR - 1u];	// the name's stored length
			if (n > CODEPLUG_NAME_LEN) {
				n = CODEPLUG_NAME_LEN;
			}
			if (n > len - (int)CODEPLUG_SCANLIST_HDR) {
				n = (uint8_t)(len - (int)CODEPLUG_SCANLIST_HDR);
			}
			memcpy(name, &b[CODEPLUG_SCANLIST_HDR], n);
			name[n] = '\0';
		}
		read_list = list;
	}
	return name;
}

#if CONFIG_DUAL_WATCH
bool ui_svc_dual_ok(const ui_dual_ref_t *ref)
{
	static zone_t z;	// static: not on the UI task's stack
	static channel_t ch;
	if (ref->vfo)
		return CONFIG_VFO_FM || CONFIG_VFO_DMR;
	return ref->pos < CODEPLUG_ZONE_MAX && codeplug_zone(ref->zone, &z) && ref->pos < z.count &&
	       codeplug_channel(z.channels[ref->pos], &ch) && ch.kind != CODEPLUG_KIND_P25_TRUNK &&
	       ch.kind != CODEPLUG_KIND_DMR_TRUNK && (ch.kind == CODEPLUG_KIND_NONE || codeplug_kind_built(ch.kind)) &&
	       radio_channel_usable(&ch);
}

// The radio core alternates the one receiver between the two channels (radio-features.md 2.1). The same pair again
// only changes the selection there, so this is cheap to call on every change. Refused here, where the answer is
// needed now (the request itself is queued): the same channel twice, a channel that can't be read
bool ui_svc_dual(const ui_dual_ref_t ref[2], uint8_t sel)
{
	if (ref == NULL) {
		radio_req_dual(NULL, 0);
		return true;
	}
	radio_dual_ref_t r[2];
	for (uint8_t i = 0; i < 2; i++) {
		r[i] = (radio_dual_ref_t){ ref[i].vfo, ref[i].vfo ? 0 : ref[i].zone,
					   ref[i].vfo ? (uint16_t)(ref[i].pos & 1u) : ref[i].pos };	// a VFO: which
		if (!ui_svc_dual_ok(&ref[i]))
			return false;
	}
	if (sel > 1 || (r[0].vfo == r[1].vfo && r[0].zone == r[1].zone && r[0].pos == r[1].pos))
		return false;
	radio_req_dual(r, sel);
	return true;
}

bool ui_svc_dual_get(ui_dual_ref_t ref[2], uint8_t *sel)
{
	radio_dual_ref_t r[2];
	uint8_t at;
	if (!radio_get_dual(r, sel, &at))
		return false;
	for (uint8_t i = 0; i < 2; i++)
		ref[i] = (ui_dual_ref_t){ r[i].vfo, r[i].zone, r[i].pos };
	return true;
}

// Two with a second receiver (board.rx2: the radio core gives it the channel not selected), else one: dual watch
// alternates
uint8_t ui_svc_receivers(void)
{
	return board.rx2 != NULL ? 2 : 1;
}

// Each pane's own receiver: the main one on the selected pane, the second on the other. False while the second
// receiver doesn't have its channel (down, or not yet): the screens then show the main receiver alone
bool ui_svc_dual_rx(uint8_t pane, ui_dual_rx_t *out)
{
	radio_view_t *const v = &ui_svc_view;
	radio_dual_ref_t ref[2];
	uint8_t sel, at;
	memset(out, 0, sizeof(*out));
	if (board.rx2 == NULL || pane > 1 || !radio_get_dual(ref, &sel, &at)) {
		return false;
	}
	radio_get_view(v);
	if (!v->rx2) {
		return false;
	}
	if (pane == sel) {
		out->active = out->heard = v->state == RS_RX;
		out->rssi_dbm = v->rssi_dbm;
		out->dmr = v->ch.mode == RADIO_MODE_DMR;
#if CONFIG_DMR
		if (out->dmr) {
			out->active = out->heard = v->state == RS_RX && v->dmr.state == RDMR_RX;
			out->src = v->dmr.call.src;
			out->dst = v->dmr.call.dst;
			out->group = v->dmr.call.group;
			strncpy(out->src_name, v->dmr.call.src_name, sizeof out->src_name - 1);
		}
#endif
		return true;
	}
	rx2_status_t st;
	board.rx2->status(&st);
	out->active = st.tuned && st.active;
	out->heard = out->active && st.heard;
	out->dmr = st.dmr;
	out->group = st.group;
	out->rssi_dbm = st.rssi_dbm;
	out->src = st.src;
	out->dst = st.dst;
	return true;
}

bool ui_svc_vfo_get(uint8_t index, channel_t *out)
{
	return radio_get_vfo(index, out);
}
#endif

#if CONFIG_BEEP
void ui_svc_beep(uint8_t beep)
{
	static const uint8_t map[] = {
		[UI_BEEP_KEY] = BEEP_KEY, [UI_BEEP_ERROR] = BEEP_ERROR, [UI_BEEP_MESSAGE] = BEEP_MESSAGE,
		[UI_BEEP_BATTERY_LOW] = BEEP_BATTERY_LOW, [UI_BEEP_CALL_ALERT] = BEEP_CALL_ALERT,
	};
	radio_req_beep(beep < sizeof map ? map[beep] : BEEP_KEY);
}
#endif

#if CONFIG_VIBRATE
void ui_svc_vibrate(uint8_t vibe)
{
	static const uint8_t map[] = {
		[UI_VIBE_MESSAGE] = VIBE_MESSAGE, [UI_VIBE_CALL] = VIBE_CALL, [UI_VIBE_EMERGENCY] = VIBE_EMERGENCY,
	};
	if (vibe < sizeof map) {
		radio_req_vibrate(map[vibe]);
	}
}
#endif

void ui_svc_ptt_block(bool blocked)
{
	input_set_ptt_block(blocked);
}

void ui_svc_dtmf_block(bool blocked)
{
	input_set_dtmf_block(blocked);
}

#if CONFIG_M17_META_TEXT
bool ui_svc_m17_text(uint8_t i, char call[10], char text[53]) { return radio_m17_text(i, call, text); }
#endif
#if CONFIG_M17_PACKET
bool ui_svc_m17_send(const char *to, const char *text)
{
	radio_get_view(&ui_svc_view);	// (not on the stack: the view is large)
	return ui_svc_view.ch.mode == RADIO_MODE_M17 && radio_req_m17_sms(to, text, ui_svc_view.ch.rx_hz);
}
#endif

void ui_svc_dtmf_sel(uint8_t cmd)
{
	radio_req_dtmf_sel(cmd);
}

bool ui_svc_dtmf_sel_open(void)
{
	return radio_dtmf_sel_open();
}

#if CONFIG_SELCALL
bool ui_svc_selcall_call(const char *id, uint32_t rx_hz)
{
	return radio_req_selcall(id, rx_hz);
}
#endif

bool ui_svc_fire_loud(void)
{
	return radio_fire_loud();
}

bool ui_svc_fire_latched(void)
{
	return radio_fire_latched();
}

void ui_svc_fire_reset(void)
{
	radio_req_fire_reset();
}

void ui_svc_fire_quiet(void)
{
	radio_req_fire_quiet();
}

void ui_svc_volume_hold(bool hold)
{
	radio_req_volume_hold(hold);
}

// The reply window the Settings screen shows: the radio's setting, else the codeplug's group hang time, else the
// call stack's 10 s
int32_t ui_svc_reply_shown(const radio_settings_t *s)
{
	if (s->reply_s <= 30u) {
		return s->reply_s;
	}
#if CONFIG_DMR
	codeplug_dmr_settings_t gs;
	if (codeplug_dmr_settings(&gs) && gs.group_hang_ms != 0) {
		int32_t sec = (int32_t)((gs.group_hang_ms + 999u) / 1000u);
		return sec > 30 ? 30 : sec;
	}
#endif
	return 10;
}

// DMR's AGC uses the board's base level. D-STAR still needs the requested manual step on software-gain radios.
static void apply_mic_gain(int32_t step, bool agc)
{
	if (step < 0) {
		step = 0;
	}
	radio_set_mic_gain_with_agc((uint8_t)(step > (int32_t)MIC_GAIN_STEPS ? (int32_t)MIC_GAIN_STEPS : step),
				    CONFIG_DMR && agc);
}

// The UI's settings that live in radio_settings_t. The radio core saves them (settings store) and restores them at
// start-up, so ui_svc_setting_get reads them back from it (ui_svc_storage.c) and a value it already has is not sent
// again. Only the field the setting names changes (rs_copy)
void ui_svc_apply(uint8_t id, int32_t value)
{
	radio_settings_t was = *rs_copy();
	uint16_t v16 = (uint16_t)(value < 0 ? 0 : value > 0xFFFF ? 0xFFFF : value);
	switch (id) {
	case UI_SET_KEY_TONES:
		rs.key_beep = value != 0;
		break;
	case UI_SET_TALK_PERMIT:
		rs.talk_permit = value != 0;
		break;
	case UI_SET_SCAN_TONE:
		rs.scan_beep = value != 0;
		break;
	case UI_SET_PERMIT_STYLE:
		rs.permit_style = (uint8_t)v16;
		break;
	case UI_SET_ROGER_BEEP:
		if (v16 <= (CONFIG_MDC1200 ? RADIO_FM_ROGER_MDC : RADIO_FM_ROGER_CLASSIC))
			rs.roger_beep = (uint8_t)v16;
		break;
	case UI_SET_FM_ROGER_MDC_ID:
		rs.fm_roger_mdc_id = v16;
		break;
	case UI_SET_MDC_TX:
		rs.mdc_tx_off = value == 0;
		break;
	case UI_SET_MDC_LEVEL:
		rs.mdc_level = value >= 1 && value <= (int32_t)RADIO_MDC_LEVEL_MAX ? (uint8_t)value :
			       RADIO_MDC_LEVEL_DEFAULT;
		break;
	case UI_SET_DMR_ROGER:
		rs.dmr_roger = value != 0;
		break;
	case UI_SET_VFO_SCAN_LOW:
		rs.scan_lo_hz = value > 0 ? (uint32_t)value : 0;
		break;
	case UI_SET_VFO_SCAN_HIGH:
		rs.scan_hi_hz = value > 0 ? (uint32_t)value : 0;
		break;
	case UI_SET_RADIO_LED_MODE:
		rs.led_mode = (uint8_t)v16;
		break;
	case UI_SET_ZONE_SCAN_DWELL:
		rs.zone_scan_dwell_ms = v16;
		break;
	case UI_SET_SCAN_DELAY_MS:
		rs.scan_delay_ms = v16;
		break;
	case UI_SET_VFO_STEP:		// 10 Hz units; 833 is the exact 8.33 kHz grid
		radio_req_vfo_step_size(value == 833 ? 8333u : value > 0 && value <= 100000 ? (uint32_t)value * 10u : 0u);
		return;
	case UI_SET_MIC_GAIN:		// the board's gain (FM and DMR) or DMR's sample scaling (radio/mic_gain.h)
		apply_mic_gain(value, ui_svc_setting_get(UI_SET_MIC_AGC) != 0);
		return;
	// W2WFP audio (w2wfp.md 36)
	case UI_SET_W2_MIC_SENS:
		radio_set_mic_sens((uint8_t)v16);
		return;
	case UI_SET_W2_RX_SENS:
		rs.rx_sens = (uint8_t)(v16 < RX_SENS_LEVELS ? v16 : RX_SENS_NORMAL);
		break;
	case UI_SET_W2_EQ_RX:
	case UI_SET_W2_EQ_TX:
		voice_audio_eq(id == UI_SET_W2_EQ_TX, (uint8_t)v16);
		return;
	case UI_SET_REF_TRIM:		// the board's reference, receive and transmit (radio/ref_trim.h)
		if (radio_set_ref_trim(value))
			radio_req_retune();	// a board that applies it when it tunes
		return;
#if CONFIG_DMR
	case UI_SET_MIC_AGC:
	case UI_SET_NOISE_REDUCTION: {	// tone frames stay on (no setting)
		bool nr = (id == UI_SET_NOISE_REDUCTION ? value : ui_svc_setting_get(UI_SET_NOISE_REDUCTION)) != 0;
		bool agc = (id == UI_SET_MIC_AGC ? value : ui_svc_setting_get(UI_SET_MIC_AGC)) != 0;
		ambeVoiceSetEncodeOptions(VOCODER_OPT_TONE_FRAMES | (nr ? VOCODER_OPT_NOISE_REDUCTION : 0u) |
					  (agc ? VOCODER_OPT_AGC : 0u));
		if (id == UI_SET_MIC_AGC) {
			apply_mic_gain(ui_svc_setting_get(UI_SET_MIC_GAIN), agc);
		}
		return;
	}
#endif
	case UI_SET_TONE_VOLUME:		// 0..10
		rs.beep_level = (uint8_t)(v16 > 10 ? 100 : v16 * 10u);
		break;
	case UI_SET_TOT_S:
		rs.tot_s = v16;
		break;
#if CONFIG_BCAST_FM
	case UI_SET_BCAST_STEP:
		rs.bcast_step = value == 100 ? RADIO_BCAST_STEP_100 : RADIO_BCAST_STEP_200_ODD;
		break;
#endif
#if CONFIG_DUAL_WATCH
	case UI_SET_DUAL_DELAY_MS:	// the radio core clamps
		rs.dual_delay_ms = v16;
		break;
#endif
	case UI_SET_BACKLIGHT_S:		// dims after this, goes off after four times as long (0 = always on; < 0: dims
		if (value < 0) {		// after -value, never goes off)
			rs.backlight_dim_s = (uint16_t)(value < -0xFFFF ? 0xFFFF : -value);
			rs.backlight_off_s = 0;
			break;
		}
		rs.backlight_dim_s = v16;
		rs.backlight_off_s = (uint16_t)(v16 > 0x3FFF ? 0xFFFF : v16 * 4u);
		break;
	case UI_SET_BATTERY_SAVER:
		rs.rx_save = value != 0 ? (rs.rx_save != 0 ? rs.rx_save : 1) : 0;
		break;
	case UI_SET_REPLY_S:		// 0..30 s. The value shown for "the codeplug's" (at start-up) keeps it so
		if (value != ui_svc_reply_shown(&rs)) {
			rs.reply_s = value >= 0 && value <= 30 ? (uint8_t)value : RADIO_REPLY_CODEPLUG;
		}
		break;
#if CONFIG_SFR
	case UI_SET_SFR_RX:		// the radio core clamps (dual-path RX only with CONFIG_SFR_DUALPATH_RX)
		rs.sfr_rx = (uint8_t)(v16 > 2 ? 0 : v16);
		break;
#endif
#if CONFIG_SFR_CWID
	case UI_SET_SFR_CWID:		// off, 5, 10, 15 or 30 min (radio_cwid.h)
		rs.sfr_cwid = (uint8_t)(v16 >= RADIO_CWID_CODES ? 0 : v16);
		break;
#endif
#if CONFIG_DMR_ROAMING
	case UI_SET_ROAM_SURVEY:
		rs.roam_survey = (uint8_t)(v16 > 2 ? 1 : v16);
		break;
	case UI_SET_ROAM_BEACON_S:	// the radio core clamps (0, 10..600)
		rs.roam_beacon_s = v16;
		break;
	case UI_SET_ROAM_BEACON_LEN:
		rs.roam_beacon_len_s = (uint8_t)(v16 > 10 ? 10 : v16);
		break;
	case UI_SET_ROAM_PROBE:
		rs.roam_probe = value != 0;
		break;
#endif
	case UI_SET_GPS:		// the module's power and the position sources, now (not a radio core setting)
		board_gps_enable(value != 0);
#if CONFIG_GPS
		position_gps_enable(value != 0);
#endif
		return;
	case UI_SET_LONG_PRESS_MS:	// the input layer's gesture timing (not a radio core setting)
	case UI_SET_REPEAT_MS: {
		static uint16_t long_ms, repeat_ms;
		if (id == UI_SET_LONG_PRESS_MS) {
			long_ms = v16;
		} else {
			repeat_ms = v16;
		}
		input_set_timing(long_ms, repeat_ms);
		return;
	}
	default:
		return;
	}
	rs_send(&was);
}
