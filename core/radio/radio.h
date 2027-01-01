// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio core: owns the channel / VFO state, squelch, PTT and the TX timer, and drives board.radio.
// It runs in its own task. The UI reads a snapshot and posts requests; it never touches the hardware.
#ifndef RADIO_CORE_H
#define RADIO_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "codeplug/codeplug.h"
#include "config.h"
#include "radio/radio_p25.h"
#include "radio/radio_nxdn.h"
#include "radio/radio_ysf.h"
#include "radio/radio_m17.h"
#if CONFIG_DSTAR
#include "dstar/radio_dstar.h"
#endif

typedef enum {
	RS_IDLE,	// receiving, squelch closed
	RS_RX,		// receiving, squelch open (carrier and tone)
	RS_TX,
	RS_TX_DENIED,	// PTT held but transmit refused (RX-only, out of band, timed out); shown until PTT release
} radio_state_t;

// TXDENY_MODE: the channel's mode is not built in (a DMR channel in an FM-only build, or the reverse).
// DMR: NO_CODEC no vocoder merged (receive only), NO_DMR the modem didn't start, BUSY a call on our slot (polite
// access), NO_REPEATER the repeater didn't wake, REJECTED the modem refused, HOTSPOT the radio is a hotspot now,
// NO_ID no DMR ID in the codeplug (REFUSED on P25 also when its engine did not start on this board), SFR_RPT the radio is the channel's single frequency repeater. BUSY on FM: busy channel lockout. INHIBIT: transmit is switched off in the
// settings. BATTERY: the battery is critical. AM: the channel is received in AM (the air band, CONFIG_AM_RX): receive
// only, the radio never transmits there. BCAST: the same for the broadcast band (CONFIG_BCAST_FM). The board refused to
// key in band: HWOPT while a hardware option still needs a person's answer (board_hwopt_pending, hal_hwopt.h),
// otherwise REFUSED. BENCH: the debug link's air interface bench holds the modem (CONFIG_AIR_RAW). TRUNK: a trunked P25
// channel gave no voice channel (radio_p25_view_t.twhy says why). AIR_NO_TX: the board's air interface receives this
// mode's profile but can't transmit it (NXDN at a rate the provider only receives)
typedef enum {
	TXDENY_NONE, TXDENY_RX_ONLY, TXDENY_BAND, TXDENY_TIMEOUT, TXDENY_NO_FREQ, TXDENY_MODE,
	TXDENY_NO_CODEC, TXDENY_NO_DMR, TXDENY_BUSY, TXDENY_NO_REPEATER, TXDENY_REJECTED, TXDENY_HOTSPOT, TXDENY_NO_ID,
	TXDENY_INHIBIT, TXDENY_BATTERY, TXDENY_AM, TXDENY_BCAST, TXDENY_SFR_RPT, TXDENY_HWOPT, TXDENY_REFUSED,
	TXDENY_CEASED,	// the system stopped the over (DMR reverse channel)
	TXDENY_BENCH, TXDENY_TRUNK, TXDENY_AIR_NO_TX,
	TXDENY_CPU,	// the mode's voice codec can't keep up on this core (M17's Codec 2: radio_air_ops_t.tx_fault)
} tx_deny_t;

// Busy channel lockout (FM): CARRIER refuses PTT while anything is heard on the channel; WRONG_TONE only while a
// carrier without our RX tone is heard (the channel is used by another group)
typedef enum { RADIO_BCL_OFF, RADIO_BCL_CARRIER, RADIO_BCL_WRONG_TONE } radio_bcl_t;
// VOX: off, on channels whose codeplug entry allows it, on every FM channel
typedef enum { RADIO_VOX_OFF, RADIO_VOX_CHANNEL, RADIO_VOX_ALL } radio_vox_t;

// Zone scan has its own settle and empty-channel dwell: speeding them up does not shorten VFO or dual-watch visits.
// Other scans still get SCAN_SETTLE_MS; 500 ms is the slowest choice offered by Tools > Zone scan speed
#define RADIO_ZONE_SCAN_DWELL_MIN_MS	25u
// The fast choice: an empty stop ends after two quiet readings on the 10 ms tick, 20 ms after the retune (DMR 50 ms), on
// a board with hal_radio_t.scan_status. A signal, or a reading that isn't sure, gets the normal stop
#define RADIO_ZONE_SCAN_FAST_MS		20u
#define RADIO_MDC_LEVEL_DEFAULT	8u	// N2UGS: hal_afsk_t level 80 at 25 kHz, 40 at 12.5 kHz (was 50 and 25)
#define RADIO_MDC_LEVEL_MAX	20u
#define RADIO_ZONE_SCAN_DWELL_MS	RADIO_ZONE_SCAN_FAST_MS
#define RADIO_ZONE_SCAN_DWELL_MAX_MS	500u

typedef enum { RADIO_LED_NORMAL, RADIO_LED_SCAN_AMBER, RADIO_LED_OFF } radio_led_mode_t;
typedef enum { RADIO_PERMIT_DEFAULT, RADIO_PERMIT_CHIRP, RADIO_PERMIT_TRIPLE } radio_permit_style_t;
enum { RADIO_FM_ROGER_OFF, RADIO_FM_ROGER_CLASSIC, RADIO_FM_ROGER_MDC };

// The radio core's settings (docs/spec/radio-features.md). The radio core loads them from the settings store at
// start-up (docs/spec/settings-store.md 3) and saves every change made with radio_set_settings
typedef struct {
	uint16_t tot_s;		// the radio's TX time-out, for channels whose own is 0; 0 = none
	uint8_t tot_warn_s;	// warning beep this long before the time-out, 0 = none
	uint8_t bcl;		// radio_bcl_t
	bool dmr_roger;		// local DMR voice end tone
	uint8_t roger_beep;	// RADIO_FM_ROGER_*: off, transmit a tone pair, or send an MDC-1200 end ID
	uint16_t fm_roger_mdc_id;	// fallback unit ID for the FM roger, 0 = unset
	bool mdc_tx_off;	// N2UGS: send no MDC-1200 (PTT IDs and the MDC roger); receive is unchanged
	uint8_t mdc_level;	// N2UGS: the burst's level, 1-20 (RADIO_MDC_LEVEL_DEFAULT); 25 kHz sends 10 per step
	bool tx_inhibit;	// refuse every transmission
	// Scan (CONFIG_SCAN)
	uint8_t scan_resume;	// scan_resume_t (radio/scan.h): 0 time, 1 carrier, 2 stop
	uint8_t scan_hold_s;	// time mode: move on after this long on a signal
	uint16_t scan_delay_ms;	// after the signal ends, move on after this long
	uint16_t scan_dwell_ms;	// VFO / dual watch: listen time per stop with nothing heard
	uint16_t zone_scan_dwell_ms;	// zone scan: its independent empty-channel dwell (20, the fast one, or 25-500 ms)
	bool scan_priority;	// zone scan: revisit the start channel between the others
	bool scan_beep;		// a short beep when the scan stops on a signal
	uint8_t led_mode;	// radio_led_mode_t
	uint32_t scan_lo_hz, scan_hi_hz;	// optional VFO limits, both must be saved in the same active band
	uint16_t dual_delay_ms;	// dual watch on one receiver: after a signal ends, stay on its channel this long (the
				// reply), looking at the other one in between
	// Beeps (CONFIG_BEEP)
	uint8_t beep_level;	// 0 = silent .. 100: the loudest a beep gets (it follows the volume up to this)
	bool key_beep;		// radio_req_beep(BEEP_KEY) sounds
	bool talk_permit;	// play the talk permit for channels without no_beep
	uint8_t permit_style;	// radio_permit_style_t
	uint8_t tones_off;	// Settings > Sound tones off, bit n for radio_tone_rows[n] (radio_keys.h); a key of the
				// codeplug's settings area holds over it (docs/spec/codeplug-settings.md 5.2)
	// VOX (CONFIG_VOX)
	uint8_t vox;		// radio_vox_t
	uint8_t vox_level;	// sensitivity 1 (needs a loud voice) .. 10
	uint16_t vox_tail_ms;	// stays keyed this long after the voice stops
	// Power
	uint8_t rx_save;	// receiver battery saving (CONFIG_BATTERY_SAVE): 0 off, 1..3 = sleep 1, 2, 4 x the listen time
	uint16_t rx_save_idle_s;	// starts after this long without activity
	uint16_t battery_off_s;	// switch off after this long with the battery critical, 0 = never
	uint16_t backlight_dim_s;	// for batt_backlight_pct (radio/battery.h): dim after, 0 = never
	uint16_t backlight_off_s;	// off after, 0 = never
	// DMR (CONFIG_DMR)
	uint8_t reply_s;	// reply window after a call, 0 = off .. 30 s, RADIO_REPLY_CODEPLUG = the codeplug's hang times
	// DMR repeater roaming (CONFIG_DMR_ROAMING; docs/spec/dmr-roaming.md). Which zones roam is kept apart (RREQ_ROAM)
	int8_t roam_rssi_dbm;	// threshold: the site counts as weak below it, a candidate must reach it (-125 .. -60)
	uint8_t roam_hyst_db;	// a candidate must beat the current site by this much (1 .. 30)
	uint8_t roam_probe;	// 0 passive, 1 wake probe (a BS_Dwn_Act on each silent site visited: transmits)
	uint16_t roam_check_s;	// periodic search: look at the other sites this often, 0 = off (30 .. 3600)
	uint16_t roam_beacon_s;	// the repeaters' idle beacon interval, 0 = none (10 .. 600); must match the repeaters
	uint8_t roam_beacon_len_s;	// their beacon duration (1 .. 10)
	uint8_t roam_survey;	// 0 off, 1 the sites beacon together (one window), 2 each on its own schedule
	bool rpt_beacon;	// our repeater roles (SFR) key an idle beacon on that interval and duration
	uint8_t sfr_rx;		// SFR user channels hear: dmr_sfr_rx_t (0 the repeat only, 1 both first arrival, 2 dual-path RX)
	uint8_t sfr_cwid;	// our SFR repeater's CW ID interval: 0 off, 1 5 min, 2 10, 3 15, 4 30 (CONFIG_SFR_CWID)
	// Broadcast FM (CONFIG_BCAST_FM)
	uint8_t bcast_step;	// the VFO's automatic step there: RADIO_BCAST_STEP_200_ODD or RADIO_BCAST_STEP_100
	// W2WFP (w2wfp.md 36): receive sensitivity, RX_SENS_* (radio/voice_audio.h): the weakest signal that opens the
	// speaker (0 Normal: no limit)
	uint8_t rx_sens;
} radio_settings_t;

