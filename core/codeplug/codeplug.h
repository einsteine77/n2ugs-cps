// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The codeplug as the core sees it: channels, zones, contacts and RX group lists, whatever format is stored
// underneath. This is the editing model the UI and the CPS share (docs/spec/codeplug-native.md 2).
// Today it is stored in the open-firmware layout (docs/spec/open-firmware-cps.md 7), read on demand and written through
// the sector journal (core/storage); with nothing stored, a small built-in set of channels, which the first edit
// turns into a stored codeplug. The native format comes later behind the same calls.
// All calls may come from any task (they take the storage lock); writes can take some 100 ms (sector rewrites).
#ifndef CODEPLUG_H
#define CODEPLUG_H

#include <stdint.h>
#include <stdbool.h>
#include "hal_radio.h"
#include "config.h"

#define CODEPLUG_NAME_LEN	16
#define CODEPLUG_ZONE_MAX	80	// channels per zone
#define CODEPLUG_DMR_ID_MAX	16776415u	// a radio's own ID; the IDs above it are the system's (gateways, all call)

typedef struct {
	char name[CODEPLUG_NAME_LEN + 1];
	uint32_t rx_hz;
	uint32_t tx_hz;
	uint8_t mode;		// radio_mode_t
	uint8_t bw;		// radio_bw_t
	subtone_t rx_tone;
	subtone_t tx_tone;
	uint8_t power;		// board power level index, or CODEPLUG_POWER_DEFAULT
	uint8_t squelch;	// FM: codeplug level, CODEPLUG_SQUELCH_DEFAULT or CODEPLUG_SQUELCH_OPEN
	bool rx_only;
	// DMR (unused by FM)
	uint8_t color_code;
	uint8_t timeslot;	// 1 or 2
	uint16_t contact;	// talk target contact index, 0 = none
	uint16_t listen_list;	// RX group list index, 0 = none
	uint32_t dmr_id;	// own DMR ID for this channel, 0 = the radio's
	bool dmo;		// direct mode even when RX and TX differ (open-firmware "force DMO")
	uint16_t tot_s;		// TX time-out, 0 = the radio's
	uint8_t alias_tx;	// talker alias TX: CODEPLUG_ALIAS_TS1_* / _TS2_* bits
	bool scan_skip;		// left out of zone scans
	bool vox;		// VOX allowed on this channel (FM)
	bool no_beep;		// no DMR talk permit / call end beeps on this channel
	bool no_eco;		// no receiver battery saving on this channel
	bool roam;		// a roaming site (the open-firmware Roaming flag; docs/spec/dmr-roaming.md 5.2), read only
	bool accept_bad_crc;
	uint8_t ctcss_tail;	// FM: ctcss_tail_t, how a transmission with a CTCSS tone ends
	bool tone_burst;	// FM: the 1750 Hz access burst at each PTT key-up (repeaters that need it)
	// SFR (docs/spec/sfr.md 4): flag 1 bit 1 and the two SFR bytes as stored, for sfrChannelDecode(); read only
	// (the encoder keeps them as read), all 0 when the channel has none
	uint8_t sfr_flag1;
	uint8_t sfr_a;
	uint8_t sfr_b;
	// A channel tag's (codeplug_tag.h, docs/spec/channel-modes.md): the channel's kind, 0 for a plain FM or DMR
	// channel, and with a kind its system (0xFF none). rx_only is then the tag's. The kind's own fields are in its
	// parameter block, which its mode module fetches (codeplug_tag_params); none of them live here
	uint8_t kind;
	uint8_t system;
	uint8_t dmr_privacy_key;	// Basic key number or keyring ID; 0 = no key
	uint8_t dmr_privacy;	// CP_DMR_PRIV_*; the VFO still keeps its AES selection separately
	uint8_t vfo_digital;	// VFO_DIG_* below; runtime only on channels
	uint8_t vfo_nxdn_key;	// AES-256 KID + 1 (0 = clear)
	uint16_t vfo_p25_kid;
	// FM signaling ID (open-firmware-cps.md 7.3.3.2): what the channel identifies itself with on air
	uint8_t ani_type;	// CODEPLUG_ANI_*: none, or MDC-1200
	uint8_t ani_opts;	// CODEPLUG_ANI_PRE / _POST / _DECODE bits
	uint16_t ani_id;	// our ID for ani_type (MDC-1200: the unit ID, 0x0001-0xFFFF; 0 = none, nothing is sent; DTMF:
				// CODEPLUG_DTMF_* flags, the digits are the radio's, dtmf/dtmf_cfg.h)
	// N2UGS DTMF signaling (dtmf/dtmf_cfg.h), read from the ani_* fields when ani_type is DTMF; 0/false otherwise
	uint8_t dtmf_pttid;	// 0 off, 1 at the start (BOT), 2 at the end (EOT), 3 both
	bool dtmf_decode;	// decode the DTMF heard on the channel and show the caller's ANI
	bool dtmf_selcall;	// selective call: the speaker stays shut until our code is heard
	bool sel_ccir;		// N2UGS: CCIR five-tone SelCall on the channel (dtmf/ccir.h); decode and selcall above are its
} channel_t;

