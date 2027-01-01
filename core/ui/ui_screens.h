// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Screen drawing (docs/ux/wireframes): layout from the display size, no task or input code, so host tests and the
// host simulator can render any screen at any geometry
#ifndef UI_SCREENS_H
#define UI_SCREENS_H

#include <stdint.h>
#include <stdbool.h>
#include "radio/radio.h"
#include "font.h"
#include "gfx.h"
#include "config.h"
#include "fmt.h"
#if CONFIG_HOTSPOT
#include "hotspot/hotspot.h"
#endif

#define UI_ENTRY_MAX	9	// eight digits keep 3+5 MHz/decimals; nine select 4+5 for GHz RX (10 Hz steps)
#define UI_ENTRY_MHZ	3
#define UI_ENTRY_GHZ_MHZ 4
#define UI_QUICK_TILES	9
#define UI_TALL_PX	200	// displays at least this high keep the whole status strip above a screen's title row
#define UI_BANNER_TEXT	64	// two lines at the widest display class

// Banners (information-architecture.md 3, "Banners and interruptions"): over any screen, no focus change
typedef enum {
	UI_BANNER_NONE,
	UI_BANNER_MESSAGE,	// text message received: CONTEXT opens it
	UI_BANNER_CALL_ALERT,	// call alert received: CONTEXT opens the caller's actions
	UI_BANNER_PRIVATE,	// private call to us: CONTEXT opens the caller's actions
	UI_BANNER_RESULT,	// result of something we sent (radio check answered, message delivered, ...)
	UI_BANNER_INFO,		// anything else ("Hotspot started by host. Back to stop.")
	UI_BANNER_ZONE_OFFER,	// another radio offers a zone or channel: CONTEXT opens the offer
	UI_BANNER_FIRE,		// a fire tone page (N2UGS): any key hides it, else a minute
} ui_banner_kind_t;

typedef struct {
	uint8_t kind;		// ui_banner_kind_t
	bool warn;		// a failure: amber
	bool hold;		// stays until opened, hidden with BACK or what it is about is gone (until_ms unused)
	uint8_t name_at;	// where the station's name starts in title (0: none): a title too long breaks there
	uint32_t until_ms;
	uint32_t id;		// the station it is about (0 = none)
	uint16_t msg;		// UI_BANNER_MESSAGE: the message's index in the inbox
	char title[UI_BANNER_TEXT];
	char text[UI_BANNER_TEXT];
} ui_banner_t;

// A loaded privacy key for the visible channel, or the protection of an active voice transmission.
bool ui_voice_lock_for_tx(const radio_view_t *v);
bool ui_voice_clear_for_tx(const radio_view_t *v);

#if CONFIG_DUAL_WATCH
// Dual watch (docs/ux/dual-watch.md): the two channels Home shows, A and B, each a channel of any zone or the VFO. Read
// from the codeplug when they are picked, so the panes stay still while the radio alternates between them
#define UI_DUAL_NONE	0xFFu
typedef struct {
	bool vfo;		// the VFO, not a channel
	uint16_t number;	// codeplug channel number (0: the VFO)
	uint8_t mode;		// radio_mode_t
	bool am;		// received in AM (mode is FM)
	uint32_t rx_hz;
	char name[CODEPLUG_NAME_LEN + 1];
	char zone[CODEPLUG_NAME_LEN + 1];	// the zone's name, "VFO" for the VFO
	char target[32];	// what PTT talks to here on DMR: "TG 3100 USA" ("" on FM: Home shows the frequency)
	char detail[24];	// the rest, short: "TS1 CC1" (DMR), "T100.0 25k" (FM)
	bool rx;		// a call or signal coming in on it now (on two receivers, both can)
	bool heard;		// its audio is playing (with two calls at once, one of them)
	bool tx_voice_lock;	// last tuned view showed a usable transmit privacy key
	bool tx_voice_clear;	// last tuned view showed a DMR channel with privacy off
	bool rx_voice_lock;	// current call supplied protected voice to the codec
	bool rx_privacy_blocked;	// protected voice of the current call is withheld
	bool busy;		// one receiver: a look in the wait after a call on the other pane found a signal here (not
				// played; the watch comes here when the wait ends)
	int16_t rssi_dbm;
	char caller[48];	// the call coming in: "Joe Smith TG 91" (with a shorter alternate, font.h)
} ui_dual_pane_t;