// radio_settings_t.bcast_step: 200 kHz between the odd tenths (88.1, 88.3 MHz: the broadcast channels of the
// Americas), or every 100 kHz. Either way a frequency typed in may be any 100 kHz point
#define RADIO_BCAST_STEP_200_ODD	0u
#define RADIO_BCAST_STEP_100		1u

#define RADIO_REPLY_CODEPLUG	0xFFu	// radio_settings_t.reply_s: the codeplug's hang times (else the stack's 10 s)
// radio_settings_t.dual_delay_ms: the default and the most. In the wait the receiver looks at the other channel for a
// scan dwell after each dwell back on the signal's
#define RADIO_DUAL_DELAY_MS	1000u
#define RADIO_DUAL_DELAY_MAX_MS	10000u

typedef enum { RADIO_BATT_OK, RADIO_BATT_LOW, RADIO_BATT_CRITICAL } radio_batt_t;	// = batt_level_t

// DTMF (radio-features.md 3.7)
#define RADIO_DTMF_MIN_MS	100	// shortest tone: a quick tap still decodes
#define RADIO_DTMF_GAP_MS	60	// shortest pause between two digits: the same digit twice decodes as two
#define RADIO_DTMF_SHOWN	8	// digits of this transmission the view keeps (the TX screen shows them)

#define RADIO_ALIAS_MAX		31	// talker alias characters (DMR_TA_TEXT_MAX); the call screens' name buffers too

#if CONFIG_DMR

// What the DMR side is doing, for the screens
typedef enum {
	RDMR_IDLE,		// listening
	RDMR_RX,		// playing a call that passed the filters
	RDMR_RX_OTHER,		// a call on our slot we don't play (other talkgroup, encrypted)
	RDMR_TX_WAIT,		// PTT held: waiting for the channel or waking the repeater
	RDMR_TX,		// on air
	RDMR_TX_ENDING,		// PTT released: finishing the superframe
	RDMR_TX_DATA,		// sending data / a CSBK for the data service (SMS, ACK, call alert, ...)
	RDMR_TX_PERMIT,		// PTT held, the channel ours: the talk permit plays before keying (CAP_BEEP_NOT_ON_AIR)
} radio_dmr_state_t;

typedef struct {
	uint32_t src, dst;
	bool group;		// group call, else private
	bool to_us;		// private call to our ID
	bool encrypted;		// privacy service option, PI or a PI header
	bool emergency;		// the emergency service option
	bool pi_header;		// a PI header was heard (an MI-based scheme: we can't decrypt it)
	char src_name[CODEPLUG_NAME_LEN + 1];	// codeplug contact, else the DMR ID database's text cut short, "" if unknown
	char dst_name[CODEPLUG_NAME_LEN + 1];	// talkgroup name, "" if unknown
	// The caller's position from an ETSI GPS Info LC (CONFIG_DMR_GPS, docs/spec/dmr-voice.md)
	bool gps_valid;
	uint8_t gps_err;	// position error code: 0 < 2 m, 1 < 20 m ... 5 <= 200 km, 6 more, 7 unknown
	int32_t gps_lat, gps_lon;	// 1e-7 degree
	bool gps_range;		// our own position is known: distance and bearing below are valid
	uint32_t gps_dist_m;
	uint16_t gps_bearing;	// degrees from north, from us to the caller
} radio_dmr_call_t;

enum { RDMR_PRIVACY_NONE, RDMR_PRIVACY_BASIC, RDMR_PRIVACY_CIPHER };

typedef struct {
	bool active;		// the call stack runs (a DMR channel, not hotspot mode)
	bool killed;		// a Tier III kill was taken: the stack never starts until a factory reset (settings t3_kill)
	bool codec;		// the vocoder is merged: voice plays and PTT works
	uint8_t state;		// radio_dmr_state_t
	uint32_t own_id;
	uint8_t cc, ts;		// the channel's
	uint8_t rx_cc, rx_ts;	// the call heard (digital monitor: any color code, either slot); rx_ts 0 = unknown
	bool rmo;		// through a repeater
	bool repeater_up;
	// Where PTT goes now (the reply target during the reply window)
	uint32_t target_id;
	bool target_private;
	char target_name[CODEPLUG_NAME_LEN + 1];
	bool reply_active;
	uint8_t reply_s;	// reply window seconds left
	bool target_manual;	// a talk target chosen for now (contact, typed ID, call back), until the channel changes
	bool privacy;		// a voice privacy type is selected
	uint8_t tx_privacy;	// RDMR_PRIVACY_*: the channel's voice path has a usable key
	bool rx_decrypt;	// this call's privacy path produced voice for the codec
	bool rx_privacy_blocked;	// encrypted voice withheld without a usable key or cipher stream
	bool alias_tx;		// our talker alias goes out on this channel
	bool gps_tx_channel;	// the channel's codeplug setting asks for our position in its calls (CONFIG_DMR_GPS)
	bool hear_all;		// every talkgroup on our slot: MONITOR held, or the hear all latch
	bool hear_all_latch;	// hear all latched (radio_req_dmr_hear_all), until the channel changes
	uint32_t focus_id;	// the focused row's target (radio_req_dmr_focus), 0 = none: PTT talks to it once
	// The channel's SFR role (CONFIG_SFR, docs/spec/sfr.md 4): sfrRole_t, 0 none. A repeater role runs instead of the
	// call stack (active false): sfr_rpt, with its outbound slot keyed (sfr_keyed) and an inbound call (sfr_busy)
	uint8_t sfr_role;
	uint8_t sfr_inbound;	// the role's inbound slot: 0 TS1, 1 TS2 (the outbound one is the other)
	bool sfr_rpt;
	bool sfr_keyed;
	bool sfr_busy;
	bool sfr_cw;		// the repeater role keys its CW ID now (CONFIG_SFR_CWID, sfr.md 4, CW ID)
	uint16_t sfr_cwid_sent, sfr_cwid_cut;	// its IDs keyed to the end, and cut or skipped (no callsign, retuned)
	bool focus_private;
	bool one_shot;		// PTT went to the focused target: it stays the talk target for the reply window
	// The current call (RX or TX); valid while state != RDMR_IDLE
	radio_dmr_call_t call;
	bool late_entry;
	char alias[RADIO_ALIAS_MAX + 1];	// talker alias so far (CONFIG_DMR_TALKER_ALIAS), "" if none
	int16_t rssi_dbm;	// last burst of the call, 0 = unknown
	uint32_t call_ms;	// duration of the current call
	// The last call heard
	radio_dmr_call_t last;
	uint32_t last_ms;	// hal_millis() of its last burst, 0 = none yet
	uint32_t underruns;	// TX voice frames sent as silence (diagnostics)
#if CONFIG_DMR_REPLAY
	bool replay_enabled, replay_ready, replay_playing;
#endif
} radio_dmr_view_t;
#endif

#if CONFIG_DMR_ROAMING
#define RADIO_ROAM_SITES	16	// = ROAM_SITES_MAX (radio/roam.h)

// Why roaming can't start a search now (docs/spec/dmr-roaming.md 4.3)
typedef enum {
	RROAM_BLOCK_NONE, RROAM_BLOCK_MODE, RROAM_BLOCK_HOTSPOT, RROAM_BLOCK_SCAN, RROAM_BLOCK_TX, RROAM_BLOCK_CALL,
	RROAM_BLOCK_REPLY, RROAM_BLOCK_QUIET, RROAM_BLOCK_OVERRIDE, RROAM_BLOCK_EMERGENCY,
} radio_roam_block_t;