enum { CP_DMR_PRIV_DEFAULT, CP_DMR_PRIV_AES, CP_DMR_PRIV_BASIC, CP_DMR_PRIV_ENHANCED, CP_DMR_PRIV_OFF,
       CP_DMR_PRIV_AES128 };

// channel_t.ani_type: the FM signaling a channel identifies itself with
#define CODEPLUG_ANI_NONE	0u
#define CODEPLUG_ANI_MDC1200	1u
#define CODEPLUG_ANI_DTMF	2u	// N2UGS: the radio's DTMF ANI (dtmf/dtmf_cfg.h); ani_id holds CODEPLUG_DTMF_* flags
#define CODEPLUG_ANI_CCIR	3u	// N2UGS: five-tone SelCall (dtmf/ccir.h); ani_id holds CODEPLUG_DTMF_* flags
#define CODEPLUG_ANI_TYPES	4u
// channel_t.ani_id with ani_type CODEPLUG_ANI_DTMF or CODEPLUG_ANI_CCIR
#define CODEPLUG_DTMF_SELCALL	0x0001u	// selective call on the channel

// channel_t.ani_opts
#define CODEPLUG_ANI_PRE	0x01u	// send the ID when the transmission starts
#define CODEPLUG_ANI_POST	0x02u	// send it when PTT is released
#define CODEPLUG_ANI_DECODE	0x04u	// decode the IDs received on the channel and show the caller's

// The DTMF fields from the signaling ID (N2UGS): a channel's PTT ID, decode and selective call flags, set whenever
// the ani_* fields are read or changed
static inline void codeplug_dtmf_sync(channel_t *c)
{
	bool d = c->mode == RADIO_MODE_FM && c->ani_type == CODEPLUG_ANI_DTMF;
	c->sel_ccir = CONFIG_SELCALL && c->mode == RADIO_MODE_FM && c->ani_type == CODEPLUG_ANI_CCIR;
	c->dtmf_pttid = d ? (uint8_t)(((c->ani_opts & CODEPLUG_ANI_PRE) ? 1u : 0u) |
				      ((c->ani_opts & CODEPLUG_ANI_POST) ? 2u : 0u)) : 0u;
	d = d || c->sel_ccir;	// how they listen is the same; only DTMF has a PTT ID
	c->dtmf_decode = d && (c->ani_opts & CODEPLUG_ANI_DECODE) != 0;
	c->dtmf_selcall = d && (c->ani_id & CODEPLUG_DTMF_SELCALL) != 0;
}

