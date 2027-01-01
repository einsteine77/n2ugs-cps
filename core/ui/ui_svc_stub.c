// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// Weak stand-ins for everything in ui_svc.h that another package owns. Each reports "not available", except the
// settings store, which keeps values in RAM so the Settings screens work before storage-cps lands. A package that
// owns one of these defines it without the weak attribute and the linker takes that one.
#include <stddef.h>
#include "ui_svc.h"

#define WEAK __attribute__((weak))

#if CONFIG_SPLASH_IMAGE
WEAK uint8_t *ui_svc_splash_buf(void)
{
	static uint8_t buf[UI_SVC_SPLASH_BYTES];
	return buf;
}
#endif

// What each package provides, ORed; a package defines its own ui_svc_feat_* when it connects its calls
WEAK uint32_t ui_svc_feat_voice(void) { return 0; }
WEAK void ui_svc_boot_text(char line1[17], char line2[17]) { line1[0] = line2[0] = '\0'; }
WEAK void ui_svc_dtmf_ani(char out[17]) { out[0] = '\0'; }
WEAK void ui_svc_name_get(uint8_t which, char out[17]) { (void)which; out[0] = '\0'; }
WEAK bool ui_svc_name_set(uint8_t which, const char *text) { (void)which; (void)text; return false; }
WEAK uint32_t ui_svc_feat_data(void) { return 0; }
WEAK uint32_t ui_svc_feat_storage(void) { return 0; }
WEAK uint32_t ui_svc_feat_radio(void) { return 0; }
WEAK uint32_t ui_svc_feat_ext(void) { return 0; }
WEAK uint32_t ui_svc_features(void)
{
	return ui_svc_feat_voice() | ui_svc_feat_data() | ui_svc_feat_storage() | ui_svc_feat_radio() |
		ui_svc_feat_ext();
}

WEAK bool ui_svc_talk_to(uint32_t id, bool private_call, uint8_t life) { (void)id; (void)private_call; (void)life; return false; }
WEAK void ui_svc_focus_target(uint32_t id, bool private_call) { (void)id; (void)private_call; }

WEAK bool ui_svc_dmr_timeslot(uint8_t ts) { (void)ts; return false; }
WEAK bool ui_svc_dmr_color_code(uint8_t cc) { (void)cc; return false; }
WEAK bool ui_svc_air_code(uint32_t code) { (void)code; return false; }
WEAK bool ui_svc_air_target(uint32_t id) { (void)id; return false; }
WEAK bool ui_svc_nxdn_trunk(uint8_t mode) { (void)mode; return false; }
WEAK bool ui_svc_ysf_destination(const char *dest) { (void)dest; return false; }
WEAK bool ui_svc_ysf_dt(uint8_t dt) { (void)dt; return false; }
WEAK bool ui_svc_ysf_wx(uint8_t command, uint32_t room, uint32_t rx_hz)
{ (void)command; (void)room; (void)rx_hz; return false; }
#if CONFIG_YSF
WEAK void ui_svc_ysf_wx_info(radio_ysf_wx_view_t *out) { *out = (radio_ysf_wx_view_t){0}; }
#endif
WEAK bool ui_svc_vfo_sfr(uint8_t a) { (void)a; return false; }
WEAK bool ui_svc_mode(uint8_t mode) { (void)mode; return false; }
WEAK bool ui_svc_vfo_mode(uint8_t mode, uint8_t variant) { (void)mode; (void)variant; return false; }
WEAK bool ui_svc_vfo_aes(uint8_t mode, int32_t kid) { (void)mode; (void)kid; return false; }
WEAK uint8_t ui_svc_talkaround(const radio_view_t *v, bool on) { (void)v; (void)on; return RADIO_TALKAROUND_BUSY; }
WEAK uint8_t ui_svc_vfo_copy(const radio_view_t *v) { (void)v; return VFO_COPY_NO_VFO; }
WEAK bool ui_svc_hear_all(bool on) { (void)on; return false; }
WEAK bool ui_svc_privacy(bool on) { (void)on; return false; }
WEAK bool ui_svc_monitor(bool on) { (void)on; return false; }
WEAK bool ui_svc_vox(bool on) { (void)on; return false; }
WEAK bool ui_svc_save_channel(void) { return false; }
WEAK bool ui_svc_write_channel(uint16_t number, const channel_t *ch, uint16_t from) { (void)number; (void)ch; (void)from; return false; }
#if CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF || CONFIG_DSTAR
WEAK bool ui_svc_write_channel_air(uint16_t number, const channel_t *ch, uint16_t from, const ui_air_conv_t *conv)
{
	(void)conv;
	return ui_svc_write_channel(number, ch, from);
}
WEAK bool ui_svc_write_channel_air_own(uint16_t number, const channel_t *ch, uint16_t from, const ui_air_conv_t *conv)
{
	return ui_svc_write_channel_air(number, ch, from, conv);
}
#endif
#if CONFIG_CONTACT_EDIT
WEAK bool ui_svc_write_contact(uint16_t index, const contact_t *c) { (void)index; (void)c; return false; }
#endif
WEAK bool ui_svc_zone_edit(const zone_op_t *op) { (void)op; return false; }
WEAK void ui_svc_zone_poll(void) { }
WEAK bool ui_svc_zone_pending(void) { return false; }
WEAK bool ui_svc_save_talk_target(uint32_t id, bool private_call) { (void)id; (void)private_call; return false; }