// radio_roam_view_t.state (= roam_state_t in radio/roam.h)
enum { RROAM_STATE_OFF, RROAM_STATE_WATCH, RROAM_STATE_SEARCH, RROAM_STATE_LOCKED, RROAM_STATE_SURVEY };

// Roaming for the screens and the debug link
typedef struct {
	bool zone_on;		// the current zone is a roaming zone
	uint8_t state;		// roam_state_t: 0 off (not active here), 1 watch, 2 search, 3 locked
	uint8_t why;		// roam_why_t of the running or last search (0 none, 1 weak, 2 tx_fail, 3 manual, 4 check, 5 stale)
	uint8_t pending;	// a latched trigger waiting (roam_why_t)
	uint8_t blocked;	// radio_roam_block_t now
	uint8_t sites;		// sites in the zone (0 when roaming is off here)
	uint8_t site;		// the site the radio is on (index)
	uint8_t home;		// the site the user picked
	int16_t rssi_dbm;	// the current site's average, 0 = unknown
	bool weak;		// that average is below the threshold
	uint32_t searches, roams, stays, aborts, probes, triggers;
	uint16_t site_number[RADIO_ROAM_SITES];	// codeplug channel numbers
	int16_t site_rssi[RADIO_ROAM_SITES];	// last measurement (the current site: its average), 0 = none
	// The survey (docs/spec/dmr-roaming.md 4.8 - 4.10)
	uint8_t visit;		// the site a survey visit or search is on, 0xFF = none
	uint8_t win_conf;	// the shared beacon window: 0 unknown, 1 from one beacon, 2+ confirmed
	uint32_t win_next_ms;	// ms until the next window, 0 = not known
	uint8_t confirm;	// a confirm visit planned to this site + 1, 0 = none
	uint32_t surveys, visits, cuts, beacons, confirms;
	int16_t site_surv[RADIO_ROAM_SITES];	// the survey's average, 0 = none / not heard
	uint16_t site_age_s[RADIO_ROAM_SITES];	// s since the survey measured it, 0xFFFF = never
	uint32_t site_phase_ms[RADIO_ROAM_SITES];	// its last beacon's start in the interval (ms), UINT32_MAX = unknown
	uint16_t site_fresh16;	// bit i: site i's survey data is fresh
} radio_roam_view_t;
#endif

#if CONFIG_DMR_TRUNK
// A DMR Tier III trunked system (docs/spec/dmr-trunking.md 11): what the screens show, in every view copy
typedef struct {
	bool on;		// a trunked system is running
	uint8_t sys;		// the channel's codeplug system, n + 1 (0: a conventional channel, or the debug link's system)
	bool unavail;		// the channel is trunked and its system isn't set up (dmr-trunking.md 12.4)
	uint8_t fallback;	// 12.5: 0 off, 1 on the fallback channel, 2 looking for the TSCC from it
	uint32_t fallbacks, backs;	// times the radio went to the fallback channel, and came back from it
	uint8_t state;		// t3_state_t
	uint8_t reg;		// t3_reg_t
	uint16_t polls, poll_fails;	// short data polls from the menus, and those refused or unanswered
	uint32_t call_tg;	// N2UGS: the talkgroup of the group voice call followed now, 0: none
	bool solo;		// N2UGS: the channel follows one talkgroup picked alone (the talk target)
} radio_t3_brief_t;

// ... and all of it, for the debug link: radio_get_t3_view, one copy (the view itself is copied by every task)
#define RADIO_T3_DGNA	15	// T3_DGNA_MAX
typedef struct {
	bool on;		// a trunked system is running
	uint8_t sys;		// the channel's codeplug system, n + 1 (0: a conventional channel, or the debug link's system)
	bool unavail;		// the channel is trunked and its system isn't set up (dmr-trunking.md 12.4)
	uint8_t fallback;	// 12.5: 0 off, 1 on the fallback channel, 2 looking for the TSCC from it
	uint32_t fallbacks, backs;	// times the radio went to the fallback channel, and came back from it
	uint8_t state;		// t3_state_t
	uint8_t reg;		// t3_reg_t
	uint16_t polls, poll_fails;	// as radio_t3_brief_t's: kept over a restart of the engine
	bool ip_gw;		// off-net IP goes to the system's IP gateway (IPI), not the conventional off-net ID
	bool ip_advised;	// the system took the radio's IP address at registration (6.4.11)
	bool confirmed;
	uint16_t syscode;	// C_SYScode of the confirmed TSCC
	uint16_t tscc_lcn;
	uint32_t rx_hz, tx_hz;	// where the radio is tuned
	uint8_t slot;		// 0 both (the TSCC), 1 / 2 a payload slot
	uint8_t cc;
	uint8_t aloha_mask, aloha_sf, aloha_nrand, aloha_backoff, aloha_reg;
	uint32_t call_dst, call_src;
	bool call_group, call_ours;
	uint8_t ax_svc, ax_result, ax_reason, ax_state;
	bool ptt_wait;		// PTT held, waiting for the grant
	bool can_talk;
	uint8_t last_rx_op, last_rx_slot;	// the last CSBK heard: opcode, slot
	uint8_t last_tx_op;	// the last CSBK sent (0xFF none)
	uint32_t last_rx_ms, last_tx_ms;
	uint32_t ticks;		// slot ticks handed to the engine
	uint32_t csbk, crc_bad, grants, followed, unmapped, returns, hunts, foreign, learned, sent, ra_tries;
	uint32_t lent;		// short LCs saying the TSCC's slot is lent to a call (composite TSCC)
	uint32_t lent_calls;	// call bursts on the TSCC's slot taken as lent, no short LC heard (t3_ms_call_burst)
	// Roaming (the t3_roam section)
	uint32_t votes, vote_moves, weak_leaves;	// adjacent TSCCs sampled, moved to; TSCCs left as weak
	uint32_t adj_refused;	// adjacent sites announced but not authorized
	int16_t level_dbm;	// the tuned channel's averaged level (0: none yet)
	int16_t leave_dbm;	// the threshold in force
	uint16_t reg_area;	// the area registered in
	uint8_t dmrla;
	bool vote_on, hunt_strict;	// sampling an adjacent TSCC; hunting away from a weak one
	uint8_t nadj;		// adjacent sites known, then each
	struct {
		uint32_t rx_hz;
		uint16_t sys14;
		uint8_t prio;	// confirmed priority << 4 | adjacent priority (table 6.81)
		int16_t dbm;	// when last sampled, 0: never
		uint32_t sampled_ms;
	} adj[4];		// T3_ADJ_MAX
	uint32_t send_fail;	// sends the stack refused (busy) and dropped
	// TX→RX turnaround: from the end of a transmission on the system to the first burst heard after it (the
	// site's answer to a random access comes 4 slots, 120 ms, after the access began)
	uint32_t turns;
	uint16_t turn_ms, turn_max_ms;	// the last, the most
	uint32_t turn_slow;	// turnarounds over 90 ms: the first frame for an answer at +4 slots was lost
	uint8_t last_tx[12];	// the last CSBK sent, CRC included (T3_CSBK_BYTES)
	uint32_t at_known;	// slot ticks with the CACH's AT bit read, and of those, busy
	uint32_t at_busy;
	uint16_t last_unmapped;
	uint32_t own_id;
	uint8_t ax_info;	// Response_Info of the last final acknowledgement (a poll's answer)
	uint8_t own_status;	// sent in answer to a poll
	uint8_t reg_tgs;	// talkgroups in the last registration's subscription list (0: none sent)
	// The last four random access bursts, oldest first (t3_ms.h ra_log): sent at tx_ms in tx_slot; answered rx_ms
	// later (0: not) in rx_slot by opcode op, frames TDMA frames after it
	struct {
		uint32_t tx_ms;
		uint16_t rx_ms;
		uint8_t tx_slot, frames, rx_slot, op;
		uint16_t air_ms;	// on air this long after tx_ms (0: not reported)
	} ra[4];
	uint8_t nra;
	uint8_t reg_tg_ok;	// which the TSCC accepted: bit 6 the first
	bool call_data;		// the call followed is packet data (PD_GRANT, TD_GRANT)
	bool pd_wait;		// the data service's packet waits for its data channel
	bool stunned;		// stunned by the TSCC: no user services (6.4.9)
	uint32_t stuns, revives;
	bool auth_key;		// the system has an authentication key
	uint32_t auths;		// challenges answered
	uint32_t massregs, moves;	// MassReg broadcasts and C_MOVEs taken
	uint8_t ps_rq, ps_offset;	// power save granted (0: none)
	bool asleep;
	uint32_t sleeps;
	bool csc_valid;		// the Common_Slot_Counter is known (a C_SYS_Parms short LC heard while camped)
	uint8_t ahoy_kind;	// the last C_AHOY to the radio on the TSCC: Service_Kind, source, when (0: none)
	uint32_t ahoys, ahoy_src, ahoy_ms;
	uint16_t csc;		// the CSC of the last C_SYS_Parms taken
	uint32_t slc_ok, slc_bad;	// CACH short LCs the modem reported since boot: good CRC, bad CRC
	bool rx_off;		// the receiver is off for power save (boards with rx_sleep_dmr)
	uint32_t rx_offs, rx_off_ms;	// times it went off, and for how long in all
	uint32_t dgna[RADIO_T3_DGNA];	// DGNA (6.6.8): the list, the One-key, the alias mode's 16th
	uint8_t ndgna;
	uint32_t dgna_onekey, dgna_alias_tg, dgnas;
	uint32_t divert_to;	// the last call answered diverted (6.6.7.2): its new destination
	bool divert_group;
	uint32_t als_calls;	// Ambient Listening calls the radio transmitted on
	bool call_als;		// the call followed is one
	bool killed;		// killed by the system (6.4.10): kept until a factory reset (settings t3_kill)
	uint32_t kills, tscc_auth_fails;
	bool st_group;		// the last status heard: to a talkgroup
	uint8_t st_value;
	uint32_t st_count, st_src, st_dst, st_ms;
	// The last short data heard (sd_len octets of sd_data, in UDT_Format sd_format)
	bool sd_group;
	uint8_t sd_format, sd_len;
	uint8_t sd_data[46];	// T3_UDT_MAX
	uint32_t sd_count, sd_src, sd_dst, sd_ms;
#if CONFIG_DMR_TRUNK_GW
	// The last caller's number a gateway sent (CLI): cli_n BCD digits, the first in the high nibble
	bool cli_group;
	bool call_cli;		// the call followed is that gateway's, and the number is its caller's
	uint8_t cli_n;
	uint8_t cli_bcd[22];	// T3_DIAL_MAX / 2
	uint32_t cli_count, cli_gw, cli_dst, cli_ms;
#endif
#if CONFIG_DMR_TRUNK_SUPL
	// The last supplementary user data heard; supl_src 0 until a call names its sender
	bool supl_group;
	uint8_t supl_format, supl_len;
	uint8_t supl_data[46];	// T3_UDT_MAX
	uint32_t supl_count, supl_src, supl_dst, supl_ms;
#endif
} radio_t3_view_t;
#endif