#define VFO_DIG_NXDN_MASK	0x03u	// 0 default, 1 NXDN48, 2 NXDN96
#define VFO_DIG_YSF_MASK		0x0Cu	// 0 default, 1 YSF Wide, 2 YSF Narrow (shifted by 2)
#define VFO_DIG_P25_AES		0x10u	// P25 KID 0 is valid
#define VFO_DIG_DMR_OFF		0x20u	// DMR privacy explicitly disabled on this VFO
#define VFO_DIG_DMR_AES128	0x40u	// DMR VFO key ID is from the AES-128 keyring
#if CONFIG_MONITOR_SCAN
#define CODEPLUG_MONITOR_PROBE	0x80u	// synthetic RX-only probe channel, never persisted
#endif
#define VFO_DMR_AES128_ID_BASE	256	// RREQ_VFO_AES / Quick settings use 256 + KID for AES-128
enum { VFO_VARIANT_DEFAULT, VFO_VARIANT_FIRST, VFO_VARIANT_SECOND, VFO_VARIANT_AM };


// channel_t.alias_tx: what the channel sends as talker alias on each timeslot (text = our radio name)
#define CODEPLUG_ALIAS_TS1_TEXT	0x01u
#define CODEPLUG_ALIAS_TS2_TEXT	0x02u
// ... and whether its calls on that timeslot carry our position (GPS Info, docs/spec/dmr-voice.md 3.1), whatever the
// radio-wide "Send in DMR calls" setting says. The codeplug's own name for the bit is APRS
#define CODEPLUG_ALIAS_TS1_GPS	0x04u
#define CODEPLUG_ALIAS_TS2_GPS	0x08u

#define CODEPLUG_POWER_DEFAULT	0xFF
// Channel byte 0x37: 0 remains the radio default; 1-21 are the codeplug's scale. RadioFoundry adds 22 for an
// explicitly open squelch (the radio's level 0); other values above 21 retain the legacy fallback to 10.
#define CODEPLUG_SQUELCH_DEFAULT	0u
#define CODEPLUG_SQUELCH_OPEN		22u

typedef struct {
	char name[CODEPLUG_NAME_LEN + 1];
	uint16_t count;
	uint16_t channels[CODEPLUG_ZONE_MAX];	// codeplug channel numbers, 1-based
	uint16_t priority;	// saved member channel number, zero disables priority watch
} zone_t;

typedef enum { CODEPLUG_NONE, CODEPLUG_BUILTIN, CODEPLUG_OPENFW } codeplug_source_t;

// Find and check the stored codeplug. Call once the board's flash works
codeplug_source_t codeplug_init(void);
codeplug_source_t codeplug_source(void);
// The open-firmware area holds records in use that aren't an open-firmware codeplug: another firmware's own
// codeplug, left there when RadioFoundry was installed over it. Decided at every index (start-up, codeplug_reload) by
// the rule the web editor uses (docs/spec/codeplug-stock-tyt.md 2, step 1), unless the owner accepted it (below). The
// radio then shows no codeplug (the built-in set, source CODEPLUG_BUILTIN) and writes nothing there: every edit fails
// until codeplug_start_new or codeplug_accept (the UI asks which first)
bool codeplug_foreign(void);
// The evidence counts behind it: the good and bad open-firmware records found
void codeplug_evidence(uint16_t *good, uint16_t *bad);
// "Start new": clear what the radio reads of the other firmware's codeplug (general settings up to the hang times,
// boot text, quick keys, contacts) and start a stored one from the built-in set. true when the codeplug is ours after
bool codeplug_start_new(void);
// "Use anyway": the codeplug is the radio's own (on) or judged again (off), erasing nothing; codeplug_reload shows it.
// The settings store keeps it (settings_t.cp_flags, app.c). codeplug_written drops it
void codeplug_accept(bool on);
typedef enum { CODEPLUG_ACCEPT_NO, CODEPLUG_ACCEPT_YES, CODEPLUG_ACCEPT_DROPPED } codeplug_accept_t;
// DROPPED: a codeplug was written since start-up or the last codeplug_accept, so the stored acceptance goes
codeplug_accept_t codeplug_acceptance(void);
// The housekeeping task's: true once after a change of the acceptance, with the state to store (YES or NO; DROPPED
// becomes NO here). No flag of its own in app.c: RAM is short
bool codeplug_accept_take(codeplug_accept_t *store);