typedef struct {
	bool on;
	bool both;		// the radio hears both at once (two receivers); else it alternates and can miss a call
	uint8_t sel;		// the selected pane, 0 A or 1 B: PTT transmits on it, keys and quick settings act on it
	uint8_t rx;		// the pane whose call is heard now, UI_DUAL_NONE (pane[].rx: every pane receiving)
	uint8_t last;		// the pane the last call came in on, UI_DUAL_NONE
	uint32_t last_ms;	// when that call ended
	bool ended[2];		// a call has ended on pane i since the watch started (or its channel last changed)
	uint32_t ended_ms[2];	// ... when the last one there ended: each pane says how long ago
	char caller[48];	// the current or last caller: "Joe Smith TG 91", "FM signal"
	uint8_t calls;		// calls in hist[]
	struct {
		uint8_t pane;
		uint32_t ms;	// when it ended
		char caller[48];
	} hist[4];		// the last calls, newest first: Home lists them where there is room
	ui_dual_pane_t pane[2];
	bool talk_back;		// the setting: after a call on the other channel, PTT talks there a while
	uint8_t back_to;	// talk back running: the pane selected before it, UI_DUAL_NONE when none runs
	uint32_t back_ms;	// ... when it goes back (moved on by a call or a transmission there)
} ui_dual_t;
#endif

enum { UI_GPS_OFF, UI_GPS_SEARCHING, UI_GPS_FIX };