// A zone's name as a key (GPL fork, N2UGS): FNV-1a of its bytes up to the first NUL, trailing spaces dropped. The
// MDC zone list table and the zone color table are keyed by it, so they follow a zone through reordering
static inline uint32_t radio_mdc_zone_hash(const char *name, size_t max)
{
	size_t n = 0;
	while (n < max && name[n] != '\0') {
		n++;
	}
	while (n > 0 && name[n - 1] == ' ') {
		n--;
	}
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++) {
		h = (h ^ (uint8_t)name[i]) * 16777619u;
	}
	return h;
}

// Each zone's border color on Home (GPL fork, N2UGS): 6-byte entries, the zone name's hash (radio_mdc_zone_hash, u32
// LE) and an RGB565 color (u16 LE). Home has a 1-pixel frame of that color around the screen below the status strip;
// a zone not in the table, or the VFO, has none
#define CODEPLUG_KEY_ZONE_COLORS	0x7E01u
#define RADIO_ZONE_COLOR_ENTRY	6u

#if CONFIG_MDC1200
// An FM channel that decodes MDC-1200 IDs (radio-features.md 3.8): the IDs heard on it
typedef struct {
	uint16_t source;		// the ID heard in this reception (0 = none)
	uint16_t last_source;	// the last one heard on the channel
	uint32_t last_ms;	// hal_millis() when it was heard, 0 = none yet
	char name[CODEPLUG_NAME_LEN + 1];	// source's name ("" none): RADIO_MDC_NAME_BASE + ID in contacts / ID database
	char last_name[CODEPLUG_NAME_LEN + 1];	// last_source's
} radio_mdc_view_t;
#endif

#if CONFIG_FIRE_TONES
// Fire tones (N2UGS, mdc/firetone.h): the last page heard on a watched FM channel
#define RADIO_FIRE_NAME_LEN	10u
enum { RADIO_FIRE_MUTE_OFF, RADIO_FIRE_MUTE_WAIT, RADIO_FIRE_MUTE_OPEN };	// not used, speaker shut, a page opened it
typedef struct {
	uint16_t seq;			// counts pages: the UI raises its banner when it changes
	uint32_t last_ms;		// hal_millis() at the last page, 0 = none yet
	uint16_t channel;		// the channel it was heard on (1-based)
	char name[RADIO_FIRE_NAME_LEN + 1];	// its department
	bool loud;			// the alert volume is held over the volume set (radio/fire_loud.h)
	uint8_t mute;			// RADIO_FIRE_MUTE_*: the channel mutes until paged
	bool latched;			// ... open until a key but PTT, or another channel (radio_req_fire_reset)
} radio_fire_view_t;
#endif

#if CONFIG_DTMF_RX
// DTMF receive (N2UGS, core/dtmf): the strings heard on an FM channel that decodes touch tones, and what they did
#define RADIO_DTMF_RX_LEN	16u
#define RADIO_DTMF_RX_HIST	5u
enum { RADIO_DTMF_EV_NONE, RADIO_DTMF_EV_STRING, RADIO_DTMF_EV_SELCALL, RADIO_DTMF_EV_STUN, RADIO_DTMF_EV_KILL,
       RADIO_DTMF_EV_REVIVE };
typedef struct {
	uint16_t seq;			// counts strings heard: the UI raises a banner for an event when it changes
	uint8_t event;			// RADIO_DTMF_EV_*: what the last string did
	uint32_t last_ms;		// hal_millis() when it ended, 0 = none yet on this channel
	uint16_t channel;		// the channel it was heard on (0 the VFO)
	char text[RADIO_DTMF_RX_LEN + 1];	// the last string ("" none)
	char name[CODEPLUG_NAME_LEN + 1];	// its DTMF contact's name, "" none
	char hist[RADIO_DTMF_RX_HIST][RADIO_DTMF_RX_LEN + 1];	// the last strings, newest first
	uint8_t inhibit;		// DTMF_INHIBIT_* (dtmf_cfg.h): stunned or killed by a remote code
	bool selcall;			// the channel waits for its selective call code: the speaker stays shut
	bool selcall_open;		// ... the code came: the speaker follows the squelch until the gate closes
} radio_dtmf_rx_view_t;
#endif

#if CONFIG_MDC1200
// MDC-1200 unit names (GPL fork, N2UGS), kept apart from the digital IDs (DMR, P25) and per zone, since an MDC ID is
// only unique on its own system: a name is the private contact or DMR ID database entry at
//   block << 16 | the 16-bit ID
// in the zone's block, then the shared block. Blocks come from the codeplug's zone list table
// (CODEPLUG_KEY_MDC_ZONES), so the CPS puts the analog names in 64K ranges no digital ID of the codeplug uses. Without
// a table the shared block is RADIO_MDC_SHARED_DEF and no zone has its own
#define RADIO_MDC_SHARED_DEF	0xFFu
#define RADIO_MDC_NAME_BASE	((uint32_t)RADIO_MDC_SHARED_DEF << 16)	// 0xFF0000: the shared list by default
#define RADIO_MDC_ZONES_MAX	68u	// entries in the table: one per zone, and the shared block

// The zone list table (settings area key CODEPLUG_KEY_MDC_ZONES): up to RADIO_MDC_ZONES_MAX entries, each the FNV-1a
// hash of a zone's name (u32 LE; the name's bytes up to its first NUL, trailing spaces dropped) and its block (u8,
// 1-255). Hash 0 is the shared block's entry. Keyed by name, so it follows the zone through reordering
#define CODEPLUG_KEY_MDC_ZONES	0x7E00u
// The radio's own MDC-1200 unit ID (settings area, u16 LE, N2UGS): sent on an FM channel set to send its ID when the
// channel has no ID of its own, and for the MDC roger. Absent or 0: the menu's FM roger MDC ID
#define CODEPLUG_KEY_MDC_ID	0x7E04u
#define RADIO_MDC_ZONE_ENTRY	5u
// The blocks to look a unit up in, from the table t (len bytes, -1 = no table): the zone's (0 = none; zone NULL for
// the VFO) and the shared one (0 = none)
static inline void radio_mdc_blocks(const uint8_t *t, int len, const char *zone, size_t max, uint8_t *zone_blk,
	uint8_t *shared)
{
	uint32_t h = zone != NULL && zone[0] != '\0' ? radio_mdc_zone_hash(zone, max) : 0u;
	*zone_blk = 0;
	*shared = len >= 0 ? 0u : RADIO_MDC_SHARED_DEF;
	for (int i = 0; i + (int)RADIO_MDC_ZONE_ENTRY <= len; i += (int)RADIO_MDC_ZONE_ENTRY) {
		uint32_t eh = (uint32_t)t[i] | ((uint32_t)t[i + 1] << 8) | ((uint32_t)t[i + 2] << 16) | ((uint32_t)t[i + 3] << 24);
		if (eh == 0u) {
			*shared = t[i + 4];
		} else if (h != 0u && eh == h && *zone_blk == 0u) {
			*zone_blk = t[i + 4];
		}
	}
}
#endif