// Highest channel number that may be in use (channels are 1..count, some may be empty)
uint16_t codeplug_channel_count(void);
// false if the slot is empty or unreadable
bool codeplug_channel(uint16_t number, channel_t *out);
// Coordinates from the existing CPS location flag/fields, signed degrees x 1e7.
bool codeplug_channel_location(uint16_t number, int32_t *lat, int32_t *lon);
// Reads of a used channel that failed (flash read or record decode), since start-up
uint32_t codeplug_channel_errors(void);

// Zones 0..count-1. With no zones stored there is one zone "All channels" holding every used channel
uint16_t codeplug_zone_count(void);
bool codeplug_zone(uint16_t index, zone_t *out);
// The name alone, false as codeplug_channel / codeplug_zone: a search by name reads 16 bytes a record, not all of it
bool codeplug_channel_name(uint16_t number, char out[CODEPLUG_NAME_LEN + 1]);
bool codeplug_zone_name(uint16_t index, char out[CODEPLUG_NAME_LEN + 1]);
// Channel to's record takes channel from's mode, receive-only bit and bandwidth, the rest of it kept: a copy of a
// channel whose tag says the record is a channel of its own (codeplug_tag_copy, docs/spec/channel-modes.md 2.4).
// False when either number holds no channel or the write fails
bool codeplug_base_copy(uint16_t from, uint16_t to);
// Whether a channel number holds a channel, from the in-use bitmap: no flash read
bool codeplug_channel_used(uint16_t number);
// Every channel 1..codeplug_channel_count() in order with its name, NULL for an empty number, a few records per flash
// read (as codeplug_contacts_each, whose rules fn follows). names false: only which numbers are used, from the in-use
// bitmap without a flash read; the name is "" then. False when the codeplug can't be read
typedef bool (*codeplug_name_fn)(uint16_t number, const char *name, void *ctx);
bool codeplug_channel_names_each(codeplug_name_fn fn, void *ctx, bool names);
// true when the zones are stored ones (false: the virtual "All channels" zone)
bool codeplug_zones_stored(void);

// --- Editing. Each returns false if nothing is stored and can't be (no flash), the argument is invalid, or the
// flash failed. A change bumps codeplug_serial(), so the radio core knows to re-read its channel ---
#define CODEPLUG_CHANNELS_MAX	1024
#define CODEPLUG_ZONES_MAX	68

// Bumped on every change (edits, and codeplug_reload after the CPS wrote the image)
uint32_t codeplug_serial(void);
// Store a channel at number 1..CODEPLUG_CHANNELS_MAX (new or replaced; fields the model doesn't know are kept)
bool codeplug_set_channel(uint16_t number, const channel_t *ch);
bool codeplug_delete_channel(uint16_t number);
// The lowest unused channel number, 0 if all are used
uint16_t codeplug_free_channel(void);
// Replace zone index (0..count-1), or add one with index == codeplug_zone_count() (when only the virtual zone
// exists, index 0 replaces it with a stored zone). Channels that aren't stored are refused
bool codeplug_set_zone(uint16_t index, const zone_t *z);
bool codeplug_delete_zone(uint16_t index);
// The index of the zone the last successful codeplug_set_zone wrote. An added zone takes the lowest free record, so
// it can land before zones that were there (core/codeplug/zone_edit.c follows it)
uint16_t codeplug_zone_written(void);
// The index a zone added now (codeplug_set_zone with index == count) would take
uint16_t codeplug_zone_add_index(void);
// Channels one zone can hold: CODEPLUG_ZONE_MAX, or 16 in a codeplug with the older 16-channel zone records
uint16_t codeplug_zone_capacity(void);
// The radio name (the open-firmware callsign field, 8 characters), "" if none
#define CODEPLUG_RADIO_NAME_LEN	8
void codeplug_radio_name(char out[CODEPLUG_NAME_LEN + 1]);
bool codeplug_set_radio_name(const char *name);
// The two boot screen text lines the CPS writes (empty when unset or not in this codeplug)
void codeplug_boot_text(char line1[CODEPLUG_NAME_LEN + 1], char line2[CODEPLUG_NAME_LEN + 1]);
bool codeplug_set_boot_text(const char *line1, const char *line2);
// The quick-key slots (EEPROM 0x7524, 10 x 2 bytes LE): RadioFoundry keeps the side key assignment there
// (core/input/keyassign.h). Read: all 0 and false without an open-firmware codeplug. Write: the first edit stores the
// built-in set, as other edits do
#define CODEPLUG_QUICK_KEYS	10
bool codeplug_quick_keys(uint16_t out[CODEPLUG_QUICK_KEYS]);
bool codeplug_set_quick_keys(const uint16_t in[CODEPLUG_QUICK_KEYS]);