WEAK bool ui_svc_scan(bool on) { (void)on; return false; }
WEAK bool ui_svc_scan_end(void) { return false; }
WEAK const char *ui_svc_scan_list_name(uint8_t list) { (void)list; return ""; }
WEAK void ui_svc_scan_zone_only(bool zone_only) { (void)zone_only; }
WEAK uint8_t ui_svc_scan_list_for(uint16_t channel) { (void)channel; return 0; }
WEAK uint8_t ui_svc_w2_scan_show(void) { return UI_SCAN_SHOW_DEFAULT; }
WEAK bool ui_svc_roam(uint8_t cmd) { (void)cmd; return false; }
#if CONFIG_DMR_TRUNK
WEAK int ui_svc_t3_channel(uint16_t num, const channel_t *ch, bool *usable) { (void)num; (void)ch; (void)usable; return -1; }
WEAK bool ui_svc_t3_name(uint8_t n, char *name) { (void)n; name[0] = '\0'; return false; }
WEAK void ui_svc_t3_poll(uint32_t id) { (void)id; }
WEAK void ui_svc_t3_dial(const char *digits) { (void)digits; }
WEAK bool ui_svc_t3_cli(uint32_t gw, char *out, size_t len) { (void)gw; (void)out; (void)len; return false; }
#endif
WEAK bool ui_svc_scan_skip(void) { return false; }
WEAK bool ui_svc_dual(const ui_dual_ref_t ref[2], uint8_t sel) { (void)ref; (void)sel; return false; }
WEAK bool ui_svc_dual_ok(const ui_dual_ref_t *ref) { (void)ref; return false; }
WEAK bool ui_svc_dual_get(ui_dual_ref_t ref[2], uint8_t *sel) { (void)ref; (void)sel; return false; }
WEAK bool ui_svc_vfo_get(uint8_t index, channel_t *out) { (void)index; (void)out; return false; }
WEAK uint8_t ui_svc_receivers(void) { return 1; }
WEAK bool ui_svc_dual_rx(uint8_t pane, ui_dual_rx_t *out) { (void)pane; (void)out; return false; }
WEAK void ui_svc_beep(uint8_t beep) { (void)beep; }
WEAK void ui_svc_vibrate(uint8_t vibe) { (void)vibe; }
WEAK void ui_svc_ptt_block(bool blocked) { (void)blocked; }
WEAK void ui_svc_dtmf_block(bool blocked) { (void)blocked; }
WEAK bool ui_svc_m17_send(const char *to, const char *text) { (void)to; (void)text; return false; }
WEAK bool ui_svc_m17_text(uint8_t i, char call[10], char text[53]) { (void)i; call[0] = text[0] = '\0'; return false; }
WEAK void ui_svc_m17_status_get(char out[53]) { out[0] = '\0'; }
WEAK bool ui_svc_m17_status_set(const char *text) { (void)text; return false; }
WEAK void ui_svc_dtmf_sel(uint8_t cmd) { (void)cmd; }
WEAK bool ui_svc_dtmf_sel_open(void) { return false; }
#if CONFIG_SELCALL
WEAK void ui_svc_selcall_get(ccir_cfg_t *out) { ccir_cfg_parse(out, NULL, 0); }
WEAK bool ui_svc_selcall_set(const ccir_cfg_t *c) { (void)c; return false; }
WEAK bool ui_svc_selcall_call(const char *id, uint32_t rx_hz) { (void)id; (void)rx_hz; return false; }
#endif
WEAK bool ui_svc_fire_loud(void) { return false; }
WEAK void ui_svc_fire_quiet(void) {}
WEAK bool ui_svc_fire_latched(void) { return false; }
WEAK void ui_svc_fire_reset(void) {}
WEAK void ui_svc_volume_hold(bool hold) { (void)hold; }
WEAK void ui_svc_poll(void) { }
WEAK void ui_svc_keys_poll(void) { }
WEAK bool ui_svc_w2_take(void) { return false; }
WEAK uint8_t ui_svc_w2_splash(void) { return 0; }
WEAK uint8_t ui_svc_w2_night_color(void) { return 1; }
WEAK uint8_t ui_svc_w2_night_level(void) { return 20; }
#if CONFIG_W2_STYLES
WEAK uint8_t ui_svc_w2_style_extras(void) { return 0; }
#endif
WEAK bool ui_svc_w2_hide_tg(uint16_t channel) { (void)channel; return false; }
// Without key assignment no home key sends ACT_HOME_KEY_n: every action is the key map's
WEAK uint8_t ui_svc_home_key(uint8_t action, uint8_t gesture, bool home) { (void)gesture; (void)home; return action; }
WEAK bool ui_svc_key_offered(uint8_t id, int32_t value) { (void)id; (void)value; return false; }
WEAK void ui_svc_apply(uint8_t id, int32_t value) { (void)id; (void)value; }