#define RADIO_LED_GREEN		0x01u	// radio_view_t.leds
#define RADIO_LED_RED		0x02u

#if CONFIG_MONITOR_SCAN
#include "radio/monitor_cw.h"

enum { MONITOR_DMR_NO_CONTROL, MONITOR_DMR_CONTROL, MONITOR_DMR_TSCC };
enum { RADIO_MONITOR_STOP, RADIO_MONITOR_PAUSE, RADIO_MONITOR_RESUME, RADIO_MONITOR_SKIP };
typedef struct {
	uint32_t hz, tg;		// tg = UINT32_MAX when unavailable; private IDs are omitted
	int16_t rssi_dbm;
	uint16_t id;		// NAC, RAN, DG-ID or CAN; UINT16_MAX when unavailable
	uint8_t state, mode;	// MC_* scan state and evidence
	uint8_t cc, ts;		// CC = UINT8_MAX, TS = 0 when unavailable
	bool restore_fault, auto_digital, control;	// AUTO runs it; a trunked control channel is followed
	uint32_t voice_hz, network, source_id;	// AUTO: the voice channel followed, the system, who talks
	uint16_t system_id, site, missing;	// ... and a grant whose channel has no known frequency (UINT16_MAX none)
	uint8_t dmr_control;	// CRC-verified control block or Tier III control-channel signalling
	bool narrow;		// verified narrow profile on a YSF hit
	char source[11];
} radio_monitor_view_t;
#endif

typedef struct {
	radio_state_t state;
	uint8_t tx_deny;	// tx_deny_t, while RS_TX_DENIED
	uint8_t leds;		// RADIO_LED_* bits: what the radio core drives its LEDs to (board.power->led)
	bool vfo;		// tuning a frequency by hand rather than a channel
	uint8_t vfo_index;	// which VFO: 0, or 1 the second (dual watch gives each channel its own)
	uint16_t zone_index;
	uint16_t zone_pos;	// position in the zone, 0-based
	uint16_t zone_size;
	uint16_t channel_number;	// codeplug channel number, 0 in VFO
	char zone_name[CODEPLUG_NAME_LEN + 1];
	// W2WFP (docs/spec/w2wfp.md 4): the P25 or NXDN caller's name from the codeplug's contacts (a private contact with
	// the unit's ID), "" if none; air_src_id is the ID it was looked up for
	uint32_t air_src_id;
	char air_src_name[CODEPLUG_NAME_LEN + 1];
	// ... and the group called and the group PTT calls, their names from the group contacts ("" if none)
	uint32_t air_dst_id, air_talk_id;
	char air_dst_name[CODEPLUG_NAME_LEN + 1];
	char air_talk_name[CODEPLUG_NAME_LEN + 1];
	// ... W2WFP (w2wfp.md 32): in a trunked talk group scan, the name of the scan's channel on air_dst_id's group when
	// it isn't the channel the scan runs on ("" otherwise): the title while that group is heard
	char air_dst_chan[CODEPLUG_NAME_LEN + 1];
	channel_t ch;		// what the radio is set to now (VFO: the VFO settings, with ch.name "VFO")
	uint8_t power;		// effective board power level index
	bool temporary;		// a temporary change (P7) is in effect on this channel
	uint16_t temp;		// which settings are temporary changes: RADIO_TEMP_* bits (temporary == (temp != 0))
	uint8_t squelch;	// 0 = open .. 9 = tight
	bool monitor;		// squelch held open by the user
	bool talkaround;	// transmitting on the receive frequency for now (radio_req_talkaround); ch.tx_hz and ch.dmo say so too
#if CONFIG_MONITOR_SCAN
	radio_monitor_view_t monitor_scan;
#endif
	bool tone_ok;		// the RX tone or code is heard (debounced; true when the channel has no RX tone)
	int16_t rssi_dbm;
#if CONFIG_RSSI_GRAPH
	uint32_t rssi_sample_hz;	// zero when there is no sample for the tuned channel
	uint32_t rssi_sample_ms;
	int16_t rssi_sample_dbm;	// raw, before the display meter's hold and deadband
#endif
	uint8_t noise;
	uint8_t pll;		// RADIO_PLL_* from the board's status (hal_radio.h); RADIO_PLL_UNKNOWN where it isn't read
	uint32_t tx_elapsed_ms;	// time in TX, while RS_TX
	bool tx_auto;		// that TX is the radio's own, not the user's: a data list (ARS, an ACK), a roaming probe, an
				// APRS beacon. It doesn't light the screen (radio_view_wakes)
	bool aprs_tx;		// APRS has keyed the FM transmitter; the channel in ch is not the one on air
	uint32_t last_tx_ms;	// hal_millis() when the last transmission began, 0 = none yet
	uint16_t tot_s;		// TX time-out, 0 = none
	uint32_t last_rx_ms;	// hal_millis() at the end of the last reception, 0 = none yet
	uint32_t vfo_step_hz;	// the VFO's step in use: as set, or with vfo_step_auto the width's (12.5 or 25 kHz); in
				// the broadcast band always the broadcast step
	bool vfo_step_auto;
	uint8_t vfo_drop;	// a saved VFO's mode that this build or board can't run, + 1 (it came back in the default
				// mode instead); 0 none. Set at power-up only
	codeplug_source_t source;
	bool hotspot;		// the radio is an MMDVM hotspot: the host link drives the modem, channel keys are off
#if CONFIG_TONE_SCAN
	subtone_t tone_scan_tone;
	uint8_t tone_scan_phase;
#endif
	// Scan (CONFIG_SCAN; all 0 otherwise)
	uint8_t scan;		// scan_kind_t: 0 off, 1 zone, 2 VFO, 3 dual watch
	uint8_t scan_phase;	// scan_phase_t: listen, probe, hold, resume, paused
	uint8_t scan_skipped;	// nuisance-deleted stops
	uint16_t scan_probes;	// this scan: stops probed (a carrier at the end of the dwell)
	uint16_t scan_synced;	// ... stops where sync was heard (DMR: bursts with the channel's color code)
	// W2WFP scan lists (docs/spec/w2wfp.md 18): the list the scan follows (0: the zone's own channels), and whether
	// this stop is a priority channel (the marker). The list's name is not here: the screen reads it from the
	// codeplug, so the view copied for the UI, the host link and the debug link carries no name (18.6)
	uint8_t scan_list;
	uint8_t scan_pri;
	uint8_t scan_resume;	// W2WFP: a scan PTT paused will resume (w2wfp.md 19): the UI shows it as still scanning
	uint8_t talk_confirm;	// W2WFP (w2wfp.md 24): counts talk confirmations (the repeater released our call); wraps
	bool rx2;		// dual watch hears both channels at once: the second receiver has the one not selected
	uint8_t dual_busy;	// dual watch on one receiver: bit i, channel i had a signal when the receiver last looked
				// at it during the wait after a call on the other (shown, not played)
	uint8_t dual_sel;	// dual watch: the selected channel as last asked for (0 A, 1 B); the UI follows a change
				// it didn't ask for (the debug link)
	uint8_t dual_stops;	// counts dual watch stops by radio_req_scan (stop, cancel, toggle): the UI keeps it off
	// FM extras
	bool tot_warning;	// TX: the time-out is near (tot_warn_s)
	bool tone_burst;	// TX: the 1750 Hz burst is on
	bool roger;		// TX: the roger beep is being sent after the PTT release
#if CONFIG_CW
#define CW_RX_TEXT_MAX 24u
	struct {
		char text[CW_RX_TEXT_MAX + 1u];
		uint16_t pitch_hz;
		int16_t rssi_dbm;
		uint8_t wpm;
		bool active, preview, evidence, refused, key_armed, rf_tx;
	} cw;
#endif
	// DTMF (CONFIG_DTMF; radio-features.md 3.7)
	bool dtmf_ready;	// a digit key would send its tone now (FM TX with PTT held, nothing else on the air)
	char dtmf;		// the digit sounding, 0 = none
	char dtmf_digits[RADIO_DTMF_SHOWN + 1];	// the last digits sent in this transmission (oldest first)
	uint16_t dtmf_sent;	// digits sent since start-up
	bool vox_keyed;		// TX keyed by VOX
	bool vox_on;		// VOX listens on this channel (the settings' vox, the channel, an FM channel)
	bool rx_sleeping;	// battery save: the receiver is off for now
	// Battery
	uint8_t battery;	// radio_batt_t
	uint8_t battery_pct;	// board.power->battery_pct(), 0 if unknown
	uint16_t battery_mv;
	uint16_t supply_mv;	// board.power->supply_mv() where the radio measures its supply (board_volts), else 0
	bool power_off;		// the radio core asks to be switched off (critical battery, battery_off_s)
	int8_t volume;		// percent last passed to hal_radio_t.volume (the knob, the override or the step), -1 = none yet
	uint8_t volume_src;	// radio_volume_src_t: where that level comes from
	uint8_t volume_step;	// the stored step (0..RADIO_VOLUME_MAX); in force when volume_src is RVOL_SOFT
	int8_t volume_override;	// the debug link's step in force over the knob (RVOL_OVERRIDE), -1 = none
	int8_t volume_knob;	// the volume knob's position 0..100 % in force or not, -1 = none read
	// The receiver demodulates AM; noise holds the AM squelch value (radio/radio_am.h).
	bool am;
	bool vfo_am;		// manual receive-only selection, even when the current frequency cannot use the AM receiver
	// Broadcast FM (CONFIG_BCAST_FM; airband-and-broadcast.md 4): an FM channel or the VFO in the broadcast
	// receiver's range plays on that receiver; receive only. noise and rssi_dbm then come from it (radio_bcast.h).
	// bcast_fault: the receiver didn't answer or refused the frequency
	bool bcast;
	bool bcast_fault;
	uint32_t bcast_khz;		// what the receiver reports it is tuned to, for the debug link (0 = not playing)
#if CONFIG_DMR
	radio_dmr_view_t dmr;
#endif
#if CONFIG_DMR_ROAMING
	radio_roam_view_t roam;
#endif
#if CONFIG_P25
	radio_p25_view_t p25;	// P25 conventional (docs/spec/p25.md 7): the call heard, the engine's transmit state
#endif
#if CONFIG_NXDN
	radio_nxdn_view_t nxdn;	// NXDN conventional (docs/spec/nxdn.md 6): the same
#endif
#if CONFIG_YSF
	radio_ysf_view_t ysf;	// YSF conventional (docs/spec/ysf.md 8): the same
#endif
#if CONFIG_DSTAR
	radio_dstar_view_t dstar;
#endif
#if CONFIG_M17
	radio_m17_view_t m17;	// M17 (docs/spec/m17.md 6): the same
#endif
#if CONFIG_MDC1200
	radio_mdc_view_t mdc;
#endif
#if CONFIG_FIRE_TONES
	radio_fire_view_t fire;
#endif
#if CONFIG_DTMF_RX
	radio_dtmf_rx_view_t dtmf_rx;
#endif
#if CONFIG_DMR_TRUNK
	radio_t3_brief_t t3;
#endif
} radio_view_t;