#if CONFIG_APRS_AFSK
// An open-firmware codeplug APRS configuration (open-firmware-cps.md 7.3.8; qdmr writes them): what the APRS engine
// takes from it. Not read: the fixed position (its encoding isn't in the interop spec yet)
#define CODEPLUG_APRS_CONFIGS	8
#define CODEPLUG_APRS_COMMENT	23
typedef struct {
	uint8_t ssid;
	char path[2][10];	// "WIDE1-1", "" = none
	char sym_table;
	char sym_code;
	char comment[CODEPLUG_APRS_COMMENT + 1];
	uint8_t ambiguity;	// 0-4
	uint32_t freq_hz;	// the frequency its beacons go out on, 0 = none given
} codeplug_aprs_t;
// Configuration n (1..CODEPLUG_APRS_CONFIGS); false when empty, unknown or no open-firmware codeplug
bool codeplug_aprs(uint8_t n, codeplug_aprs_t *out);
#if CONFIG_DTMF_RX
// The DTMF contact whose code is digits (open-firmware-cps.md 7.3.7): its name in out. False when none matches
bool codeplug_dtmf_contact_find(const char *digits, char out[CODEPLUG_NAME_LEN + 1]);
#endif
// Rewrite configuration n's two path entries ("WIDE1-1", "" for none), the rest of the record kept; false when the
// record is empty or unknown (a new record isn't made: its other fields' encodings aren't all known)
bool codeplug_set_aprs_path(uint8_t n, const char *path1, const char *path2);
// Rewrite configuration n's SSID (0-15), the same way
bool codeplug_set_aprs_ssid(uint8_t n, uint8_t ssid);
#endif

// Re-read everything after the image was written underneath (the CPS); bumps the serial
codeplug_source_t codeplug_reload(void);
// The same after a new codeplug was written (a CPS session or commit, a TFTP write): the acceptance goes with the old one
codeplug_source_t codeplug_written(void);

// The open-firmware 56-byte channel record (open-firmware-cps.md 7.3.3), for the CPS shim's VFO handling. decode: false
// if the frequencies are malformed. encode: updates rec in place, keeping the bytes the model doesn't own
#define CODEPLUG_OPENFW_CHANNEL_SIZE	56
bool codeplug_openfw_decode(const uint8_t *rec, channel_t *out);
void codeplug_openfw_encode(const channel_t *ch, uint8_t *rec);

#if CONFIG_DMR
#define CODEPLUG_CONTACTS_MAX	1024
#define CODEPLUG_LISTS_MAX	76	// RX group lists (listen lists)
#define CODEPLUG_LIST_LEN	32	// contacts per list

typedef enum { CONTACT_GROUP, CONTACT_PRIVATE, CONTACT_ALL_CALL } contact_type_t;

typedef struct {
	char name[CODEPLUG_NAME_LEN + 1];
	uint32_t id;		// talkgroup or DMR ID (24 bits)
	uint8_t type;		// contact_type_t
	uint8_t timeslot;	// 1 or 2 overrides the channel's, 0 = the channel's
} contact_t;

typedef struct {
	char name[CODEPLUG_NAME_LEN + 1];
	uint8_t count;
	uint16_t contacts[CODEPLUG_LIST_LEN];	// contact indices, 1-based
} listen_list_t;