WEAK uint16_t ui_svc_msg_count(void) { return 0; }
WEAK uint16_t ui_svc_msg_unread(void) { return 0; }
WEAK bool ui_svc_msg_get(uint16_t i, ui_msg_t *out) { (void)i; (void)out; return false; }
WEAK void ui_svc_msg_read(uint16_t i) { (void)i; }
WEAK bool ui_svc_msg_delete(uint16_t i) { (void)i; return false; }
WEAK bool ui_svc_msg_send(uint32_t dst, bool group, const char *text) { (void)dst; (void)group; (void)text; return false; }
WEAK bool ui_svc_radio_check(uint32_t id) { (void)id; return false; }
WEAK bool ui_svc_request_position(uint32_t id) { (void)id; return false; }
WEAK bool ui_svc_call_alert(uint32_t id) { (void)id; return false; }
WEAK uint8_t ui_svc_ars_state(void) { return UI_ARS_OFF; }

WEAK bool ui_svc_position(ui_position_t *out) { (void)out; return false; }
WEAK bool ui_svc_gps_sat(uint8_t i, ui_gps_sat_t *out) { (void)i; (void)out; return false; }
WEAK bool ui_svc_emergency(bool on) { (void)on; return false; }
WEAK void ui_svc_emergency_dismiss(void) { }
WEAK bool ui_svc_emergency_active(void) { return false; }
WEAK bool ui_svc_factory_reset(void) { return false; }
WEAK bool ui_svc_codeplug_answer(uint8_t answer) { (void)answer; return false; }