// view.temp bits
#define RADIO_TEMP_POWER	0x01u
#define RADIO_TEMP_SQUELCH	0x02u
#define RADIO_TEMP_BW		0x04u
#define RADIO_TEMP_TX_TONE	0x08u
#define RADIO_TEMP_RX_TONE	0x10u
#define RADIO_TEMP_TS		0x20u	// DMR timeslot (radio_req_dmr_timeslot)
#define RADIO_TEMP_CC		0x40u	// DMR color code (radio_req_dmr_color_code)
#define RADIO_TEMP_MODE		0x80u	// FM <-> DMR <-> P25 <-> NXDN <-> YSF (radio_req_mode)
#define RADIO_TEMP_AIR		0x100u	// P25 NAC/TG, NXDN RAN/TG or YSF DG-ID/destination (radio_req_*_quick)

// Which tone radio_req_tone sets
#define RADIO_TONE_TX		0x01u
#define RADIO_TONE_RX		0x02u
#define RADIO_TONE_BOTH		(RADIO_TONE_TX | RADIO_TONE_RX)

typedef enum { RADIO_TSCAN_CANCEL, RADIO_TSCAN_CTCSS, RADIO_TSCAN_DCS, RADIO_TSCAN_APPLY } radio_tscan_cmd_t;
typedef enum { RADIO_TSCAN_IDLE, RADIO_TSCAN_WAIT, RADIO_TSCAN_CHECK, RADIO_TSCAN_FOUND, RADIO_TSCAN_NONE } radio_tscan_phase_t;

void radio_core_start(void);
// A consistent copy of the current state
void radio_get_view(radio_view_t *v);
// Just the view's state, for a caller short of stack (the view is some 0.7 KB)
radio_state_t radio_get_state(void);
// Just the view's zone index and position and the zone's size (0 while none is loaded), likewise. False while the
// radio would refuse radio_req_zone_pos (transmitting, a hotspot)
bool radio_get_zone_pos(uint16_t *zone, uint16_t *pos, uint16_t *size);
#if CONFIG_DMR_TRUNK
// Runs fn on the whole trunking view as published with the view, under its lock (no copy: the view is 0.5 KB); fn
// must be short and take no other lock
void radio_with_t3_view(void (*fn)(const radio_t3_view_t *x, void *ctx), void *ctx);
#endif
// Bumped on every visible change, so the UI can redraw only when needed
uint32_t radio_view_serial(void);

// Requests taken by the radio task, and lost to a full queue, since start-up
void radio_req_stats(uint32_t *handled, uint32_t *dropped);