// N2UGS (GPL fork): an RX group list longer than one record's 32 contacts continues in other list slots, linked by
// CODEPLUG_KEY_FORK_LIST_NEXT (codeplug_kv.h, docs/spec/open-firmware-cps.md 7.3.6.1). A list is its first slot and
// up to CODEPLUG_LIST_CHAIN - 1 continuation slots; a continuation slot isn't a list of its own (no channel names it
// and the pickers hide it). Readers that want the whole list walk it with codeplug_listen_list_each: one record on
// the caller's stack at a time, never the whole list
#define CODEPLUG_LIST_CHAIN	4	// slots per list, the first included
#define CODEPLUG_LIST_MEMBERS	(CODEPLUG_LIST_LEN * CODEPLUG_LIST_CHAIN)	// contacts per list, 128

// The radio's own DMR ID from the general settings, 0 if none is stored
uint32_t codeplug_dmr_id(void);
// Contacts 1..CODEPLUG_CONTACTS_MAX; false if empty or unreadable
bool codeplug_contact(uint16_t index, contact_t *out);
// Every contact slot in order, many records per flash read: a scan with codeplug_contact (one read per slot) took
// about 0.7 s for 1024 slots on an HR_C7000 radio and kept the idle task out. fn gets the slot (1-based) and the contact,
// or NULL for an empty slot, under the storage lock, and returns false to stop. It may call codeplug functions, a
// nested scan included (that one reads slot by slot). False when the codeplug can't be read
typedef bool (*codeplug_contact_fn)(uint16_t index, const contact_t *c, void *ctx);
bool codeplug_contacts_each(codeplug_contact_fn fn, void *ctx);
// RX group lists 1..CODEPLUG_LISTS_MAX; false if unused or unreadable. One slot: its name and its own (up to 32)
// contacts, not a continuation's (codeplug_listen_list_each walks those)
bool codeplug_listen_list(uint16_t index, listen_list_t *out);
// N2UGS: the slot list index continues in, 0 if none (or a link that is out of range, to itself or to an unused slot)
uint16_t codeplug_list_next(uint16_t index);
// N2UGS: true when slot index is another list's continuation, not a list of its own
bool codeplug_list_continues(uint16_t index);
// N2UGS: every contact of list index in order, its continuation slots' included (at most CODEPLUG_LIST_MEMBERS);
// fn returns false to stop. False if the list is unused or unreadable. codeplug_talk.c, on codeplug_listen_list and
// codeplug_list_next only
typedef bool (*codeplug_member_fn)(uint16_t contact, void *ctx);
bool codeplug_listen_list_each(uint16_t index, codeplug_member_fn fn, void *ctx);
// The contact a channel talks to by default: its TX contact, else the first talkgroup of its RX group list; 0 when
// it has neither (then talkgroup 9). codeplug_talk.c, docs/spec/dmr-voice.md 2
uint16_t codeplug_channel_talk_contact(const channel_t *ch);

bool codeplug_set_dmr_id(uint32_t id);		// 1..CODEPLUG_DMR_ID_MAX, 0 = none
bool codeplug_set_contact(uint16_t index, const contact_t *c);
bool codeplug_delete_contact(uint16_t index);
bool codeplug_set_listen_list(uint16_t index, const listen_list_t *l);
bool codeplug_delete_listen_list(uint16_t index);
// The first contact with this ID: group true finds a talkgroup (or all call for 0xFFFFFF), false a private contact.
// Reads every contact record (24 KB of flash) in the worst case: cache the answer
bool codeplug_contact_find(uint32_t id, bool group, contact_t *out);
// The same, its index (0: none, or a contact record that couldn't be read); out may be NULL
uint16_t codeplug_contact_find_index(uint32_t id, bool group, contact_t *out);

// General DMR settings (open-firmware general settings, docs/spec/open-firmware-cps.md 7.3.2)
typedef struct {
	char radio_name[CODEPLUG_RADIO_NAME_LEN + 1];	// callsign / radio name, "" if none
	uint16_t group_hang_ms;		// group call hang time, 0 = none stored
	uint16_t private_hang_ms;	// private call hang time, 0 = none stored
} codeplug_dmr_settings_t;

// false (and out zeroed) without an open-firmware codeplug
bool codeplug_dmr_settings(codeplug_dmr_settings_t *out);
#endif

#endif