// What the screens show besides the radio view; owned by the UI (ui_app.c)
typedef struct {
	uint32_t now_ms;
	uint8_t battery_pct;
	bool no_battery;		// the radio has no battery: no icon, percentage or battery pages (board_has_battery)
	bool dmr_off;			// the DMR channel's modem has been off a while (ui_app.c), not just a moment
	bool entry;			// VFO frequency entry in progress
	uint8_t entry_len;
	char entry_digits[UI_ENTRY_MAX + 1];
	const char *toast;		// one-line message over the hint row, NULL = none
	uint8_t quick_focus;		// 0..8 = tiles 1..9
	int32_t aes_edit;		// VFO AES KID, -1 clear, -2 radio-wide DMR privacy
	bool quick_edit;		// the focused tile's value editor is open
	uint8_t brightness;		// backlight percent chosen in quick settings
	uint8_t tone_target;		// Tone editor: RADIO_TONE_BOTH, RADIO_TONE_TX or RADIO_TONE_RX
	subtone_t tone_edit;		// Tone editor: the value picked (shown at once, before the radio's view catches up)
	uint8_t cc_edit;		// Color code editor: the value picked
	uint32_t air_edit;		// the Quick air tile's value being edited (NAC, RAN, DG-ID or talk group)
	char air_dest[YSF_CALLSIGN_LEN + 1];	// ... or its YSF destination
	uint8_t diag_first;	// first board line on the diagnostics page
	bool locked;		// keys locked (long QUICK)
	bool scanning;
	uint8_t usb_net;	// UI_USB_NET_*: the status strip's USB network word and link arrows
	bool hints;		// the hint row is shown (Settings > Display)
	bool large_text;	// Home shows only the channel and the talk target (Settings > Display)
	bool home_no_zone, home_compact_dual;
	bool home_no_scan_number;
	uint8_t home_text_color;
	uint8_t gps_status;	// UI_GPS_*
	uint8_t gps_sats;	// N2UGS: satellites used in the position
	bool gps_seen;		// N2UGS: the receiver reports satellites, used or not (no sky table built: it is heard)
	bool w2_home;		// W2WFP: the simple Home (docs/spec/w2wfp.md 4): the zone and the channel's name, nothing else
	uint8_t w2_tg;		// W2WFP: simple mode's talkgroups: 0 number and name, 1 number, 2 name
	bool privacy;		// the next DMR transmission is encrypted
	bool hear_all;		// hear all latched (quick tile 5 on DMR); follows the radio view where the radio has it
	// Here, in the byte before auto_lock_s that was padding: the radio with the least RAM has none to spare in its
	// maximal build
	bool label_first;	// Home's talk line: the talkgroup's name before its number (Settings > Display, a side key)
	uint16_t auto_lock_s;	// lock the keys after this long without a key press, 0 = never (Settings > Keys)
	bool alias_show;	// show received talker aliases (Settings > Talk & listen), DMR's and P25's
	bool ptt_locked;	// PTT works while the keys are locked (Settings > Privacy)
	bool hear_all_default;	// hear all on whenever a DMR channel is selected (Settings > Talk & listen)
	bool message_tone;	// a tone when a message arrives (Settings > Sound)
	bool vibrate;		// vibrate for messages, calls to us, emergencies (Settings > Sound, CONFIG_VIBRATE)
	uint8_t updown;		// what Up / Down change on Home: 0 channel, 1 zone, 2 talk target (Settings > Keys)
	uint8_t low_batt_pct;	// warn at this battery percent, 0 = never (Settings > Power saving)
	uint8_t volume;		// speaker volume step 0..RADIO_VOLUME_MAX of a radio without a knob (the volume screen, Settings > Sound)
	int8_t volbar;		// the knob was turned: its step in the bar over the screen (ui_draw_volume_bar), -1 = none
	bool knob_lock;		// the volume knob does nothing while the keys are locked (Knob when locked Off)
	bool night;		// W2WFP night mode on (w2wfp.md 15): RAM only, off at power up
#if CONFIG_W2_STYLES
	uint8_t w2_style;	// W2WFP display style (w2wfp.md 30): UI_W2_STYLE_*, the codeplug's key 0x7D29
	int8_t w2_utc_off;	// W2WFP: the clock's hours from UTC, -12..14 (key 0x7D2B)
#endif
	uint16_t auto_off_min;	// switch off after this long without use, 0 = never (Settings > Power saving)
	uint16_t unread;	// unread messages
	const char *home_hint;	// the hint for Home's idle state, built from the board's keys ("OK Menu *Quick #Joe")
	ui_banner_t banner;
#if CONFIG_DUAL_WATCH
	ui_dual_t dual;
#endif
} ui_state_t;

// The frequency being typed on Home (s->entry): the digits so far, blanks for the next
void ui_home_entry_text(const ui_state_t *s, char *buf, size_t len);

// The name of the P25 or NXDN caller src, "" none: sent with the call or its contact's
const char *ui_air_src_name(const radio_view_t *v, uint32_t src);