// Requests (queued, handled by the radio task)
void radio_req_channel_step(int8_t dir);	// next / previous channel in the zone, wraps
void radio_req_zone_pos(uint16_t pos);		// jump to a position in the zone
void radio_req_zone(uint16_t index);
void radio_req_vfo(bool on);
void radio_req_vfo_step(int8_t dir);
void radio_req_vfo_set(uint32_t hz);		// RX frequency; TX keeps a split's offset where it can transmit, else = RX
void radio_req_vfo_tx(uint32_t hz);		// the VFO's TX frequency (split), 0 = simplex; in the VFO only
// Copy to VFO: what is in effect on the channel now (temporary changes too) becomes the VFO's own settings and the VFO
// opens; the channel is unchanged (docs/spec/dmr-voice.md 2.2). Nothing changes when radio_vfo_copy_check refuses
void radio_req_vfo_copy(void);
typedef enum {
	VFO_COPY_OK,
	VFO_COPY_NO_VFO,	// the build has no VFO
	VFO_COPY_NO_MODE,	// the channel's mode has no VFO in this build (CONFIG_VFO_FM / CONFIG_VFO_DMR)
	VFO_COPY_OUT_OF_BAND,	// a frequency outside the board's bands: the VFO can't hold it
	VFO_COPY_ALREADY,	// already in the VFO (the VFO is not a channel)
} radio_vfo_copy_t;
// Whether the VFO can take ch (the channel on view); implemented in radio_sm.c, safe to call from any task
radio_vfo_copy_t radio_vfo_copy_check(const channel_t *ch, bool in_vfo);
// The check on the shared view, then the request when it passes (the debug link); returns the check's answer
radio_vfo_copy_t radio_req_vfo_copy_checked(void);
// Talkaround (docs/spec/radio-features.md 3.9): transmit on the frequency received, in direct mode, until it is turned off
// or the channel or frequency changes. Never stored
typedef enum {
	RADIO_TALKAROUND_OK,
	RADIO_TALKAROUND_BUSY,		// transmitting, scanning, dual watch or a hotspot
	RADIO_TALKAROUND_SIMPLEX,	// the channel already transmits where it receives
	RADIO_TALKAROUND_TRUNKED,	// the system picks the frequencies
	RADIO_TALKAROUND_RX_ONLY,
} radio_talkaround_t;
// Whether it can be turned on for what v shows; implemented in radio_sm.c, safe to call from any task
radio_talkaround_t radio_talkaround_check(const radio_view_t *v);
void radio_req_talkaround(bool on);
// The VFO's step (Up / Down, VFO scan), kept in the settings: 1 kHz .. 1 MHz; RADIO_AM_STEP_833 (8333) is the exact
// 8.33 kHz air band grid (radio/radio_am.h); 0 = auto, the width's: 12.5 kHz, 25 kHz wide or in the air band
void radio_req_vfo_step_size(uint32_t hz);
void radio_req_ptt(bool down);
// PTT for a host audio session (USRP, docs/spec/usb-audio.md): the host's samples go on air instead of the microphone
// (FM: through the board's audio tap, refused without one; DMR: into the encoder, core/usbaudio/audio_mux.c). Up is
// radio_req_ptt(false)
void radio_req_ptt_host(bool down);
void radio_req_monitor(bool down);
#if CONFIG_MONITOR_SCAN
bool radio_req_monitor_scan_start(uint32_t lo_hz, uint32_t hi_hz, uint32_t step_hz, int16_t threshold_dbm, uint8_t filter);
// Ordered, bounded list; a nonzero mask restricts protocol probes. Receive-only.
bool radio_req_monitor_scan_list(const uint32_t *hz, uint8_t count, uint16_t mask);
void radio_req_monitor_scan(uint8_t cmd);
#endif
// The monitor key released after its hold function ran (keyassign.h): FM closes the squelch, DMR doesn't toggle
void radio_req_monitor_held_up(void);
void radio_req_power(int8_t dir);		// temporary change of power level, wraps
void radio_req_squelch(int8_t dir);
void radio_req_clear_temporary(void);		// BACK on Home: revert temporary changes
void radio_req_retune(void);			// tune again now, or after the transmission (the reference trim changed)
void radio_req_reload(void);			// the settings' preferences changed (squelch, master power, DMR ID)
// FM bandwidth and sub-audio. On a channel these are temporary changes (P7); in the VFO they change the VFO itself.
// Refused on DMR channels, while transmitting, and for tones tones_valid() rejects
void radio_req_bandwidth(radio_bw_t bw);
#if CONFIG_TONE_SCAN
void radio_req_tone_scan(radio_tscan_cmd_t cmd);
#endif
#if CONFIG_CW
enum {
	CW_CONFIG, CW_RX_START, CW_RX_STOP, CW_PREVIEW_CQ, CW_PREVIEW_CALL, CW_PREVIEW_73,
	CW_KEY_DOWN, CW_KEY_UP, CW_PREVIEW_TEXT, CW_CANCEL, CW_KEY_ARM,
	CW_SEND_CQ, CW_SEND_CALL, CW_SEND_73, CW_SEND_TEXT
};
void radio_req_cw(uint8_t action, uint8_t wpm, uint16_t pitch_hz);
bool radio_req_cw_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch_hz);
bool radio_req_cw_send_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch_hz);
#endif
void radio_req_tone(uint8_t which, subtone_t tone);	// which: RADIO_TONE_TX, RADIO_TONE_RX or RADIO_TONE_BOTH
#if CONFIG_DMR || CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF
// The current channel's or the VFO's mode (radio_mode_t): FM, DMR, P25 (CONFIG_P25), NXDN (CONFIG_NXDN) or YSF
// (CONFIG_YSF). On a channel a temporary change; in the VFO its own, kept with it (a saved P25, NXDN or YSF VFO
// comes back in its default mode where the build or the board doesn't run that mode). Refused while transmitting,
// in hotspot mode, in a listen band, and for a mode the build, the board or the VFO doesn't have
void radio_req_mode(uint8_t mode);
void radio_req_vfo_mode(uint8_t mode, uint8_t variant);
void radio_req_vfo_aes(uint8_t mode, int32_t kid);
#endif
#if CONFIG_P25
// The P25 settings (RAM only, radio_p25.h): copied now, in force from the radio task's next turn
void radio_req_p25_settings(const radio_p25_settings_t *s);
// A stored channel's NAC and/or talk group for now (mask RADIO_P25_QUICK_*), until it is saved or cleared; in the
// VFO these are the RAM settings themselves
void radio_req_p25_quick(const radio_p25_settings_t *s, uint8_t mask);
#endif
#if CONFIG_NXDN
// The NXDN settings (RAM only, radio_nxdn.h): the same
void radio_req_nxdn_settings(const radio_nxdn_settings_t *s);
// A stored channel's RAN and/or talk group for now (mask RADIO_NXDN_QUICK_*): the same
void radio_req_nxdn_quick(const radio_nxdn_settings_t *s, uint8_t mask);
#endif
#if CONFIG_YSF
// The YSF settings (RAM only, radio_ysf.h): the same
void radio_req_ysf_settings(const radio_ysf_settings_t *s);
// A stored channel's DG-ID and/or destination for now (mask RADIO_YSF_QUICK_*): the same
void radio_req_ysf_quick(const radio_ysf_settings_t *s, uint8_t mask);
// WIRES-X (docs/spec/ysf.md, "WIRES-X"): a request (YSF_WX_DX search, YSF_WX_LINK to room 1..99999, YSF_WX_UNLINK) on
// the YSF channel shown, tied to its receive frequency so a channel change in between drops it; the state and the
// node's answer are radio_get_ysf_wx's
bool radio_req_ysf_wx(uint8_t command, uint32_t room, uint32_t rx_hz);
// N2UGS (CONFIG_M17_PACKET): send an M17 text message on the M17 channel tuned to rx_hz, to a callsign or "ALL"
// (docs/spec/m17.md 9). False: one is still waiting, or no M17 here. It is filed in the M17 inbox as sent or failed
bool radio_req_m17_sms(const char *to, const char *text, uint32_t rx_hz);
void radio_get_ysf_wx(radio_ysf_wx_view_t *out);
#endif
#if CONFIG_DMR
void radio_req_reply_cancel(void);		// BACK on Home: end the DMR reply window
// Talk to someone else for now (until the channel changes or radio_req_dmr_target_clear): a typed ID or talkgroup,
// a codeplug contact, or back to whoever was heard last (their ID for a private call, the talkgroup for a group call).
// In the VFO a typed ID or a contact is the VFO's own talk target, kept with its settings (CONFIG_VFO_DMR); the call
// back is for now as on a channel
void radio_req_dmr_target(uint32_t id, bool private_call);
void radio_req_dmr_contact(uint16_t index);
void radio_req_dmr_call_back(void);
void radio_req_dmr_target_clear(void);
// On-the-fly channel changes (temporary, P7; undone by radio_req_clear_temporary, kept by a save to the channel).
// Refused while transmitting and in hotspot mode. Timeslot and color code only on a DMR channel (or in the DMR VFO);
// the timeslot beats a contact's timeslot override. The mode change retunes (the call stack starts or stops). In the
// VFO these are the VFO's own settings, kept with it (not temporary, no dot on Home); the mode needs both
// CONFIG_VFO_FM and CONFIG_VFO_DMR
void radio_req_dmr_timeslot(uint8_t ts);	// 1 or 2
void radio_req_dmr_color_code(uint8_t cc);	// 0..15
// The VFO's SFR role (CONFIG_SFR, docs/spec/sfr.md 4): a as a codeplug channel's SFR byte A, role bits 0 = none; the
// outbound color code is the VFO's own. Saved with the VFO; refused outside it, while transmitting and in hotspot mode
void radio_req_vfo_sfr(uint8_t a);
// Hear all latched on (every talkgroup on our slot, as while MONITOR is held) until off or the channel changes
void radio_req_dmr_hear_all(bool on);
// The talk target focused in a list (the UI calls it on every focus change; id 0 = none). A PTT press while one is
// focused transmits to it once (one-shot) and keeps it as the talk target for the reply window, then the channel's
// (or the chosen) target is back. BACK on Home (radio_req_reply_cancel) ends it at once
void radio_req_dmr_focus(uint32_t id, bool private_call);
#if CONFIG_DMR_PRIVACY
// Load a basic privacy key (type dmrPrivacyType_t, 0 = off). Held in RAM until changed or the radio restarts
void radio_req_dmr_privacy(uint8_t type, uint16_t key);
#endif
#endif
// Scan (CONFIG_SCAN; no-ops otherwise). A zone scan starts from the current channel, a VFO scan steps the VFO by its
// step between lo_hz and hi_hz (both 0: the band the VFO is in), dual watch alternates between the current channel
// and zone position pos. Stop stays where the scan is, cancel goes back to where it started. Nuisance leaves the
// current stop out until the scan ends and moves on. Any channel, zone or VFO change, PTT, or hotspot mode stops it
// (dual watch: PTT doesn't, and a change starts from the selected channel; radio_req_dual)
typedef enum { RSCAN_STOP, RSCAN_ZONE, RSCAN_VFO, RSCAN_DUAL, RSCAN_CANCEL, RSCAN_NUISANCE, RSCAN_TOGGLE, RSCAN_END } radio_scan_cmd_t;
#if CONFIG_DMR_REPLAY
typedef enum { RADIO_DMR_REPLAY_OFF, RADIO_DMR_REPLAY_ON, RADIO_DMR_REPLAY_PLAY } radio_dmr_replay_cmd_t;
bool radio_req_dmr_replay(radio_dmr_replay_cmd_t cmd);
#endif