WEAK bool ui_svc_crash_get(ui_crash_t *out) { (void)out; return false; }
WEAK void ui_svc_crash_seen(void) { }
WEAK void ui_svc_crash_clear(void) { }
WEAK bool ui_svc_crash_send(void) { return false; }
WEAK uint8_t ui_svc_crash_tx_state(void) { return UI_CRASH_TX_IDLE; }
WEAK uint8_t ui_svc_zone_send(uint16_t zone, uint16_t pos, bool one, uint32_t dst, bool group, uint8_t *total)
{
	(void)zone; (void)pos; (void)one; (void)dst; (void)group;
	if (total != NULL)
		*total = 0;
	return 0;
}
WEAK bool ui_svc_zone_offer(ui_zone_offer_t *out) { (void)out; return false; }
WEAK void ui_svc_zone_offer_open(uint32_t serial) { (void)serial; }
WEAK bool ui_svc_zone_offer_pending(void) { return false; }
WEAK bool ui_svc_zone_offer_channel(uint32_t serial, uint16_t i, ui_zone_offer_ch_t *out) { (void)serial; (void)i; (void)out; return false; }
WEAK void ui_svc_zone_offer_reject(uint32_t serial) { (void)serial; }
WEAK bool ui_svc_zone_offer_import(uint32_t serial, uint16_t zone) { (void)serial; (void)zone; return false; }

// Safe defaults (P7): no auto-transmit feature on, tones on, hints on
static int32_t settings[UI_SET_RAM_COUNT] = {
	[UI_SET_KEY_TONES] = 1, [UI_SET_TONE_VOLUME] = 5, [UI_SET_TALK_PERMIT] = 1, [UI_SET_MESSAGE_TONE] = 1,
	[UI_SET_BRIGHTNESS] = 100, [UI_SET_BACKLIGHT_S] = 30, [UI_SET_HINTS] = 1,
	[UI_SET_REPLY_S] = 10, [UI_SET_TOT_S] = 180, [UI_SET_SQUELCH] = 5, [UI_SET_MIC_GAIN] = 5, [UI_SET_ALIAS_SHOW] = 1,
	[UI_SET_PTT_LOCKED] = 1, [UI_SET_LOW_BATTERY] = 15, [UI_SET_LONG_PRESS_MS] = 600, [UI_SET_REPEAT_MS] = 120,
	[UI_SET_ROAM_SURVEY] = 1, [UI_SET_ROAM_BEACON_S] = 60, [UI_SET_ROAM_BEACON_LEN] = 4, [UI_SET_TFTP_WRITE] = 1,
	[UI_SET_MSG_FORMAT] = 2,	// ETSI IP text
	[UI_SET_VIBRATE] = 1, [UI_SET_VOLUME] = RADIO_VOLUME_DEFAULT, [UI_SET_DUAL_DELAY_MS] = RADIO_DUAL_DELAY_MS,
	[UI_SET_BCAST_STEP] = 200,
	[UI_SET_NOISE_REDUCTION] = 1,
};
// (ui_svc_storage.c keeps the ones settings_t has fields for: these are the defaults of the rest, and the UI's
// stand-ins in a build without the store)

// W2WFP audio (w2wfp.md 36): past the table, a few bytes of their own (Medium, Normal, Flat: 0)
static int32_t w2_audio[UI_SET_W2_EQ_TX - UI_SET_W2_MIC_SENS + 1];

int32_t ui_svc_ram_get(uint8_t id)
{
	if (id >= UI_SET_W2_MIC_SENS && id <= UI_SET_W2_EQ_TX)
		return w2_audio[id - UI_SET_W2_MIC_SENS];
	return id < UI_SET_RAM_COUNT ? settings[id] : 0;
}

bool ui_svc_ram_set(uint8_t id, int32_t value)
{
	if (id >= UI_SET_W2_MIC_SENS && id <= UI_SET_W2_EQ_TX) {
		w2_audio[id - UI_SET_W2_MIC_SENS] = value;
		return true;
	}
	if (id >= UI_SET_RAM_COUNT)
		return false;	// past the table (RAM is short): the codeplug's, set through ui_svc_storage.c
	settings[id] = value;
	return true;
}

WEAK int32_t ui_svc_setting_get(uint8_t id) { return ui_svc_ram_get(id); }
WEAK bool ui_svc_setting_set(uint8_t id, int32_t value) { return ui_svc_ram_set(id, value); }