// Quick settings tiles. The position of each depends on the mode (information-architecture.md 5): ui_quick_kind()
enum {
	QT_POWER, QT_SQUELCH, QT_TONE, QT_MODE, QT_MONITOR, QT_VOX, QT_SCAN, QT_BANDWIDTH, QT_BRIGHTNESS,
	QT_TIMESLOT, QT_CC, QT_HEAR_ALL, QT_PRIVACY, QT_TALK_TO,
	QT_TO_VFO,		// on a channel, in place of QT_MODE: copy the channel to the VFO
	QT_AES,		// AES-256 key for the current VFO and mode
	QT_SPLIT,		// in the VFO, in place of QT_MONITOR (FM) / QT_PRIVACY (DMR): the TX frequency or offset
	QT_AIR_CODE,		// P25 NAC, NXDN RAN or YSF DG-ID (tile 2 on those modes)
	QT_AIR_TG,		// the talk group PTT calls (P25/NXDN, tile 8)
	QT_YSF_DEST,		// the YSF destination PTT calls (tile 8)
	QT_YSF_DT,		// the YSF VFO voice data type (tile 3)
	QT_NXDN_TRUNK,		// the NXDN VFO's Type-C trunking: off, our group, every group (tile 9, nxdn-trunking.md)
	QT_YSF_WX,		// N2UGS: WIRES-X on a YSF channel or the VFO (tile 9)
	QT_SELCALL,		// N2UGS: call an ID on a SelCall channel (tile 9)
};
// N2UGS: open WIRES-X where it can work (a YSF channel), else say what it needs (ui_wiresx.c)
void ui_wiresx_open(void);
// The tile kind at position 0..8 (keys 1..9) for this channel or the VFO
uint8_t ui_quick_kind(int pos, const radio_view_t *v);
const char *ui_vfo_mode_name(uint8_t mode, uint8_t variant);
uint8_t ui_vfo_variant(const radio_view_t *v);
int32_t ui_vfo_aes_id(const radio_view_t *v);
// True when a contact name only repeats its ID ("TG 123" for talkgroup 123): Home then shows the ID once
bool ui_name_is_id(const char *name, uint32_t id, bool private_call);

// Fonts and region positions for the current display, from gfx_width() / gfx_height()
typedef struct {
	const font_t *tiny, *small, *medium, *large;
	int strip_h;
	int zone_y;		// < 0: no zone line on this display
	int channel_y, talk_y, chips_y;
	int sep_y;		// < 0: no separator
	int activity_y, activity_h;
	int hint_y;
	int row_h;		// list row height
} ui_layout_t;

extern ui_layout_t ui_layout;

// ui_state_t.usb_net: USB is a serial port, a network adapter waiting for the computer ("IP"), or a network adapter
// the computer has brought up, so IP over DMR can flow ("IP" and the up and down arrows, usb-network.md 1)
enum { UI_USB_NET_OFF, UI_USB_NET_WAIT, UI_USB_NET_UP };

// Colors carry meaning only (P5); every color cue also has a word. On 1 bpp panels everything is ink on paper and
// pills are inverse video
typedef struct {
	color_t bg, fg, dim, line, tx, rx, warn, idle, pill_fg, pill_dark_fg, focus, hint_bg, priv;
	color_t focus_fg;		// text on the focus highlight
	color_t chnum;			// Home's channel number
	color_t strip_bg;		// the filled status strip's background (its text is pill_dark_fg)
	color_t strip_warn;		// warnings on it
} ui_colors_t;
extern ui_colors_t ui_col;
// Color theme on color displays (Settings > Display): 0 dark, 1 light, 2 high contrast (stored, so never reordered;
// W2WFP's Bright / Dark mode key writes 0 and 1). This fork has no Night theme: 3 reads as dark. After ui_layout_init
enum { UI_THEME_DARK, UI_THEME_LIGHT, UI_THEME_HIGH_CONTRAST, UI_THEME_NIGHT, UI_THEME_COUNT };
void ui_theme_set(uint8_t theme);
uint8_t ui_theme_get(void);
// Color displays (Settings > Display): the highlight color (UI_ACCENT_*, ui_svc.h) for list and tile focus and Home's
// channel number, and whether the status strip is filled with it. Both re-apply the theme's colors
void ui_accent_set(uint8_t accent);
void ui_strip_set(bool filled);

// Pick fonts and place the regions; call after gfx_init
void ui_layout_init(void);

// Shared pieces for every screen. ui_draw_top draws the status strip (or the title row that carries the state pill)
// and counts how often it ran, so tests can check every screen draws it (P2)
extern uint32_t ui_strip_draws;
// Hint rows drawn (keys or a toast): a frame that drew one left the row free of the screen's own content
extern uint32_t ui_hint_draws;
int ui_draw_top(const radio_view_t *v, const ui_state_t *s, const char *prefix, const char *name);