void radio_req_scan(uint8_t cmd);		// radio_scan_cmd_t; TOGGLE: stop if scanning, else zone (or VFO in the VFO)
// W2WFP (docs/spec/w2wfp.md 19): the same, a zone scan of the zone's own channels when zone_only, else its scan list
void radio_req_scan_w2(uint8_t cmd, bool zone_only);
void radio_req_scan_vfo(uint32_t lo_hz, uint32_t hi_hz);
void radio_req_scan_dual(uint16_t pos);		// the current channel (selected) and zone position pos
// Dual watch (CONFIG_DUAL_WATCH; docs/spec/radio-features.md 2.1): the receiver alternates between two channels, each
// a channel of any zone or the VFO (its own settings). ref[sel] is the selected one: PTT retunes to it, transmits,
// and the watch goes on after. Asking again with the same pair only changes the selection. NULL: stop on the
// selected channel
typedef struct {
	bool vfo;
	uint16_t zone, pos;	// a channel: zone index and position in it; a VFO: pos is which, 0 or 1
} radio_dual_ref_t;
void radio_req_dual(const radio_dual_ref_t ref[2], uint8_t sel);
// VFO `index`'s own settings (0 or 1), whether or not the radio is in it now (CONFIG_DUAL_WATCH). False: no frequency
// yet
bool radio_get_vfo(uint8_t index, channel_t *out);
// Dual watch now (CONFIG_SCAN): the two channels, the selected one and the one the receiver is on. False while it is off
bool radio_get_dual(radio_dual_ref_t ref[2], uint8_t *sel, uint8_t *at);
// DMR repeater roaming (CONFIG_DMR_ROAMING; no-op otherwise; docs/spec/dmr-roaming.md 6.1): the current zone's
// roaming flag (stored), roam now (a search at once, clears a lock), lock to the current site (RAM only)
typedef enum {
	RROAM_ZONE_OFF, RROAM_ZONE_ON, RROAM_ZONE_TOGGLE, RROAM_NOW, RROAM_LOCK, RROAM_UNLOCK, RROAM_LOCK_TOGGLE,
} radio_roam_cmd_t;
void radio_req_roam(uint8_t cmd);
// A trunked system (CONFIG_DMR_TRUNK, radio/radio_trunk.h): arg = radio_t3_cmd_t
void radio_req_t3(uint8_t cmd);
// Poll MS dst for its short data (dmr-trunking.md 7.6): the reply comes as a message; t3.poll_fails counts failures
void radio_req_t3_poll(uint32_t dst);
// The digits ("0-9*#", up to 16; "" none) the next call through a dialing gateway sends (dmr-trunking.md 7.6;
// CONFIG_DMR_TRUNK_GW, else ignored). The system in use only: a new start drops them
void radio_req_t3_dial(const char *digits);
// A beep (radio/beep.h beep_t) at the settings' level: key beeps only when key_beep is set (CONFIG_BEEP)
void radio_req_beep(uint8_t beep);
// The same delay_ms later (0 = now): a speaker test can start on a radio whose cable mutes the speaker, after the
// cable is out. A later request replaces one not yet played
void radio_req_beep_after(uint8_t beep, uint32_t delay_ms);
// A vibration pattern (radio/vibe.h vibe_t) on the board's motor (CONFIG_VIBRATE; nothing on a radio without
// hal_power_t.vibrate). Whether an alert vibrates is the caller's setting
void radio_req_vibrate(uint8_t pattern);
// FM 1750 Hz tone burst while on (CONFIG_FM_TX_TONES): keys up if not transmitting, stops when off or max_ms after
// it started (0: no limit but the TX time-out), so a host that goes away can't leave the radio keyed
void radio_req_tone_burst(bool on, uint32_t max_ms);
// Side-key edges: send for at least RADIO_BURST_MIN_MS, then until released.
void radio_req_tone_burst_key(bool down);
// A DTMF key down / up (CONFIG_DTMF; radio-features.md 3.7): digit '0'-'9', '*', '#', 'A'-'D'. Ignored unless the
// view's dtmf_ready; the tone lasts at least RADIO_DTMF_MIN_MS. The input task sends the keypad's edges (any task)
void radio_req_dtmf(char digit, bool down);
// DTMF receive (N2UGS): RADIO_DTMF_SEL_CLOSE shuts an open selective call channel again (a key pressed), and
// RADIO_DTMF_SEL_REVIVE clears a remote stun or kill on the radio itself (Settings)
#define RADIO_DTMF_SEL_CLOSE	0
#define RADIO_DTMF_SEL_REVIVE	1
void radio_req_dtmf_sel(uint8_t cmd);
// N2UGS five-tone SelCall (docs/spec/selcall.md): call id (five digits, trailing ones may be the group tone 'A') on the
// SelCall channel received on rx_hz: the radio keys up, sends the tones and unkeys. False when id isn't one or the
// request wasn't taken
bool radio_req_selcall(const char *id, uint32_t rx_hz);
// The view's dtmf_rx.selcall_open as last published, cheap for the UI's key handling (false without CONFIG_DTMF_RX)
bool radio_dtmf_sel_open(void);
// N2UGS: the volume set in force again after a fire tone page (a key), and whether the alert volume is held now
void radio_req_fire_quiet(void);
void radio_req_fire_reset(void);	// shut the speaker a page opened until reset
bool radio_fire_latched(void);
bool radio_fire_loud(void);
// The view's dtmf_ready as last published, cheap for the input task (false without CONFIG_DTMF)
bool radio_dtmf_ready(void);
// Speaker volume steps (radio-features.md 4.2): 0 (mute) .. RADIO_VOLUME_MAX, passed to hal_radio_t.volume() as a
// percent, round(step * 100 / RADIO_VOLUME_MAX). The step count is this one constant: the stored form, the screens,
// the debug link and the boards' tables follow it. A radio without a volume knob (radio_volume_soft(): the board has
// the hook and hal_power_t.volume() reports -1) is set by the stored step; a radio whose MCU reads the knob follows
// the knob unless the debug link overrides it (radio_req_volume_override)
#define RADIO_VOLUME_MAX	16
#define RADIO_VOLUME_DEFAULT	8
#define RADIO_VOLUME_KNOB	0xFF	// the debug link's "back to the knob" (and, with no knob, back to the default)
typedef enum {
	RVOL_NONE,		// the board has no hook: the volume works in analog hardware (the MCU can't set it)
	RVOL_KNOB,		// the MCU reads the knob and passes it on
	RVOL_SOFT,		// no knob: the stored step
	RVOL_OVERRIDE,		// a knob radio with the debug link's level in force
	RVOL_HOLD,		// a knob radio holding its level while the keys are locked (radio_req_volume_hold)
} radio_volume_src_t;
void radio_req_volume(uint8_t step);
// The level over the knob (step 0..RADIO_VOLUME_MAX), or -1 to give it back; RAM only. Does nothing without a knob
void radio_req_volume_override(int8_t step);
// Hold the level in force and ignore the knob (the keys are locked), or follow the knob again: it takes the knob's
// level at once. RAM only. Does nothing without a knob
void radio_req_volume_hold(bool hold);
// Whether the MCU reads a volume knob (the level follows it): Settings > Key lock > Knob when locked is shown only then
bool radio_volume_knob(void);
bool radio_volume_soft(void);
// Whether the MCU can set the speaker level at all (the board has the hook): knob radios accept an override
bool radio_volume_settable(void);
uint8_t radio_volume_percent(uint8_t step);
// A level in percent (the knob) as a step: 0 only at 0 %, at least 1 above it, 100 % and over the top step. Inline:
// the UI uses it without the radio core
static inline uint8_t radio_volume_step_of(uint8_t percent)
{
	unsigned s = (percent * RADIO_VOLUME_MAX + 50u) / 100u;
	return (uint8_t)(percent == 0 ? 0 : s < 1 ? 1 : s > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : s);
}
// settings_t.volume (0 = default, else a stored step) to a step, and back. A byte written by the 0..10 version (1..11)
// is scaled to the new range; the new form has bit 7 set
uint8_t radio_volume_step(uint8_t stored);
uint8_t radio_volume_stored(uint8_t step);
// A beep's level when the MCU sets the speaker volume (the board has hal_radio_t.volume) and that volume doesn't
// reach the PCM path the beeps play on (volume_pcm false): the volume percent last given to the board, up to the
// beep_level setting (cap). volume_percent < 0 (none given yet): the cap
uint8_t radio_beep_level(uint8_t cap, int16_t volume_percent);

// Settings: radio_settings_default() fills the built-in defaults; set copies them in and applies them. get answers
// with the last ones set until the radio task has taken them in, so a caller that reads, changes one field and sets
// (the UI, the debug link) keeps every other caller's change, its own earlier ones included
void radio_settings_default(radio_settings_t *s);
void radio_set_settings(const radio_settings_t *s);
void radio_get_settings(radio_settings_t *s);
// view.power_off without copying the view (the housekeeping task polls it)
bool radio_power_off_wanted(void);
// Switching off: the radio core sends what has to go out first (the ARS deregistration). radio_power_off_busy() is
// true until that is done; the caller gives up after a few seconds (gotcha 7.4)
void radio_req_power_off(void);
bool radio_power_off_busy(void);
// The radio is still running after a power off (the knob holds the supply): back to normal operation
void radio_req_power_off_cancel(void);
// Soft off: the receiver asleep, the speaker quiet, no transmission. Auto power off uses it when the latch drop
// couldn't switch the radio off (the knob holds the supply); any key wakes it again
void radio_req_standby(bool on);
// The backlight percent for the UI: batt_backlight_pct with the settings and the current battery level
uint8_t radio_backlight_pct(uint8_t brightness, uint32_t idle_ms);
// The radio does something the user would want to see, so the backlight comes on: a transmission they keyed, a
// refused PTT, a call that plays (DMR) or an open squelch (FM). Not the radio's own traffic: ARS, ACKs, location
// answers, roaming probes, APRS beacons, data or calls it receives but doesn't play, a broadcast program, a hotspot.
// What reaches the user as a message, a call alert or an emergency wakes it through the UI (its banner)
bool radio_view_wakes(const radio_view_t *v);
#if CONFIG_HOTSPOT
// Bumped when the hotspot engine reports a change (hotspot_radio_ops_t.changed), for the UI's hotspot screen
uint32_t radio_hotspot_serial(void);
#endif

#endif