// A trunked channel's hold on its system's control channel (N2UGS): P25 trunking and DMR Tier III / Connect Plus.
// Talkaround takes the same place with "TA", steady: a trunked channel has none.
// The strips show "SITE" (not CC, which is DMR's color code), steady when locked, blinking while the radio looks for it, nothing on a conventional channel
enum { UI_CC_NONE, UI_CC_HUNT, UI_CC_LOCKED, UI_CC_TALKAROUND };
const char *ui_cc_word(uint8_t cc);	// "SITE", or "TA" for talkaround
uint8_t ui_cc_lock(const radio_view_t *v);
// Whether "SITE" shows now: always when locked, every other second while hunting, as the GPS mark blinks while it searches
bool ui_cc_shown(uint8_t cc, uint32_t now_ms);
void ui_draw_title(const font_t *f, int x, int y, int max_w, const char *prefix, const char *name, color_t c);
// N2UGS: a caller's or contact's name in w pixels: whole (the longest of its text alternates that fits), else the part
// a scroll shows now, a character at a time from the start to the end and again. Idle, it scrolls UI_NAME_PASSES times,
// then rest (shortened as gfx_text_fit does) stays. The text returned holds until the next call. ui_name_frame before
// each frame; ui_name_due: a name on the screen has moved on, draw again
#define UI_NAME_HOLD_MS		1500u	// at the start, and again at the end
#define UI_NAME_STEP_MS		300u	// a character
#define UI_NAME_PASSES		2u
const char *ui_name_fit(const font_t *f, const char *s, const char *rest, int w);
void ui_name_frame(uint32_t now_ms, bool live);	// live: a call is on, names scroll until it ends
bool ui_name_due(uint32_t now_ms);
void ui_draw_hint(const char *text, bool toast);
// The bottom row: the toast if there is one, else the hint (unless hints are off)
void ui_draw_bottom(const ui_state_t *s, const char *hint);
// The banner, if one is up, over the lower part of the screen
void ui_draw_banner(const ui_state_t *s);

// One row of a list screen
#define UI_ITEM_DIM	0x01u	// not available here (shown, explained on SELECT)
#define UI_ITEM_TEMP	0x02u	// a temporary change: dot
#define UI_ITEM_WARN	0x04u
#define UI_ITEM_EDIT	0x08u	// the row's inline editor is open
#define UI_ITEM_INFO	0x10u	// a text line, not something to pick (never focused)
#define UI_ITEM_PREVIEW	0x20u	// the label is the start of a longer text (a message): shortened at its end, not the middle

typedef struct {
	char label[36];
	char value[44];		// may hold text alternates (font.h); an empty last alternate leaves the value out
	char num;		// key shown before the label ('1'..'9', '0'), 0 = none
	uint8_t flags;
	uint8_t icon;		// N2UGS: UI_ICON_*, the WaveX app grid's tile (Hub); 0 = none
} ui_item_t;
// N2UGS: the WaveX app grid's tiles (ui_wx_tile)
enum { UI_ICON_NONE, UI_ICON_PHONE, UI_ICON_CONTACTS, UI_ICON_MESSAGES, UI_ICON_RECENT, UI_ICON_ZONES,
	UI_ICON_CHANNELS, UI_ICON_TOOLS, UI_ICON_SETTINGS, UI_ICON_MAP, UI_ICON_SCAN, UI_ICON_APRS };	// tools/gen_hub_icons.py's order

typedef void (*ui_item_fn)(uint16_t i, ui_item_t *it);

typedef struct {
	const char *prefix, *name;	// title
	const char *header;		// a line under the title (the Find query), NULL = none
	const char *body;		// word-wrapped text above the rows (a message, an info page), NULL = none
	uint16_t count;
	uint16_t focus;
	uint16_t *top;			// first row shown; updated so the focus is visible
	ui_item_fn item;
	const char *empty;		// shown when count is 0
	const char *hint;
	bool grid;		// destination tiles; item order and number shortcuts stay the same
} ui_list_t;

void ui_draw_list(const radio_view_t *v, const ui_state_t *s, const ui_list_t *l);
// A page of text (About, a message) in the smallest font, word-wrapped, never shortened: lines from *first on (clamped
// so the last page is full). labels: a line's "Label:" is dim (not in a message, whose sender wrote the colons). The
// status strip only while the radio isn't idle. Returns the largest *first (0: all fits)
int ui_draw_text_page(const radio_view_t *v, const ui_state_t *s, const char *title, const char *text,
	uint16_t *first, bool labels);
// Rows that fit below the title (and header) on this display, for paging
int ui_list_rows(const ui_list_t *l);
// The list's body fits above its rows as ui_draw_list draws it, without being shortened
bool ui_list_body_fits(const ui_state_t *s, const ui_list_t *l);

// The boot screen: the mark, the name, the owner's two boot text lines (empty: left out), board and version
void ui_draw_splash(const char *board_name, const char *version, const char *line1, const char *line2);
void ui_draw_user_splash(const char *board_name, const char *version, const char *line1, const char *line2);
void ui_draw_home(const radio_view_t *v, const ui_state_t *s);
// Before a screen is drawn: it isn't Home in a zone border until ui_draw_home says so (GPL fork)
void ui_home_frame_clear(void);
#if CONFIG_DUAL_WATCH
// Home while dual watch runs: both channels, each with its frequency, which one PTT uses (PTT) and which one a call is
// coming in on (RX) or came in on last (Heard)
void ui_draw_home_dual(const radio_view_t *v, const ui_state_t *s);
#endif
void ui_draw_quick(const radio_view_t *v, const ui_state_t *s);
#if CONFIG_HOTSPOT
// Hotspot mode (hostlink in MMDVM mode): frequencies, color code, TX / RX, last call, how to leave
void ui_draw_hotspot(const radio_view_t *v, const hotspot_view_t *h, const ui_state_t *s);
#endif
// Received emergency: full screen, the caller, how to acknowledge
void ui_draw_emergency(const radio_view_t *v, const ui_state_t *s, uint32_t id, const char *name);
// W2WFP (w2wfp.md 32): the channel's title as Home shows it: in a trunked talk group scan, the scan's channel of the
// group heard while it is heard, else the channel's name
const char *ui_title(const radio_view_t *v);
// N2UGS (w2wfp.md 19): a zone scan is between signals and the scan display is the zone and SCANNING: Home shows nothing
// of the channel the radio is on for a moment
bool ui_scan_searching(const radio_view_t *v);
// N2UGS: on a trunked channel that is running (P25, NXDN Type-C, DMR Tier III), where its receiver really is: *hz the
// control channel held or tried (shown bare), or the voice channel (*vc true, shown "VC ..."); false on any other channel
bool ui_trunk_hz(const radio_view_t *v, uint32_t *hz, bool *vc);
// N2UGS: a P25 channel's NAC as Home shows it: the one set, or for a channel set to any (F7E) the NAC actually heard
// (a call's, now or since the channel came up, or a trunked channel's control channel), F7E until one is
uint16_t ui_p25_nac(const radio_view_t *v);
// The mode word of a P25 trunked channel while it is on Phase 2 (docs/spec/p25-trunking.md 10)
#define UI_P25_PHASE2	"P25 P2"
// The font SITE is drawn in on a status strip that "P25 P2" leaves room pixels of: the tiny one, a smaller one, or NULL
const font_t *ui_strip_site_font(int room, const char *word);
#if CONFIG_W2_STYLES
// W2WFP display styles (docs/spec/w2wfp.md 30): Home drawn as a one-channel radio of another kind, in the light
// (Bright mode) or dark (Dark mode) theme. Standard is the Home above, untouched
// N2UGS: WaveX, a phone-style Home (rounded cards on black: the channel and its frequency large, chips, a segment
// meter, a second card and a status card); its other screens are Standard's
enum { UI_W2_STYLE_STANDARD, UI_W2_STYLE_TACTICAL, UI_W2_STYLE_MODERN, UI_W2_STYLE_WAVEX, UI_W2_STYLE_COUNT };
#if CONFIG_W2_STYLES
// N2UGS: WaveX's menus (ui_screens.c): the status row and a large centered title, rows in a rounded card, Hub as an
// app grid. On a tall color screen in Bright or Dark mode only (ui_theme_set)
extern bool ui_wavex_menus;
// Its colors for the theme into c: true when WaveX's menus are on
bool ui_wx_menu_colors(bool bright, ui_colors_t *c);
// A card, a row's selection, and an app tile of the grid (UI_ICON_*, size px square, focus ringed)
void ui_wx_card(int x, int y, int w, int h);
void ui_wx_select(int x, int y, int w, int h, color_t c);
void ui_wx_tile(uint8_t icon, int x, int y, int size, bool focus);
// The title's height under the status row: as ui_w2_style_top draws it
int ui_wx_top_h(const char *prefix, const char *name);
#endif
// What a style's Home shows, gathered from the view the way the standard screens read it (ui_screens.c)
typedef struct {
	const char *proto;		// "FM", "DMR", "P25", "P25 P2" (Phase 2), "NXDN", "M17", "YSF", "D-STAR"
	char info_l[16], info_r[16];	// idle: "NAC 293" / "TG 101", "RAN 1" / "GRP 101", "CC 1  TS 1" / "TG 91", "PL 100.0"
	char power[4];			// the power: "D" for the channel's default level, else "L", "M", "H"
	uint8_t bars;			// 0..4 from the RSSI
	bool rx, tx, emergency, waiting;
	char who[RADIO_ALIAS_MAX + 1];	// the caller: a name, else "ID n" (RX, emergency), our ID (TX)
	char target[24];		// what the call is to ("TG 101"); empty when hidden or none
	char last[RADIO_ALIAS_MAX + 1];	// the last caller heard: a name or "ID n", empty when none
	bool last_mdc;			// last is an MDC-1200 ID: the styles show it idle without the extras switch
	uint8_t cc;			// UI_CC_*: the trunked system's control channel, or talkaround
	bool scan;
	const char *scan_name;		// the scan list's name, or NULL (the zone's own channels)
	bool clock;			// hh, mm valid (GPS time and the offset)
	uint8_t hh, mm;
	bool gps_fix;
	char note[32];			// N2UGS: an M17 receive state worth a word ("NO VOICE: other CAN"), empty when none
	bool note_warn;			// ... a problem (warn color), not a call playing
} ui_w2_facts_t;
// A style's power word: D while the channel takes the radio's own power (its record asks for the default level and no
// temporary power change is in force), else L, M or H for the part of the range the level sits in, the lowest L and the
// highest H. Five levels read L, L, M, M, H (tests/host/w2PowerTest.c)
static inline const char *ui_w2_power_word(uint8_t level, uint8_t levels, uint8_t ch_power, uint8_t temp)
{
	static const char *const word[4] = { "D", "L", "M", "H" };
	if (ch_power == CODEPLUG_POWER_DEFAULT && (temp & RADIO_TEMP_POWER) == 0)
		return word[0];
	if (levels < 2)
		return word[3];	// one level, or none to choose: the radio transmits at its top and only there
	if (level >= levels)
		level = (uint8_t)(levels - 1u);
	return word[1 + (uint8_t)(((uint16_t)level * 2u) / (levels - 1u))];
}
void ui_w2_facts(const radio_view_t *v, const ui_state_t *s, ui_w2_facts_t *f);
// W2WFP (w2wfp.md 33): the menus follow the style. ui_style_set takes the style (the theme is set again); the theme
// calls ui_w2_style_colors, which recolors c for the style in Bright mode (bright) or Dark mode and returns true when
// the text is to be drawn in capitals (Tactical); a style with no palette (Standard) leaves c as it is
void ui_style_set(uint8_t style);
bool ui_w2_style_colors(uint8_t style, bool bright, ui_colors_t *c);
// Home in the style s->w2_style. false: nothing drawn (Standard, or a theme a style doesn't take: high contrast,
// night red), the standard Home is drawn instead
bool ui_w2_style_home(const radio_view_t *v, const ui_state_t *s);
// N2UGS (w2wfp.md 19): WaveX's moving wave while a scan searches. ui_wave_off before each frame; ui_wave_on: the last
// frame drew it; ui_wave_due: it has moved on, draw again
void ui_wave_off(void);
bool ui_wave_on(void);
bool ui_wave_due(uint32_t now_ms);
// W2WFP (w2wfp.md 33): every other screen's status strip and title row in the style, the same height as the standard
// ones so lists keep their rows; the y under them, or -1 when the standard top is drawn (Standard, a theme the style
// doesn't take, a short or 1 bpp display)
int ui_w2_style_top(const radio_view_t *v, const ui_state_t *s, radio_state_t st, const char *prefix, const char *name);
// N2UGS: the WaveX menus' top (status row, title): its height
int ui_wx_top(const radio_view_t *v, const ui_state_t *s, radio_state_t st, const char *prefix, const char *name);
// The received emergency screen in the style; false as above
bool ui_w2_style_emergency(const radio_view_t *v, const ui_state_t *s, uint32_t id, const char *name);
#endif
// Volume (the VOL key, a radio without a knob): the step 0 (mute) .. RADIO_VOLUME_MAX as a bar and a number
void ui_draw_volume(const radio_view_t *v, const ui_state_t *s);
#if CONFIG_VOLUME_BAR
// The knob's volume (s->volbar) over whatever screen is drawn: the label, the same bar as the volume screen and the
// step, in the hint row's place, or the status strip's (top) on a screen that uses the bottom row for itself
void ui_draw_volume_bar(const ui_state_t *s, bool top);
#endif
// Diagnostics: raw key bits, encoder total, radio readings and the board's own lines
void ui_draw_diag(const radio_view_t *v, uint32_t keys, int32_t enc_total, uint8_t first_line);
// The first board line of the page after the one starting at first_line (wraps to 0)
uint8_t ui_diag_next_page(uint8_t first_line);

// Quick settings tile at position 0..8: false if it can't be used here. label and value get short texts
bool ui_quick_tile(int tile, const radio_view_t *v, const ui_state_t *s, char *label, size_t label_len,
	char *value, size_t value_len);

// Frequency typed as digits (VFO entry, the channel editor): up to eight digits run from 100 MHz down to 10 Hz;
// a ninth switches the whole entry to four MHz digits plus five decimals for GHz receive frequencies. Storage is
// digits[UI_ENTRY_MAX + 1]. A digit is appended when some band can still start so; false
// when the digits are full, or with a toast naming the bands when no band can
bool ui_freq_entry_digit(char *digits, uint8_t *len, char d);
// The typed frequency, or 0 with a toast saying why (fewer than the MHz digits, not in a band)
uint32_t ui_freq_entry_hz(const char *digits, uint8_t len);
// The same without a toast: 0 for too few or too many digits, or outside the receive bands (Find's Tune VFO row)
uint32_t ui_freq_parse(const char *digits, uint8_t len);
// Text for the board's bands ("136-174 400-480"), for hints; only the ones that may transmit when tx
void ui_bands_text(char *out, size_t len, bool tx);
// The board's power level name
const char *ui_power_name(uint8_t level, uint32_t tx_hz);
// A call from a dialing gateway on the trunked system in use (CONFIG_DMR_TRUNK_GW): the caller's number it gave
// (dmr-trunking.md 7.6), else "Phone line"; false (nothing written) for any other source
bool ui_sb_gw_caller(sbuf_t *b, uint32_t src);

// W2WFP (docs/spec/w2wfp.md 5): ui_draw_splash draws the owner's start screen (the boot text large, no logo) when set
extern uint8_t ui_w2_splash;

#endif
