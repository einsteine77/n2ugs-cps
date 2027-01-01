// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The UI host simulator (ui_sim.h). Everything core/ui needs from the firmware is simulated here: the board
// descriptor, hal_millis, the radio core (radio_get_view / radio_req_*), the codeplug, the host link and the
// services other packages own (ui_svc.h; the settings store is the weak one from ui_svc_stub.c).
//
// Script tokens (separated by spaces):
//   up down left right ok back quick ctx 0..9 tt mon user1..user4 emerg enc+ enc-   a short press (counted);
//   powerkey zone+ zone- scankey lockkey cbkey homekey dualkey abkey nightkey scanmodekey brightdarkkey: what a
//                       reassigned side key sends
//   long:<key>          a long press (counted)
//   ptt / ptt:<ms>      PTT pressed for 1 s / ms (counted); pttdown ... pttup holds it
//   mondown ... monup   the monitor key held (FM: the squelch held open)
//   datatx / dataend    DMR data goes out without PTT (ARS, SMS, IP): the view says TX; it ends
//   aprstx / aprsend    an APRS RF beacon keys the transmitter / returns to the selected channel
//   dtmf:<digits>       during TX: the radio core has sent these DTMF digits (the TX screen's DTMF line)
//   wait:<ms>           time passes
//   reboot              power off and on: the screens start over, the settings stay
//   receivers:2         a receiver per dual watch channel; rxa:/rxb:<src>,<dst>,g|p a call on A's / B's own,
//                       rxaend / rxbend its end
//   tune:a|b            dual watch: the receiver moves to channel A or B (a call there holds it)
//   busy:a|b|none       dual watch: the radio's mark for a signal found on A / B in the wait after a call
//   dlpos:<n>           another task (the debug link) asks the radio for position n of the zone
//   dldual:<n>          the debug link's scan dual: the radio watches the channel it is on (A) and position n
//   dlstop              the debug link's scan stop (dual watch: ends on the selected channel, view.dual_stops)
//   dlsel:a|b           the debug link selects A or B of the dual watch (view.dual_sel); no UI tick after it
//   cpwrite, cpdel:<n>, zonesize:<z>,<n>   the codeplug is written: channel 40 first in zone 0, channel n deleted,
//                       zone z cut to n channels
//   zonejob:<z>         another task (an import) deletes zone z (0-based) through the zone storage job
//   fmrx / fmrxend      an FM signal opens / closes the squelch
//   p25name:<text>      the name that call's low speed data gave (CONFIG_P25_ALIAS builds), up to 8 characters, _ a space;
//                       a new p25rx has none
//   aliasshow:on|off    turns Settings > Talk & listen > Show talker alias on or off
//   p25rx:<src>,<dst>[,u|e|o]   a P25 call (CONFIG_P25 builds): u a unit call, e encrypted, o another talk group
//                       (both not played); p25rxend ends it
//   ysfrx:<call> / ysfrxend   start / end a YSF reception with a decoded source call sign
//   ysfdt:<dt>         configure the TX data type of the simulated YSF view
//   chkind:<n>,p25|nxdn|ysf|dstar|m17 sets the kind of stored channel n (as enabled in the build)
//   t3solo              (after t3) the channel on view: listen-only trunked, RX list 1; Up / Down step the talk target
//   gpson               the GPS setting on (wait a second for Home to read the fix)
//   t3call:<tg>[,<hz>]  a group call followed on talkgroup tg (0: back on the TSCC), the channel retuned to hz;
//                       t3alone: the target picked alone;
//                       t3one: the channel on view without an RX group list
//   scanstop:<n>[,<p>]    the running scan is on channel n of the zone, in phase p (scan_phase_t; absent 0, listening)
//   scanshow:<0|1|2>      the codeplug's scan display: static, the zone and SCANNING, each channel (not sent: 1)
//   goch:<n>              the radio goes to channel n of its zone, as the Zones menu asks for it
//   p25t:<state>[,<tg>[,<hz>]] the channel on view is a trunked P25 one (CONFIG_P25_TRUNK builds), its follower in
//                       state 1 finding the system, 2 on the control channel, 3 following talk group tg; hz where the
//                       follower has the receiver (the control or voice channel). p25heard:<hex> the NAC heard.
//                       p25t2: the same on Phase 2 (CONFIG_P25_PHASE2 builds)
//   nxdnt:<hz>          a running NXDN Type-C trunked channel: 0 on its control channel, else on the voice channel hz
//   rx:<src>,<dst>,g|p[,name]   a DMR call starts (g = group, p = private to us); rxend ends it
//   call:<src>,<dst>,g|p        a 2 s call, then 1 s of quiet
//   msg:<src>,<text>    a text message arrives (_ = space); alert:<src>; emergency:<src>; privcall:<src>
//                       (each also <src>,<name>: the station's name, _ = space, for one not in the contacts)
//   zoneoffer:<src>[,c] another radio offers its zone "Club net" (,c: one channel); the import and sends always work
//   zoneexpire          the offer is gone (not opened in time)
//   dlmode:fm|dmr|p25   the debug link sets the mode: the channel's for now, the VFO's own in the VFO
//   hotspot:on|off      the host link enters / leaves hotspot mode
//   usbnet:off|on|up    USB a serial port, a network adapter, or a network adapter the computer has brought up
//   timeout             the TX timeout cuts the transmission off while PTT is still held (shows the timeout deny)
//   pttlocked:on|off    turns Settings > Key lock > PTT when locked on or off
//   autolock:<s>        Settings > Keys > Auto lock: s seconds, 0 off
//   battery:<pct>       the battery reads pct; offfailed: auto power off couldn't switch off
//   foreign             the codeplug is another firmware's: a channel write asks first (codeplug-foreign)
//   nobattery           the board has no battery (CAP_NO_BATTERY), until the next reset
//   supply:<mv>         no battery, and the board measures its DC input, which reads mv (hal_power_t.supply_mv)
//   contacts:full       every contact number holds a talkgroup ("Long 31" ...), but every third: a list past 128
//   contacts:<n>        the same up to contact n (a list just past 128 at 220)
//   channels:full       every channel number past the 40 holds one ("Far 41" ...), but every third: a list past 128
//   color:<name>        the highlight color (sim_color_find); strip:on|off  the filled status bar (Settings > Display)
//   theme:<name>        the color theme (sim_theme_find: dark, light, high_contrast)
//   night:red|green|off W2WFP night mode's tint as the panel shows it (the PNG too)
//   style:<name>        W2WFP display style: standard, tactical, modern; utcoff:<h> the clock's hours from UTC;
//                       w2opt:<bits> the style extras; w2toast:bright|dark the Bright / Dark mode toast
//   chnumber:<n>        Home shows n as the channel's number (the stored channel stays)
//   zonename:<name>     the zone on view is named this (_ = space); p25ch:<nac hex>,<tg> / nxdnch:<ran>,<grp> the
//                       P25 / NXDN channel's NAC and talk group, RAN and group
//   splash              draw the boot screen (put it last: nothing redraws over it)
//   splash:loader       the same splash as the stub entry draws it, while the flashing tools have the radio
//   shot:<name>         save the screen (sim_set_shot_dir)
//   expect:<key>=<value>   check (see check()); value "*" = anything; shows=<text> / hides=<text>: a drawn
//                          text contains it / none does; markafter=<text> / nomarkafter=<text>: a mark is drawn just right of it / none is;
//                          centered=<text>: a text that contains it is centered on the screen, to a character cell
#include "config.h"
#if CONFIG_APRS_MAP
#include "aprs/aprs_map.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_sim.h"
// The board is changed at run time here (display, key map): this file defines it writable, the UI sees it const
#define board board_as_declared
#include "board.h"
#undef board
#include "hal_time.h"
#include "ui/gfx.h"
#include "ui/ui_screens.h"
#include "ui/ui_app.h"
#include "ui/ui_svc.h"
#include "ui/ui_nav.h"
#include "input/input.h"
#include "hostlink/hostlink.h"
#include "hotspot/hotspot.h"
#include "stubentry/stub_entry.h"
#include "ui/ui_svc_aprs.h"
#include "codeplug/codeplug_tag.h"
#include "radio/radio_bcast.h"
#if CONFIG_P25
#include "p25/p25_codeplug.h"
#include "radio/radio_p25.h"
#endif
#if CONFIG_DMR_TRUNK
#include "dmr/trunk/t3_ms.h"
#endif

#define TICK_MS		50
#define PRESS_MS	150
#define LONG_MS		700
#define REPLY_S		10

sim_record_t sim_rec;

static void (*fit_hook)(const char *src, const char *out);

void sim_set_fit_hook(void (*hook)(const char *src, const char *out))
{
	fit_hook = hook;
}

void gfx_fit_trace(const char *src, const char *out)
{
	sim_rec.shortened++;
	if (fit_hook != NULL)
		fit_hook(src, out);
}

// ---------------- the layout check (gfx_draw_trace) ----------------
// Each frame starts with a clear. Texts drawn since then are "live" until a box (a fill at least 2 px each way) is
// drawn over them: a box as wide as the screen is an overlay (banner, toast, hint row) and may hide whole texts, but
// not half a line; a narrower box over part of a text is a problem too. Two texts side by side with no space between
// them read as one word. Marks of 6 px or less (scroll marks, ellipsis dots) and lines (one pixel thick) are left out.

static bool worst;	// sim_worst: worst-case codeplug content
static uint16_t full_contacts;	// contacts:full / :<n>: every contact number up to it used, but every third
static bool full_channels;	// channels:full: every channel number used, but every third past 40

#define LIVE_MAX	160
static struct { int x0, y0, x1, y1; char s[40]; } live[LIVE_MAX];
static int live_n;
static char issues[SIM_LAYOUT_MAX][160];
static int issue_n;

static void layout_reset(void)
{
	live_n = 0;
	issue_n = 0;
}

static void issue(const char *what, const char *s, int x, int y, int w, int h, const char *other)
{
	if (issue_n >= SIM_LAYOUT_MAX)
		return;
	char a[40], b[40];
	snprintf(a, sizeof a, "%s", s);
	snprintf(b, sizeof b, "%s", other != NULL ? other : "");
	for (char *p = a; *p; p++)
		if ((unsigned char)*p >= 0x80 || (unsigned char)*p < 0x20)
			*p = '~';
	for (char *p = b; *p; p++)
		if ((unsigned char)*p >= 0x80 || (unsigned char)*p < 0x20)
			*p = '~';
	for (int i = 0; i < issue_n; i++)
		if (strstr(issues[i], a) != NULL && strncmp(issues[i], what, strlen(what)) == 0)
			return;		// the same text, the same problem: once
	if (other != NULL)
		snprintf(issues[issue_n++], sizeof issues[0], "%s: \"%s\" at %d,%d %dx%d and \"%s\"", what, a, x, y, w, h, b);
	else
		snprintf(issues[issue_n++], sizeof issues[0], "%s: \"%s\" at %d,%d %dx%d", what, a, x, y, w, h);
}

int sim_layout_issues(char out[][160], int max)
{
	int n = issue_n < max ? issue_n : max;
	for (int i = 0; i < n; i++)
		memcpy(out[i], issues[i], sizeof issues[0]);
	return n;
}

int sim_text_height(const char *text)
{
	for (int i = 0; i < live_n; i++)
		if (strcmp(live[i].s, text) == 0)
			return live[i].y1 - live[i].y0;
	return 0;
}

void gfx_draw_trace(gfx_trace_kind_t kind, int x, int y, int w, int h, const int clip[4], const char *s)
{
	int vw, vh;
	gfx_visible_size(&vw, &vh);	// trace coordinates are the visible area's, inside a frame too (gfx_frame)
	if (kind == GFX_TRACE_CLEAR) {
		layout_reset();
		return;
	}
	// The part drawn: inside the clip rectangle
	int x0 = x > clip[0] ? x : clip[0], y0 = y > clip[1] ? y : clip[1];
	int x1 = x + w < clip[2] ? x + w : clip[2], y1 = y + h < clip[3] ? y + h : clip[3];
	if (kind == GFX_TRACE_FILL) {
		if (w < 2 || h < 2 || w * h <= 6 || x0 >= x1 || y0 >= y1)
			return;
		bool overlay = x0 <= 0 && x1 >= vw;
		for (int i = 0; i < live_n; i++) {
			if (live[i].x0 >= x1 || live[i].x1 <= x0 || live[i].y0 >= y1 || live[i].y1 <= y0)
				continue;
			// Covered: no ink of the text (a pixel unlike the cell's background, its top-left corner) is left
			// outside the box, or none is under it (only the cell's blank margin is)
			bool covers = true, touches = false;
			color_t paper = gfx_get_pixel(live[i].x0, live[i].y0);
			for (int py = live[i].y0; py < live[i].y1; py++) {
				for (int px = live[i].x0; px < live[i].x1; px++) {
					if (gfx_get_pixel(px, py) == paper)
						continue;
					bool in = px >= x0 && px < x1 && py >= y0 && py < y1;
					touches |= in;
					covers &= in;
				}
			}
			if (!touches) {
				// The box only meets the blank margin of the cell: the text stays whole, its cell ends at the box
				if (x0 <= live[i].x0 && x1 >= live[i].x1) {
					if (y0 > live[i].y0)
						live[i].y1 = y0;
					else
						live[i].y0 = y1;
				} else if (x0 > live[i].x0) {
					live[i].x1 = x0;
				} else {
					live[i].x0 = x1;
				}
				continue;
			}

			if (!covers)

				issue(overlay ? "partly under an overlay" : "box over text", live[i].s, live[i].x0, live[i].y0,
				      live[i].x1 - live[i].x0, live[i].y1 - live[i].y0, NULL);
			live[i--] = live[--live_n];	// hidden now
		}
		return;
	}
	if (w <= 0 || s == NULL || s[0] == 0)
		return;
	// Spaces at either end draw nothing: measure the ink's cells only
	size_t n = strlen(s), a = 0, e = n;
	int cw = w / (int)n;
	while (a < n && s[a] == ' ')
		a++;
	while (e > a && s[e - 1] == ' ')
		e--;
	if (a == e)
		return;
	x += (int)a * cw;
	w = (int)(e - a) * cw;
	x0 = x > clip[0] ? x : clip[0];
	x1 = x + w < clip[2] ? x + w : clip[2];
	if (x < 0 || y < 0 || x + w > vw || y + h > vh)
		issue("outside the screen", s, x, y, w, h, NULL);
	else if (x0 > x || y0 > y || x1 < x + w || y1 < y + h)
		issue("cut by its box", s, x, y, w, h, NULL);
	if (x0 >= x1 || y0 >= y1)
		return;
	// Invisible: a whole text (not one its box cuts) whose cells are one color after it is drawn, its ink the
	// color of what is under it (the high-contrast theme's white idle pill had white text)
	if (x0 == x && y0 == y && x1 == x + w && y1 == y + h) {
		color_t c0 = gfx_get_pixel(x0, y0);
		bool one = true;
		for (int py = y0; py < y1 && one; py++)
			for (int px = x0; px < x1 && one; px++)
				one = gfx_get_pixel(px, py) == c0;
		if (one)
			issue("invisible", s, x, y, w, h, NULL);
	}
	for (int i = 0; i < live_n; i++) {
		if (live[i].y0 >= y1 || live[i].y1 <= y0)
			continue;
		if (live[i].x1 == x0 || live[i].x0 == x1) {
			// Two words run together. A mark of one glyph (the temporary dot) sits next to its value on purpose,
			// and the wordmark is two colors of one word
			bool mark = e - a == 1 || live[i].s[1] == 0;
			bool wordmark = strcmp(live[i].s, "Radio") == 0 && strcmp(s + a, "Foundry") == 0;
			if (!mark && !wordmark)
				issue("no space between", s, x, y, w, h, live[i].s);
		} else if (live[i].x0 < x1 && live[i].x1 > x0) {
			issue("overlap", s, x, y, w, h, live[i].s);
		}
	}
	if (live_n < LIVE_MAX) {
		live[live_n].x0 = x0;
		live[live_n].y0 = y0;
		live[live_n].x1 = x1;
		live[live_n].y1 = y1;
		snprintf(live[live_n].s, sizeof live[0].s, "%.*s", (int)(e - a), s + a);
		live_n++;
	}
}

const sim_geom_t sim_geoms[] = {
	{ "160x120i5", 160, 120, 4, 5, 0, false, false },	// DM-1701: the lens hides 5 px left and right (boards/dm1701/config.mk)
	{ "160x128", 160, 128, 4, 0, 0, false, false },	// MD-380 / MD-UV380 / MD-9600 class
	{ "128x64", 128, 64, 1, 0, 0, false, false },	// GD-77 class, mono
	// DM-32UV: 16 colors, the bezel hides 10 px left and right, 5 top and bottom; FONT_BIG
	{ "240x320i10x5", 240, 320, 4, 10, 5, true, true },
	{ "240x320", 240, 320, 16, 0, 0, true, false },	// 240x320 class at full resolution, standard text size
};
const int sim_geom_count = sizeof sim_geoms / sizeof sim_geoms[0];

const sim_geom_t *sim_geom_find(const char *name)
{
	static sim_geom_t custom;
	for (int i = 0; i < sim_geom_count; i++)
		if (strcmp(name, sim_geoms[i].name) == 0)
			return &sim_geoms[i];
	unsigned w, h, inset = 0, inset_tb = 0;
	char tail = 0;
	int n = sscanf(name, "%ux%u%c%ux%u", &w, &h, &tail, &inset, &inset_tb);
	if (n < 2 || w < 64 || h < 48 || w > 320 || h > 320)
		return NULL;
	custom.name = name;
	custom.w = (uint16_t)w;
	custom.h = (uint16_t)h;
	custom.bpp = tail == 'm' ? 1 : 16;
	custom.inset = tail == 'i' ? (uint8_t)inset : 0;
	custom.inset_tb = tail == 'i' ? (uint8_t)(n == 5 ? inset_tb : inset) : 0;
	custom.aa = custom.bpp != 1 && w >= 220;	// as the gallery's classes
	return &custom;
}

// ---------------- the board ----------------

enum { K_GREEN, K_RED, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_STAR, K_HASH, K_0, K_9 = K_0 + 9, K_SK1, K_SK2, K_SK3,
       K_FN1, K_FN2, K_PTT, K_P1, K_P2 };

static const keymap_entry_t map_k[] = {	// DM-1701 (7.1)
	{ K_GREEN, ACT_SELECT, ACT_SELECT, false, false, 0 }, { K_RED, ACT_BACK, ACT_BACK, false, false, 0 },
	{ K_UP, ACT_NAV_UP, ACT_NAV_UP, false, true, 0 }, { K_DOWN, ACT_NAV_DOWN, ACT_NAV_DOWN, false, true, 0 },
	{ K_STAR, ACT_QUICK, ACT_QUICK, false, false, 0 }, { K_HASH, ACT_CONTEXT, ACT_CONTEXT, false, false, 0 },
	{ K_0, ACT_DIGIT_0, ACT_DIGIT_0, false, false, 0 }, { K_0 + 1, ACT_DIGIT_1, ACT_DIGIT_1, false, false, 0 },
	{ K_0 + 2, ACT_DIGIT_2, ACT_DIGIT_2, false, false, 0 }, { K_0 + 3, ACT_DIGIT_3, ACT_DIGIT_3, false, false, 0 },
	{ K_0 + 4, ACT_DIGIT_4, ACT_DIGIT_4, false, false, 0 }, { K_0 + 5, ACT_DIGIT_5, ACT_DIGIT_5, false, false, 0 },
	{ K_0 + 6, ACT_DIGIT_6, ACT_DIGIT_6, false, false, 0 }, { K_0 + 7, ACT_DIGIT_7, ACT_DIGIT_7, false, false, 0 },
	{ K_0 + 8, ACT_DIGIT_8, ACT_DIGIT_8, false, false, 0 }, { K_0 + 9, ACT_DIGIT_9, ACT_DIGIT_9, false, false, 0 },
	{ K_SK1, ACT_MONITOR, ACT_MONITOR, true, false, 0 }, { K_SK2, ACT_AB, ACT_USER_2, false, false, 0 },
	{ K_SK3, ACT_USER_3, ACT_EMERGENCY, false, false, 0 }, { K_FN1, ACT_USER_1, ACT_USER_1, false, false, 0 },
	{ K_FN2, ACT_USER_4, ACT_USER_4, false, false, 0 }, { K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
static const keymap_entry_t map_m[] = {	// GD-77 (7.3)
	{ K_GREEN, ACT_SELECT, ACT_SELECT, false, false, 0 }, { K_RED, ACT_BACK, ACT_BACK, false, false, 0 },
	{ K_UP, ACT_NAV_UP, ACT_NAV_UP, false, true, 0 }, { K_DOWN, ACT_NAV_DOWN, ACT_NAV_DOWN, false, true, 0 },
	{ K_LEFT, ACT_NAV_LEFT, ACT_NAV_LEFT, false, true, 0 }, { K_RIGHT, ACT_NAV_RIGHT, ACT_NAV_RIGHT, false, true, 0 },
	{ K_STAR, ACT_QUICK, ACT_QUICK, false, false, 0 }, { K_HASH, ACT_CONTEXT, ACT_CONTEXT, false, false, 0 },
	{ K_0, ACT_DIGIT_0, ACT_DIGIT_0, false, false, 0 }, { K_0 + 1, ACT_DIGIT_1, ACT_DIGIT_1, false, false, 0 },
	{ K_0 + 2, ACT_DIGIT_2, ACT_DIGIT_2, false, false, 0 }, { K_0 + 3, ACT_DIGIT_3, ACT_DIGIT_3, false, false, 0 },
	{ K_0 + 4, ACT_DIGIT_4, ACT_DIGIT_4, false, false, 0 }, { K_0 + 5, ACT_DIGIT_5, ACT_DIGIT_5, false, false, 0 },
	{ K_0 + 6, ACT_DIGIT_6, ACT_DIGIT_6, false, false, 0 }, { K_0 + 7, ACT_DIGIT_7, ACT_DIGIT_7, false, false, 0 },
	{ K_0 + 8, ACT_DIGIT_8, ACT_DIGIT_8, false, false, 0 }, { K_0 + 9, ACT_DIGIT_9, ACT_DIGIT_9, false, false, 0 },
	{ K_SK1, ACT_MONITOR, ACT_MONITOR, true, false, 0 }, { K_SK2, ACT_AB, ACT_USER_2, false, false, 0 },
	{ K_SK3, ACT_USER_3, ACT_USER_3, false, false, 0 }, { K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
static const keymap_entry_t map_v[] = {	// MD-9600 front panel + hand mic (7.4); the encoder sends ENC_STEP
	{ K_GREEN, ACT_SELECT, ACT_SELECT, false, false, 0 }, { K_RED, ACT_BACK, ACT_BACK, false, false, 0 },
	{ K_P1, ACT_QUICK, ACT_QUICK, false, false, 0 }, { K_P2, ACT_CONTEXT, ACT_CONTEXT, false, false, 0 },
	{ K_UP, ACT_NAV_UP, ACT_NAV_UP, false, true, 0 }, { K_DOWN, ACT_NAV_DOWN, ACT_NAV_DOWN, false, true, 0 },
	{ K_STAR, ACT_QUICK, ACT_QUICK, false, false, 0 }, { K_HASH, ACT_CONTEXT, ACT_CONTEXT, false, false, 0 },
	{ K_0, ACT_DIGIT_0, ACT_DIGIT_0, false, false, 0 }, { K_0 + 1, ACT_DIGIT_1, ACT_DIGIT_1, false, false, 0 },
	{ K_0 + 2, ACT_DIGIT_2, ACT_DIGIT_2, false, false, 0 }, { K_0 + 3, ACT_DIGIT_3, ACT_DIGIT_3, false, false, 0 },
	{ K_0 + 4, ACT_DIGIT_4, ACT_DIGIT_4, false, false, 0 }, { K_0 + 5, ACT_DIGIT_5, ACT_DIGIT_5, false, false, 0 },
	{ K_0 + 6, ACT_DIGIT_6, ACT_DIGIT_6, false, false, 0 }, { K_0 + 7, ACT_DIGIT_7, ACT_DIGIT_7, false, false, 0 },
	{ K_0 + 8, ACT_DIGIT_8, ACT_DIGIT_8, false, false, 0 }, { K_0 + 9, ACT_DIGIT_9, ACT_DIGIT_9, false, false, 0 },
	{ K_SK1, ACT_MONITOR, ACT_MONITOR, true, false, 0 }, { K_SK2, ACT_AB, ACT_USER_2, false, false, 0 },
	{ K_SK3, ACT_USER_3, ACT_USER_3, false, false, 0 }, { K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
static const keymap_entry_t map_f[] = {	// few keys (7.5): Up / Down / Select / Back, PTT
	{ K_GREEN, ACT_SELECT, ACT_SELECT, false, false, 0 }, { K_RED, ACT_BACK, ACT_BACK, false, false, 0 },
	{ K_UP, ACT_NAV_UP, ACT_NAV_UP, false, true, 0 }, { K_DOWN, ACT_NAV_DOWN, ACT_NAV_DOWN, false, true, 0 },
	{ K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
// The MD-9600's front panel as boards/md9600/board.c maps it, the hand-mic keypad not read (7.4): Enter, Back, P1 /
// P2 as QUICK / CONTEXT, Up / Down, P3 monitor (SK1), P4 talk target (SK2), the orange key (SK3), no digits
static const keymap_entry_t map_p[] = {
	{ K_GREEN, ACT_SELECT, ACT_SELECT, false, false, 0 }, { K_RED, ACT_BACK, ACT_BACK, false, false, 0 },
	{ K_P1, ACT_QUICK, ACT_QUICK, false, false, 0 }, { K_P2, ACT_CONTEXT, ACT_CONTEXT, false, false, 0 },
	{ K_UP, ACT_NAV_UP, ACT_NAV_UP, false, true, 0 }, { K_DOWN, ACT_NAV_DOWN, ACT_NAV_DOWN, false, true, 0 },
	{ K_SK1, ACT_MONITOR, ACT_MONITOR, true, false, 0 }, { K_SK2, ACT_TALK_TARGET, ACT_USER_2, false, false, 0 },
	{ K_SK3, ACT_USER_3, ACT_USER_3, false, false, 0 }, { K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
static const keymap_entry_t map_s[] = {	// side keys only, no display to navigate: two side keys and PTT
	{ K_SK1, ACT_MONITOR, ACT_MONITOR, true, false, 0 }, { K_SK2, ACT_USER_1, ACT_USER_2, false, false, 0 },
	{ K_PTT, ACT_PTT, ACT_PTT, true, false, 0 },
};
static const uint8_t side_k[] = { K_SK1, K_SK2, K_SK3 }, side_m[] = { K_SK1, K_SK2 };	// board.side_keys
static const char *const side_names[] = { "SK1", "SK2", "SK3" };
static const char *const side_names_p[] = { "P3", "P4", "Orange" };	// the MD-9600 (boards/md9600/board.c)
static const struct {
	const keymap_entry_t *m;
	uint8_t n;
	uint32_t caps;
	const uint8_t *side;
	uint8_t side_n;
	const char *const *names;
} maps[SIM_MAP_COUNT] = {
	{ map_k, sizeof map_k / sizeof map_k[0], CAP_KEYPAD | CAP_ENCODER | CAP_DMR, side_k, 3, side_names },	// the DM-1701 has the channel knob
	{ map_m, sizeof map_m / sizeof map_m[0], CAP_KEYPAD | CAP_DMR, side_m, 2, side_names },
	{ map_v, sizeof map_v / sizeof map_v[0], CAP_KEYPAD | CAP_ENCODER | CAP_DMR, side_m, 2, side_names },
	{ map_f, sizeof map_f / sizeof map_f[0], CAP_ENCODER | CAP_DMR, NULL, 0, NULL },
	{ map_p, sizeof map_p / sizeof map_p[0], CAP_ENCODER | CAP_DMR, side_k, 3, side_names_p },
	{ map_s, sizeof map_s / sizeof map_s[0], 0, side_m, 2, side_names },
};

static void d_init(void) {}
static void d_flush(const void *fb, uint16_t y0, uint16_t y1) { (void)fb; (void)y0; (void)y1; }
static void d_flush_indexed(const void *fb, const uint16_t *pal, uint16_t y0, uint16_t y1)
{
	(void)fb; (void)pal; (void)y0; (void)y1;
}
static void d_backlight(uint8_t p) { (void)p; }
// The backlight tests' raw hooks (CONFIG_BACKLIGHT_TEST): a 4096-count period at 7324 Hz, three rates
static uint16_t bl_raw;
static void d_backlight_raw(uint16_t v) { bl_raw = v; }
static uint16_t d_backlight_raw_get(void) { return bl_raw; }
static uint32_t d_backlight_rate(uint8_t i) { return 29296u >> (i < 3 ? i * 2 : 2); }
static hal_display_t disp = { .width = 160, .height = 120, .bpp = 16, .init = d_init, .flush = d_flush,
			      .flush_indexed = d_flush_indexed,
			      .set_backlight = d_backlight,
			      .backlight_raw_max = 4096, .set_backlight_raw = d_backlight_raw,
			      .backlight_raw = d_backlight_raw_get, .backlight_rates = 3, .backlight_rate_std = 1,
			      .set_backlight_rate = d_backlight_rate };
static uint8_t battery = 84;
static uint8_t p_battery(void) { return battery; }
static uint16_t p_supply(void) { return 13800; }	// the sim's view carries the reading (supply:<mv>)
static hal_power_t power = { .battery_pct = p_battery };

// The air band receive only, as on radios that have it (docs/spec/airband-and-broadcast.md 3.2)
static const band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true },
				{ 108000000, 136000000, false } };
// "rxonly": a radio whose transmitter isn't written yet, every band receive only
static const band_t extended_bands[] = {
	{ 136000000, 174000000, true }, { 400000000, 480000000, true },
	{ 108000000, 136000000, false }, { 65000000, 108000000, false },
	{ 16000000, 65000000, false }, { 174000000, 400000000, false }, { 480000000, 1120000000, false },
};
static const band_t rx_only_bands[] = { { 136000000, 174000000, false }, { 400000000, 480000000, false } };
static bool rx_ext_on;
static const char *const power_names[] = { "50mW", "250mW", "500mW", "750mW", "1W", "2W", "3W", "4W", "5W" };

static bool afsk_tx_start(const uint8_t *t, uint16_t n, uint16_t baud, uint16_t mark, uint16_t space, uint8_t level)
{
	(void)t; (void)n; (void)baud; (void)mark; (void)space; (void)level;
	return false;
}
static bool afsk_tx_busy(void) { return false; }
static void afsk_tx_stop(void) {}
// A transmit path (the APRS RF rows are live); the UI doesn't key, so it never sends
static const hal_afsk_t afsk = { .tx_start = afsk_tx_start, .tx_busy = afsk_tx_busy, .tx_stop = afsk_tx_stop };
// A vocoder with encode options (Settings > Talk & listen > Mic AGC and Mic noise reduction are live); only options()
// is called
static uint32_t v_options(void) { return VOCODER_OPT_NOISE_REDUCTION | VOCODER_OPT_TONE_FRAMES | VOCODER_OPT_AGC; }
static const hal_vocoder_t vocoder = { .options = v_options };

// A receiver that does AM (the "am" token): radio_am_channel() reads only that rx_am is there
static bool r_rx_am(uint32_t hz, radio_bw_t bw) { (void)hz; (void)bw; return true; }
static const hal_radio_t am_radio = { .rx_am = r_rx_am };
static bool r_rx_am_vfo_ok(uint32_t hz)
{
	return (hz >= 136000000u && hz <= 174000000u) || (hz >= 400000000u && hz <= 480000000u);
}
static const hal_radio_t manual_am_radio = { .rx_am = r_rx_am, .rx_am_vfo_ok = r_rx_am_vfo_ok };
#if CONFIG_TONE_SCAN
static bool r_rx_tone_test(const subtone_t *tone) { (void)tone; return true; }
static const hal_radio_t tone_radio = { .rx_tone_test = r_rx_tone_test };
#endif
// The broadcast receiver (the "bcast" token): the UI needs its frequency range and tuning grid
static const hal_bcast_t fm_broadcast = { .lo_khz = 65000, .hi_khz = 108000, .grid_khz = 50 };

board_t board = {
	.name = "Simulator", .bands = bands, .band_count = 3, .rx_ext_on = &rx_ext_on,
	.power_count = 9, .power_names = power_names,
	.power_default = 4, .display = &disp, .power = &power, .afsk = &afsk, .vocoder = &vocoder,
};

static uint32_t now_ms = 1000;
#if CONFIG_FIRE_TONES
static unsigned fire_seq_sim;
#endif
uint32_t hal_millis(void) { return now_ms; }
uint32_t sim_now(void) { return now_ms; }

// Stand-ins for firmware pieces core/ui calls
static bool hotspot_on;
hostlink_mode_t hostlink_mode(void) { return hotspot_on ? HOSTLINK_HOTSPOT : HOSTLINK_IDLE; }
void hostlink_hotspot_exit(void) { hotspot_on = false; }
static bool usb_net;	// the USB personality (Tools > USB network)
static bool usb_up;	// the computer has brought the network adapter up (hal_netif_t.up)

// APRS (Tools > APRS, core/ui/ui_aprs.c): a small stand-in for the engine's view and configuration
static struct {
	bool off;		// "aprs:off": not in this build
	bool no_call;		// "aprs:nocall": no callsign anywhere
	bool message;		// "aprs:message": an unread APRS message
	bool m17;		// "aprs:m17message" (N2UGS): the message in the store is an M17 one
	bool message_read;
	uint32_t message_ms;
	bool evicted;
	bool no_speed, no_course, zero_motion, no_station_pos, same_age, empty_text, long_text;
	bool reordered;		// a packet moves the second station to the front
	bool no_pos;		// "aprs:nopos": no position of our own (no GPS fix, no fixed position)
	aprs_cfg_t cfg;
	uint32_t sent;
} aprs_sim;
// N2UGS: the APRS Map's stations after the two (aprsst:), each heard when its token ran (rx_frames counts them)
static aprs_station_t sim_st[APRS_STATIONS - 2];
static uint8_t sim_st_n;
static void aprs_sim_reset(void)
{
	memset(&aprs_sim, 0, sizeof aprs_sim);
	aprs_sim.cfg.region = APRS_REGION_NA;
	aprs_sim.cfg.ssid = 7;
	aprs_sim.cfg.path = APRS_PATH_WIDE1_WIDE2;
	aprs_sim.cfg.level = 50;
}
bool ui_svc_aprs_view(aprs_view_t *v)
{
	static const uint32_t hz[APRS_REGION_COUNT] = { 144390000, 144800000, 145175000, 144575000, 144660000, 144640000, 0, 145570000 };
	memset(v, 0, sizeof *v);
	if (aprs_sim.off)
		return false;
	if (!aprs_sim.no_call)
		strcpy(v->call, "Q0SIM-7");
	v->block = aprs_sim.no_call ? APRS_NO_CALL : APRS_OK;
	v->freq_hz = aprs_sim.cfg.region == APRS_REGION_CUSTOM ? aprs_sim.cfg.freq_hz : hz[aprs_sim.cfg.region % APRS_REGION_COUNT];
	v->pos_valid = !aprs_sim.no_call && !aprs_sim.no_pos;
	v->pos_src = POSITION_SRC_FIXED;
	v->lat = 337000000;
	v->lon = -841000000;
	v->next_s = aprs_sim.cfg.tx_on ? 245 : 0xFFFFu;
	v->rf_sent = aprs_sim.sent;
	v->stations = (uint8_t)(2u + sim_st_n);
	v->rx_frames = sim_st_n;	// N2UGS: a packet for each station added (the APRS Map's notice)
	v->messages = aprs_sim.message ? 1 : 0;
	v->unread = aprs_sim.message && !aprs_sim.message_read ? 1 : 0;
	return true;
}
void ui_svc_aprs_cfg(aprs_cfg_t *c) { *c = aprs_sim.cfg; }
void ui_svc_aprs_set_cfg(const aprs_cfg_t *c) { aprs_sim.cfg = *c; }
bool ui_svc_aprs_send_now(void)
{
	if (aprs_sim.off || aprs_sim.no_call)
		return false;
	aprs_sim.sent++;
	return true;
}
uint8_t ui_svc_aprs_station_count(void) { return aprs_sim.off || aprs_sim.evicted ? 0 : (uint8_t)(2u + sim_st_n); }
bool ui_svc_aprs_station(uint8_t i, aprs_station_t *out)
{
	static const char *const calls[] = { "Q4WABC-15", "QJ4XYZ" };	// the longest call there is, and one without a position
	if (aprs_sim.off || aprs_sim.evicted || i >= 2u + sim_st_n)
		return false;
	if (i >= 2) {
		*out = sim_st[i - 2];
		return true;
	}
	memset(out, 0, sizeof *out);
	i ^= aprs_sim.reordered ? 1u : 0u;
	strcpy(out->call, calls[i]);
	out->heard_ms = now_ms > 60000u * (i + 1u) ? now_ms - 60000u * (i + 1u) : 0;
	out->direct = i == 0;
	out->has_pos = i == 0 && !aprs_sim.no_station_pos;
	out->lat = 338000000;	// 14.5 km NE of our fixed position (ui_svc_aprs_view)
	out->lon = -840000000;
	out->speed_kn = aprs_sim.no_speed || i != 0 ? 0xFFFFu : aprs_sim.zero_motion ? 0 : 10;
	out->course = aprs_sim.no_course || i != 0 ? 0xFFFFu : aprs_sim.zero_motion ? 0 : 40;
	out->sym_table = i == 0 && !aprs_sim.empty_text ? '/' : 0;
	out->sym_code = i == 0 ? '>' : 0;
	out->count = 3;
	strcpy(out->text, aprs_sim.empty_text ? "" : aprs_sim.long_text ? "12345678901234567890123" :
	       i == 0 ? "On the road" : "At home");
	out->pos_ms = aprs_sim.same_age ? out->heard_ms : 0;	// the position heard at start, the packets since (heard_ms) without one
	return true;
}
bool ui_svc_aprs_station_find(const char *call, aprs_station_t *out)
{
	for (uint8_t i = 0; i < ui_svc_aprs_station_count(); i++) {
		if (ui_svc_aprs_station(i, out) && strcmp(out->call, call) == 0)
			return true;
	}
	return false;
}
// The engine's range for station 0 from our position (the sim has no aprs_fmt.c: the figures, not the math)
bool ui_svc_aprs_range(const aprs_station_t *s, uint32_t *m, uint16_t *deg)
{
	if (aprs_sim.off || aprs_sim.no_call || aprs_sim.no_pos || !s->has_pos)
		return false;
	*m = 14461;
	*deg = 40;
	return true;
}
uint8_t ui_svc_aprs_msg_count(void) { return aprs_sim.message ? 1 : 0; }
bool ui_svc_aprs_msg(uint8_t i, aprs_msg_t *out, bool read)
{
	if (i != 0 || !aprs_sim.message)
		return false;
	memset(out, 0, sizeof *out);
	strcpy(out->from, aprs_sim.m17 ? "N0CALL" : "Q4WAB-9");
	strcpy(out->text, aprs_sim.m17 ? "Hello M17" : "Hello APRS");
	if (aprs_sim.m17) {
		out->src = APRS_MSG_SRC_M17;
		strcpy(out->to, "ALL");
	}
	out->ms = aprs_sim.message_ms;
	out->read = aprs_sim.message_read;
	if (read)
		aprs_sim.message_read = true;
	return true;
}
bool ui_svc_aprs_msg_delete(uint8_t i)
{
	if (i != 0 || !aprs_sim.message)
		return false;
	aprs_sim.message = false;
	return true;
}
bool hostlink_request_usb_network(bool network) { usb_net = network; return true; }
bool hostlink_network_mode(void) { return usb_net; }
static bool netif_up(void) { return usb_net && usb_up; }
static const hal_netif_t sim_netif = { .up = netif_up };
void hotspot_get_view(hotspot_view_t *v)
{
	memset(v, 0, sizeof *v);
	v->running = true;
	v->rx_hz = v->tx_hz = 438800000;
	v->cc = 1;
	v->src = 9991234;
	v->dst = 91;
	v->group = true;
	v->from_net = true;
}
uint32_t input_raw_keys(void) { return 0; }
int32_t input_encoder_total(void) { return 0; }
uint32_t input_ptt_downs(void) { return 0; }
void ui_crit_enter(void) {}
void ui_crit_exit(void) {}

// ---------------- the codeplug (tests/ux: 3 zones, 40 channels, 30 contacts, 20 talkgroups) ----------------

typedef struct { const char *name; uint32_t hz; uint8_t mode; } sim_ch_t;
static const sim_ch_t chans[40] = {
	{ "Base repeater", 146940000, RADIO_MODE_FM }, { "Valley rpt", 147060000, RADIO_MODE_FM },
	{ "COUNTY DMR", 453625000, RADIO_MODE_DMR }, { "County fire", 154250000, RADIO_MODE_FM },
	{ "Metro DMR", 444500000, RADIO_MODE_DMR }, { "Hill top", 442100000, RADIO_MODE_DMR },
	{ "North link", 443450000, RADIO_MODE_DMR }, { "Harbor", 145230000, RADIO_MODE_FM },
	{ "Airport DMR", 441000000, RADIO_MODE_DMR }, { "Lake rpt", 146820000, RADIO_MODE_FM },
	{ "Ridge DMR", 444925000, RADIO_MODE_DMR }, { "Downtown", 443000000, RADIO_MODE_DMR },
	{ "College rpt", 147300000, RADIO_MODE_FM }, { "Johnson Pk", 442500000, RADIO_MODE_DMR },
	{ "Tower DMR", 440700000, RADIO_MODE_DMR }, { "Mill rpt", 145490000, RADIO_MODE_FM },
	// Simplex (FM)
	{ "2M CALLING", 146520000, RADIO_MODE_FM }, { "70CM CALLING", 446000000, RADIO_MODE_FM },
	{ "2M SPX 1", 146550000, RADIO_MODE_FM }, { "2M SPX 2", 146580000, RADIO_MODE_FM },
	{ "70CM SPX 1", 446025000, RADIO_MODE_FM }, { "70CM SPX 2", 446225000, RADIO_MODE_FM },
	{ "MURS 1", 151820000, RADIO_MODE_FM }, { "MURS 2", 151880000, RADIO_MODE_FM },
	{ "NOAA 1", 162550000, RADIO_MODE_FM }, { "NOAA 2", 162400000, RADIO_MODE_FM },
	{ "Marine 16", 156800000, RADIO_MODE_FM }, { "SAR", 155160000, RADIO_MODE_FM },
	// Hotspots (DMR)
	{ "HS 438.8", 438800000, RADIO_MODE_DMR }, { "HS 433.5", 433500000, RADIO_MODE_DMR },
	{ "HS 430.1", 430100000, RADIO_MODE_DMR }, { "DMR SPX 1", 441000000, RADIO_MODE_DMR },
	{ "DMR SPX 2", 446500000, RADIO_MODE_DMR }, { "DMR SPX 3", 446275000, RADIO_MODE_DMR },
	{ "DMR SPX 4", 433450000, RADIO_MODE_DMR }, { "DMR SPX 5", 145510000, RADIO_MODE_DMR },
	{ "Parrot", 438800000, RADIO_MODE_DMR }, { "Brandmeister", 438800000, RADIO_MODE_DMR },
	{ "TGIF", 438800000, RADIO_MODE_DMR }, { "Local TS2", 438800000, RADIO_MODE_DMR },
};
static const struct { const char *name; uint16_t first, count; } zones[3] = {
	{ "Local repeaters", 1, 16 }, { "Simplex", 17, 12 }, { "Hotspots", 29, 12 },
};
typedef struct { const char *name; uint32_t id; uint8_t type; } sim_contact_t;
static const sim_contact_t contacts[] = {
	{ "USA", 3100, CONTACT_GROUP }, { "World", 91, CONTACT_GROUP }, { "N.Amer", 93, CONTACT_GROUP },
	{ "Mass", 3125, CONTACT_GROUP }, { "TAC 310", 310, CONTACT_GROUP }, { "Local", 9, CONTACT_GROUP },
	{ "Parrot", 9990, CONTACT_GROUP }, { "Calif", 3106, CONTACT_GROUP }, { "Texas", 3148, CONTACT_GROUP },
	{ "NY", 3136, CONTACT_GROUP }, { "TAC 311", 311, CONTACT_GROUP }, { "TAC 312", 312, CONTACT_GROUP },
	{ "SKYWARN", 3133, CONTACT_GROUP }, { "ARES", 31064, CONTACT_GROUP }, { "UK", 235, CONTACT_GROUP },
	{ "Germany", 262, CONTACT_GROUP }, { "Canada", 302, CONTACT_GROUP }, { "Mexico", 334, CONTACT_GROUP },
	{ "Main Ops", 201, CONTACT_GROUP }, { "Regional", 8, CONTACT_GROUP },
	{ "Q1ABC Joe", 9991234, CONTACT_PRIVATE }, { "Q1XYZ Jodi", 9995678, CONTACT_PRIVATE },
	{ "QD9ABC Ann", 9992222, CONTACT_PRIVATE }, { "Q9XYZ Bob", 9993333, CONTACT_PRIVATE },
	{ "Q2ABC Carl", 9994444, CONTACT_PRIVATE }, { "Q3XYZ Dana", 9996666, CONTACT_PRIVATE },
	{ "Q4WAB Eve", 9997777, CONTACT_PRIVATE }, { "Q5XYZ Fred", 9998888, CONTACT_PRIVATE },
	{ "Q6ABC Gail", 9999090, CONTACT_PRIVATE }, { "All call", 0xFFFFFF, CONTACT_ALL_CALL },
};
#define N_CONTACTS	(sizeof contacts / sizeof contacts[0])

// Worst case (sim_worst): the same channels with 16-character names, numbered 985 to 1024, on frequencies with four
// decimals and color code 15; the same contacts with 16-character names, 8-digit talkgroups and 7-digit IDs; three
// zones of 80 channels with 16-character names
static const char *const worst_ch[16] = {
	"Johnson Peak Rpt", "COUNTY FIRE DISP", "Metro DMR Wide 2", "North Link TS2 B",
	"Harbor Pilots Ch", "Airport Ops DMR1", "Lakeshore Rpt 22", "Ridge DMR Statew",
	"Downtown Tac 310", "College Rpt 147.", "Tower DMR Local9", "Mill Valley Rpt.",
	"Base Repeater 01", "Valley Repeat 02", "Hill Top DMR 003", "County Fire 0004"
};
static const char *const worst_zone[3] = { "Northeast Region", "Simplex & Call 2", "Hotspots & Links" };
static const sim_contact_t worst_contacts[] = {
	{ "North America TG", 16776415, CONTACT_GROUP }, { "Worldwide Englsh", 9100091, CONTACT_GROUP },
	{ "Christopher Wood", 9999999, CONTACT_PRIVATE }, { "Alexandra Nguyen", 9998765, CONTACT_PRIVATE },
	{ "Massachusetts St", 3125000, CONTACT_GROUP }, { "TAC 310 Tactical", 31010, CONTACT_GROUP },
};
#define N_WORST	(sizeof worst_contacts / sizeof worst_contacts[0])
#define WORST_FIRST	985u

codeplug_source_t codeplug_source(void) { return CODEPLUG_OPENFW; }

// Another firmware's codeplug ("foreign"): a channel write is held and the UI asked, as ui_svc_storage.c does
static bool sim_foreign, sim_held;
#if CONFIG_TETRA
#include "ui/ui_nav.h"
static void sim_tetra_set(const char *what);
void ui_svc_tetra_run(bool on) { (void)on; }
#endif
bool codeplug_foreign(void) { return sim_foreign; }

static bool sim_hold(void)
{
	if (!sim_foreign)
		return false;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_CODEPLUG_FOREIGN;
	sim_held = ui_notify(&ev);
	return true;
}

// Start new makes the write (counted), Use anyway drops it; both make the codeplug the radio's own
bool ui_svc_codeplug_answer(uint8_t answer)
{
	if (!sim_held)
		return false;
	sim_held = false;
	if (answer == UI_CP_NEW)
		sim_rec.codeplug_writes++;
	if (answer != UI_CP_CANCEL)
		sim_foreign = false;
	return true;
}

// The settings past the stub's RAM table (UI_SET_RAM_COUNT): the firmware keeps them in the codeplug
// (ui_svc_storage.c); here they are plain values
static int32_t sim_late[UI_SET_COUNT - UI_SET_RAM_COUNT];

#if CONFIG_DMR_REPLAY
static radio_view_t view;

bool radio_req_dmr_replay(radio_dmr_replay_cmd_t cmd)
{
	if (cmd == RADIO_DMR_REPLAY_PLAY) {
		view.dmr.replay_playing = !view.dmr.replay_playing;
	} else {
		view.dmr.replay_enabled = cmd == RADIO_DMR_REPLAY_ON;
		view.dmr.replay_ready = view.dmr.replay_enabled;
	}
	return true;
}
#endif

int32_t ui_svc_setting_get(uint8_t id)
{
#if CONFIG_DMR_REPLAY
	if (id == UI_SET_DMR_REPLAY)
		return view.dmr.replay_enabled;
#endif
	return id >= UI_SET_RAM_COUNT && id < UI_SET_COUNT ? sim_late[id - UI_SET_RAM_COUNT] : ui_svc_ram_get(id);
}

bool ui_svc_setting_set(uint8_t id, int32_t value)
{
#if CONFIG_DMR_REPLAY
	if (id == UI_SET_DMR_REPLAY)
		return radio_req_dmr_replay(value ? RADIO_DMR_REPLAY_ON : RADIO_DMR_REPLAY_OFF);
#endif
	if (id == UI_SET_VFO_SCAN_LOW || id == UI_SET_VFO_SCAN_HIGH)
		return true;	// ui_svc_apply updates the radio-owned value
	if (id < UI_SET_RAM_COUNT || id >= UI_SET_COUNT)
		return ui_svc_ram_set(id, value);
	sim_late[id - UI_SET_RAM_COUNT] = value;
	return true;
}

// Channels the channel editor saved (ui_svc_write_channel): they shadow the built-in ones and fill numbers past 40
#define SIM_EDITS	8
static struct {
	uint16_t number;
	channel_t ch;
#if CONFIG_P25 || CONFIG_NXDN
	bool air_set;		// saved with a block (ui_svc_write_channel_air)
	ui_air_conv_t air;
#endif
} sim_edits[SIM_EDITS];
static uint8_t n_edits;

static const channel_t *sim_edit(uint16_t number)
{
	for (uint8_t i = 0; i < n_edits; i++)
		if (sim_edits[i].number == number)
			return &sim_edits[i].ch;
	return NULL;
}

static int sim_write(uint16_t number, const channel_t *ch)
{
	uint8_t i = 0;
	while (i < n_edits && sim_edits[i].number != number)
		i++;
	if (i == SIM_EDITS)
		return -1;
	if (i == n_edits)
		n_edits++;
	sim_edits[i].number = number;
	sim_edits[i].ch = *ch;
#if CONFIG_P25 || CONFIG_NXDN
	sim_edits[i].air_set = false;
#endif
	sim_rec.codeplug_writes++;
	return i;
}

bool ui_svc_write_channel(uint16_t number, const channel_t *ch, uint16_t from)
{
	(void)from;
	if (sim_hold())
		return sim_held;
	return sim_write(number, ch) >= 0;
}

#if CONFIG_P25 || CONFIG_NXDN
// The block goes with the channel: a plain channel in P25 or NXDN becomes one of the kind, as the storage job makes it
bool ui_svc_write_channel_air(uint16_t number, const channel_t *ch, uint16_t from, const ui_air_conv_t *conv)
{
	(void)from;
	if (sim_hold())
		return sim_held;
	channel_t c = *ch;
	if (c.kind == CODEPLUG_KIND_NONE) {
		c.kind = c.mode == RADIO_MODE_DSTAR ? CODEPLUG_KIND_DSTAR :
			c.mode == RADIO_MODE_P25 ? CODEPLUG_KIND_P25 : CODEPLUG_KIND_NXDN;
		c.mode = RADIO_MODE_DMR;	// the stand-in record
	}
#if CONFIG_NXDN_SCRAMBLER
	if (nxdn_cp_kind(c.kind))
		c.kind = conv->nxdn.scramble ? CODEPLUG_KIND_NXDN_SCRAMBLER : CODEPLUG_KIND_NXDN;
#endif
	int i = sim_write(number, &c);
	if (i < 0)
		return false;
	sim_edits[i].air_set = true;
	sim_edits[i].air = *conv;
	return true;
}

#if CONFIG_MONITOR_SCAN
bool ui_svc_write_channel_air_own(uint16_t number, const channel_t *ch, uint16_t from, const ui_air_conv_t *conv)
{
	return ui_svc_write_channel_air(number, ch, from, conv);
}
#endif

// The block saved with channel number, NULL: none
static const ui_air_conv_t *sim_air(uint16_t number)
{
	for (uint8_t i = 0; i < n_edits; i++)
		if (sim_edits[i].number == number && sim_edits[i].air_set)
			return &sim_edits[i].air;
	return NULL;
}
#endif

uint16_t codeplug_free_channel(void)
{
	for (uint16_t n = worst ? 1 : 41; n <= CODEPLUG_CHANNELS_MAX; n++) {
		if ((worst && n >= WORST_FIRST && n < WORST_FIRST + 40u) || (full_channels && n % 3u != 0))
			continue;
		if (sim_edit(n) == NULL)
			return n;
	}
	return 0;
}

uint16_t codeplug_channel_count(void)
{
	uint16_t top = worst || full_channels ? CODEPLUG_CHANNELS_MAX : 40;
	for (uint8_t i = 0; i < n_edits; i++)
		if (sim_edits[i].number > top)
			top = sim_edits[i].number;
	return top;
}

static bool codeplug_channel_sim(uint16_t number, channel_t *out);
static int sim_zone_6m = -1;	// zone6m:Z: zone Z's channels are 6 m FM (53.17 MHz), for the zone carousel's skip
static bool sim_zone_has(int z, uint16_t number);

bool codeplug_channel(uint16_t number, channel_t *out)
{
	bool ok = codeplug_channel_sim(number, out);
	if (ok && sim_zone_6m >= 0 && sim_zone_has(sim_zone_6m, number)) {
		out->rx_hz = out->tx_hz = 53170000;
		out->mode = RADIO_MODE_FM;
		out->kind = CODEPLUG_KIND_NONE;
	}
	return ok;
}

static bool codeplug_channel_sim(uint16_t number, channel_t *out)
{
	const channel_t *e = sim_edit(number);
	if (e != NULL) {
		*out = *e;
		return true;
	}
	if (full_channels && number > 40 && number <= CODEPLUG_CHANNELS_MAX) {
		// "Far 41" ...: channel 1's settings at each number, none at 42, 45, 48 ...
		if (number % 3u == 0 || !codeplug_channel(1, out))
			return false;
		snprintf(out->name, sizeof out->name, "Far %u", (unsigned)number);
		return true;
	}
	if (worst) {
		if (number < WORST_FIRST || number >= WORST_FIRST + 40u)
			return false;
		number = (uint16_t)(number - WORST_FIRST + 1u);
	}
	if (number < 1 || number > 40)
		return false;
	const sim_ch_t *c = &chans[number - 1];
	memset(out, 0, sizeof *out);
	strncpy(out->name, worst ? worst_ch[(number - 1) % 16] : c->name, CODEPLUG_NAME_LEN);
	out->rx_hz = out->tx_hz = c->hz;
	if (number <= 2 || number == 10 || number == 13 || number == 16)
		out->tx_hz = c->hz + (c->hz > 147000000 ? 600000 : -600000);	// repeaters
	out->mode = c->mode;
	out->bw = RADIO_BW_25K;
	out->power = CODEPLUG_POWER_DEFAULT;
	if (c->mode == RADIO_MODE_FM && number <= 16) {
		out->tx_tone.type = TONE_CTCSS;
		out->tx_tone.value = 1000;
	}
	out->color_code = 1;
	if (worst) {
		// The widest a frequency and a color code print: 453.6375, CC15. A 12.5 kHz channel with four
		// decimals and a two-digit color code ran off dual watch's third row on the DM-32UV class (#837)
		out->rx_hz += 12500;
		out->tx_hz += 12500;
		out->color_code = 15;
	}
	out->timeslot = 1;
	out->contact = 1;	// TG 3100 USA
	out->listen_list = 1;
	out->rx_only = number == 25 || number == 26;	// NOAA
	return true;
}

#if CONFIG_NXDN_SCRAMBLER
static bool sim_scrambler_key;
#endif
#if CONFIG_AIR_AES || CONFIG_NXDN_SCRAMBLER
int codeplug_key_step(uint8_t alg, uint8_t bytes, int32_t current, int dir, uint16_t min, uint16_t max)
{
#if CONFIG_NXDN_SCRAMBLER
	if (alg == 1 && bytes == 2)
		return sim_scrambler_key && min <= 7 && max >= 7 && (dir > 0 ? current < 7 : current < 0 || current > 7) ? 7 : -1;
#endif
	uint16_t id = alg == 0x84 ? 0x1234 : alg == 3 ? 0 : alg == 0x21 ? 9 : alg == 0x24 ? 98 : 7;
	if (bytes != (alg == 0x21 ? 5 : alg == 0x24 ? 16 : 32))
		return -1;
	return id >= min && id <= max && (dir > 0 ? current < id : current < 0 || current > id) ? id : -1;
}
#endif

// Channel tags (codeplug_tag.c): no tag area here; a copy keeps its kind in sim_edits already
bool codeplug_tag_copy(uint16_t from, uint16_t to, const channel_t *ch)
{
	(void)from;
	(void)to;
	(void)ch;
	return true;
}

#if CONFIG_DSTAR
// The D-STAR channel editor reads back the block written through the simulated storage job.
int codeplug_tag_params(uint16_t number, const channel_t *ch, uint8_t *buf, uint16_t cap)
{
	const ui_air_conv_t *air = sim_air(number);
	uint8_t packed[DSTAR_ROUTE_BYTES];
	if (ch->kind != CODEPLUG_KIND_DSTAR || !air || !dstar_route_pack(&air->dstar, packed))
		return -1;
	memcpy(buf, packed, cap < sizeof packed ? cap : sizeof packed);
	return sizeof packed;
}

// Writes in this simulator go through ui_svc_write_channel_air, which keeps the decoded block.
bool codeplug_tag_write(uint16_t number, const char *name, const codeplug_tag_t *tag, const uint8_t *params, uint16_t len)
{
	return false;
}

bool codeplug_tag_rewrite(uint16_t number, const char *name, const codeplug_tag_t *tag, const uint8_t *params, uint16_t len)
{
	return false;
}
#endif

#if CONFIG_P25
static bool p25_radio;		// below: the "p25" token
// A stored P25 channel's block (p25_codeplug.c): the defaults (NAC 293, normal squelch)
bool p25_conv_params(uint16_t number, const channel_t *ch, p25_conv_t *out)
{
	if (ch->kind != CODEPLUG_KIND_P25)
		return false;
	out->rx_nac = out->tx_nac = P25_NAC_DEFAULT;
	out->squelch = P25_SQUELCH_NORMAL;
	if (sim_air(number) != NULL)
		*out = sim_air(number)->p25;	// as the editor saved it
	return true;
}

#if CONFIG_P25_TRUNK
// N2UGS: a stored P25 trunked channel's "follow every group": off until the editor saves it (p25t:<n>,1 sets it)
static uint16_t sim_p25t_follow;	// a channel number stored with it on, 0 = none
bool p25_trunk_follow_read(uint16_t number, const channel_t *ch, bool *on)
{
	if (ch->kind != CODEPLUG_KIND_P25_TRUNK)
		return false;
	*on = sim_air(number) != NULL ? sim_air(number)->p25t.follow_all : sim_p25t_follow == number;
	return true;
}
#endif
bool p25_conv_load(uint16_t number, const channel_t *ch, p25_conv_cfg_t *out)
{
	memset(out, 0, sizeof *out);
	if (!p25_conv_params(number, ch, &out->conv))
		return false;
	out->target = P25_CP_TG_DEFAULT;
	contact_t contact;
	uint16_t idx = codeplug_channel_talk_contact(ch);
	if (idx && codeplug_contact(idx, &contact)) {
		out->target_unit = contact.type == CONTACT_PRIVATE;
		if (contact.type == CONTACT_ALL_CALL)
			out->target = P25_CP_TG_ALL;
		else if (out->target_unit || (contact.id >= 1u && contact.id <= 0xffffu))
			out->target = contact.id;
	}
	return true;
}
bool radio_p25_fits(void) { return p25_radio; }
#endif
#if CONFIG_NXDN
#if CONFIG_DSTAR
static bool dstar_radio;
bool radio_dstar_fits(void);
bool radio_dstar_fits(void) { return dstar_radio; }
#endif
static bool nxdn_radio;		// below: the "nxdn" token
bool radio_nxdn_fits(void) { return nxdn_radio; }
static bool dpmr_radio;		// below: the "dpmr" token (the channel editor offers dPMR)
bool radio_dpmr_fits(void) { return dpmr_radio; }
// A stored NXDN channel's set-up (nxdn_codeplug.c): 9600 bit/s, RAN 1, unless the editor saved a block
bool nxdn_conv_load(uint16_t number, const channel_t *ch, nxdn_conv_cfg_t *out)
{
	if (!nxdn_cp_kind(ch->kind))
		return false;
	memset(out, 0, sizeof *out);
	out->conv = (nxdn_conv_t){ .rate9600 = true, .rx_ran = 1, .tx_ran = 1, .squelch = NXDN_SQUELCH_RAN };
	if (sim_air(number) != NULL)
		out->conv = sim_air(number)->nxdn;
	out->unit_id = 1;
	out->target = 1;
	return true;
}
#endif

// Zones the zone editor wrote (ui_svc_zone_edit, the real zone_edit.c on these fakes): once one is written, every
// zone is a copy here, which the editor changes
#define SIM_ZONES	6
static zone_t sim_z[SIM_ZONES];
static uint16_t sim_zn;
static bool sim_zones_edited;
static uint16_t sim_zone_written;
static bool sim_zone_builtin(uint16_t index, zone_t *out);

uint16_t codeplug_zone_count(void) { return sim_zones_edited ? sim_zn : 3; }

// A codeplug written while the radio runs (cpwrite, cpdel:N, zonesize:Z,N): codeplug_serial() moves on
static uint32_t sim_cp_serial;
static bool sim_cp_insert;		// cpwrite: zone 0 starts with channel 40, its other channels one position down
static uint16_t sim_cp_deleted;		// cpdel:N: channel N is in no zone
static uint8_t sim_zone_size[3];	// zonesize:Z,N: zone Z has its first N channels only (0: all)
uint32_t codeplug_serial(void) { return sim_cp_serial; }

bool codeplug_zone(uint16_t index, zone_t *out)
{
	if (sim_zones_edited) {
		if (index >= sim_zn)
			return false;
		*out = sim_z[index];
		return true;
	}
	return sim_zone_builtin(index, out);
}

static bool sim_zone_has(int z, uint16_t number)
{
	static zone_t t;
	if (!codeplug_zone((uint16_t)z, &t))
		return false;
	for (uint16_t i = 0; i < t.count; i++)
		if (t.channels[i] == number)
			return true;
	return false;
}

static bool sim_zone_builtin(uint16_t index, zone_t *out)
{
	if (index >= 3)
		return false;
	memset(out, 0, sizeof *out);
	if (worst) {
		strncpy(out->name, worst_zone[index], CODEPLUG_NAME_LEN);
		out->count = CODEPLUG_ZONE_MAX;
		for (uint16_t i = 0; i < out->count; i++)
			out->channels[i] = (uint16_t)(WORST_FIRST + (index * 13u + i) % 40u);
		return true;
	}
	strncpy(out->name, zones[index].name, CODEPLUG_NAME_LEN);
	uint16_t n = sim_zone_size[index] ? sim_zone_size[index] : zones[index].count;
	out->count = 0;
	if (index == 0 && sim_cp_insert)
		out->channels[out->count++] = 40;
	for (uint16_t i = 0; i < n; i++)
		if (zones[index].first + i != sim_cp_deleted)
			out->channels[out->count++] = (uint16_t)(zones[index].first + i);
	return true;
}

static void sim_zones_take(void)
{
	if (sim_zones_edited)
		return;
	for (sim_zn = 0; sim_zn < 3; sim_zn++)
		sim_zone_builtin(sim_zn, &sim_z[sim_zn]);
	sim_zones_edited = true;
}

bool codeplug_zones_stored(void) { return true; }
uint16_t codeplug_zone_capacity(void) { return CODEPLUG_ZONE_MAX; }
uint16_t codeplug_zone_written(void) { return sim_zone_written; }
uint16_t codeplug_zone_add_index(void) { return codeplug_zone_count(); }
// The sim keeps no settings record: nothing to note for a power cut (zone_settle.c, zoneEditTest covers it)
void zone_settle_begin(bool deleted, uint16_t index) { (void)deleted; (void)index; }
void zone_edit_settle(void) {}

// A new zone (index = the count) goes last: the sim has no slots to reuse
bool codeplug_set_zone(uint16_t index, const zone_t *z)
{
	sim_zones_take();
	if (index > sim_zn || (index == sim_zn && sim_zn >= SIM_ZONES))
		return false;
	sim_z[index] = *z;
	if (index == sim_zn)
		sim_zn++;
	sim_zone_written = index;
	sim_cp_serial++;
	sim_rec.codeplug_writes++;
	return true;
}

bool codeplug_delete_zone(uint16_t index)
{
	sim_zones_take();
	if (index >= sim_zn)
		return false;
	memmove(&sim_z[index], &sim_z[index + 1u], (size_t)(sim_zn - index - 1u) * sizeof sim_z[0]);
	sim_zn--;
	sim_cp_serial++;
	sim_rec.codeplug_writes++;
	return true;
}

bool codeplug_set_channel(uint16_t number, const channel_t *ch) { return ui_svc_write_channel(number, ch, 0); }
// Only a channel the editor wrote (Copy here's rollback when its zone write fails)
bool codeplug_delete_channel(uint16_t number)
{
	for (uint8_t i = 0; i < n_edits; i++) {
		if (sim_edits[i].number == number) {
			sim_edits[i] = sim_edits[--n_edits];
			return true;
		}
	}
	return false;
}
void storage_lock(void) { }
void storage_unlock(void) { }

static radio_view_t view;

#if CONFIG_YSF
bool radio_ysf_fits(void) { return view.ch.mode == RADIO_MODE_YSF; }
void radio_ysf_settings(radio_ysf_settings_t *s)
{
	*s = (radio_ysf_settings_t){
		.dt = view.ysf.tx_dt, .narrow = (view.ysf.flags & RADIO_YSF_NARROW) != 0, .tx_dgid = view.ysf.tx_dgid,
	};
	strcpy(s->dest, view.ysf.talk);
}
bool ysf_conv_load(uint16_t number, const channel_t *ch, ysf_conv_cfg_t *out)
{
	(void)number;
	if (ch->kind != CODEPLUG_KIND_YSF)
		return false;
	*out = (ysf_conv_cfg_t){ .conv = { .dt = YSF_DT_VD_MODE2, .dest = "ALL" } };
	return true;
}
#endif

#if CONFIG_M17
bool radio_m17_fits(void) { return view.ch.mode == RADIO_MODE_M17; }
void radio_m17_settings(radio_m17_settings_t *s)
{
	*s = (radio_m17_settings_t){ .can = view.m17.tx_can, .dest = M17_DEST_ALL };
}
bool m17_conv_load(uint16_t number, const channel_t *ch, m17_conv_t *out)
{
	(void)number;
	if (ch->kind != CODEPLUG_KIND_M17)
		return false;
	*out = (m17_conv_t){ .dest = M17_DEST_ALL };
	return true;
}
#endif

static void load_channel(void);
static ui_dual_ref_t sim_dual[2];

// The zone editor's job, run at once. The radio follows its zone through zone_edit's log as the radio core's reload
// does, and stays on its channel (by number); a refusal is the job's failure toast
bool ui_svc_zone_edit(const zone_op_t *op)
{
	uint32_t from = zone_edit_shifts();
	zone_edit_result_t r = zone_edit_apply(op, NULL);
	if (r != ZONE_EDIT_OK) {
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_SAVE_FAILED;
		snprintf(ev.text, sizeof ev.text, "Zone edit refused (%d)", (int)r);
		ui_notify(&ev);
		return true;
	}
	uint16_t to;
	for (int i = 0; i < 2; i++) {
		// Dual watch's channels follow their zones as in the radio core; the UI finds a deleted one's channel again
		if (!sim_dual[i].vfo && zone_edit_map(from, zone_edit_shifts(), sim_dual[i].zone, &to) != ZONE_MAP_LOST)
			sim_dual[i].zone = to;
	}
	if (view.vfo)
		return true;
	zone_t z;
	if (zone_edit_map(from, zone_edit_shifts(), view.zone_index, &to) == ZONE_MAP_GONE)
		view.zone_pos = 0;
	view.zone_index = to < codeplug_zone_count() ? to : (uint16_t)(codeplug_zone_count() - 1u);
	if (codeplug_zone(view.zone_index, &z) && zone_list_find(&z, view.channel_number) >= 0)
		view.zone_pos = (uint16_t)zone_list_find(&z, view.channel_number);
	uint16_t pos = view.zone_pos;
	load_channel();
	view.zone_pos = pos;
	return true;
}

uint32_t codeplug_dmr_id(void) { return 9996543; }

// Contacts the contact editor saved (ui_svc_write_contact): at the numbers past the built-in ones
#define SIM_CONTACT_EDITS	4
static struct { uint16_t index; contact_t c; } sim_ct_edits[SIM_CONTACT_EDITS];
static uint8_t n_ct_edits;

#if CONFIG_CONTACT_EDIT
bool ui_svc_write_contact(uint16_t index, const contact_t *c)
{
	if (n_ct_edits == SIM_CONTACT_EDITS)
		return false;
	sim_ct_edits[n_ct_edits].index = index;
	sim_ct_edits[n_ct_edits].c = *c;
	n_ct_edits++;
	sim_rec.codeplug_writes++;
	return true;
}
#endif

bool codeplug_contact(uint16_t index, contact_t *out)
{
	for (uint8_t i = 0; i < n_ct_edits; i++) {
		if (sim_ct_edits[i].index == index) {
			*out = sim_ct_edits[i].c;
			return true;
		}
	}
	if (full_contacts != 0) {
		// "TG 100001" ... a talkgroup at each number, none at 3, 6, 9 ...; past the built-in ones
		if (index <= N_CONTACTS || index > full_contacts || index % 3u == 0)
			goto builtin;
		memset(out, 0, sizeof *out);
		out->id = 100000u + index;
		snprintf(out->name, sizeof out->name, "Long %u", (unsigned)index);
		out->type = CONTACT_GROUP;
		return true;
	}
builtin:
	if (worst) {
		if (index < 1 || index > N_WORST)
			return false;
		memset(out, 0, sizeof *out);
		strncpy(out->name, worst_contacts[index - 1].name, CODEPLUG_NAME_LEN);
		out->id = worst_contacts[index - 1].id;
		out->type = worst_contacts[index - 1].type;
		return true;
	}
	if (index < 1 || index > N_CONTACTS)
		return false;
	memset(out, 0, sizeof *out);
	strncpy(out->name, contacts[index - 1].name, CODEPLUG_NAME_LEN);
	out->id = contacts[index - 1].id;
	out->type = contacts[index - 1].type;
	return true;
}

bool codeplug_contacts_each(codeplug_contact_fn fn, void *ctx)
{
	contact_t c;
	for (uint16_t i = 1; i <= CODEPLUG_CONTACTS_MAX; i++) {
		if (!fn(i, codeplug_contact(i, &c) ? &c : NULL, ctx))
			break;
	}
	return true;
}

uint16_t codeplug_contact_find_index(uint32_t id, bool group, contact_t *out)
{
	contact_t c;
	if (out == NULL)
		out = &c;
	for (uint16_t i = 1; id != 0 && i <= CODEPLUG_CONTACTS_MAX; i++) {
		if (codeplug_contact(i, out) && out->id == id && (out->type != CONTACT_PRIVATE) == group)
			return i;
	}
	return 0;
}

bool codeplug_contact_find(uint32_t id, bool group, contact_t *out)
{
	return codeplug_contact_find_index(id, group, out) != 0;
}

bool codeplug_channel_name(uint16_t number, char out[CODEPLUG_NAME_LEN + 1])
{
	channel_t ch;
	if (!codeplug_channel(number, &ch))
		return false;
	memcpy(out, ch.name, CODEPLUG_NAME_LEN + 1);
	return true;
}

bool codeplug_channel_used(uint16_t number)
{
	channel_t ch;
	return codeplug_channel(number, &ch);
}

bool codeplug_channel_names_each(codeplug_name_fn fn, void *ctx, bool names)
{
	char name[CODEPLUG_NAME_LEN + 1];
	uint16_t top = codeplug_channel_count();
	for (uint16_t n = 1; n <= top; n++) {
		bool used = codeplug_channel_name(n, name);
		if (!fn(n, !used ? NULL : names ? name : "", ctx))
			break;
	}
	return true;
}

// The codeplug settings area, for what the UI reads of it itself (the zone color table, GPL fork): empty, unless
// SIM_KV_7E01 holds that key's value in hex (renders of the zone borders)
#if CONFIG_TETRA
static int sim_tetra_kv_get(uint16_t key, void *buf, uint16_t max);
#endif
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max)
{
	const char *hex = key == 0x7E01u ? getenv("SIM_KV_7E01") : NULL;
#if CONFIG_TETRA
	if (hex == NULL)
		return sim_tetra_kv_get(key, buf, max);
#endif
	if (hex == NULL)
		return -1;
	int n = 0;
	for (; hex[0] != '\0' && hex[1] != '\0'; hex += 2, n++) {
		unsigned x;
		if (sscanf(hex, "%2x", &x) != 1)
			return -1;
		if (n < max)
			((uint8_t *)buf)[n] = (uint8_t)x;
	}
	return n;
}

int codeplug_kv_get_at(uint16_t key, uint16_t off, void *buf, uint16_t max)
{
	static uint8_t all[512];
	int n = codeplug_kv_get(key, all, sizeof all);
	if (n < 0)
		return n;
	for (int i = 0; i < max && off + i < n && off + i < (int)sizeof all; i++)
		((uint8_t *)buf)[i] = all[off + i];
	return n;
}

uint8_t codeplug_kv_serial(void)
{
	return 0;
}

bool codeplug_zone_name(uint16_t index, char out[CODEPLUG_NAME_LEN + 1])
{
	zone_t z;
	if (!codeplug_zone(index, &z))
		return false;
	memcpy(out, z.name, CODEPLUG_NAME_LEN + 1);
	return true;
}

bool codeplug_listen_list(uint16_t index, listen_list_t *out)
{
	static const uint16_t l1[] = { 1, 2, 3, 4, 5 };	// USA, World, N.Amer, Mass, TAC 310
	if (index != 1)
		return false;
	memset(out, 0, sizeof *out);
	strcpy(out->name, "County");
	out->count = sizeof l1 / sizeof l1[0];
	memcpy(out->contacts, l1, sizeof l1);
	return true;
}
// N2UGS: no chained RX group lists in this fake codeplug
uint16_t codeplug_list_next(uint16_t index) { (void)index; return 0; }
bool codeplug_list_continues(uint16_t index) { (void)index; return false; }

static const char *contact_name(uint32_t id, bool group)
{
	if (worst) {
		for (size_t i = 0; i < N_WORST; i++)
			if (worst_contacts[i].id == id && (worst_contacts[i].type == CONTACT_GROUP) == group)
				return worst_contacts[i].name;
		return "";
	}
	for (size_t i = 0; i < N_CONTACTS; i++)
		if (contacts[i].id == id && (contacts[i].type == CONTACT_GROUP) == group)
			return contacts[i].name;
	return "";
}

// ---------------- the radio core ----------------

static radio_view_t view;
static uint32_t serial;
// W2WFP: the scan list the strip names (w2wfp.md 18.6). The screen reads it through ui_svc_scan_list_name, which the
// radio view carries the number of only: the sim answers with what its scanlist: fixture last set, strong over the stub
static char sim_scan_name[CODEPLUG_NAME_LEN + 1];

const char *ui_svc_scan_list_name(uint8_t list)
{
	return list != 0 ? sim_scan_name : "";
}
static channel_t ch_saved;	// the channel as stored (temporary changes are on view.ch)
static uint32_t temp_target;	// temporary talk target (0 = channel default)
static bool temp_private;
static uint32_t focus_id;
static bool focus_private;
// The VFO's own mode, color code, slot and talk target: kept while on a channel (core/radio/radio_sm.c vfo_ch)
static uint8_t vfo_mode = RADIO_MODE_FM, vfo_cc = 1, vfo_ts = 1, vfo_bw = RADIO_BW_25K;
static uint32_t vfo_rx_hz = 146520000, vfo_tx_hz = 146520000;
static subtone_t vfo_rx_tone, vfo_tx_tone;
static uint32_t vfo_talk;
static bool vfo_talk_private;
// The other VFO (dual watch gives each channel its own), swapped with the ones above by sim_vfo_use
typedef struct {
	uint8_t mode, cc, ts, bw;
	uint32_t rx_hz, tx_hz, talk;
	subtone_t rx_tone, tx_tone;
	bool talk_private;
} sim_vfo_t;
static sim_vfo_t vfo_other;
static void sim_vfo_get(sim_vfo_t *o)
{
	*o = (sim_vfo_t){ vfo_mode, vfo_cc, vfo_ts, vfo_bw, vfo_rx_hz, vfo_tx_hz, vfo_talk, vfo_rx_tone, vfo_tx_tone,
			  vfo_talk_private };
}
static void sim_vfo_use(uint8_t idx)
{
	if (idx == view.vfo_index)
		return;
	if (view.vfo) {		// the changes made in it (bandwidth, tones) are its own
		vfo_rx_hz = view.ch.rx_hz;
		vfo_tx_hz = view.ch.tx_hz;
		vfo_rx_tone = view.ch.rx_tone;
		vfo_tx_tone = view.ch.tx_tone;
		vfo_bw = view.ch.bw;
		vfo_mode = view.ch.mode;
		vfo_cc = view.ch.color_code;
		vfo_ts = view.ch.timeslot;
	}
	sim_vfo_t t = vfo_other;
	sim_vfo_get(&vfo_other);
	vfo_mode = t.mode;
	vfo_cc = t.cc;
	vfo_ts = t.ts;
	vfo_bw = t.bw;
	vfo_rx_hz = t.rx_hz;
	vfo_tx_hz = t.tx_hz;
	vfo_talk = t.talk;
	vfo_rx_tone = t.rx_tone;
	vfo_tx_tone = t.tx_tone;
	vfo_talk_private = t.talk_private;
	view.vfo_index = idx;
}
static uint8_t sim_sel;
static uint32_t reply_until;
static uint32_t ptt_up_at;
static bool rx_on;
static uint32_t check_due, check_id;

const radio_view_t *sim_view(void) { return &view; }
void radio_get_view(radio_view_t *v) { *v = view; }
uint32_t radio_view_serial(void) { return serial; }
static int32_t sim_step;	// UI_SET_VFO_STEP: 0 auto (the width's), else 10 Hz units
static uint8_t sim_bcast_step(void)
{
	return ui_svc_setting_get(UI_SET_BCAST_STEP) == 100 ? RADIO_BCAST_STEP_100 : RADIO_BCAST_STEP_200_ODD;
}
static void changed(void)
{
	view.bcast = radio_bcast_band(view.ch.rx_hz);
	view.vfo_step_hz = sim_step == 833 ? 8333u : sim_step > 0 ? (uint32_t)sim_step * 10u :
			   view.ch.mode == RADIO_MODE_DSTAR ? 6250u :
			   view.ch.bw == RADIO_BW_25K ? 25000u : 12500u;
	if (view.bcast) {
		view.ch.mode = RADIO_MODE_FM;
		if (view.vfo)
			vfo_mode = RADIO_MODE_FM;
		view.dmr.active = false;
		view.vfo_step_hz = radio_bcast_step_hz(sim_bcast_step());
	}
	view.vfo_step_auto = sim_step == 0;
	serial++;
}

static void default_target(void)
{
	contact_t c;
	view.dmr.target_manual = temp_target != 0;
	if (view.vfo && !temp_target) {
		view.dmr.target_id = vfo_talk != 0 ? vfo_talk : 9;
		view.dmr.target_private = vfo_talk != 0 && vfo_talk_private;
		strcpy(view.dmr.target_name, contact_name(view.dmr.target_id, !view.dmr.target_private));
	} else if (temp_target) {
		view.dmr.target_id = temp_target;
		view.dmr.target_private = temp_private;
		strcpy(view.dmr.target_name, contact_name(temp_target, !temp_private));
	} else if (codeplug_contact(view.ch.contact, &c)) {
		view.dmr.target_id = c.id;
		view.dmr.target_private = c.type == CONTACT_PRIVATE;
		strcpy(view.dmr.target_name, c.name);
	}
}

#if CONFIG_DMR_TRUNK
// Trunked channels (dmr-trunking-codeplug.md 4), after the "t3" token: channel 3 uses the system "County", set up; channel 5
// "Metro", not set up. On a usable one the radio is registered; "t3state:" changes what it is doing
static bool t3_tagged;
int ui_svc_t3_channel(uint16_t num, const channel_t *ch, bool *usable)
{
	(void)ch;
	if (!t3_tagged || (num != 3 && num != 5))
		return -1;
	if (usable != NULL)
		*usable = num == 3;
	return num == 3 ? 0 : 1;
}
bool ui_svc_t3_name(uint8_t n, char *name)
{
	static const char *const names[] = { "County", "Metro" };
	if (n > 1)
		return false;
	strcpy(name, names[n]);
	return true;
}
void ui_svc_t3_poll(uint32_t id)
{
	(void)id;
	view.t3.polls++;
}
// The digits staged for a gateway call ("dial" check), and the caller's number "t3cli:" gives the gateway 0xFFFEC0
static char t3_dial_digits[17], t3_cli_digits[17];
void ui_svc_t3_dial(const char *digits)
{
	snprintf(t3_dial_digits, sizeof t3_dial_digits, "%s", digits);
}
bool ui_svc_t3_cli(uint32_t gw, char *out, size_t len)
{
	if (gw != 0xFFFEC0u || len == 0 || !view.t3.on)
		return false;
	snprintf(out, len, "%s", view.t3.state == T3_FOLLOW ? t3_cli_digits : "");
	return true;
}
static void t3_view(void)
{
	bool usable = false;
	int sys = view.vfo ? -1 : ui_svc_t3_channel(view.channel_number, NULL, &usable);
	uint32_t backs = view.t3.backs;
	uint16_t poll_fails = view.t3.poll_fails;
	memset(&view.t3, 0, sizeof view.t3);
	view.t3.backs = backs;
	view.t3.poll_fails = poll_fails;
	if (sys < 0)
		return;
	view.t3.sys = (uint8_t)(sys + 1);
	view.t3.unavail = !usable;
	view.t3.on = usable;
	view.t3.state = usable ? T3_CAMPED : T3_OFF;
	view.t3.reg = usable ? T3_REG_OK : T3_REG_UNKNOWN;
}
#endif

static void load_channel(void)
{
	zone_t z;
	codeplug_zone(view.zone_index, &z);
	view.zone_size = z.count;
	if (view.zone_pos >= z.count)
		view.zone_pos = 0;
	strcpy(view.zone_name, z.name);
	view.channel_number = z.channels[view.zone_pos];
	codeplug_channel(view.channel_number, &ch_saved);
	view.ch = ch_saved;
	view.talkaround = false;
	view.power = board.power_default;
	view.temp = 0;
	view.temporary = false;
	view.squelch = 5;
	temp_target = 0;
	view.dmr.hear_all_latch = false;	// the latch ends with the channel, as in the radio core
	view.dmr.hear_all = view.monitor;
#if CONFIG_DMR_TRUNK
	t3_view();
#endif
	view.dmr.active = view.ch.mode == RADIO_MODE_DMR;
	view.dmr.codec = true;
	view.dmr.cc = view.dmr.rx_cc = view.ch.color_code;
	view.dmr.ts = view.ch.timeslot;
	view.dmr.reply_active = false;
	reply_until = 0;
	default_target();
	changed();
}

void sim_worst(bool on)
{
	worst = on;
	if (on) {
		view.zone_pos = 2;
		load_channel();
	}
}

static void set_temp(uint16_t bit)
{
	view.temp |= bit;
	view.temporary = true;
	changed();
}

static void retune(void);
static void to_selected(void);
void radio_req_channel_step(int8_t dir)
{
	retune();
	view.vfo = false;
	view.zone_pos = (uint16_t)((view.zone_pos + view.zone_size + dir) % view.zone_size);
	load_channel();
}
void radio_req_zone_pos(uint16_t pos) { retune(); view.vfo = false; view.zone_pos = pos; load_channel(); }
void radio_req_zone(uint16_t index) { retune(); view.zone_index = index; view.zone_pos = 0; load_channel(); }
static void sim_vfo(bool on);
void radio_req_vfo(bool on)
{
	retune();
	sim_vfo(on);
#if CONFIG_DMR_TRUNK
	t3_view();
#endif
}
static void sim_vfo(bool on)
{
	view.talkaround = false;
	view.vfo = on;
	if (on) {
		memset(&view.ch, 0, sizeof view.ch);
		strcpy(view.ch.name, "VFO");
		view.ch.rx_hz = vfo_rx_hz;
		view.ch.tx_hz = vfo_tx_hz;
		view.ch.rx_tone = vfo_rx_tone;
		view.ch.tx_tone = vfo_tx_tone;
		view.ch.bw = vfo_bw;
		view.ch.power = CODEPLUG_POWER_DEFAULT;
		view.ch.mode = vfo_mode;
		view.ch.color_code = vfo_cc;
		view.ch.timeslot = vfo_ts;
		view.dmr.active = vfo_mode == RADIO_MODE_DMR;
		view.dmr.cc = view.dmr.rx_cc = vfo_cc;
		view.dmr.ts = vfo_ts;
		view.channel_number = 0;
		view.temp = 0;		// the VFO has no temporary changes
		view.temporary = false;
		temp_target = 0;
		default_target();
		changed();
	} else {
		load_channel();
	}
}
// board_tx_band on this file's writable board (board.h's inline one reads the const declaration)
static int sim_tx_band(uint32_t hz)
{
	for (uint8_t i = 0; i < board.band_count; i++)
		if (hz >= board.bands[i].lo_hz && hz <= board.bands[i].hi_hz && board.bands[i].tx)
			return i;
	return -1;
}
// As the radio core (vfo_set_hz): a split keeps its offset within one transmit band, else it is simplex
static void sim_vfo_rx(uint32_t hz)
{
	uint32_t tx = vfo_tx_hz - vfo_rx_hz + hz;
	int band = sim_tx_band(hz);
	bool carries = band >= 0 && sim_tx_band(vfo_rx_hz) == band && sim_tx_band(tx) == band;
	vfo_rx_hz = hz;
	vfo_tx_hz = carries ? tx : hz;
}
void radio_req_vfo_step(int8_t dir)
{
	retune();
	uint32_t hz = view.bcast ? radio_bcast_step(view.ch.rx_hz, dir, sim_bcast_step()) :
				   view.ch.rx_hz + dir * view.vfo_step_hz;
	sim_vfo_rx(hz);
	view.ch.rx_hz = vfo_rx_hz;
	view.ch.tx_hz = vfo_tx_hz;
	changed();
}
// As the radio core: off the VFO, the VFO opens on the frequency (Find's Tune VFO)
void radio_req_vfo_set(uint32_t hz)
{
	retune();
	sim_vfo_rx(hz);
	if (!view.vfo)
		sim_vfo(true);
	view.ch.rx_hz = vfo_rx_hz;
	view.ch.tx_hz = vfo_tx_hz;
	changed();
}
void radio_req_vfo_tx(uint32_t hz)
{
	if (!view.vfo || sim_tx_band(hz ? hz : vfo_rx_hz) < 0)
		return;
	vfo_tx_hz = view.ch.tx_hz = hz ? hz : vfo_rx_hz;
	changed();
}
// Talkaround as the radio core does (core/radio/radio_sm.c radio_talkaround_check, talkaround_set)
uint8_t ui_svc_talkaround(const radio_view_t *v, bool on)
{
	static uint32_t tx_hz;
	if (on) {
		if (v->state == RS_TX || v->state == RS_TX_DENIED || v->scan != 0)
			return RADIO_TALKAROUND_BUSY;
		if (codeplug_kind_trunked(v->ch.kind))
			return RADIO_TALKAROUND_TRUNKED;
		if (v->ch.rx_only || v->am || v->bcast)
			return RADIO_TALKAROUND_RX_ONLY;
		if (v->ch.tx_hz == 0 || v->ch.tx_hz == v->ch.rx_hz || v->ch.dmo)
			return RADIO_TALKAROUND_SIMPLEX;
		tx_hz = view.ch.tx_hz;
	}
	view.ch.tx_hz = on ? view.ch.rx_hz : tx_hz;
	view.ch.dmo = on;
	view.talkaround = on;
	changed();
	return RADIO_TALKAROUND_OK;
}
// Copy to VFO as the radio core does (core/radio/radio_sm.c vfo_copy): what is in effect now is the VFO's own
uint8_t ui_svc_vfo_copy(const radio_view_t *v)
{
	if (v->vfo)
		return VFO_COPY_ALREADY;
	if (v->ch.mode == RADIO_MODE_DMR ? !CONFIG_VFO_DMR : !CONFIG_VFO_FM)
		return VFO_COPY_NO_MODE;
	if (v->ch.rx_hz < 136000000 || v->ch.rx_hz > 480000000 || (v->ch.rx_hz > 174000000 && v->ch.rx_hz < 400000000))
		return VFO_COPY_OUT_OF_BAND;
	if (view.scan == 3) {	// dual watch: a VFO the other channel isn't on
		const ui_dual_ref_t *o = &sim_dual[!sim_sel];
		uint8_t idx = view.vfo_index;
		sim_vfo_use(o->vfo && o->pos == idx ? (uint8_t)!idx : idx);
	}
	retune();
	vfo_rx_hz = v->ch.rx_hz;
	vfo_tx_hz = v->ch.tx_hz ? v->ch.tx_hz : v->ch.rx_hz;
	vfo_bw = v->ch.bw;
	vfo_mode = v->ch.mode;
	if (v->ch.mode == RADIO_MODE_DMR) {
		vfo_cc = v->ch.color_code;
		vfo_ts = v->ch.timeslot;
		vfo_talk = v->dmr.target_id;
		vfo_talk_private = v->dmr.target_private;
	} else {
		vfo_rx_tone = v->ch.rx_tone;
		vfo_tx_tone = v->ch.tx_tone;
	}
	sim_vfo(true);
	return VFO_COPY_OK;
}
#if CONFIG_MONITOR_SCAN
static uint32_t sim_monitor_hi, sim_monitor_step;

bool radio_req_monitor_scan_start(uint32_t lo, uint32_t hi, uint32_t step, int16_t threshold, uint8_t filter)
{
	if (lo > hi || step == 0 || !filter || threshold < -150 || threshold > -30 || view.state == RS_TX || view.scan)
		return false;
	view.monitor_scan = (radio_monitor_view_t){
		.hz = lo, .state = MC_LISTEN, .rssi_dbm = -160,
		.id = UINT16_MAX, .tg = UINT32_MAX, .cc = UINT8_MAX,
	};
	sim_monitor_hi = hi;
	sim_monitor_step = step;
	changed();
	return true;
}

bool radio_req_monitor_scan_list(const uint32_t *hz, uint8_t count, uint16_t mask)
{
	(void)mask;
	return hz && count && radio_req_monitor_scan_start(hz[0], hz[0], 6250, -105, 3);
}
void radio_req_monitor_scan(uint8_t command)
{
	radio_monitor_view_t *m = &view.monitor_scan;
	if (m->state == MC_OFF)
		return;
	switch (command) {
	case RADIO_MONITOR_STOP: m->state = MC_OFF; break;
	case RADIO_MONITOR_PAUSE: m->state = MC_PAUSED; break;
	case RADIO_MONITOR_SKIP:
	case RADIO_MONITOR_RESUME:
		m->state = MC_LISTEN;
		m->mode = MC_UNKNOWN;
		m->hz = sim_monitor_hi - m->hz >= sim_monitor_step ? m->hz + sim_monitor_step : sim_monitor_hi;
		break;
	default: break;
	}
	changed();
}
#endif

#if CONFIG_CW
void radio_req_cw(uint8_t command, uint8_t wpm, uint16_t pitch)
{
	view.cw.wpm = wpm;
	view.cw.pitch_hz = pitch;
	switch (command) {
	case CW_RX_START:
		view.cw.refused = view.ch.mode != RADIO_MODE_FM || (view.ch.bw != RADIO_BW_12K5 && view.ch.bw != RADIO_BW_25K);
		view.cw.active = !view.cw.refused;
		break;
	case CW_CANCEL:
		view.cw.key_armed = view.cw.preview = view.cw.rf_tx = false;
		/* fall through */
	case CW_RX_STOP: view.cw.refused = view.cw.active = false; break;
	case CW_PREVIEW_CQ:
	case CW_PREVIEW_CALL:
	case CW_PREVIEW_73:
	case CW_PREVIEW_TEXT: view.cw.preview = true; break;
	case CW_SEND_CQ:
	case CW_SEND_CALL:
	case CW_SEND_73:
	case CW_SEND_TEXT:
		view.cw.refused = view.ch.mode != RADIO_MODE_FM || view.ch.rx_only || !view.ch.tx_hz ||
			(view.ch.bw != RADIO_BW_12K5 && view.ch.bw != RADIO_BW_25K) ||
			view.cw.active || view.cw.preview || view.cw.key_armed;
		view.cw.rf_tx = !view.cw.refused;
		break;
	case CW_KEY_ARM: view.cw.key_armed = !view.cw.key_armed; break;
	case CW_KEY_DOWN: view.cw.preview = view.cw.key_armed; break;
	case CW_KEY_UP: view.cw.preview = false; break;
	default: break;
	}
	changed();
}

bool radio_req_cw_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch)
{
	if (!text || !len)
		return false;
	radio_req_cw(CW_PREVIEW_TEXT, wpm, pitch);
	return true;
}

bool radio_req_cw_send_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch)
{
	if (!text || !len)
		return false;
	radio_req_cw(CW_SEND_TEXT, wpm, pitch);
	return true;
}
#endif

void radio_req_monitor(bool down)
{
#if CONFIG_MONITOR_SCAN
	if (view.monitor_scan.state != MC_OFF)
		return;
#endif
#if CONFIG_CW
	if (view.cw.key_armed) {
		radio_req_cw(down ? CW_KEY_DOWN : CW_KEY_UP, view.cw.wpm, view.cw.pitch_hz);
		return;
	}
#endif
	to_selected();
	// As the radio core (#19): on DMR, P25 and NXDN a short press toggles digital monitor on its release; FM holds it open
	if ((view.ch.mode == RADIO_MODE_DMR || view.ch.mode == RADIO_MODE_P25 || view.ch.mode == RADIO_MODE_NXDN) &&
	    !view.monitor) {
		if (!down) {
			view.dmr.hear_all_latch = !view.dmr.hear_all_latch;
			view.dmr.hear_all = view.dmr.hear_all_latch;
		}
	} else {
		view.monitor = down;
	}
	changed();
}

void radio_req_standby(bool on) { (void)on; }	// the simulated radio never sleeps: the UI's soft off is what the tests check

void position_gps_enable(bool on) { (void)on; }	// the simulated position module: no GPS hardware here

void radio_req_power(int8_t dir)
{
	to_selected();
	view.power = (uint8_t)((view.power + board.power_count + dir) % board.power_count);
	if (!view.vfo)
		set_temp(RADIO_TEMP_POWER);
	changed();
}
void radio_req_squelch(int8_t dir)
{
	to_selected();
	int s = view.squelch + dir;
	view.squelch = (uint8_t)(s < 0 ? 0 : s > 9 ? 9 : s);
	if (!view.vfo)
		set_temp(RADIO_TEMP_SQUELCH);
	changed();
}
void radio_req_clear_temporary(void)
{
	to_selected();
	if (view.vfo)
		return;
	view.ch = ch_saved;
	view.talkaround = false;
	view.power = board.power_default;
	view.squelch = 5;
	view.temp = 0;
	view.temporary = false;
	view.dmr.active = view.ch.mode == RADIO_MODE_DMR;
	view.dmr.cc = view.dmr.rx_cc = view.ch.color_code;
	view.dmr.ts = view.ch.timeslot;
	temp_target = 0;
	default_target();
	changed();
}
// A setting that retunes ends dual watch on the selected channel, as the radio core does (radio-features.md 2.1): the
// change is made there, and the UI starts the watch again
static void sim_tune(int pane);
static void retune(void)
{
	if (view.scan == 3) {
		sim_tune(sim_sel);
		view.scan = 0;
	}
}
void radio_req_bandwidth(radio_bw_t bw) { retune(); view.ch.bw = bw; if (!view.vfo) set_temp(RADIO_TEMP_BW); changed(); }
#if CONFIG_TONE_SCAN
void radio_req_tone_scan(radio_tscan_cmd_t cmd)
{
	if (cmd == RADIO_TSCAN_CTCSS || cmd == RADIO_TSCAN_DCS) {
		view.tone_scan_tone = cmd == RADIO_TSCAN_CTCSS ? (subtone_t){ TONE_CTCSS, 1000 } :
			(subtone_t){ TONE_DCS_INV, 0023 };
		view.tone_scan_phase = RADIO_TSCAN_FOUND;
	} else {
		if (cmd == RADIO_TSCAN_APPLY)
			radio_req_tone(RADIO_TONE_RX, view.tone_scan_tone);
		view.tone_scan_phase = RADIO_TSCAN_IDLE;
	}
	changed();
}
#endif
void radio_req_tone(uint8_t which, subtone_t tone)
{
	retune();
	if (which & RADIO_TONE_TX) view.ch.tx_tone = tone;
	if (which & RADIO_TONE_RX) view.ch.rx_tone = tone;
	if (!view.vfo)
		set_temp((which & RADIO_TONE_TX ? RADIO_TEMP_TX_TONE : 0) | (which & RADIO_TONE_RX ? RADIO_TEMP_RX_TONE : 0));
	changed();
}
void radio_req_reply_cancel(void) { view.dmr.reply_active = false; reply_until = 0; default_target(); changed(); }

static void ptt(bool down)
{
#if CONFIG_MONITOR_SCAN
	if (view.monitor_scan.state != MC_OFF)
		return;
#endif
	if (down) {
		to_selected();	// the radio core transmits on the selected channel
		if (view.bcast || view.ch.rx_only) {
			view.state = RS_TX_DENIED;
			view.tx_deny = view.bcast ? TXDENY_BCAST : TXDENY_RX_ONLY;
			changed();
			return;
		}
		view.state = RS_TX;
		view.tx_elapsed_ms = 0;
		if (view.scan != 3)
			view.scan = 0;	// as the radio core does: PTT ends a scan; dual watch goes on (SCAN_DUAL)
		if (view.dmr.active) {
			if (focus_id) {
				// one-shot: the focused row's target, kept for the reply window
				view.dmr.target_id = focus_id;
				view.dmr.target_private = focus_private;
				strcpy(view.dmr.target_name, contact_name(focus_id, !focus_private));
				view.dmr.reply_active = true;
			}
			view.dmr.state = RDMR_TX;
			view.dmr.call.encrypted = view.dmr.tx_privacy != RDMR_PRIVACY_NONE;
			sim_rec.tx_id = view.dmr.target_id;
			sim_rec.tx_private = view.dmr.target_private;
		} else {
			sim_rec.tx_id = view.ch.tx_hz;
			sim_rec.tx_private = false;
		}
		sim_rec.tx_count++;
	} else {
		if (view.state == RS_TX && view.dmr.active && view.dmr.reply_active)
			reply_until = now_ms + REPLY_S * 1000u;
		view.state = RS_IDLE;
		view.dmr.state = RDMR_IDLE;
		view.dtmf_digits[0] = 0;
	}
	changed();
}
void radio_req_ptt(bool down) { ptt(down); }

static void rx_start(uint32_t src, uint32_t dst, bool group, const char *alias)
{
	view.state = RS_RX;
	view.rssi_dbm = -71;
	view.dmr.state = RDMR_RX;
	view.dmr.rssi_dbm = -71;
	view.dmr.rx_decrypt = view.dmr.rx_privacy_blocked = false;
	memset(&view.dmr.call, 0, sizeof view.dmr.call);
	view.dmr.call.src = src;
	view.dmr.call.dst = group ? dst : view.dmr.own_id;
	view.dmr.call.group = group;
	view.dmr.call.to_us = !group;
	strcpy(view.dmr.call.src_name, contact_name(src, false));
	if (group)
		strcpy(view.dmr.call.dst_name, contact_name(dst, true));
	strncpy(view.dmr.alias, alias != NULL ? alias : "", RADIO_ALIAS_MAX);
	rx_on = true;
	if (!group) {
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_PRIVATE_CALL;
		ev.id = src;
		strcpy(ev.name, view.dmr.call.src_name);
		ui_notify(&ev);
	}
	changed();
}

static void rx_end(void)
{
	if (!rx_on)
		return;
	rx_on = false;
	view.dmr.last = view.dmr.call;
	view.dmr.last_ms = now_ms;
	view.state = RS_IDLE;
	view.dmr.state = RDMR_IDLE;
	view.dmr.rx_decrypt = view.dmr.rx_privacy_blocked = false;
	view.dmr.alias[0] = 0;
	view.last_rx_ms = now_ms;
	// The reply window: PTT answers on their talkgroup (or them, privately)
	view.dmr.reply_active = true;
	view.dmr.target_id = view.dmr.last.group ? view.dmr.last.dst : view.dmr.last.src;
	view.dmr.target_private = !view.dmr.last.group;
	strcpy(view.dmr.target_name, view.dmr.last.group ? view.dmr.last.dst_name : view.dmr.last.src_name);
	reply_until = now_ms + REPLY_S * 1000u;
	changed();
}

// ---------------- services other packages own (ui_svc.h) ----------------

typedef struct { ui_msg_t m; uint32_t at; } sim_msg_t;
static sim_msg_t inbox[8];
static uint16_t n_inbox;

// The volume feature (a radio without a knob: the VOL key, Settings > Sound > Volume) only with the "softvol" token, so
// the other screens look as on the radios with a knob
static bool soft_volume;
// P25 on this radio (UI_FEAT_P25: the VFO's mode tile offers it) only with the "p25" token; NXDN with "nxdn"
static bool p25_radio;
static bool nxdn_radio;
// Hardware options (Settings > Advanced > Hardware, hal_hwopt.h) only with the "hwopt" token: a revision that starts
// unset and a plain option
static int8_t hwopt_val[2];
static const char *const hwopt_revs[] = { "V1", "V2", "V3" };
static const char *const hwopt_onoff[] = { "Off", "On" };
static int8_t hwopt_get0(void) { return hwopt_val[0]; }
static int8_t hwopt_get1(void) { return hwopt_val[1]; }
static bool hwopt_set0(uint8_t c) { hwopt_val[0] = (int8_t)c; return true; }
static bool hwopt_set1(uint8_t c) { hwopt_val[1] = (int8_t)c; return true; }
static const hal_hwopt_t sim_hwopts[] = {
	{ .name = "Board revision", .count = 3, .choices = hwopt_revs, .get = hwopt_get0, .set = hwopt_set0, .restart = true },
	{ .name = "Option", .count = 2, .choices = hwopt_onoff, .get = hwopt_get1, .set = hwopt_set1 },
};

// A reference trim (Settings > Advanced > Freq trim) only with the "trim" token, the same way
static bool ref_trim;
// A volume knob the MCU reads (Settings > Key lock > Knob when locked) only with a "knob:<percent>" token
static bool knob_radio;
static bool vol_held;		// ui_svc_volume_hold: the radio ignores the volume knob
uint32_t ui_svc_features(void)
{
	return 0xFFFFFFFFu &
#if CONFIG_M17
	       ~(radio_m17_fits() ? 0 : UI_FEAT_M17) &
#endif
	       ~(soft_volume ? 0 : UI_FEAT_VOLUME) & ~(radio_bcast_capable() ? 0 : UI_FEAT_BCAST) &
	       ~(ref_trim ? 0 : UI_FEAT_REF_TRIM) &
	       ~(knob_radio ? 0 : UI_FEAT_VOLUME_KNOB) & ~(p25_radio ? 0 : UI_FEAT_P25) &
#if CONFIG_DSTAR
	       ~(dstar_radio ? 0 : UI_FEAT_DSTAR) &
#endif
	       ~(nxdn_radio ? 0 : UI_FEAT_NXDN);
}
// My radio's names (ui_svc_name_*): placeholders, as the user's own would be; a save writes at once
static char sim_names[UI_NAME_COUNT][17];
static void sim_names_reset(void)
{
	strcpy(sim_names[UI_NAME_RADIO], "Q0TEST");
	strcpy(sim_names[UI_NAME_BOOT1], "Q0TEST");
	strcpy(sim_names[UI_NAME_BOOT2], "Jamie Thompson");
}
void ui_svc_name_get(uint8_t which, char out[17])
{
	strcpy(out, which < UI_NAME_COUNT ? sim_names[which] : "");
}
bool ui_svc_name_set(uint8_t which, const char *text)
{
	if (which >= UI_NAME_COUNT)
		return false;
	strncpy(sim_names[which], text, 16);
	sim_names[which][16] = '\0';
	sim_rec.codeplug_writes++;
	return true;
}
void ui_svc_boot_text(char line1[17], char line2[17])
{
	strcpy(line1, sim_names[UI_NAME_BOOT1]);
	strcpy(line2, sim_names[UI_NAME_BOOT2]);
}
// Zone sharing (ui_svc.h): one offer of 7 channels, one of them outside the radio's bands, one trunked on a system the
// radio hasn't set up
static struct {
	bool pending, channel;
	uint32_t src, serial;
	unsigned sends, imports;
	bool sent_one;			// the last send: one channel, from this zone and position
	uint16_t sent_zone, sent_pos;
} zs_sim;
static const struct { const char *name; uint32_t hz; bool dmr; bool in_band; bool unavailable; } zs_chans[] = {
	{ "Club rpt", 146760000, false, true, false }, { "Club DMR", 442375000, true, true, false },
	{ "Simplex", 146520000, false, true, false }, { "Club TG 2", 442375000, true, true, false },
	{ "Field day", 446350000, true, true, false }, { "Club 900", 927500000, true, false, false },
	{ "County Fire", 451000000, true, true, true },
};
#define ZS_SIM_CHANNELS	(sizeof zs_chans / sizeof zs_chans[0])
uint8_t ui_svc_zone_send(uint16_t zone, uint16_t pos, bool one, uint32_t dst, bool group, uint8_t *total)
{
	(void)dst; (void)group;
	zs_sim.sends++;
	zs_sim.sent_one = one;
	zs_sim.sent_zone = zone;
	zs_sim.sent_pos = pos;
	if (total != NULL)
		*total = one ? 1 : 16;
	return one ? 1 : 16;
}
bool ui_svc_zone_offer(ui_zone_offer_t *out)
{
	if (!zs_sim.pending)
		return false;
	memset(out, 0, sizeof *out);
	out->channel = zs_sim.channel;
	out->serial = zs_sim.serial;
	out->src = zs_sim.src;
	out->channels = zs_sim.channel ? 1 : (uint8_t)ZS_SIM_CHANNELS;
	out->in_band = zs_sim.channel ? 1 : (uint8_t)(ZS_SIM_CHANNELS - 1);
	out->unavailable = zs_sim.channel ? 0 : 1;
	strcpy(out->name, zs_sim.channel ? "Club rpt" : "Club net");
	strcpy(out->from, contact_name(zs_sim.src, false));
	return true;
}
void ui_svc_zone_offer_open(uint32_t which) { (void)which; }
bool ui_svc_zone_offer_pending(void) { return zs_sim.pending; }
bool ui_svc_zone_offer_channel(uint32_t which, uint16_t i, ui_zone_offer_ch_t *out)
{
	if (!zs_sim.pending || which != zs_sim.serial || i >= (zs_sim.channel ? 1 : ZS_SIM_CHANNELS))
		return false;
	memset(out, 0, sizeof *out);
	strcpy(out->name, zs_chans[i].name);
	out->rx_hz = zs_chans[i].hz;
	out->dmr = zs_chans[i].dmr;
	out->in_band = zs_chans[i].in_band;
	out->unavailable = zs_chans[i].unavailable;
	return true;
}
void ui_svc_zone_offer_reject(uint32_t which)
{
	if (which == zs_sim.serial)
		zs_sim.pending = false;
}
bool ui_svc_zone_offer_import(uint32_t which, uint16_t zone)
{
	(void)zone;
	if (!zs_sim.pending || which != zs_sim.serial)
		return false;
	zs_sim.pending = false;
	zs_sim.imports++;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_ZONE_IMPORTED;
	ev.ok = true;
	strcpy(ev.name, zs_sim.channel ? "Zone 1" : "Club net");
	ev.index = zs_sim.channel ? 1 : (uint16_t)(ZS_SIM_CHANNELS - 1);
	ev.ms = zs_sim.channel ? 0 : 1;
	ui_notify(&ev);
	return true;
}
bool ui_svc_zone_event(uint8_t kind, uint32_t id, ui_event_t *ev) { (void)kind; (void)id; (void)ev; return false; }

bool ui_svc_talk_to(uint32_t id, bool private_call, uint8_t life)
{
	to_selected();
	if (view.vfo && life != UI_TALK_DEFAULT) {
		vfo_talk = id;		// the VFO's own target, kept with it: nothing to write
		vfo_talk_private = private_call;
		default_target();
		changed();
		return true;
	}
	if (life == UI_TALK_DEFAULT) {
		temp_target = 0;
	} else {
		temp_target = id;
		temp_private = private_call;
		if (life == UI_TALK_PERMANENT) {
			sim_rec.codeplug_writes++;
			temp_target = 0;
			for (uint16_t i = 0; i < N_CONTACTS; i++)
				if (contacts[i].id == id && (contacts[i].type == CONTACT_PRIVATE) == private_call)
					ch_saved.contact = view.ch.contact = (uint16_t)(i + 1);
			if (!view.ch.contact || contacts[view.ch.contact - 1].id != id) {
				temp_target = id;	// not in the contacts: stays temporary in this model
			}
		}
	}
	view.dmr.reply_active = false;
	reply_until = 0;
	default_target();
	changed();
	return true;
}
bool ui_svc_save_talk_target(uint32_t id, bool private_call)
{
	return view.vfo && ui_svc_talk_to(id, private_call, UI_TALK_TEMPORARY);	// the VFO has no channel to write
}
void ui_svc_focus_target(uint32_t id, bool private_call)
{
	focus_id = id;
	focus_private = private_call;
	view.dmr.focus_id = id;
	view.dmr.focus_private = id != 0 && private_call;
}
bool ui_svc_dmr_timeslot(uint8_t ts)
{
	retune();
	view.dmr.ts = view.ch.timeslot = ts;
	if (view.vfo) {
		vfo_ts = ts;
		changed();
	} else {
		set_temp(0x20);
	}
	return true;
}
bool ui_svc_dmr_color_code(uint8_t cc)
{
	retune();
	view.dmr.cc = view.dmr.rx_cc = view.ch.color_code = cc;
	if (view.vfo) {
		vfo_cc = cc;
		changed();
	} else {
		set_temp(0x40);
	}
	return true;
}

#if CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF
static void air_quick_changed(void)
{
	retune();
	if (view.vfo)
		changed();
	else
		set_temp(RADIO_TEMP_AIR);
}
#endif

bool ui_svc_air_code(uint32_t code)
{
	to_selected();
#if CONFIG_P25
	if (view.ch.mode == RADIO_MODE_P25) {
		if (code > 0xFFFu || code == P25_NAC_REPEAT_ANY || view.ch.kind == CODEPLUG_KIND_P25_TRUNK)
			return false;
		view.p25.rx_nac = (uint16_t)code;
		if (code != P25_NAC_ANY)
			view.p25.tx_nac = (uint16_t)code;
		air_quick_changed();
		return true;
	}
#endif
#if CONFIG_NXDN
	if (view.ch.mode == RADIO_MODE_NXDN) {
		if (code > RADIO_NXDN_RAN_MAX)
			return false;
		view.nxdn.rx_ran = (uint8_t)code;
		if (code != 0)
			view.nxdn.tx_ran = (uint8_t)code;
		air_quick_changed();
		return true;
	}
#endif
#if CONFIG_YSF
	if (view.ch.mode == RADIO_MODE_YSF) {
		if (code > RADIO_YSF_DGID_USER_MAX)
			return false;
		view.ysf.rx_dgid = view.ysf.tx_dgid = (uint8_t)code;
		air_quick_changed();
		return true;
	}
#endif
	(void)code;
	return false;
}

bool ui_svc_air_target(uint32_t id)
{
	to_selected();
	if (id == 0 || id > 0xFFFFu)
		return false;
#if CONFIG_P25
	if (view.ch.mode == RADIO_MODE_P25) {
		if (view.ch.kind == CODEPLUG_KIND_P25_TRUNK)
			return false;
		view.p25.talk = id;
		view.p25.flags &= (uint8_t)~RADIO_P25_TALK_UNIT;
		air_quick_changed();
		return true;
	}
#endif
#if CONFIG_NXDN
	if (view.ch.mode == RADIO_MODE_NXDN) {
		view.nxdn.talk = (uint16_t)id;
		view.nxdn.flags &= (uint8_t)~RADIO_NXDN_TALK_UNIT;
		air_quick_changed();
		return true;
	}
#endif
	return false;
}

bool ui_svc_ysf_dt(uint8_t dt)
{
#if CONFIG_YSF
	to_selected();
	if (!view.vfo || view.ch.mode != RADIO_MODE_YSF)
		return false;
	view.ysf.tx_dt = dt;
	view.ch.vfo_digital &= (uint8_t)~VFO_DIG_YSF_MASK;
	if (dt == YSF_DT_VOICE_FR)
		view.ysf.flags &= (uint8_t)~RADIO_YSF_NARROW;
	else
		view.ysf.flags |= RADIO_YSF_NARROW;
	return true;
#else
	(void)dt;
	return false;
#endif
}

#if CONFIG_SELCALL
// N2UGS: five-tone SelCall: the settings, and a call keys the radio with the ID shown
static ccir_cfg_t sim_selcall = { "", CCIR_TONE_DEFAULT_MS, CCIR_LEAD_DEFAULT_MS };
void ui_svc_selcall_get(ccir_cfg_t *out) { *out = sim_selcall; }
bool ui_svc_selcall_set(const ccir_cfg_t *c) { sim_selcall = *c; return true; }
bool ui_svc_selcall_call(const char *id, uint32_t rx_hz)
{
	if (!view.ch.sel_ccir || rx_hz != view.ch.rx_hz || !ccir_id_ok(id, true))
		return false;
	view.state = RS_TX;
	sim_rec.tx_count++;
	snprintf(view.dtmf_digits, sizeof view.dtmf_digits, "%s", id);
	changed();
	return true;
}
#endif

#if CONFIG_YSF
// N2UGS: WIRES-X as the UI sees it. A request waits for the node; "wxreply:<state>" answers it (2 linked, 3 not linked)
static radio_ysf_wx_view_t sim_wx;
void ui_svc_ysf_wx_info(radio_ysf_wx_view_t *out) { *out = sim_wx; }
#endif
bool ui_svc_ysf_wx(uint8_t command, uint32_t room, uint32_t rx_hz)
{
#if CONFIG_YSF
	if (view.ch.mode != RADIO_MODE_YSF || rx_hz != view.ch.rx_hz || room > YSF_WX_ID_MAX)
		return false;
	sim_wx.room = command == YSF_WX_LINK ? room : 0;
	sim_wx.state = view.ysf.wx_state = RADIO_WX_WAITING;
	changed();
	return true;
#else
	(void)command; (void)room; (void)rx_hz;
	return false;
#endif
}

bool ui_svc_ysf_destination(const char *dest)
{
#if CONFIG_YSF
	if (dest == NULL || view.ch.mode != RADIO_MODE_YSF)
		return false;
	to_selected();
	strncpy(view.ysf.talk, dest[0] == '\0' ? YSF_CP_DEST_ALL : dest, YSF_CALLSIGN_LEN);
	view.ysf.talk[YSF_CALLSIGN_LEN] = '\0';
	air_quick_changed();
	return true;
#else
	(void)dest;
	return false;
#endif
}

// The VFO's SFR role, as the radio core takes it (radio_sfr_channel): in force in DMR on one frequency
bool ui_svc_vfo_sfr(uint8_t a)
{
	if (!view.vfo)
		return true;	// the radio core refuses it quietly
	bool on = (a & 0x07u) != 0;
	view.ch.sfr_flag1 = on ? 0x02u : 0;
	view.ch.sfr_a = on ? a : 0;
	view.ch.sfr_b = 0;
	bool simplex = view.ch.tx_hz == view.ch.rx_hz || view.ch.tx_hz == 0;
	view.dmr.sfr_role = on && view.ch.mode == RADIO_MODE_DMR && simplex ? (uint8_t)(a & 0x07u) : 0;
	view.dmr.sfr_inbound = (a & 0x20u) != 0;
	changed();
	return true;
}
bool ui_svc_mode(uint8_t mode)
{
	retune();
	view.ch.mode = mode;
	view.dmr.active = mode == RADIO_MODE_DMR;
#if CONFIG_NXDN
	if (mode == RADIO_MODE_NXDN)
		view.nxdn.flags |= RADIO_NXDN_ON;
	else
		view.nxdn.flags &= (uint8_t)~RADIO_NXDN_ON;
#endif
	if (view.vfo) {
		vfo_mode = mode;
		default_target();
		changed();
	} else {
		set_temp(0x80);
	}
	return true;
}
bool ui_svc_vfo_mode(uint8_t mode, uint8_t variant)
{
	if (board.radio == &manual_am_radio) {
		view.vfo_am = view.vfo && mode == RADIO_MODE_FM && variant == VFO_VARIANT_AM;
		view.am = view.vfo_am;
		view.ch.rx_only = view.vfo_am;
	}
	if (mode == RADIO_MODE_NXDN)
		view.ch.vfo_digital = (uint8_t)((view.ch.vfo_digital & ~VFO_DIG_NXDN_MASK) | variant);
	if (mode == RADIO_MODE_YSF)
		view.ch.vfo_digital = (uint8_t)((view.ch.vfo_digital & ~VFO_DIG_YSF_MASK) | (variant << 2));
#if CONFIG_NXDN
	if (mode == RADIO_MODE_NXDN)
		view.nxdn.flags = variant == VFO_VARIANT_SECOND ? RADIO_NXDN_9600 : 0;
#endif
#if CONFIG_YSF
	if (mode == RADIO_MODE_YSF)
		view.ysf.flags = (variant == VFO_VARIANT_DEFAULT ? view.ysf.tx_dt != YSF_DT_VOICE_FR :
				  variant == VFO_VARIANT_SECOND) ? RADIO_YSF_NARROW : 0;
#endif
	return ui_svc_mode(mode);
}
#if CONFIG_AIR_AES
bool ui_svc_vfo_aes(uint8_t mode, int32_t kid)
{
	if (!view.vfo || mode != view.ch.mode)
		return false;
	if (mode == RADIO_MODE_DMR) {
		view.ch.dmr_privacy_key = kid < 0 ? 0 : (uint8_t)kid;
		view.ch.vfo_digital &= (uint8_t)~(VFO_DIG_DMR_OFF | VFO_DIG_DMR_AES128);
		if (kid == -1)
			view.ch.vfo_digital |= VFO_DIG_DMR_OFF;
		else if (kid >= VFO_DMR_AES128_ID_BASE)
			view.ch.vfo_digital |= VFO_DIG_DMR_AES128;
	} else if (mode == RADIO_MODE_P25) {
		view.ch.vfo_digital &= ~VFO_DIG_P25_AES;
		if (kid >= 0) {
			view.ch.vfo_digital |= VFO_DIG_P25_AES;
			view.ch.vfo_p25_kid = (uint16_t)kid;
		}
	} else if (mode == RADIO_MODE_NXDN) {
		view.ch.vfo_nxdn_key = (uint8_t)(kid + 1);
	} else {
		return false;
	}
	changed();
	return true;
}
#endif
bool ui_svc_hear_all(bool on)
{
	to_selected();
	view.dmr.hear_all_latch = on;
	view.dmr.hear_all = on || view.monitor;
	changed();
	return true;
}
bool ui_svc_privacy(bool on)
{
	view.dmr.privacy = on && view.dmr.active;
	view.dmr.tx_privacy = view.dmr.privacy ? RDMR_PRIVACY_BASIC : RDMR_PRIVACY_NONE;
	changed();
	return view.dmr.privacy == on;
}
bool ui_svc_monitor(bool on) { view.monitor = on; changed(); return true; }
bool ui_svc_vox(bool on)
{
	view.vox_on = on && view.ch.mode == RADIO_MODE_FM;
	changed();
	return true;
}
bool ui_svc_save_channel(void)
{
	if (sim_hold())
		return sim_held;
	sim_rec.codeplug_writes++;
	ch_saved = view.ch;
	view.temp = 0;
	view.temporary = false;
	changed();
	return true;
}
static uint8_t sim_scan_show = UI_SCAN_SHOW_DEFAULT;
uint8_t ui_svc_w2_scan_show(void) { return sim_scan_show; }
static uint16_t sim_scan_from;	// the zone position the scan started from
bool ui_svc_scan_end(void)	// as RSCAN_END: back there while searching, else on the channel that holds the scan
{
	if (view.scan == 1 && view.scan_phase < 2) {
		view.zone_pos = sim_scan_from;
		load_channel();
	}
	return ui_svc_scan(false);
}
bool ui_svc_scan(bool on)
{
	ui_app_scan_view(&view);	// as ui.c does with each view: the channel a scan starts from
	view.scan_phase = 0;
	if (on)
		sim_scan_from = view.zone_pos;
	view.scan = on ? (view.vfo ? 2 : 1) : 0;	// scan_kind_t: zone, VFO
	changed();
	return true;
}
// Roaming as the radio core does it, without sites to search: roam now "moves" at once
bool ui_svc_roam(uint8_t cmd)
{
#if CONFIG_DMR_ROAMING
	radio_roam_view_t *r = &view.roam;
	switch (cmd) {
	case RROAM_ZONE_OFF: r->zone_on = false; break;
	case RROAM_ZONE_ON: r->zone_on = true; break;
	case RROAM_ZONE_TOGGLE: r->zone_on = !r->zone_on; break;
	case RROAM_NOW:
		if (r->state != RROAM_STATE_OFF) {
			r->searches++;
			r->roams++;
			r->state = RROAM_STATE_WATCH;
		}
		break;
	case RROAM_LOCK: if (r->state != RROAM_STATE_OFF) r->state = RROAM_STATE_LOCKED; break;
	case RROAM_UNLOCK: if (r->state == RROAM_STATE_LOCKED) r->state = RROAM_STATE_WATCH; break;
	default: break;
	}
	if (!r->zone_on || view.vfo) {
		r->state = RROAM_STATE_OFF;
		r->sites = 0;
	} else if (r->state == RROAM_STATE_OFF) {
		r->state = RROAM_STATE_WATCH;
		r->sites = 3;
		r->rssi_dbm = -92;
	}
	changed();
	return true;
#else
	return false;
#endif
}
static void (*beep_hook)(uint8_t beep, uint32_t now_ms);
void sim_set_beep_hook(void (*hook)(uint8_t beep, uint32_t now_ms)) { beep_hook = hook; }
void ui_svc_beep(uint8_t beep)
{
	sim_rec.beeps++;
	sim_rec.last_beep = beep;
	if (beep_hook != NULL)
		beep_hook(beep, now_ms);
}
void ui_svc_vibrate(uint8_t vibe) { sim_rec.vibes++; sim_rec.last_vibe = vibe; }
static bool ptt_blocked;	// ui_svc_ptt_block: the input layer keeps PTT presses from the radio
void ui_svc_ptt_block(bool blocked) { ptt_blocked = blocked; }
void ui_svc_volume_hold(bool hold) { vol_held = hold; }
void ui_svc_apply(uint8_t id, int32_t value)
{
	if (id == UI_SET_LONG_PRESS_MS)
		sim_rec.long_press_ms = (uint32_t)value;
	else if (id == UI_SET_TOT_S)
		sim_rec.tot_s = (uint32_t)value;
	else if (id == UI_SET_BACKLIGHT_S)
		sim_rec.backlight_s = value;
	else if (id == UI_SET_VFO_STEP) {
		sim_step = value;
		changed();
	} else if (id == UI_SET_BCAST_STEP)
		changed();
	else if (id == UI_SET_RX_EXT)
		rx_ext_on = value != 0;
	else if (id == UI_SET_VFO_SCAN_LOW || id == UI_SET_VFO_SCAN_HIGH)
		sim_late[id - UI_SET_RAM_COUNT] = value;
}
bool ui_svc_scan_skip(void) { radio_req_channel_step(1); return true; }
// Dual watch as the radio core does it with a receiver per channel: the view stays on the selected channel (the
// keys act on it); `tune:a` / `tune:b` move it to a channel, as the alternating receiver does when a call holds it
// Each channel keeps its changes for now while the receiver is on the other (as radio_sm.c's dual_keep)
static uint8_t sim_at = 0xFF;		// the pane the receiver is on
static radio_view_t sim_keep[2];
static uint32_t sim_keep_target[2];
static bool sim_keep_ok[2];
static bool sim_same(const ui_dual_ref_t *a, const ui_dual_ref_t *b)
{
	return a->vfo == b->vfo && a->pos == b->pos && (a->vfo || a->zone == b->zone);
}
bool ui_svc_dual_get(ui_dual_ref_t ref[2], uint8_t *sel)
{
	if (view.scan != 3)
		return false;
	ref[0] = sim_dual[0];
	ref[1] = sim_dual[1];
	*sel = sim_sel;
	return true;
}
bool ui_svc_dual_ok(const ui_dual_ref_t *ref)	// as ui_svc_radio.c: a trunked channel follows its system
{
	zone_t z;
	channel_t c;
	return ref->vfo || (codeplug_zone(ref->zone, &z) && ref->pos < z.count && codeplug_channel(z.channels[ref->pos], &c) &&
			    c.kind != CODEPLUG_KIND_P25_TRUNK && c.kind != CODEPLUG_KIND_DMR_TRUNK);
}
bool ui_svc_dual(const ui_dual_ref_t ref[2], uint8_t sel)
{
	if (ref == NULL) {
		if (view.scan == 3)
			sim_tune(sim_sel);	// the radio stops on the selected channel
		view.scan = 0;
		sim_keep_ok[0] = sim_keep_ok[1] = false;
		changed();
		return true;
	}
	for (int i = 0; i < 2; i++) {
		if (!ref[i].vfo) {
			zone_t z;
			if (!codeplug_zone(ref[i].zone, &z) || ref[i].pos >= z.count)
				return false;
			if (!ui_svc_dual_ok(&ref[i]))
				return false;
		}
		if (!sim_same(&sim_dual[i], &ref[i]))
			sim_keep_ok[i] = false;
	}
	sim_dual[0] = ref[0];
	sim_dual[1] = ref[1];
	sim_sel = sel;
	view.dual_sel = sel;
	// As the radio core: the receiver stays where it is when that is one of the two (a new selection alone never
	// retunes), else it tunes the selected one
	ui_dual_ref_t here = { view.vfo, view.zone_index, view.vfo ? view.vfo_index : view.zone_pos };
	if (sim_same(&here, &ref[sel]))
		sim_at = sel;
	else if (sim_same(&here, &ref[!sel]))
		sim_at = (uint8_t)!sel;
	else
		sim_tune(sel);
	view.scan = 3;	// SCAN_DUAL
	changed();
	return true;
}
// The selected channel for a request that acts on it (power, squelch, the monitor, a talk target), as the radio core
static void to_selected(void)
{
	if (view.scan == 3 && sim_at != sim_sel)
		sim_tune(sim_sel);
}
static void sim_tune(int pane)
{
	const ui_dual_ref_t *r = &sim_dual[pane];
	if (sim_at < 2 && view.scan == 3) {
		sim_keep[sim_at] = view;
		sim_keep_target[sim_at] = temp_target;
		sim_keep_ok[sim_at] = true;
	}
	sim_at = (uint8_t)pane;
	if (r->vfo) {
		sim_vfo_use((uint8_t)r->pos);
		sim_vfo(true);
	} else {
		view.vfo = false;
		view.zone_index = r->zone;
		view.zone_pos = r->pos;
		load_channel();
	}
	if (sim_keep_ok[pane]) {
		const radio_view_t *k = &sim_keep[pane];
		view.ch = k->ch;
		view.power = k->power;
		view.squelch = k->squelch;
		view.temp = k->temp;
		view.temporary = k->temporary;
		view.dmr.hear_all_latch = k->dmr.hear_all_latch;
		temp_target = sim_keep_target[pane];
		default_target();
		changed();
	}
}
// receivers:2 makes the radio one with a receiver per dual watch channel; rxa: / rxb: then start a call on A's or
// B's own receiver (the first call is the one heard), rxaend / rxbend end it
static uint8_t sim_receivers = 1;
static ui_dual_rx_t sim_drx[2];
uint8_t ui_svc_receivers(void) { return sim_receivers; }
bool ui_svc_dual_rx(uint8_t pane, ui_dual_rx_t *out)
{
	if (sim_receivers < 2 || pane > 1)
		return false;
	*out = sim_drx[pane];
	return true;
}
bool ui_svc_vfo_get(uint8_t index, channel_t *out)
{
	sim_vfo_t o;
	if (index != view.vfo_index) {
		o = vfo_other;
	} else {
		sim_vfo_get(&o);
	}
	memset(out, 0, sizeof *out);
	strcpy(out->name, "VFO");
	out->rx_hz = o.rx_hz;
	out->tx_hz = o.tx_hz;
	out->rx_tone = o.rx_tone;
	out->tx_tone = o.tx_tone;
	out->bw = o.bw;
	out->mode = o.mode;
	out->color_code = o.cc;
	out->timeslot = o.ts;
	return true;
}
uint16_t ui_svc_msg_count(void) { return n_inbox; }
uint16_t ui_svc_msg_unread(void)
{
	uint16_t n = 0;
	for (uint16_t i = 0; i < n_inbox; i++)
		n += inbox[i].m.unread;
	return n;
}
bool ui_svc_msg_get(uint16_t i, ui_msg_t *out)
{
	if (i >= n_inbox)
		return false;
	*out = inbox[i].m;
	out->age_ms = now_ms - inbox[i].at;
	return true;
}
void ui_svc_msg_read(uint16_t i) { if (i < n_inbox) inbox[i].m.unread = false; }
bool ui_svc_msg_delete(uint16_t i)
{
	if (i >= n_inbox)
		return false;
	memmove(&inbox[i], &inbox[i + 1], (n_inbox - i - 1u) * sizeof inbox[0]);
	n_inbox--;
	return true;
}
bool ui_svc_msg_send(uint32_t dst, bool group, const char *text)
{
	(void)group;
	sim_rec.messages_sent++;
	strncpy(sim_rec.last_text, text, sizeof sim_rec.last_text - 1);
	sim_rec.tx_id = dst;
	return true;
}
#if CONFIG_M17_PACKET
bool ui_svc_m17_send(const char *to, const char *text)
{
	if (view.ch.mode != RADIO_MODE_M17)
		return false;
	sim_rec.messages_sent++;
	sim_rec.m17_sent++;
	strncpy(sim_rec.last_m17_to, to, sizeof(sim_rec.last_m17_to) - 1);
	strncpy(sim_rec.last_text, text, sizeof(sim_rec.last_text) - 1);
	return true;
}
#endif
bool ui_svc_aprs_send_message(const char *to, const char *text, uint8_t flags)
{
	if (to[0] == '\0')
		return false;
	sim_rec.messages_sent++;
	strncpy(sim_rec.last_aprs_to, to, sizeof(sim_rec.last_aprs_to) - 1);
	strncpy(sim_rec.last_text, text, sizeof(sim_rec.last_text) - 1);
	sim_rec.last_aprs_flags = flags;
	return true;
}
bool ui_svc_radio_check(uint32_t id) { sim_rec.radio_checks++; check_id = id; check_due = now_ms + 800; return true; }
bool ui_svc_call_alert(uint32_t id) { (void)id; sim_rec.call_alerts++; return true; }
// A GPS + BeiDou receiver near Boston with a 3D fix: 9 of 14 satellites used
static const ui_gps_sat_t sim_sats[] = {
	{ UI_GNSS_GPS, 2, 62, 44, 48, true }, { UI_GNSS_GPS, 5, 35, 40, 120, true },
	{ UI_GNSS_GPS, 12, 18, 31, 210, true }, { UI_GNSS_GPS, 15, 74, 47, 300, true },
	{ UI_GNSS_GPS, 18, 8, 18, 330, false }, { UI_GNSS_GPS, 24, 41, 38, 260, true },
	{ UI_GNSS_GPS, 29, 5, 0, 160, false }, { UI_GNSS_BEIDOU, 6, 52, 36, 80, true },
	{ UI_GNSS_BEIDOU, 9, 27, 33, 190, true }, { UI_GNSS_BEIDOU, 16, 13, 22, 20, false },
	{ UI_GNSS_BEIDOU, 23, 66, 42, 140, true }, { UI_GNSS_BEIDOU, 35, 30, 29, 240, true },
	{ UI_GNSS_GLONASS, 7, 22, 0, 100, false }, { UI_GNSS_GALILEO, 11, 15, 15, 280, false },
};
#define SIM_SATS	(sizeof(sim_sats) / sizeof(sim_sats[0]))

// N2UGS: the APRS Map's tests: our position (pos:lat,lon in degrees x 1e7, or pos:nofix), the map's file (mapfile:path), heard
// stations (aprsst:CALL,lat,lon,TC with TC the symbol's table and code)
static int32_t sim_lat = 423601000, sim_lon = -710589000;
static bool sim_nofix;	// N2UGS: pos:nofix, the receiver without a fix
static bool sim_nosat;	// N2UGS: pos:nosat, no fix and no satellites heard either
#if CONFIG_APRS_MAP
extern void ui_aprs_map_reset(void);
#endif
#if CONFIG_APRS_MAP
static uint8_t *sim_map;
static long sim_map_len;
bool ui_svc_map_read(uint32_t off, void *buf, uint32_t len)
{
	if (sim_map == NULL || (long)off + (long)len > sim_map_len)
		return false;
	memcpy(buf, sim_map + off, len);
	return true;
}
#endif

bool ui_svc_position(ui_position_t *out)
{
	memset(out, 0, sizeof(*out));
	out->fix = !sim_nofix;
	out->sats = sim_nofix ? 0 : 9;
	out->lat_e7 = sim_lat;
	out->lon_e7 = sim_lon;
	out->alt_m = 43;
	out->alt_ok = true;
	out->mode = 3;
	out->in_view = sim_nosat ? 0 : SIM_SATS;
	out->hdop10 = 9;
	out->speed_kmh = 4;
	out->course = 45;
	out->utc_hms = 123519;
	out->utc_date = 231126;
	return true;
}

bool ui_svc_gps_sat(uint8_t i, ui_gps_sat_t *out)
{
	if (i >= SIM_SATS)
		return false;
	*out = sim_sats[i];
	return true;
}
static bool emergency_on;
bool ui_svc_emergency(bool on) { emergency_on = on; return true; }
bool ui_svc_emergency_active(void) { return emergency_on; }
bool ui_svc_factory_reset(void) { return true; }

// The crash log (ui_svc.h): "crash:on" a record from before this start nobody has seen, "crash:ask" / "crash:auto"
// the same with the report's mode and the first contact (USA, TG 3100) as its target. A report goes at once;
// "crashtx:refuse" makes the next sends fail to start (one still going), "crashtx:fail" makes them end failed
enum { CRASH_TX_SIM_OK, CRASH_TX_SIM_REFUSE, CRASH_TX_SIM_FAIL };
static struct { bool have, seen, sent; uint8_t tx, tx_mode; unsigned sends; } crash_sim;
bool ui_svc_crash_get(ui_crash_t *out)
{
	if (!crash_sim.have)
		return false;
	memset(out, 0, sizeof *out);
	out->seen = crash_sim.seen;
	out->sent = crash_sim.sent;
	out->count = 2;
	out->uptime_ms = 754000;
	out->build = 0x34c825a6u;
	strcpy(out->summary, "Fault 3 at 0802C4A9 in radio");
	return true;
}
void ui_svc_crash_seen(void) { crash_sim.seen = true; }
void ui_svc_crash_clear(void) { crash_sim.have = false; }
bool ui_svc_crash_send(void)
{
	if (!crash_sim.have || ui_svc_setting_get(UI_SET_CRASH_CONTACT) <= 0 || crash_sim.tx_mode == CRASH_TX_SIM_REFUSE)
		return false;
	crash_sim.sends++;
	crash_sim.tx = UI_CRASH_TX_QUEUED;
	return true;
}
uint8_t ui_svc_crash_tx_state(void)
{
	if (crash_sim.tx == UI_CRASH_TX_QUEUED) {
		if (crash_sim.tx_mode == CRASH_TX_SIM_FAIL) {
			crash_sim.tx = UI_CRASH_TX_FAILED;
		} else {
			crash_sim.tx = UI_CRASH_TX_OK;
			crash_sim.sent = crash_sim.seen = true;
		}
	}
	return crash_sim.tx;
}

static void add_message(uint32_t src, const char *text)
{
	if (n_inbox == 8)
		n_inbox--;
	memmove(&inbox[1], &inbox[0], n_inbox * sizeof inbox[0]);
	n_inbox++;
	memset(&inbox[0], 0, sizeof inbox[0]);
	inbox[0].m.src = src;
	inbox[0].m.unread = true;
	inbox[0].at = now_ms;
	strcpy(inbox[0].m.name, contact_name(src, false));
	strncpy(inbox[0].m.text, text, UI_MSG_TEXT_MAX);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_MESSAGE;
	ev.id = src;
	ev.index = 0;
	strcpy(ev.name, inbox[0].m.name);
	strncpy(ev.text, text, sizeof ev.text - 1);
	ui_notify(&ev);
}

// ---------------- time, keys, scripts ----------------

static int presses;
static sim_map_t cur_map;
static const char *shot_dir, *shot_prefix;
int sim_presses(void) { return presses; }
void sim_count_reset(void) { presses = 0; }
void sim_set_shot_dir(const char *dir, const char *prefix) { shot_dir = dir; shot_prefix = prefix; }
static void (*tick_hook)(uint32_t now_ms);
void sim_set_tick_hook(void (*hook)(uint32_t now_ms)) { tick_hook = hook; }

static void step(void)
{
	now_ms += TICK_MS;
	if (view.state == RS_TX)
		view.tx_elapsed_ms += TICK_MS;
	if (ptt_up_at && now_ms >= ptt_up_at) {
		ptt_up_at = 0;
		input_event_t ev = { ACT_PTT, GESTURE_UP, 0, false };
		ui_app_key(&ev);
		ptt(false);
	}
	if (view.dmr.reply_active && view.state != RS_TX && reply_until) {
		if (now_ms >= reply_until) {
			view.dmr.reply_active = false;
			reply_until = 0;
			default_target();
			changed();
		} else {
			uint8_t s = (uint8_t)((reply_until - now_ms + 999u) / 1000u);
			if (s != view.dmr.reply_s) {
				view.dmr.reply_s = s;
				changed();
			}
		}
	}
	if (check_due && now_ms >= check_due) {
		check_due = 0;
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_RADIO_CHECK;
		ev.ok = true;
		ev.id = check_id;
		ev.ms = 800;
		strcpy(ev.name, contact_name(check_id, false));
		ui_notify(&ev);
	}
	view.hotspot = hotspot_on;
#if CONFIG_RSSI_GRAPH
	view.rssi_sample_hz = view.ch.rx_hz;
	view.rssi_sample_ms = now_ms;
	view.rssi_sample_dbm = view.rssi_dbm;
#endif
	if (ui_app_tick(&view, now_ms))
		ui_app_draw();
	if (tick_hook != NULL)
		tick_hook(now_ms);
}

static void advance(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += TICK_MS)
		step();
}

#if CONFIG_W2_STYLES
static uint8_t sim_w2_extras;	// w2opt: the W2WFP style extras, until the next reset
#endif

#if CONFIG_TETRA
static void sim_tetra_reset(void);
#endif
void sim_reset(const sim_geom_t *g, sim_map_t map)
{
	sim_lat = 423601000;	// N2UGS: the APRS Map's tests start from the same place, with nothing heard
	sim_lon = -710589000;
	sim_st_n = 0;
	sim_nofix = sim_nosat = false;
#if CONFIG_APRS_MAP
	free(sim_map);		// no map at each reset
	sim_map = NULL;
	sim_map_len = 0;
	ui_aprs_map_reset();
#endif
	gfx_night(0);		// night mode is RAM only: off at power up, so off at each reset
	// The W2WFP keys live in RAM, from the codeplug (w2_ui_keys): absent at each reset
	(void)ui_svc_setting_set(UI_SET_W2_HOME, 0);
#if CONFIG_W2_STYLES
	(void)ui_svc_setting_set(UI_SET_W2_STYLE, 0);
	(void)ui_svc_setting_set(UI_SET_W2_UTC_OFF, 0);
	(void)ui_svc_setting_set(UI_SET_W2_TG, 0);	// N2UGS: w2tg: number and name, the default
	sim_w2_extras = 0;
#endif
	(void)ui_svc_setting_set(UI_SET_GPS, 0);	// N2UGS: gpson: off, as at power up here
	emergency_on = false;
	sim_foreign = sim_held = false;
	disp.width = g->w;
	disp.height = g->h;
	disp.bpp = g->bpp;
	disp.inset_left = disp.inset_right = g->inset;
	disp.inset_top = disp.inset_bottom = g->inset_tb;
	font_aa_on = g->aa;
	font_big_on = g->big;
	worst = false;
	full_contacts = 0;
	full_channels = false;
	layout_reset();
	board.keymap = maps[map].m;
	board.keymap_len = maps[map].n;
	board.side_keys = maps[map].side;
	board.side_key_names = maps[map].names;
	board.side_key_count = maps[map].side_n;
	board.caps = maps[map].caps;
	board.bcast = NULL;
	board.bands = bands;
	board.band_count = sizeof bands / sizeof bands[0];
	board.rx_ext_count = 0;
	board.nfm_rx_band = NULL;
	sim_zone_6m = -1;
	rx_ext_on = false;
	power.supply_mv = NULL;
	// The MD-9600's panel names its QUICK and CONTEXT keys in the hints
	board.quick_label = map == SIM_MAP_P ? "P1" : NULL;
	board.context_label = map == SIM_MAP_P ? "P2" : NULL;
	cur_map = map;
	gfx_init(&disp);
	gfx_invalidate();
	ui_layout_init();
	memset(&view, 0, sizeof view);
	memset(&sim_rec, 0, sizeof sim_rec);
	vfo_mode = RADIO_MODE_FM;	// a fresh VFO
	vfo_cc = vfo_ts = 1;
	vfo_bw = RADIO_BW_25K;
	vfo_rx_hz = vfo_tx_hz = 146520000;
	sim_receivers = 1;
	memset(sim_drx, 0, sizeof sim_drx);
	vfo_rx_tone = vfo_tx_tone = (subtone_t){ TONE_NONE, 0 };
	vfo_talk = 0;
	vfo_talk_private = false;
	vfo_other = (sim_vfo_t){ RADIO_MODE_FM, 1, 1, RADIO_BW_25K, 146520000, 146520000, 0, { TONE_NONE, 0 },
				 { TONE_NONE, 0 }, false };
	view.vfo_step_hz = 12500;
	view.tot_s = 180;
	view.rssi_dbm = -95;
	view.source = CODEPLUG_OPENFW;
	view.dmr.own_id = 9996543;
	view.zone_index = 0;
	view.zone_pos = 2;	// 3 COUNTY DMR
	n_inbox = 0;
	hotspot_on = rx_on = usb_net = usb_up = false;
	board.netif = &sim_netif;
	aprs_sim_reset();
#if CONFIG_DMR_TRUNK
	t3_tagged = false;
	memset(&view.t3, 0, sizeof view.t3);
	t3_dial_digits[0] = t3_cli_digits[0] = 0;
#endif
	n_edits = 0;
#if CONFIG_P25_TRUNK
	sim_p25t_follow = 0;
#endif
	n_ct_edits = 0;
	sim_names_reset();
	sim_cp_serial = 0;
	sim_cp_insert = false;
	sim_cp_deleted = 0;
	sim_scan_show = UI_SCAN_SHOW_DEFAULT;
	memset(sim_zone_size, 0, sizeof sim_zone_size);
	sim_zones_edited = false;
	sim_zn = 0;
	focus_id = 0;
	check_due = 0;
	ptt_up_at = 0;
	battery = 84;
	now_ms = 1000;
	load_channel();
	soft_volume = false;
	view.volume = -1;	// no level passed on yet (power-up)
	view.volume_src = RVOL_KNOB;
	p25_radio = false;
	nxdn_radio = false;
#if CONFIG_NXDN
	dpmr_radio = false;
#endif
#if CONFIG_DSTAR
	dstar_radio = false;
#endif
#if CONFIG_NXDN_SCRAMBLER
	sim_scrambler_key = false;
#endif
#if CONFIG_NXDN
	memset(&view.nxdn, 0, sizeof view.nxdn);
	view.nxdn.flags = RADIO_NXDN_9600;	// the NXDN settings' defaults (radio_nxdn.c): 9600 bit/s, RAN 1, group 1
	view.nxdn.tx_ran = 1;
	view.nxdn.talk = 1;
#endif
#if CONFIG_P25
	memset(&view.p25, 0, sizeof view.p25);
	view.p25.tx_nac = view.p25.rx_nac = 0x293;	// the P25 settings' defaults (radio_p25.c): NAC 293, talk group 1
	view.p25.heard_nac = 0xF7Eu;			// none heard yet (P25_NAC_ANY)
	view.p25.talk = 1;
#endif
#if CONFIG_YSF
	memset(&view.ysf, 0, sizeof view.ysf);
	view.ysf.tx_dt = YSF_DT_VD_MODE2;
	view.ysf.tx_dgid = 42;
	strcpy(view.ysf.talk, "N0CALL");
#endif
	board.radio = NULL;
	ref_trim = false;
	knob_radio = false;
	vol_held = false;
	ui_svc_setting_set(UI_SET_KNOB_WHEN_LOCKED, 1);
	board.hwopts = NULL;
	board.hwopt_count = 0;
	hwopt_val[0] = HWOPT_NONE;
	hwopt_val[1] = 0;
	ui_svc_setting_set(UI_SET_VOLUME, RADIO_VOLUME_DEFAULT);
	ui_svc_setting_set(UI_SET_HINTS, 1);
	ui_svc_setting_set(UI_SET_LARGE_TEXT, 0);
	ui_svc_setting_set(UI_SET_HOME_ZONE, 1);
	ui_svc_setting_set(UI_SET_SCAN_CHANNEL_NUMBER, 1);
	ui_svc_setting_set(UI_SET_HOME_TEXT_COLOR, 0);
	ui_svc_setting_set(UI_SET_HOME_COMPACT_DUAL, 0);
	ui_svc_setting_set(UI_SET_BRIGHTNESS, 100);
	ui_svc_setting_set(UI_SET_TOT_S, 180);
	ui_svc_setting_set(UI_SET_BACKLIGHT_S, 30);
	ui_svc_setting_set(UI_SET_REF_TRIM, 0);
	ui_svc_setting_set(UI_SET_POS_SOURCE, 0);
	ui_svc_setting_set(UI_SET_POS_FIXED_LAT, 0);
	ui_svc_setting_set(UI_SET_POS_FIXED_LON, 0);
	ui_svc_setting_set(UI_SET_POS_DMR_CALLS, 0);
	ui_svc_setting_set(UI_SET_LONG_PRESS_MS, 600);	// settings a flow changes start from their defaults
	ui_svc_setting_set(UI_SET_AUTO_LOCK_S, 0);
	ui_svc_setting_set(UI_SET_ARS_SERVER, 0);
	ui_svc_setting_set(UI_SET_IP_GATEWAY, 0);
	ui_svc_setting_set(UI_SET_PTT_LOCKED, 1);
	for (uint8_t id = UI_SET_CALL_END_TONE; id <= UI_SET_EMERGENCY_TONE; id++) {
		if (id != UI_SET_ZONE_SCAN_DWELL)
			ui_svc_setting_set(id, id != UI_SET_SCAN_TONE);	// scan stop tone off, the other tones on
	}
	ui_svc_setting_set(UI_SET_ZONE_SCAN_DWELL, RADIO_ZONE_SCAN_DWELL_MS);
	ui_svc_setting_set(UI_SET_SCAN_DELAY_MS, 2000);
	ui_svc_apply(UI_SET_VFO_SCAN_LOW, 0);
	ui_svc_apply(UI_SET_VFO_SCAN_HIGH, 0);
	ui_svc_setting_set(UI_SET_DMR_ROGER, 0);
	ui_svc_setting_set(UI_SET_HEAR_ALL_DEFAULT, 0);
	ui_svc_setting_set(UI_SET_NOISE_REDUCTION, 1);
	ui_svc_setting_set(UI_SET_MIC_AGC, 0);
	ui_svc_setting_set(UI_SET_UPDOWN_HOME, 0);
	ui_svc_setting_set(UI_SET_VFO_STEP, 0);
	ui_svc_setting_set(UI_SET_BCAST_STEP, 200);
	sim_step = 0;
	for (uint8_t k = UI_SET_KEY_FIRST; k <= UI_SET_KEY_LAST; k++)
		ui_svc_setting_set(k, 0);	// the side keys as the board has them
	ui_svc_setting_set(UI_SET_AUTO_OFF_MIN, 0);
	ui_svc_setting_set(UI_SET_LOW_BATTERY, 15);
	ui_svc_setting_set(UI_SET_THEME, 0);
	ui_svc_setting_set(UI_SET_ACCENT, 0);
	ui_svc_setting_set(UI_SET_STRIP, 1);
	ui_svc_setting_set(UI_SET_ALIAS_SHOW, 1);
	ui_svc_setting_set(UI_SET_MESSAGE_TONE, 1);
	ui_svc_setting_set(UI_SET_MSG_FORMAT, 2);
	ui_svc_setting_set(UI_SET_VIBRATE, 1);
	ui_svc_setting_set(UI_SET_PRIVACY_TYPE, 0);
	ui_svc_setting_set(UI_SET_PRIVACY_KEY, 0);
	ui_svc_setting_set(UI_SET_ROAM_SURVEY, 1);
	ui_svc_setting_set(UI_SET_ROAM_BEACON_S, 60);
	ui_svc_setting_set(UI_SET_ROAM_BEACON_LEN, 4);
	ui_svc_setting_set(UI_SET_ROAM_PROBE, 0);
	ui_svc_setting_set(UI_SET_CRASH_MODE, UI_CRASH_SEND_OFF);
	ui_svc_setting_set(UI_SET_CRASH_CONTACT, 0);
	// English, or the language UI_LANG names ("es": a gallery in that language, docs/dev/translating.md)
	const char *lang = getenv("UI_LANG");
	ui_svc_setting_set(UI_SET_LANGUAGE, lang != NULL && strlen(lang) == 2 ? (uint8_t)lang[0] << 8 | (uint8_t)lang[1] : 0);
#if CONFIG_DUAL_WATCH
	ui_svc_setting_set(UI_SET_DUAL_TALK_BACK, 0);
	ui_svc_setting_set(UI_SET_DUAL_B, 0);
	memset(sim_dual, 0, sizeof sim_dual);
	sim_at = 0xFF;
	sim_keep_ok[0] = sim_keep_ok[1] = false;
#endif
	memset(&crash_sim, 0, sizeof crash_sim);
	memset(&zs_sim, 0, sizeof zs_sim);
	ptt_blocked = false;
	ui_app_init();
	presses = 0;
	advance(200);
#if CONFIG_TETRA
	sim_tetra_reset();
#endif
}

static const struct { const char *name; uint8_t action; } keys[] = {
	{ "up", ACT_NAV_UP }, { "down", ACT_NAV_DOWN }, { "left", ACT_NAV_LEFT }, { "right", ACT_NAV_RIGHT },
	{ "ok", ACT_SELECT }, { "back", ACT_BACK }, { "quick", ACT_QUICK }, { "ctx", ACT_CONTEXT },
	{ "tt", ACT_TALK_TARGET }, { "mon", ACT_MONITOR }, { "emerg", ACT_EMERGENCY }, { "user1", ACT_USER_1 },
	{ "user2", ACT_USER_2 }, { "user3", ACT_USER_3 }, { "user4", ACT_USER_4 },
	// what a reassigned side key sends (core/input/keyassign.h)
	{ "powerkey", ACT_POWER }, { "zone+", ACT_ZONE_UP }, { "zone-", ACT_ZONE_DOWN }, { "scankey", ACT_SCAN },
	{ "lockkey", ACT_LOCK }, { "cbkey", ACT_CALL_BACK },
	{ "homekey", ACT_HOME_ZONE }, { "copykey", ACT_COPY_VFO },
#if CONFIG_DMR_REPLAY
	{ "replaykey", ACT_DMR_REPLAY },
#endif
	{ "dualkey", ACT_DUAL_WATCH }, { "abkey", ACT_AB },	// dual watch's side key functions
	{ "vfokey", ACT_VFO_TOGGLE },		// a VFO/MR key in the board's key map, or a side key set to VFO/Channel
	{ "labelkey", ACT_TALK_LABEL },
	{ "takey", ACT_TALKAROUND },		// N2UGS: a side key set to Talkaround
	{ "nightkey", ACT_NIGHT },		// W2WFP: a side key set to Night mode
	{ "scanmodekey", ACT_SCAN_MODE },	// W2WFP: a side key set to Scan: list / zone
	{ "brightdarkkey", ACT_BRIGHT_DARK },	// W2WFP: a side key set to Bright / Dark mode
	{ "volkey", ACT_VOLUME },
	{ "0", ACT_DIGIT_0 }, { "1", ACT_DIGIT_1 }, { "2", ACT_DIGIT_2 }, { "3", ACT_DIGIT_3 }, { "4", ACT_DIGIT_4 },
	{ "5", ACT_DIGIT_5 }, { "6", ACT_DIGIT_6 }, { "7", ACT_DIGIT_7 }, { "8", ACT_DIGIT_8 }, { "9", ACT_DIGIT_9 },
};

static bool on_map(uint8_t action, bool lng)
{
	if ((action >= ACT_POWER && action <= ACT_VOLUME) || action == ACT_VFO_TOGGLE || action == ACT_DUAL_WATCH ||
	    action == ACT_AB || action == ACT_TALK_TARGET || action == ACT_TALK_LABEL || action == ACT_DMR_REPLAY ||
	    action == ACT_NIGHT || action == ACT_SCAN_MODE || action == ACT_BRIGHT_DARK || action == ACT_TALKAROUND)
		// any side key can be set to send these; the few-key map has none, but a radio with side keys and no QUICK key
		// is the case the key lock needs on it
		return board.side_key_count != 0 || cur_map == SIM_MAP_F;

	for (int i = 0; i < board.keymap_len; i++) {
		const keymap_entry_t *k = &board.keymap[i];
		if ((!lng && k->short_action == action) || (lng && k->long_action == action))
			return true;
	}
	return false;
}

static bool press(const char *name, bool lng, char *err, size_t len)
{
	if (strcmp(name, "enc+") == 0 || strcmp(name, "enc-") == 0) {
		if (!(board.caps & CAP_ENCODER)) {
			snprintf(err, len, "no encoder on this key map");
			return false;
		}
		input_event_t ev = { ACT_ENC_STEP, GESTURE_DOWN, (int8_t)(name[3] == '+' ? 1 : -1), false };
		presses++;
		ui_app_key(&ev);
		advance(PRESS_MS);
		return true;
	}
	// "sk2": the key itself, whatever the key map gives it (keys[] are actions, which any side key can send)
	if (strcmp(name, "sk2") == 0) {
		for (int i = 0; i < board.keymap_len; i++) {
			const keymap_entry_t *k = &board.keymap[i];
			if (k->bit != K_SK2)
				continue;
			input_event_t ev = { lng ? k->long_action : k->short_action,
					     (uint8_t)(lng ? GESTURE_LONG : GESTURE_PRESS), 0, false };
			presses++;
			advance(lng ? LONG_MS : PRESS_MS / 2);
			ui_app_key(&ev);
			advance(PRESS_MS / 2);
			return true;
		}
		snprintf(err, len, "no SK2 on this key map");
		return false;
	}
	for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		if (strcmp(name, keys[i].name) != 0)
			continue;
		uint8_t a = keys[i].action;
		if (!on_map(a, lng) && !(a == ACT_MONITOR && on_map(a, false))) {
			snprintf(err, len, "no key for %s%s on this key map", lng ? "long " : "", name);
			return false;
		}
		presses++;
		if (a == ACT_MONITOR) {
			input_event_t ev = { ACT_MONITOR, GESTURE_DOWN, 0, false };
			// Keep the firmware's radio -> UI event order; reversing it hides the toast's view inversion.
			radio_req_monitor(true);
			ui_app_key(&ev);
			advance(lng ? LONG_MS : PRESS_MS);
			ev.gesture = GESTURE_UP;
			radio_req_monitor(false);
			ui_app_key(&ev);
			return true;
		}
		input_event_t ev = { a, (uint8_t)(lng ? GESTURE_LONG : GESTURE_PRESS), 0, false };
		advance(lng ? LONG_MS : PRESS_MS / 2);
		ui_app_key(&ev);
		advance(PRESS_MS / 2);
		return true;
	}
	snprintf(err, len, "unknown key %s", name);
	return false;
}

static const char *screen(void)
{
	ui_app_status_t s;
	ui_app_status(&s);
	return s.screen;
}

static bool check(const char *kv, char *err, size_t len)
{
	char key[32], want[64], got[64];
	const char *eq = strchr(kv, '=');
	if (eq == NULL || eq - kv >= (long)sizeof key) {
		snprintf(err, len, "bad expect %s", kv);
		return false;
	}
	memcpy(key, kv, (size_t)(eq - kv));
	key[eq - kv] = 0;
	snprintf(want, sizeof want, "%s", eq + 1);
	for (char *p = want; *p; p++)
		if (*p == '_' && strcmp(key, "showsraw") != 0)
			*p = ' ';
	ui_app_status_t s;
	ui_app_status(&s);
	bool prefix = false;
	if (strcmp(key, "screen") == 0) snprintf(got, sizeof got, "%s", s.screen);
	else if (strcmp(key, "focus") == 0) { snprintf(got, sizeof got, "%s", ui_app_focus_label()); prefix = true; }
	else if (strcmp(key, "zone") == 0) snprintf(got, sizeof got, "%u", view.zone_index);
	else if (strcmp(key, "pos") == 0) snprintf(got, sizeof got, "%u", view.zone_pos + 1u);
	else if (strcmp(key, "vfo") == 0) snprintf(got, sizeof got, "%u", view.vfo);
	else if (strcmp(key, "freq") == 0) snprintf(got, sizeof got, "%u", (unsigned)view.ch.rx_hz);
	else if (strcmp(key, "txfreq") == 0) snprintf(got, sizeof got, "%u", (unsigned)view.ch.tx_hz);
	else if (strcmp(key, "mode") == 0) snprintf(got, sizeof got, "%s", view.ch.mode == RADIO_MODE_DMR ? "dmr" :
								     view.ch.mode == RADIO_MODE_P25 ? "p25" :
								     view.ch.mode == RADIO_MODE_NXDN ? "nxdn" :
								     view.ch.mode == RADIO_MODE_TETRA_TMO ? "tmo" :
								     view.ch.mode == RADIO_MODE_TETRA_DMO ? "dmo" :
								     view.ch.mode == RADIO_MODE_DSTAR ? "dstar" :
								     view.ch.mode == RADIO_MODE_YSF ? "ysf" : "fm");
	else if (strcmp(key, "vfoaes") == 0) snprintf(got, sizeof got, "%ld", (long)ui_vfo_aes_id(&view));
	else if (strcmp(key, "tx") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.tx_count);
	else if (strcmp(key, "txid") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.tx_id);
	else if (strcmp(key, "txpriv") == 0) snprintf(got, sizeof got, "%u", sim_rec.tx_private);
	else if (strcmp(key, "talk") == 0) snprintf(got, sizeof got, "%u", (unsigned)view.dmr.target_id);
	else if (strcmp(key, "vol") == 0) snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get(UI_SET_VOLUME));
	else if (strcmp(key, "locked") == 0) snprintf(got, sizeof got, "%u", s.locked);
	else if (strcmp(key, "volhold") == 0) snprintf(got, sizeof got, "%u", vol_held);
	else if (strcmp(key, "query") == 0) snprintf(got, sizeof got, "%s", s.query);
	else if (strcmp(key, "banner") == 0) { snprintf(got, sizeof got, "%s", s.banner[0] ? s.banner : "none"); prefix = true; }
	else if (strcmp(key, "toast") == 0) { snprintf(got, sizeof got, "%s", s.toast[0] ? s.toast : "none"); prefix = true; }
	else if (strcmp(key, "power") == 0) snprintf(got, sizeof got, "%u", view.power);
	else if (strcmp(key, "sq") == 0) snprintf(got, sizeof got, "%u", view.squelch);
	else if (strcmp(key, "ts") == 0) snprintf(got, sizeof got, "%u", view.dmr.ts);
	else if (strcmp(key, "cc") == 0) snprintf(got, sizeof got, "%u", view.dmr.cc);
	else if (strcmp(key, "aircode") == 0) {
		uint32_t code = 0;
		bool hex = false;
#if CONFIG_P25
		if (view.ch.mode == RADIO_MODE_P25) { code = view.p25.rx_nac; hex = true; }
#endif
#if CONFIG_NXDN
		if (view.ch.mode == RADIO_MODE_NXDN) code = view.nxdn.rx_ran;
#endif
#if CONFIG_YSF
		if (view.ch.mode == RADIO_MODE_YSF) code = view.ysf.rx_dgid;
#endif
		snprintf(got, sizeof got, hex ? "%03X" : "%u", (unsigned)code);
	}
	else if (strcmp(key, "airtalk") == 0) {
		uint32_t id = 0;
#if CONFIG_P25
		if (view.ch.mode == RADIO_MODE_P25) id = view.p25.talk;
#endif
#if CONFIG_NXDN
		if (view.ch.mode == RADIO_MODE_NXDN) id = view.nxdn.talk;
#endif
		snprintf(got, sizeof got, "%u", (unsigned)id);
	}
	else if (strcmp(key, "airdest") == 0) {
#if CONFIG_YSF
		snprintf(got, sizeof got, "%s", view.ysf.talk);
#else
		got[0] = 0;
#endif
	}
	else if (strcmp(key, "talkaround") == 0) snprintf(got, sizeof got, "%u", view.talkaround);
	else if (strcmp(key, "temporary") == 0) snprintf(got, sizeof got, "%u", view.temporary);
	else if (strcmp(key, "writes") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.codeplug_writes);
#if CONFIG_P25_TRUNK
	else if (strcmp(key, "saved_follow_all") == 0 || strcmp(key, "saved41_follow_all") == 0) {
		// N2UGS: channel 3's (or the new channel 41's) "follow every group" as last saved
		const ui_air_conv_t *a = sim_air(key[5] == '4' ? 41 : 3);
		snprintf(got, sizeof got, "%s", a == NULL ? "none" : a->p25t.follow_all ? "1" : "0");
	}
#endif
#if CONFIG_NXDN_SCRAMBLER
	else if (strcmp(key, "saved_scrambler_id") == 0) {
		const ui_air_conv_t *saved = sim_air(41);
		const channel_t *c = sim_edit(41);
		int id = c != NULL && c->kind == CODEPLUG_KIND_NXDN_SCRAMBLER && saved != NULL && saved->nxdn.scramble ?
			 saved->nxdn.kid : -1;
		snprintf(got, sizeof got, "%d", id);
	}
#endif
	else if (strcmp(key, "saved_kind") == 0) {
		snprintf(got, sizeof got, "%u", n_edits ? (unsigned)sim_edits[n_edits - 1].ch.kind : 0u);
	}
	else if (strcmp(key, "saved_rxonly_hz") == 0) {
		const channel_t *saved = n_edits ? &sim_edits[n_edits - 1].ch : NULL;
		snprintf(got, sizeof got, "%u", saved != NULL && saved->rx_only ? (unsigned)saved->rx_hz : 0);
	} else if (strcmp(key, "saved_alias_tx") == 0) {	// the talker alias bits of the channel saved last
		const channel_t *saved = n_edits ? &sim_edits[n_edits - 1].ch : NULL;
		snprintf(got, sizeof got, "%u", saved != NULL ? saved->alias_tx : 0u);
	} else if (strcmp(key, "checks") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.radio_checks);
	else if (strcmp(key, "sent") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.messages_sent);
	else if (strcmp(key, "text") == 0) snprintf(got, sizeof got, "%s", sim_rec.last_text);
	else if (strcmp(key, "aprs_to") == 0) snprintf(got, sizeof got, "%s", sim_rec.last_aprs_to);
	else if (strcmp(key, "m17_to") == 0) snprintf(got, sizeof got, "%s", sim_rec.last_m17_to[0] ? sim_rec.last_m17_to : "ALL");
	else if (strcmp(key, "m17_sent") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.m17_sent);
	else if (strcmp(key, "aprs_flags") == 0) snprintf(got, sizeof got, "%u", sim_rec.last_aprs_flags);
	else if (strcmp(key, "scanning") == 0) snprintf(got, sizeof got, "%u", view.scan != 0 && view.scan != 3);
	// W2WFP: the scan list the strip names, and the priority stop's marker (w2wfp.md 18.6)
	else if (strcmp(key, "scanlist") == 0) {
		const char *sn = ui_svc_scan_list_name(view.scan_list);
		snprintf(got, sizeof got, "%s", sn[0] != '\0' ? sn : "-");
	}
	else if (strcmp(key, "scanpri") == 0) snprintf(got, sizeof got, "%u", view.scan_pri);
#if CONFIG_DUAL_WATCH
	else if (strcmp(key, "dual") == 0) snprintf(got, sizeof got, "%u", ui_st.dual.on && view.scan == 3);
	else if (strcmp(key, "dualtxlock") == 0) snprintf(got, sizeof got, "%u%u",
		ui_st.dual.pane[0].tx_voice_lock, ui_st.dual.pane[1].tx_voice_lock);
	else if (strcmp(key, "dualrxlock") == 0) snprintf(got, sizeof got, "%u%u",
		ui_st.dual.pane[0].rx_voice_lock, ui_st.dual.pane[1].rx_voice_lock);
	else if (strcmp(key, "dualrxblocked") == 0) snprintf(got, sizeof got, "%u%u",
		ui_st.dual.pane[0].rx_privacy_blocked, ui_st.dual.pane[1].rx_privacy_blocked);
	else if (strcmp(key, "azone") == 0) snprintf(got, sizeof got, "%u", sim_dual[0].zone);
	else if (strcmp(key, "apos") == 0) snprintf(got, sizeof got, "%u", sim_dual[0].pos + 1u);
	else if (strcmp(key, "bzone") == 0) snprintf(got, sizeof got, "%u", sim_dual[1].zone);
	else if (strcmp(key, "bvfo") == 0) snprintf(got, sizeof got, "%u", sim_dual[1].vfo);
	else if (strcmp(key, "bpos") == 0) snprintf(got, sizeof got, "%u", sim_dual[1].pos + 1u);
	else if (strcmp(key, "avfo") == 0) snprintf(got, sizeof got, "%u", sim_dual[0].vfo);
	else if (strcmp(key, "bfreq") == 0) snprintf(got, sizeof got, "%u", (unsigned)ui_st.dual.pane[1].rx_hz);
	// What the UI works from (ui_view): in dual watch, the selected channel wherever the receiver is
	else if (strcmp(key, "uipos") == 0) snprintf(got, sizeof got, "%u", ui_view()->zone_pos + 1u);
	else if (strcmp(key, "uitemp") == 0) snprintf(got, sizeof got, "%u", ui_view()->temporary);
	else if (strcmp(key, "entry") == 0) snprintf(got, sizeof got, "%s", ui_st.entry ? ui_st.entry_digits : "none");
	else if (strcmp(key, "sel") == 0) snprintf(got, sizeof got, "%c", ui_st.dual.sel ? 'B' : 'A');
	else if (strcmp(key, "rx") == 0) snprintf(got, sizeof got, "%c", "AB-"[ui_st.dual.rx > 1 ? 2 : ui_st.dual.rx]);
	else if (strcmp(key, "last") == 0) snprintf(got, sizeof got, "%c", "AB-"[ui_st.dual.last > 1 ? 2 : ui_st.dual.last]);
	else if (strcmp(key, "livecaller") == 0) snprintf(got, sizeof got, "%s", ui_st.dual.caller);
	else if (strcmp(key, "histcaller") == 0) snprintf(got, sizeof got, "%s", ui_st.dual.hist[0].caller);
	else if (strcmp(key, "calls") == 0) snprintf(got, sizeof got, "%u", ui_st.dual.calls);
#endif
	else if (strcmp(key, "privacy") == 0) snprintf(got, sizeof got, "%u", view.dmr.privacy);
	else if (strcmp(key, "hearall") == 0) snprintf(got, sizeof got, "%u", view.dmr.hear_all_latch);
	else if (strcmp(key, "vox") == 0) snprintf(got, sizeof got, "%u", view.vox_on);
	else if (strcmp(key, "focusid") == 0) snprintf(got, sizeof got, "%u", (unsigned)view.dmr.focus_id);
#if CONFIG_DMR_TRUNK
	else if (strcmp(key, "dial") == 0) snprintf(got, sizeof got, "%s", t3_dial_digits);
#endif
	else if (strcmp(key, "longpress") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.long_press_ms);
	else if (strcmp(key, "monitor") == 0) snprintf(got, sizeof got, "%u", view.monitor);
	else if (strcmp(key, "beeps") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.beeps);
	else if (strcmp(key, "beep") == 0) snprintf(got, sizeof got, "%u", sim_rec.last_beep);	// ui_beep_t
	else if (strcmp(key, "vibes") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.vibes);
	else if (strcmp(key, "vibe") == 0) snprintf(got, sizeof got, "%u", sim_rec.last_vibe);	// ui_vibe_t
	else if (strcmp(key, "shows") == 0 || strcmp(key, "showsraw") == 0) {	// drawn text contains the value
		got[0] = 0;
		for (int i = 0; i < live_n; i++) {
			if (strstr(live[i].s, want) != NULL) {
				snprintf(got, sizeof got, "%s", want);
				break;
			}
			if (strlen(got) + strlen(live[i].s) + 3 < sizeof got) {	// else what is there, for the message
				strcat(got, "|");
				strcat(got, live[i].s);
			}
		}
	}
	else if (strcmp(key, "markafter") == 0 || strcmp(key, "nomarkafter") == 0 ||
		 strcmp(key, "markbefore") == 0 || strcmp(key, "nomarkbefore") == 0) {
		// Ink within one character cell next to the named text indicates a mark such as an icon.
		bool mark = false;
		bool before = strstr(key, "before") != NULL;
		for (int i = 0; i < live_n; i++) {
			if (strstr(live[i].s, want) == NULL || live[i].s[0] == 0)
				continue;
			int cw = (live[i].x1 - live[i].x0) / (int)strlen(live[i].s);
			color_t paper = gfx_get_pixel(live[i].x0, live[i].y0);
			int start = before ? live[i].x0 - cw : live[i].x1;
			int end = start + cw;
			for (int py = live[i].y0; py < live[i].y1; py++)
				for (int px = start > 0 ? start : 0; px < end && px < gfx_width(); px++)
					mark |= gfx_get_pixel(px, py) != paper;
		}
		snprintf(got, sizeof got, "%s", mark == (key[0] == 'm') ? want : mark ? "a mark next to it" : "nothing next to it");
	}
	else if (strcmp(key, "centered") == 0) {	// a text that contains the value, its middle within a cell of the screen's
		snprintf(got, sizeof got, "not shown");
		for (int i = 0; i < live_n; i++) {
			if (strstr(live[i].s, want) == NULL || live[i].s[0] == 0)
				continue;
			int cw = (live[i].x1 - live[i].x0) / (int)strlen(live[i].s);
			int off = (live[i].x0 + live[i].x1) / 2 - gfx_width() / 2;
			if (off >= -cw && off <= cw) {
				snprintf(got, sizeof got, "%s", want);
				break;
			}
			snprintf(got, sizeof got, "%d px off center", off);
		}
	}
	else if (strcmp(key, "hides") == 0) {	// no text on the screen contains the value
		snprintf(got, sizeof got, "%s", want);
		for (int i = 0; i < live_n; i++)
			if (strstr(live[i].s, want) != NULL)
				snprintf(got, sizeof got, "shown in \"%s\"", live[i].s);
	}
	else if (strcmp(key, "volbar_at") == 0) snprintf(got, sizeof got, "%s", s.volbar_top ? "top" : "bottom");
	else if (strcmp(key, "volbar") == 0) snprintf(got, sizeof got, "%d", s.volbar);	// the knob's bar, -1 = none
	else if (strcmp(key, "pttblock") == 0) snprintf(got, sizeof got, "%u", ptt_blocked);
	else if (strcmp(key, "poweroff") == 0) snprintf(got, sizeof got, "%u", ui_app_power_off_due());
	else if (strcmp(key, "softoff") == 0) snprintf(got, sizeof got, "%u", ui_app_soft_off());
	else if (strcmp(key, "wake") == 0) snprintf(got, sizeof got, "%u", ui_app_take_wake());	// the backlight asked for
	else if (strncmp(key, "set", 3) == 0 && key[3] >= '0' && key[3] <= '9')	// set<N>: ui_setting_t N's value
		snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get((uint8_t)atoi(key + 3)));
	else if (strcmp(key, "radio_tot") == 0) snprintf(got, sizeof got, "%u", (unsigned)sim_rec.tot_s);
	else if (strcmp(key, "radio_backlight") == 0) snprintf(got, sizeof got, "%ld", (long)sim_rec.backlight_s);
	else if (strcmp(key, "count") == 0) snprintf(got, sizeof got, "%u", s.count);
	else if (strcmp(key, "depth") == 0) snprintf(got, sizeof got, "%u", s.depth);
	else if (strcmp(key, "hotspot") == 0) snprintf(got, sizeof got, "%u", hotspot_on);
	else if (strcmp(key, "usbnet") == 0) snprintf(got, sizeof got, "%u", usb_net);
	else if (strcmp(key, "aprs_sent") == 0) snprintf(got, sizeof got, "%u", (unsigned)aprs_sim.sent);
	else if (strcmp(key, "zs_sends") == 0) snprintf(got, sizeof got, "%u", zs_sim.sends);
	else if (strcmp(key, "zs_one") == 0) snprintf(got, sizeof got, "%u", zs_sim.sent_one);
	else if (strcmp(key, "zs_zone") == 0) snprintf(got, sizeof got, "%u", zs_sim.sent_zone);
	else if (strcmp(key, "zs_pos") == 0) snprintf(got, sizeof got, "%u", zs_sim.sent_pos);
	else if (strcmp(key, "crash_sends") == 0) snprintf(got, sizeof got, "%u", crash_sim.sends);
	else if (strcmp(key, "crash_seen") == 0) snprintf(got, sizeof got, "%u", crash_sim.seen);
	else if (strcmp(key, "crash_have") == 0) snprintf(got, sizeof got, "%u", crash_sim.have);
	else if (strcmp(key, "aprs_auto") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.tx_on);
	else if (strcmp(key, "aprs_region") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.region);
	else if (strcmp(key, "aprs_interval") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.interval_s);
	else if (strcmp(key, "aprs_smart") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.smart);
	else if (strcmp(key, "aprs_via") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.via);
	else if (strcmp(key, "pos_source") == 0) snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get(UI_SET_POS_SOURCE));
	else if (strcmp(key, "aprs_power") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.power);
	else if (strcmp(key, "aprs_path") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.path);
	else if (strcmp(key, "aprs_ssid") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.ssid);
	else if (strcmp(key, "pos_lat") == 0) snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get(UI_SET_POS_FIXED_LAT));
	else if (strcmp(key, "pos_lon") == 0) snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get(UI_SET_POS_FIXED_LON));
	else if (strcmp(key, "pos_dmrgps") == 0) snprintf(got, sizeof got, "%d", (int)ui_svc_setting_get(UI_SET_POS_DMR_CALLS));
	else if (strcmp(key, "aprs_kiss") == 0) snprintf(got, sizeof got, "%u", aprs_sim.cfg.kiss);
#if CONFIG_DMR_ROAMING
	else if (strcmp(key, "roam") == 0) snprintf(got, sizeof got, "%u", view.roam.state);	// RROAM_STATE_*
	else if (strcmp(key, "roamzone") == 0) snprintf(got, sizeof got, "%u", view.roam.zone_on);
	else if (strcmp(key, "roams") == 0) snprintf(got, sizeof got, "%u", (unsigned)view.roam.roams);
#endif
	else {
		snprintf(err, len, "unknown expect key %s", key);
		return false;
	}
	bool ok = strcmp(want, "*") == 0 || (prefix ? strncmp(got, want, strlen(want)) == 0 : strcmp(got, want) == 0);
	if (!ok)
		snprintf(err, len, "expected %s=%s, got %s (screen %s)", key, want, got, s.screen);
	return ok;
}

// W2WFP: the channels' "hide talkgroup" bit (the w2hidetg token: all of them)
static bool sim_w2_hide_tg;
bool ui_svc_w2_hide_tg(uint16_t channel) { (void)channel; return sim_w2_hide_tg; }
#if CONFIG_W2_STYLES
uint8_t ui_svc_w2_style_extras(void) { return sim_w2_extras; }
#endif

#if CONFIG_FIRE_TONES
bool ui_svc_fire_latched(void) { return view.fire.latched; }
void ui_svc_fire_reset(void)
{
	view.fire.latched = false;
	view.fire.mute = RADIO_FIRE_MUTE_WAIT;
	ui_dirty();
}
#endif

static bool run_token(char *t, char *err, size_t len)
{
	char *arg = strchr(t, ':');
	if (arg != NULL)
		*arg++ = 0;
#if CONFIG_RSSI_GRAPH
	if (arg != NULL && strcmp(t, "rssi") == 0) {
		view.rssi_dbm = (int16_t)atoi(arg);
		advance(100);
		return true;
	}
#endif
	if (strcmp(t, "long") == 0)
		return press(arg, true, err, len);
	if (strcmp(t, "ptt") == 0) {
		uint32_t ms = arg != NULL ? (uint32_t)atoi(arg) : 1000u;
		if (!on_map(ACT_PTT, false)) {
			snprintf(err, len, "no PTT");
			return false;
		}
		presses++;
		input_event_t ev = { ACT_PTT, GESTURE_DOWN, 0, false };
		ui_app_key(&ev);
		if (!ptt_blocked)
			ptt(true);
		ptt_up_at = now_ms + ms;
		advance(ms + TICK_MS);
		return true;
	}
#if CONFIG_MONITOR_SCAN
	if (strcmp(t, "monhit") == 0 && arg != NULL) {
		radio_monitor_view_t *m = &view.monitor_scan;
		if (m->state == MC_OFF || strtoul(arg, NULL, 10) != m->hz)
			return false;
		m->state = MC_HELD;
		m->mode = MC_DMR;
		m->rssi_dbm = -56;
		m->tg = 3100;
		m->cc = 0;
		m->ts = 2;
		changed();
		advance(100);
		return true;
	}
#endif
#if CONFIG_CW
	if (strcmp(t, "cwdecoded") == 0 && arg != NULL) {
		if (!view.cw.active)
			return false;
		strncpy(view.cw.text, arg, sizeof view.cw.text - 1u);
		view.cw.text[sizeof view.cw.text - 1u] = 0;
		changed();
		advance(100);
		return true;
	}
#endif
	if (strcmp(t, "pttdown") == 0) {	// PTT held until pttup (for a look at the TX screen)
		presses++;
		input_event_t ev = { ACT_PTT, GESTURE_DOWN, 0, false };
		ui_app_key(&ev);
		if (!ptt_blocked)
			ptt(true);
		advance(1500);
		return true;
	}
	if (strcmp(t, "datatx") == 0 || strcmp(t, "dataend") == 0) {	// the DMR stack sends a data burst list without PTT
		bool on = t[4] == 't';
		view.state = on ? RS_TX : RS_IDLE;
		view.dmr.state = on ? RDMR_TX_DATA : RDMR_IDLE;
		view.tx_elapsed_ms = 0;
		changed();
		advance(1500);
		return true;
	}
	if (strcmp(t, "aprstx") == 0 || strcmp(t, "aprsend") == 0) {
		bool on = strcmp(t, "aprstx") == 0;
		view.state = on ? RS_TX : RS_IDLE;
		view.aprs_tx = on;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "dtmf") == 0 && arg != NULL) {
		const char *d = arg;
		size_t n = strlen(d);
		if (n > RADIO_DTMF_SHOWN)
			d += n - RADIO_DTMF_SHOWN;	// the newest, as the radio core keeps them
		snprintf(view.dtmf_digits, sizeof view.dtmf_digits, "%s", d);
		view.dtmf_sent = (uint16_t)(view.dtmf_sent + n);
		changed();
		advance(200);
		return true;
	}
#if CONFIG_SELCALL
	// a five-tone SelCall channel (N2UGS), muted until called: idle, wait (a carrier, not called), called (our ID heard),
	// other (another radio's call heard while idle)
	if (strcmp(t, "selcall") == 0 && arg != NULL) {
		view.ch.mode = RADIO_MODE_FM;
		strcpy(view.ch.name, "Station");
		view.ch.rx_hz = view.ch.tx_hz = 467425000;
		view.ch.ani_type = CODEPLUG_ANI_CCIR;
		view.ch.ani_id = CODEPLUG_DTMF_SELCALL;
		view.ch.ani_opts = CODEPLUG_ANI_DECODE;
		codeplug_dtmf_sync(&view.ch);
		bool called = strcmp(arg, "called") == 0;
		memset(&view.dtmf_rx, 0, sizeof view.dtmf_rx);
		view.dtmf_rx.selcall = true;
		view.dtmf_rx.selcall_open = called;
		view.state = called || strcmp(arg, "wait") == 0 ? RS_RX : RS_IDLE;
		if (called || strcmp(arg, "other") == 0) {
			strcpy(view.dtmf_rx.text, called ? "12345" : "54321");
			view.dtmf_rx.last_ms = now_ms > 2500 ? now_ms - 2500 : 1;
			view.dtmf_rx.channel = view.vfo ? 0 : view.channel_number;
			view.dtmf_rx.event = called ? RADIO_DTMF_EV_SELCALL : RADIO_DTMF_EV_STRING;
			view.dtmf_rx.seq++;
		}
		changed();
		advance(TICK_MS);
		return true;
	}
#endif
#if CONFIG_MDC1200
	// an FM channel that decodes MDC-1200 IDs: idle (unit 0644 heard 2 s ago), rx (its ID heard in this reception),
	// quiet (nothing heard yet), end (the reception with the ID ends)
	if (strcmp(t, "mdc") == 0 && arg != NULL && strcmp(arg, "end") == 0) {
		// end: the reception with the ID ends as end_reception does (the caller cleared, last_source kept)
		view.state = RS_IDLE;
		view.mdc.source = 0;
		view.mdc.name[0] = '\0';
		view.last_rx_ms = now_ms;
		changed();
		advance(TICK_MS);
		return true;
	}
	if (strcmp(t, "mdc") == 0 && arg != NULL) {
		view.ch.mode = RADIO_MODE_FM;
		strcpy(view.ch.name, "Dispatch");
		view.ch.rx_hz = view.ch.tx_hz = 155475000;
		view.ch.ani_type = CODEPLUG_ANI_MDC1200;
		view.ch.ani_opts = CODEPLUG_ANI_DECODE;
		memset(&view.mdc, 0, sizeof(view.mdc));
		view.state = RS_IDLE;
		if (strcmp(arg, "quiet") != 0) {
			view.mdc.last_source = 0x0644;
			view.mdc.last_ms = now_ms > 2500 ? now_ms - 2500 : 1;
		}
		if (strcmp(arg, "rx") == 0) {
			view.state = RS_RX;
			view.rssi_dbm = -82;
			view.mdc.source = 0x0644;
		}
		ui_dirty();
		advance(TICK_MS);
		return true;
	}
#endif
#if CONFIG_FIRE_TONES
	// fire tones (N2UGS) on a watched FM channel: page (ENGINE 1 paged now: the banner), idle (paged 3 min ago, the
	// banner gone), quiet (nothing heard), mute (muted until paged, a carrier heard), latch (page, the speaker open
	// until reset, a carrier heard)
	if (strcmp(t, "fire") == 0 && arg != NULL) {
		view.ch.mode = RADIO_MODE_FM;
		strcpy(view.ch.name, "Fire Disp");
		view.ch.rx_hz = view.ch.tx_hz = 154430000;
		view.vfo = false;
		if (view.channel_number == 0)
			view.channel_number = 1;
		view.state = RS_IDLE;
		memset(&view.fire, 0, sizeof(view.fire));
		if (strcmp(arg, "mute") == 0 || strcmp(arg, "latch") == 0) {
			view.state = RS_RX;
			view.fire.latched = arg[0] == 'l';
			view.fire.mute = view.fire.latched ? RADIO_FIRE_MUTE_OPEN : RADIO_FIRE_MUTE_WAIT;
		}
		if (strcmp(arg, "quiet") != 0 && strcmp(arg, "mute") != 0) {
			strcpy(view.fire.name, "ENGINE 1");
			view.fire.channel = view.channel_number;
			view.fire.last_ms = now_ms;
			view.fire.seq = (uint16_t)(fire_seq_sim += 1);
		}
		ui_dirty();
		advance(TICK_MS);
		if (strcmp(arg, "idle") == 0) {
			input_event_t ev = { ACT_BACK, GESTURE_PRESS, 0, false };
			ui_app_key(&ev);
			view.fire.last_ms = now_ms > 180000 ? now_ms - 180000 : 1;
			now_ms += 180000;
			view.fire.last_ms = now_ms - 180000;
			advance(TICK_MS);
		}
		return true;
	}
#endif
	if (strcmp(t, "pttup") == 0) {
		input_event_t ev = { ACT_PTT, GESTURE_UP, 0, false };
		ui_app_key(&ev);
		ptt(false);
		advance(200);
		return true;
	}
	if (strcmp(t, "timeout") == 0) {	// the TX timeout cuts the transmission off while PTT is still held
		if (view.state == RS_TX) {
			view.state = RS_TX_DENIED;
			view.tx_deny = TXDENY_TIMEOUT;
			view.dmr.state = RDMR_IDLE;
			changed();
		}
		advance(200);
		return true;
	}
	if (strcmp(t, "autolock") == 0 && arg != NULL) {	// Settings > Keys > Auto lock
		int32_t sec = atoi(arg);
		ui_svc_setting_set(UI_SET_AUTO_LOCK_S, sec);
		ui_apply_setting(UI_SET_AUTO_LOCK_S, sec);
		advance(200);
		return true;
	}
	if (strcmp(t, "hints") == 0 && arg != NULL) {	// Settings > Display > Hint row
		bool on = strcmp(arg, "on") == 0;
		if (!on && strcmp(arg, "off") != 0) {
			snprintf(err, len, "hints: expected on or off, got %s", arg);
			return false;
		}
		ui_svc_setting_set(UI_SET_HINTS, on);
		ui_apply_setting(UI_SET_HINTS, on);
		advance(200);
		return true;
	}
	if (strcmp(t, "pttlocked") == 0 && arg != NULL) {	// Settings > Key lock > PTT when locked
		bool on = strcmp(arg, "on") == 0;
		if (!on && strcmp(arg, "off") != 0) {
			snprintf(err, len, "pttlocked: expected on or off, got %s", arg);
			return false;
		}
		ui_svc_setting_set(UI_SET_PTT_LOCKED, on);
		ui_apply_setting(UI_SET_PTT_LOCKED, on);
		advance(200);
		return true;
	}
	if (strcmp(t, "autotx") == 0) {		// the radio keys by itself (an APRS beacon): TX without a PTT event
		ptt(true);
		advance(500);
		return true;
	}
	if (strcmp(t, "autotxend") == 0) {
		ptt(false);
		advance(200);
		return true;
	}
	if (strcmp(t, "mondown") == 0 || strcmp(t, "monup") == 0) {	// the monitor key held, as `mon` sends it
		bool down = t[3] == 'd';
		if (down)
			presses++;
		input_event_t ev = { ACT_MONITOR, down ? GESTURE_DOWN : GESTURE_UP, 0, false };
		radio_req_monitor(down);
		ui_app_key(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "wait") == 0) {
		advance(arg != NULL ? (uint32_t)atoi(arg) : 1000u);
		return true;
	}
	if (strcmp(t, "rx") == 0 || strcmp(t, "call") == 0) {
		unsigned src = 0, dst = 0;
		char kind = 'g', alias[32] = "";
		if (arg == NULL || sscanf(arg, "%u,%u,%c,%31[^\n]", &src, &dst, &kind, alias) < 2) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		for (char *p = alias; *p; p++)
			if (*p == '_')
				*p = ' ';
		rx_start(src, dst, kind != 'p', alias);
		view.dmr.call.encrypted = kind == 'a' || kind == 'e';
		view.dmr.rx_decrypt = kind == 'a';
		view.dmr.rx_privacy_blocked = kind == 'e';
		if (t[0] == 'c') {
			advance(2000);
			rx_end();
			advance(1000);
		} else {
			advance(300);
		}
		return true;
	}
	if (strcmp(t, "receivers") == 0 && arg != NULL) {
		sim_receivers = (uint8_t)atoi(arg);
		return true;
	}
	if ((strcmp(t, "rxa") == 0 || strcmp(t, "rxb") == 0) && arg != NULL) {
		unsigned src = 0, dst = 0;
		char kind = 'g';
		if (sscanf(arg, "%u,%u,%c", &src, &dst, &kind) < 2) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		ui_dual_rx_t *x = &sim_drx[t[2] == 'b'];
		memset(x, 0, sizeof *x);
		x->active = x->dmr = true;
		x->heard = !sim_drx[t[2] != 'b'].active;
		x->group = kind != 'p';
		x->src = src;
		x->dst = dst;
		x->rssi_dbm = t[2] == 'b' ? -92 : -71;
		strncpy(x->src_name, contact_name(src, false), sizeof x->src_name - 1);
		changed();
		advance(300);
		return true;
	}
	if (strcmp(t, "rxaend") == 0 || strcmp(t, "rxbend") == 0) {
		ui_dual_rx_t *x = &sim_drx[t[2] == 'b'], *o = &sim_drx[t[2] != 'b'];
		x->active = x->heard = false;
		o->heard = o->active;	// the other call's audio now
		changed();
		advance(300);
		return true;
	}
	if (strcmp(t, "cpwrite") == 0 || (strcmp(t, "cpdel") == 0 && arg != NULL) ||
			(strcmp(t, "zonesize") == 0 && arg != NULL)) {	// the codeplug changes under the radio
		if (t[2] == 'w') {
			sim_cp_insert = true;
		} else if (t[2] == 'd') {
			sim_cp_deleted = (uint16_t)atoi(arg);
		} else {
			unsigned zi = 0, n = 0;
			if (sscanf(arg, "%u,%u", &zi, &n) == 2 && zi < 3)
				sim_zone_size[zi] = (uint8_t)n;
		}
		sim_cp_serial++;
		if (view.scan != 3 && !view.vfo)
			load_channel();
		advance(300);
		return true;
	}
#if CONFIG_ZONE_EDIT
	if (strcmp(t, "zonejob") == 0 && arg != NULL) {	// not the UI's own edit: its screens learn of it from the log
		zone_op_t op;
		memset(&op, 0, sizeof op);
		op.kind = ZONE_OP_DELETE;
		op.zone = (uint16_t)atoi(arg);
		ui_svc_zone_edit(&op);
		advance(300);
		return true;
	}
#endif
#if CONFIG_DMR_TRUNK
	if (strcmp(t, "t3") == 0) {		// channels 3 and 5 become trunked (see t3_view)
		t3_tagged = true;
		t3_view();
		serial++;
		return true;
	}
	if (strcmp(t, "t3call") == 0 && arg != NULL) {	// N2UGS: a group call followed on talkgroup n (0: back on the TSCC)
		char *end;
		view.t3.call_tg = (uint32_t)strtoul(arg, &end, 10);
		view.t3.state = view.t3.call_tg ? T3_FOLLOW : T3_CAMPED;
		if (*end == ',')	// N2UGS: t3call:<tg>,<hz>: the engine retunes the channel (the payload, or the TSCC)
			view.ch.rx_hz = (uint32_t)strtoul(end + 1, NULL, 10);
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "t3alone") == 0) {	// N2UGS: the talk target picked alone (radio_sm.c t3_follow)
		view.t3.solo = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "t3one") == 0) {		// N2UGS: the channel on view without an RX group list
		view.ch.listen_list = 0;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "t3solo") == 0) {	// N2UGS: the channel on view a listen-only trunked one with RX list 1, and
						// Up / Down on Home set to the talk target (talk_step)
		view.ch.mode = RADIO_MODE_DMR;
		view.ch.kind = CODEPLUG_KIND_DMR_TRUNK;
		view.ch.rx_only = true;
		view.ch.contact = 1;
		view.ch.listen_list = 1;
		temp_target = 0;
		default_target();
		ui_svc_setting_set(UI_SET_UPDOWN_HOME, 2);
		ui_apply_setting(UI_SET_UPDOWN_HOME, 2);
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "t3cli") == 0) {		// the next call from the PSTN gateway gives this caller's number
		snprintf(t3_cli_digits, sizeof t3_cli_digits, "%s", arg != NULL ? arg : "");
		return true;
	}
	if (strcmp(t, "t3state") == 0 && arg != NULL && view.t3.sys != 0) {	// hunt, follow, refused, fallback, back
		view.t3.on = true;
		view.t3.fallback = 0;
		view.t3.state = T3_CAMPED;
		view.t3.reg = T3_REG_OK;
		if (strcmp(arg, "hunt") == 0) {
			view.t3.state = T3_HUNT;
		} else if (strcmp(arg, "follow") == 0) {
			view.t3.state = T3_FOLLOW;
		} else if (strcmp(arg, "refused") == 0) {
			view.t3.reg = T3_REG_DENIED;
		} else if (strcmp(arg, "fallback") == 0) {
			view.t3.on = false;
			view.t3.fallback = 1;
			view.t3.fallbacks++;
		} else if (strcmp(arg, "back") == 0) {
			view.t3.backs++;
		} else if (strcmp(arg, "pollfail") == 0) {
			view.t3.poll_fails++;
		}
		serial++;
		advance(100);
		return true;
	}
#endif
	if (strcmp(t, "dlpos") == 0 && arg != NULL) {	// the debug link (or any other task) asks for channel position N
		radio_req_zone_pos((uint16_t)(atoi(arg) - 1));
		advance(100);
		return true;
	}
	if (strcmp(t, "dldual") == 0 && arg != NULL && view.scan == 0) {	// the debug link's scan dual: the channel
		sim_dual[0] = (ui_dual_ref_t){ view.vfo, view.zone_index,	// here (A, selected) and position N
					       view.vfo ? view.vfo_index : view.zone_pos };
		sim_dual[1] = (ui_dual_ref_t){ false, view.zone_index, (uint16_t)(atoi(arg) - 1) };
		sim_sel = 0;
		sim_at = 0;
		view.dual_sel = 0;
		view.scan = 3;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "dlstop") == 0) {	// the debug link's scan stop: dual watch ends on the selected channel, counted
		if (view.scan == 3) {
			sim_tune(sim_sel);
			view.scan = 0;
			view.dual_stops++;
			changed();
		}
		advance(100);
		return true;
	}
	if (strcmp(t, "dlsel") == 0 && arg != NULL && view.scan == 3) {	// the debug link selects A or B
		sim_sel = arg[0] == 'b';
		view.dual_sel = sim_sel;
		changed();	// no UI tick here: a request right after it races the UI, as on the radio
		return true;
	}
	if (strcmp(t, "tune") == 0 && arg != NULL && (arg[0] == 'a' || arg[0] == 'b')) {	// dual watch: the receiver
		sim_tune(arg[0] == 'b');							// on A or B
		advance(100);
		return true;
	}
	if (strcmp(t, "busy") == 0 && arg != NULL) {	// dual watch: the looks in the wait found a signal there
		view.dual_busy = arg[0] == 'a' ? 1 : arg[0] == 'b' ? 2 : 0;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "m17here") == 0) {	// N2UGS: the channel tuned now runs M17
		view.ch.mode = RADIO_MODE_M17;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "dlmode") == 0 && arg != NULL) {	// set the channel or VFO's radio mode
		ui_svc_mode(strcmp(arg, "tmo") == 0 ? RADIO_MODE_TETRA_TMO :
			strcmp(arg, "dmo") == 0 ? RADIO_MODE_TETRA_DMO :
			strcmp(arg, "p25") == 0 ? RADIO_MODE_P25 : strcmp(arg, "nxdn") == 0 ? RADIO_MODE_NXDN :
			strcmp(arg, "ysf") == 0 ? RADIO_MODE_YSF :
			strcmp(arg, "dstar") == 0 ? RADIO_MODE_DSTAR :
			strcmp(arg, "dmr") == 0 ? RADIO_MODE_DMR : RADIO_MODE_FM);
		advance(100);
		return true;
	}
#if CONFIG_YSF
	if ((strcmp(t, "ysfrx") == 0 && arg != NULL) || strcmp(t, "ysfrxend") == 0) {
		if (arg != NULL) {
			view.state = RS_RX;
			view.ysf.flags |= RADIO_YSF_RX;
			snprintf(view.ysf.src, sizeof view.ysf.src, "%s", arg);
		} else {
			view.ysf.flags &= (uint8_t)~RADIO_YSF_RX;
			view.state = RS_IDLE;
		}
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "ysfon") == 0) {	// N2UGS: the YSF engine runs and the board receives and transmits it
		view.ysf.flags |= RADIO_YSF_ON;
		view.ysf.fit = AIR_FIT_RX | AIR_FIT_TX;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "wxreply") == 0 && arg != NULL) {	// N2UGS: the node answers the WIRES-X request
		sim_wx.state = view.ysf.wx_state = (uint8_t)strtoul(arg, NULL, 10);
		sim_wx.node_id = 1234;
		snprintf(sim_wx.node, sizeof sim_wx.node, "%s", "YSFNODE");
		if (sim_wx.state == RADIO_WX_LINKED)
			snprintf(sim_wx.name, sizeof sim_wx.name, "%s", "KC-WIDE");
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "ysfdt") == 0 && arg != NULL) {
		view.ysf.tx_dt = (uint8_t)strtoul(arg, NULL, 10);
		changed();
		advance(100);
		return true;
	}
#endif
	if (strcmp(t, "aliasshow") == 0 && arg != NULL) {	// Settings > Talk & listen > Show talker alias
		bool on = strcmp(arg, "on") == 0;
		if (!on && strcmp(arg, "off") != 0) {
			snprintf(err, len, "aliasshow: expected on or off, got %s", arg);
			return false;
		}
		ui_svc_setting_set(UI_SET_ALIAS_SHOW, on);
		ui_apply_setting(UI_SET_ALIAS_SHOW, on);
		advance(200);
		return true;
	}
	if (strcmp(t, "w2name") == 0 && arg != NULL) {	// W2WFP: the P25 / NXDN caller's contact name: id,Name_with_underscores
		unsigned id = 0;
		int end = 0;
		if (sscanf(arg, "%u,%n", &id, &end) != 1 || end == 0) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		view.air_src_id = id;
		snprintf(view.air_src_name, sizeof view.air_src_name, "%s", arg + end);
		for (char *c = view.air_src_name; *c; c++)
			if (*c == '_')
				*c = ' ';
		changed();
		return true;
	}
	if (strcmp(t, "w2hidetg") == 0) {	// W2WFP: every channel hides its talkgroup (CODEPLUG_KEY_W2_HIDE_TG)
		sim_w2_hide_tg = true;
		changed();
		return true;
	}
	if (strcmp(t, "w2splash") == 0) {	// W2WFP: the owner's start screen (CODEPLUG_KEY_W2_SPLASH)
		ui_w2_splash = 1;
		return true;
	}
	if (strcmp(t, "w2home") == 0) {	// W2WFP: the simple Home (the codeplug's CODEPLUG_KEY_W2_HOME)
		ui_svc_setting_set(UI_SET_W2_HOME, 1);
		ui_apply_setting(UI_SET_W2_HOME, 1);
		return true;
	}
#if CONFIG_W2_STYLES
	if (strcmp(t, "style") == 0 && arg != NULL) {	// W2WFP: the display style (w2wfp.md 30): standard, tactical, modern
		int v = strcmp(arg, "tactical") == 0 ? UI_W2_STYLE_TACTICAL : strcmp(arg, "modern") == 0 ?
			UI_W2_STYLE_MODERN : strcmp(arg, "wavex") == 0 ? UI_W2_STYLE_WAVEX : UI_W2_STYLE_STANDARD;
		(void)ui_svc_setting_set(UI_SET_W2_STYLE, v);
		ui_apply_setting(UI_SET_W2_STYLE, v);
		return true;
	}
	if (strcmp(t, "pos") == 0 && arg != NULL) {	// N2UGS: our position, degrees x 1e7
		sim_nosat = strcmp(arg, "nosat") == 0;
		sim_nofix = sim_nosat || strcmp(arg, "nofix") == 0;
		if (!sim_nofix)
			sscanf(arg, "%d,%d", &sim_lat, &sim_lon);
		return true;
	}
#if CONFIG_APRS_MAP
	if (strcmp(t, "mapfile") == 0 && arg != NULL) {	// N2UGS: the APRS Map's map
		FILE *mf = fopen(arg, "rb");
		free(sim_map);
		sim_map = NULL;
		sim_map_len = 0;
		if (mf != NULL) {
			sim_map = malloc(APRS_MAP_MAX);
			sim_map_len = (long)fread(sim_map, 1, APRS_MAP_MAX, mf);
			fclose(mf);
		}
		ui_aprs_map_reset();	// as a CPS write does
		return true;
	}
	if (strcmp(t, "aprsst") == 0 && arg != NULL && sim_st_n < APRS_STATIONS - 2) {	// N2UGS: a station heard
		aprs_station_t *st = &sim_st[sim_st_n];
		char call[16] = "", sym[4] = "/>";
		memset(st, 0, sizeof *st);
		if (sscanf(arg, "%15[^,],%d,%d,%3s", call, &st->lat, &st->lon, sym) >= 3) {
			strncpy(st->call, call, sizeof st->call - 1);
			st->has_pos = true;
			st->sym_table = sym[0];
			st->sym_code = sym[1];
			st->heard_ms = now_ms;
			strcpy(st->text, "Sim");
			sim_st_n++;
		}
		return true;
	}
#endif
	if (strcmp(t, "gpson") == 0) {		// N2UGS: the GPS setting on (the sim's receiver has a fix); Home reads it
		(void)ui_svc_setting_set(UI_SET_GPS, 1);	// at its next refresh: wait a second after
		ui_apply_setting(UI_SET_GPS, 1);
		return true;
	}
	if (strcmp(t, "w2tg") == 0 && arg != NULL) {	// W2WFP: talkgroups shown as 0 number and name, 1 number, 2 name
		(void)ui_svc_setting_set(UI_SET_W2_TG, atoi(arg));
		ui_apply_setting(UI_SET_W2_TG, atoi(arg));
		return true;
	}
	if (strcmp(t, "utcoff") == 0 && arg != NULL) {	// W2WFP: the clock's hours from UTC (key 0x7D2B)
		(void)ui_svc_setting_set(UI_SET_W2_UTC_OFF, atoi(arg));
		ui_apply_setting(UI_SET_W2_UTC_OFF, atoi(arg));
		return true;
	}
	if (strcmp(t, "w2opt") == 0 && arg != NULL) {	// W2WFP: the style extras (CODEPLUG_KEY_W2_STYLE_EXTRA)
		sim_w2_extras = (uint8_t)atoi(arg);
		changed();
		return true;
	}
	if (strcmp(t, "w2toast") == 0 && arg != NULL) {	// W2WFP: the Bright / Dark mode toast as the key shows it
		ui_toast(strcmp(arg, "bright") == 0 ? "Bright mode" : "Dark mode");
		return true;
	}
#endif
#if CONFIG_P25
	if (strcmp(t, "p25ch") == 0 && arg != NULL) {	// the P25 channel's NAC (hex) and talk group: p25ch:293,101
		unsigned nac = 0, tg = 0;
		if (sscanf(arg, "%x,%u", &nac, &tg) != 2) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		view.p25.nac = view.p25.rx_nac = (uint16_t)nac;
		view.p25.heard_nac = 0xF7Eu;	// another channel: nothing heard on it yet
		view.p25.talk = tg;
		changed();
		return true;
	}
#endif
#if CONFIG_NXDN
	if (strcmp(t, "nxdnch") == 0 && arg != NULL) {	// the NXDN channel's RAN and group: nxdnch:1,101
		unsigned ran = 0, grp = 0;
		if (sscanf(arg, "%u,%u", &ran, &grp) != 2) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		view.nxdn.tx_ran = view.nxdn.rx_ran = (uint8_t)ran;
		view.nxdn.talk = (uint16_t)grp;
		changed();
		return true;
	}
#endif
	if (strcmp(t, "night") == 0 && arg != NULL) {	// W2WFP: night mode's tint, red / green / off, as the panel shows it
		gfx_night(strcmp(arg, "red") == 0 ? 1 : strcmp(arg, "green") == 0 ? 2 : 0);
		return true;
	}
	if (strcmp(t, "zonename") == 0 && arg != NULL) {	// the zone on view is named this (_ = space)
		snprintf(view.zone_name, sizeof view.zone_name, "%s", arg);
		for (char *c = view.zone_name; *c; c++)
			if (*c == '_')
				*c = ' ';
		changed();
		return true;
	}
	if (strcmp(t, "chnumber") == 0 && arg != NULL) {	// the number Home shows for the channel on view (four digits)
		view.channel_number = (uint16_t)atoi(arg);
		changed();
		return true;
	}
	if (strcmp(t, "scanlist") == 0) {	// W2WFP: the scan follows a list with this name (w2wfp.md 18), ",P" on a priority stop
		view.scan_list = 1;
		snprintf(sim_scan_name, sizeof sim_scan_name, "%s", arg != NULL ? arg : "");
		view.scan_pri = 0;
		char *comma = strchr(sim_scan_name, ',');
		if (comma != NULL) {
			*comma = '\0';
			view.scan_pri = 1;
		}
		changed();
		return true;
	}
#if CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF || CONFIG_M17 || CONFIG_DSTAR
	if (strcmp(t, "chkind") == 0) {		// the kind of a stored channel, over a DMR stand-in record
		unsigned n = 0;
		char k[8] = "";
		int end = 0;
		channel_t c;
		if (arg == NULL || sscanf(arg, "%u,%7[^,]%n", &n, k, &end) != 2 || !codeplug_channel((uint16_t)n, &c)) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		if (arg[end] == ',') {	// W2WFP's tests: a name for the channel too (_ = space)
			snprintf(c.name, sizeof c.name, "%s", arg + end + 1);
			for (char *ch = c.name; *ch; ch++)
				if (*ch == '_')
					*ch = ' ';
		}
		c.kind = strcmp(k, "nxdn") == 0 ? CODEPLUG_KIND_NXDN :
#if CONFIG_P25_TRUNK
			strcmp(k, "p25t") == 0 ? CODEPLUG_KIND_P25_TRUNK :
#endif
#if CONFIG_YSF
			strcmp(k, "ysf") == 0 ? CODEPLUG_KIND_YSF :
#endif
#if CONFIG_M17
			strcmp(k, "m17") == 0 ? CODEPLUG_KIND_M17 :
#endif
#if CONFIG_DSTAR
			strcmp(k, "dstar") == 0 ? CODEPLUG_KIND_DSTAR :
#endif
			CODEPLUG_KIND_P25;
		c.mode = RADIO_MODE_DMR;
		if (c.kind == CODEPLUG_KIND_YSF || c.kind == CODEPLUG_KIND_M17)
			c.contact = 0;
#if CONFIG_P25_TRUNK
		if (c.kind == CODEPLUG_KIND_P25_TRUNK) {	// N2UGS: a trunked channel of system 0, receive only
			c.system = 0;
			c.rx_only = true;
		}
#endif
#if CONFIG_DSTAR
		if (c.kind == CODEPLUG_KIND_DSTAR)
			c.contact = 0;
#endif
		if (sim_write((uint16_t)n, &c) < 0) {
			snprintf(err, len, "no room for %s", t);
			return false;
		}
		sim_rec.codeplug_writes--;	// the codeplug as found, not a write of the UI's
		return true;
	}
#endif
#if CONFIG_P25_TRUNK
	if (strcmp(t, "p25tfollow") == 0) {	// N2UGS: stored channel n's "follow every group" on, as the CPS writes it
		unsigned n = 0;
		if (arg == NULL || sscanf(arg, "%u", &n) != 1) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		sim_p25t_follow = (uint16_t)n;
		return true;
	}
#endif
#if CONFIG_P25
	if (strcmp(t, "p25rx") == 0) {		// a P25 call: src,dst[,u|e|o] (unit call, encrypted, other talk group)
		unsigned src = 0, dst = 0;
		char kind = 'g';
		if (arg == NULL || sscanf(arg, "%u,%u,%c", &src, &dst, &kind) < 2) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		view.p25.flags = (uint8_t)((view.p25.flags & RADIO_P25_TALK_UNIT) | RADIO_P25_ON | RADIO_P25_RX |
			(kind == 'u' ? RADIO_P25_UNIT : 0) | (kind == 'a' || kind == 'e' ? RADIO_P25_ENC : 0) |
			(kind == 'e' || kind == 'o' ? 0 : RADIO_P25_PLAYED));
		view.p25.src = src;
		view.p25.dst = dst;
#if CONFIG_P25_ALIAS
		memset(view.p25.alias, 0, sizeof view.p25.alias);
#endif
		view.p25.nac = view.p25.heard_nac = 0x2a7;	// as radio_p25_poll: the NAC heard stays after the call
		view.state = RS_RX;
		view.rssi_dbm = -84;
		changed();
		advance(300);
		return true;
	}
#if CONFIG_P25_ALIAS
	if (strcmp(t, "p25name") == 0) {	// the name the call in hand (p25rx) sent in its low speed data
		memset(view.p25.alias, 0, sizeof view.p25.alias);
		strncpy(view.p25.alias, arg != NULL ? arg : "", sizeof view.p25.alias - 1);
		for (char *c = view.p25.alias; *c; c++)
			if (*c == '_')
				*c = ' ';
		view.air_src_id = view.p25.src;		// as radio_sm.c's w2_air_name: the last caller's too
		changed();
		advance(100);
		return true;
	}
#endif
#if CONFIG_P25_TRUNK
	if (strcmp(t, "p25t") == 0 || strcmp(t, "p25t2") == 0) {	// p25t2: the same on Phase 2 (TDMA)
		unsigned st = 0, tg = 0, hz = 0;
		if (arg == NULL || sscanf(arg, "%u,%u,%u", &st, &tg, &hz) < 1 || st > RADIO_P25_TRUNK_VOICE) {
			snprintf(err, len, "bad %s", t);
			return false;
		}
		view.ch.mode = RADIO_MODE_P25;
		view.ch.kind = CODEPLUG_KIND_P25_TRUNK;
		view.ch.rx_only = true;
		view.p25.flags = RADIO_P25_ON;
		view.p25.trunk = (uint8_t)st;
		view.p25.dst = tg;
#if CONFIG_P25_PHASE2
		view.p25.phase2 = t[4] == '2' && st != RADIO_P25_TRUNK_HUNT;	// as radio_p25_poll: nothing held, not known
#endif
		view.p25.tuned_hz = hz;		// N2UGS: where the follower has the receiver (0: not known)
		changed();
		advance(100);
		return true;
	}
#endif
	if (strcmp(t, "p25heard") == 0 && arg != NULL) {	// N2UGS: the NAC heard (hex), as a trunked control channel's
		view.p25.heard_nac = (uint16_t)strtoul(arg, NULL, 16);
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "p25rxend") == 0) {
		view.p25.flags &= (uint8_t)~(RADIO_P25_RX | RADIO_P25_PLAYED | RADIO_P25_ENC);
		view.state = RS_IDLE;
		view.last_rx_ms = now_ms;
		changed();
		advance(200);
		return true;
	}
#endif
#if CONFIG_NXDN
	if (strcmp(t, "nxdnt") == 0 && arg != NULL) {	// N2UGS: a running Type-C trunked channel; hz 0 on the control
		unsigned hz = 0;				// channel, else on the voice channel at hz
		if (sscanf(arg, "%u", &hz) != 1)
			return false;
		view.ch.mode = RADIO_MODE_NXDN;
		view.nxdn.flags |= RADIO_NXDN_ON;
		view.nxdn.trunk = RADIO_NXDN_TRUNK_ALL;
		view.nxdn.tstate = hz ? RADIO_NXDN_TS_VOICE : RADIO_NXDN_TS_CONTROL;
		view.nxdn.voice_hz = hz;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "nxdnrx") == 0 && arg != NULL) {
		unsigned ran, dst;
		if (sscanf(arg, "%u,%u", &ran, &dst) != 2 || ran > 63)
			return false;
		view.nxdn.flags = RADIO_NXDN_ON | RADIO_NXDN_RX | RADIO_NXDN_PLAYED;
		view.nxdn.ran = (uint8_t)ran;
		view.nxdn.src = 15;
		view.nxdn.dst = dst;
		view.state = RS_RX;
		changed();
		advance(300);
		return true;
	}
#endif
	if (strcmp(t, "rxmeta") == 0 && arg != NULL) {
		unsigned ts, cc;
		if (sscanf(arg, "%u,%u", &ts, &cc) != 2 || ts > 2 || cc > 15)
			return false;
		view.dmr.rx_ts = (uint8_t)ts;
		view.dmr.rx_cc = (uint8_t)cc;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "fmrx") == 0) {		// an FM signal opens the squelch; fmrxend closes it
		view.state = RS_RX;
		view.rssi_dbm = -84;
		changed();
		advance(300);
		return true;
	}
	if (strcmp(t, "fmrxend") == 0) {
		view.state = RS_IDLE;
		view.last_rx_ms = now_ms;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "rxend") == 0) {
		rx_end();
		advance(200);
		return true;
	}
	if (strcmp(t, "msg") == 0 && arg != NULL) {
		char text[UI_MSG_TEXT_MAX + 1];
		unsigned src = 0;
		if (sscanf(arg, "%u,%143[^\n]", &src, text) != 2) {
			snprintf(err, len, "bad msg");
			return false;
		}
		for (char *p = text; *p; p++)
			if (*p == '_')
				*p = ' ';
		add_message(src, text);
		advance(200);
		return true;
	}
	if ((strcmp(t, "alert") == 0 || strcmp(t, "emergency") == 0 || strcmp(t, "privcall") == 0) && arg != NULL) {
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = t[0] == 'a' ? UI_EV_CALL_ALERT : t[0] == 'e' ? UI_EV_EMERGENCY : UI_EV_PRIVATE_CALL;
		ev.id = (uint32_t)atoi(arg);
		const char *name = strchr(arg, ',');
		strncpy(ev.name, name != NULL ? name + 1 : contact_name(ev.id, false), sizeof ev.name - 1);
		for (char *p = ev.name; *p; p++)
			if (*p == '_')
				*p = ' ';
		ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "zoneoffer") == 0 && arg != NULL) {
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		zs_sim.pending = true;
		zs_sim.channel = strstr(arg, ",c") != NULL;
		zs_sim.src = (uint32_t)atoi(arg);
		zs_sim.serial++;
		ev.kind = UI_EV_ZONE_OFFER;
		ev.id = zs_sim.src;
		ev.index = zs_sim.channel;
		strcpy(ev.name, contact_name(ev.id, false));
		strcpy(ev.text, zs_sim.channel ? "Channel Club rpt" : "Zone Club net, 6 channels");
		ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "zoneexpire") == 0) {
		zs_sim.pending = false;
		advance(200);
		return true;
	}
	if (strcmp(t, "aprs") == 0 && arg != NULL) {	// aprs:off (not built), aprs:nocall, aprs:nopos, aprs:custom (a custom frequency set)
		aprs_sim.off = strcmp(arg, "off") == 0;
		aprs_sim.no_call = strcmp(arg, "nocall") == 0;
		aprs_sim.m17 = strcmp(arg, "m17message") == 0;
		aprs_sim.message = strcmp(arg, "message") == 0 || aprs_sim.m17;
		if (aprs_sim.message)
			aprs_sim.message_ms = now_ms;
		aprs_sim.no_pos = strcmp(arg, "nopos") == 0;
		aprs_sim.reordered = strcmp(arg, "reorder") == 0;
		aprs_sim.evicted = strcmp(arg, "evict") == 0;
		aprs_sim.no_speed = strcmp(arg, "nospeed") == 0 || strcmp(arg, "speedunknown") == 0;
		aprs_sim.no_course = strcmp(arg, "nospeed") == 0 || strcmp(arg, "courseunknown") == 0;
		aprs_sim.zero_motion = strcmp(arg, "zero") == 0;
		aprs_sim.no_station_pos = strcmp(arg, "stationnopos") == 0;
		aprs_sim.same_age = strcmp(arg, "sameage") == 0;
		aprs_sim.empty_text = strcmp(arg, "emptytext") == 0;
		aprs_sim.long_text = strcmp(arg, "longtext") == 0;
		if (strcmp(arg, "heard") == 0) {
			ui_push(SCR_APRS_HEARD, 0);
			advance(200);
		}
		if (strcmp(arg, "custom") == 0)
			aprs_sim.cfg.freq_hz = 144930000;
		return true;
	}
	if (strcmp(t, "crash") == 0 && arg != NULL) {	// crash:on, crash:ask, crash:auto (see crash_sim)
		crash_sim.have = true;
		crash_sim.seen = crash_sim.sent = false;
		if (strcmp(arg, "on") != 0) {
			ui_svc_setting_set(UI_SET_CRASH_MODE, strcmp(arg, "ask") == 0 ? UI_CRASH_SEND_ASK : UI_CRASH_SEND_AUTO);
			ui_svc_setting_set(UI_SET_CRASH_CONTACT, 1);
		}
		return true;
	}
	if (strcmp(t, "crashtx") == 0 && arg != NULL) {	// crashtx:ok, crashtx:refuse, crashtx:fail (see crash_sim)
		crash_sim.tx_mode = strcmp(arg, "refuse") == 0 ? CRASH_TX_SIM_REFUSE :
				    strcmp(arg, "fail") == 0 ? CRASH_TX_SIM_FAIL : CRASH_TX_SIM_OK;
		return true;
	}
	if (strcmp(t, "usbnet") == 0 && arg != NULL) {
		usb_net = strcmp(arg, "off") != 0;
		usb_up = strcmp(arg, "up") == 0;
		// No changed(): the radio's view doesn't change with the USB link, the UI's own poll must see it
		advance(100);
		return true;
	}
	if (strcmp(t, "scanshow") == 0 && arg != NULL) {
		sim_scan_show = (uint8_t)atoi(arg);
		return true;
	}
	if (strcmp(t, "scanstop") == 0 && arg != NULL && view.scan == 1) {
		unsigned n = 0, phase = 0;
		if (sscanf(arg, "%u,%u", &n, &phase) < 1 || n < 1)
			return false;
		view.zone_pos = (uint16_t)(n - 1);
		load_channel();
		view.scan_phase = (uint8_t)phase;
		ui_app_scan_view(&view);	// what ui.c does with each new view
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "goch") == 0 && arg != NULL) {	// the radio moved to channel n of its zone, as a menu asks for it
		radio_req_zone_pos((uint16_t)(atoi(arg) - 1));
		return true;
	}
	if (strcmp(t, "hotspot") == 0 && arg != NULL) {
		hotspot_on = strcmp(arg, "on") == 0;
		if (hotspot_on && view.scan != 0)
			view.scan = 0;	// as the radio core: hotspot mode ends any scan, dual watch too
		advance(300);
		return true;
	}
	if (strcmp(t, "reboot") == 0) {		// power off and on: the screens start over, the settings stay
		to_selected();	// the saved position is the selected channel's (radio-features.md 2.1)
		view.scan = 0;
		ui_app_init();
		advance(200);
		return true;
	}
	if (strcmp(t, "splash") == 0) {		// the boot screen (last in a script: nothing redraws over it)
		if (arg != NULL && strcmp(arg, "loader") == 0) {	// the stub entry's (stub_entry.c show_banner)
			ui_draw_splash(board.name, "a1b2c3d4", tr(STUB_ENTRY_LINE1), tr(STUB_ENTRY_LINE2));
			return true;
		}
		char l1[17], l2[17];
		ui_svc_boot_text(l1, l2);
		ui_draw_splash(board.name, "a1b2c3d4", l1, l2);
		return true;
	}
	if (strcmp(t, "offfailed") == 0) {	// the housekeeping task couldn't switch off (the knob holds the supply)
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_POWER_OFF_FAILED;
		ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "foreign") == 0) {	// the codeplug is another firmware's: the first edit asks
		sim_foreign = true;
		return true;
	}
#if CONFIG_TONE_SCAN
	if (strcmp(t, "tone-search") == 0) {
		board.radio = &tone_radio;
		return true;
	}
#endif
	if (strcmp(t, "nfmband") == 0) {	// the DM-32's narrow-FM receive band: plain FM outside every band is refused
		board.nfm_rx_band = &extended_bands[3];
		return true;
	}
	if (strcmp(t, "zone6m") == 0 && arg != NULL) {
		sim_zone_6m = atoi(arg);
		return true;
	}
	if (strcmp(t, "extended-bands") == 0) {
		board.bands = extended_bands;
		board.band_count = sizeof extended_bands / sizeof extended_bands[0];
		board.rx_ext_count = 3;
		ui_svc_setting_set(UI_SET_RX_EXT, 1);	// these flows start extended, as they did before the switch was simulated
		rx_ext_on = ui_svc_setting_get(UI_SET_RX_EXT) != 0;
		return true;
	}
	if (strcmp(t, "pll-unlock") == 0 || strcmp(t, "pll-lock-b") == 0) {	// the board read the synthesizer past the bands
		view.pll = strcmp(t, "pll-unlock") == 0 ? RADIO_PLL_UNLOCK : (RADIO_PLL_LOCK | RADIO_PLL_SECTION_B);
		return true;
	}
	if (strcmp(t, "rxonly") == 0) {	// no band may transmit
		board.bands = rx_only_bands;
		board.band_count = sizeof rx_only_bands / sizeof rx_only_bands[0];
		return true;
	}
	if (strcmp(t, "cipher") == 0 && arg != NULL) {
		view.dmr.privacy = true;
		view.dmr.tx_privacy = strcmp(arg, "ready") == 0 ? RDMR_PRIVACY_CIPHER : RDMR_PRIVACY_NONE;
		changed();
		advance(100);
		return true;
	}
	if (strcmp(t, "nobattery") == 0) {
		board.caps |= CAP_NO_BATTERY;
		advance(1100);
		return true;
	}
	if (strcmp(t, "battery-mv") == 0 && arg != NULL) {
		view.battery_mv = (uint16_t)atoi(arg);
		advance(1100);
		return true;
	}
	if (strcmp(t, "supply") == 0 && arg != NULL) {
		board.caps |= CAP_NO_BATTERY;
		power.supply_mv = p_supply;
		view.supply_mv = (uint16_t)atoi(arg);
		advance(1100);
		return true;
	}
#if CONFIG_TETRA
	if (strcmp(t, "tetra") == 0 && arg) {
		sim_tetra_set(arg);
		ui_tetra_open();
		advance(600);
		return true;
	}
	if (strcmp(t, "bubble") == 0 && arg) {
		int style = atoi(arg);
		ui_svc_setting_set(UI_SET_CLASSIC_STYLE, style);
		ui_apply_setting(UI_SET_CLASSIC_STYLE, style);
		advance(200);
		return true;
	}
#endif
	if ((strcmp(t, "color") == 0 || strcmp(t, "strip") == 0 || strcmp(t, "theme") == 0) && arg != NULL) {
		bool color = t[0] == 'c', theme = t[0] == 't';
		int v = color ? sim_color_find(arg) : theme ? sim_theme_find(arg) :
			strcmp(arg, "on") == 0 ? 1 : strcmp(arg, "off") == 0 ? 0 : -1;
		if (v < 0) {
			snprintf(err, len, "%s: no %s", t, arg);
			return false;
		}
		uint8_t id = color ? UI_SET_ACCENT : theme ? UI_SET_THEME : UI_SET_STRIP;
		ui_svc_setting_set(id, v);
		ui_apply_setting(id, v);
		advance(200);
		return true;
	}
	if (strcmp(t, "battery") == 0 && arg != NULL) {
		battery = (uint8_t)atoi(arg);
		advance(1100);
		return true;
	}
	if (strcmp(t, "shot") == 0 && arg != NULL) {
		if (shot_dir != NULL) {
			char path[512];
			advance(TICK_MS);
			ui_app_draw();
			snprintf(path, sizeof path, "%s/%s%s.png", shot_dir, shot_prefix ? shot_prefix : "", arg);
			if (!sim_save_png(path, 1)) {
				snprintf(err, len, "can't write %s", path);
				return false;
			}
		}
		return true;
	}
	if ((strcmp(t, "knob") == 0 || strcmp(t, "override") == 0) && arg != NULL) {
		// The level the radio core passed on (radio_view_t.volume) and where from: the knob a radio's MCU reads,
		// the debug link's override, or the stored step of a radio without a knob ("softvol"). "knob" also makes
		// this a radio whose MCU reads the knob; while the keys hold the level (ui_svc_volume_hold) the core
		// keeps it and only the knob's position moves
		int8_t level = (int8_t)atoi(arg);
		if (t[0] == 'k') {
			knob_radio = true;
			view.volume_knob = level;
		}
		if (t[0] != 'k' || !vol_held) {
			view.volume = level;
			view.volume_src = soft_volume ? RVOL_SOFT : t[0] == 'k' ? RVOL_KNOB : RVOL_OVERRIDE;
		}
		changed();
		step();
		return true;
	}
	if (strcmp(t, "softvol") == 0) {	// this radio has no volume knob: the board sets the speaker volume
		soft_volume = true;
		advance(200);
		return true;
	}
	if (strcmp(t, "am") == 0) {		// this radio receives air band AM (CAP_AM_RX), until the next reset
		board.caps |= CAP_AM_RX;
		board.radio = &am_radio;
		return true;
	}
	if (strcmp(t, "amvfo") == 0) {
		board.caps |= CAP_AM_RX;
		board.radio = &manual_am_radio;
		return true;
	}
	if (strcmp(t, "bcast") == 0) {		// this radio has a broadcast FM receiver
		board.caps |= CAP_BCAST_FM;
		board.bcast = &fm_broadcast;
		board.bands = extended_bands;
		board.band_count = sizeof extended_bands / sizeof extended_bands[0];
		board.rx_ext_count = 3;
		ui_svc_setting_set(UI_SET_RX_EXT, 0);
		rx_ext_on = false;
		return true;
	}
	if (strcmp(t, "p25") == 0) {		// this radio runs P25
		p25_radio = true;
		return true;
	}
#if CONFIG_DSTAR
	if (strcmp(t, "dstar") == 0) {
		dstar_radio = true;
		return true;
	}
#endif
#if CONFIG_NXDN
	if (strcmp(t, "dpmr") == 0) {		// it receives dPMR on the same engine
		nxdn_radio = dpmr_radio = true;
		return true;
	}
#endif
	if (strcmp(t, "nxdn") == 0) {		// this radio runs NXDN
		nxdn_radio = true;
		return true;
	}
#if CONFIG_NXDN_SCRAMBLER
	if (strcmp(t, "scrambler-key") == 0) {
		sim_scrambler_key = true;
		return true;
	}
#endif
	if (strcmp(t, "hwopt") == 0) {		// this radio has hardware options (sim_hwopts)
		board.hwopts = sim_hwopts;
		board.hwopt_count = 2;
		return true;
	}
	if (strcmp(t, "trim") == 0) {		// this radio has a reference trim (hal_radio_t.ref_trim)
		ref_trim = true;
		return true;
	}
	if (strcmp(t, "contacts") == 0 && arg != NULL) {	// contacts:full, contacts:<n>
		unsigned long n = strcmp(arg, "full") == 0 ? CODEPLUG_CONTACTS_MAX : strtoul(arg, NULL, 10);
		if (n == 0 || n > CODEPLUG_CONTACTS_MAX) {
			snprintf(err, len, "contacts: full or 1..%u", (unsigned)CODEPLUG_CONTACTS_MAX);
			return false;
		}
		full_contacts = (uint16_t)n;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "channels") == 0 && arg != NULL && strcmp(arg, "full") == 0) {
		full_channels = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "worst") == 0) {		// worst-case codeplug content from here on (sim_worst)
		sim_worst(true);
		advance(200);
		return true;
	}
	if (strcmp(t, "power") == 0 && arg != NULL) {	// power:<level>, the board's level index
		view.power = (uint8_t)atoi(arg);
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "cpspower") == 0 && arg != NULL) {	// cpspower:<level>: the channel's record gives that level
		view.ch.power = (uint8_t)atoi(arg);	// as the codeplug sets it (0 or CODEPLUG_POWER_DEFAULT: the radio's own)
		view.temp = 0;
		view.power = view.ch.power >= board.power_count ? board.power_default : view.ch.power;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "expect") == 0 && arg != NULL)
		return check(arg, err, len);
	return press(t, false, err, len);
}

const char *const sim_themes[SIM_THEME_COUNT] = { "dark", "light", "high_contrast" };	// ui_theme_set's order

int sim_theme_find(const char *name)
{
	for (int i = 0; i < SIM_THEME_COUNT; i++)
		if (strcmp(name, sim_themes[i]) == 0)
			return i;
	return -1;
}

int sim_color_find(const char *name)
{
	// Settings > Display > Highlight color, lower case, a space as _ (gallery names are [A-Za-z0-9_])
	static const char *const names[UI_ACCENT_COUNT] = {
		[UI_ACCENT_DEFAULT] = "default", [UI_ACCENT_RED] = "red", [UI_ACCENT_ORANGE] = "orange",
		[UI_ACCENT_YELLOW] = "yellow", [UI_ACCENT_TEAL] = "teal", [UI_ACCENT_BLUE] = "light_blue",
		[UI_ACCENT_PURPLE] = "purple", [UI_ACCENT_PINK] = "pink",
	};
	for (int i = 0; i < UI_ACCENT_COUNT; i++)
		if (strcmp(name, names[i]) == 0)
			return i;
	return -1;
}

bool sim_run(const char *script, char *err, size_t err_len)
{
	char buf[1024];
	snprintf(buf, sizeof buf, "%s", script);
	char *save = NULL;
	for (char *t = strtok_r(buf, " \t\n", &save); t != NULL; t = strtok_r(NULL, " \t\n", &save)) {
		char tok[256];
		snprintf(tok, sizeof tok, "%s", t);
		if (!run_token(tok, err, err_len)) {
			char tmp[256];
			snprintf(tmp, sizeof tmp, "%s (at '%s', screen %s)", err, t, screen());
			snprintf(err, err_len, "%s", tmp);
			return false;
		}
	}
	(void)cur_map;
	return true;
}

#if CONFIG_TETRA
// "tetra:direct", "directcall", "directheld", "directhidden", "directnet", "idle", "call", "enc", "private", "privateplay", "novoice", "unmarked", "trying", "lost", "none": a made-up TETRA system, the groups
// real core/tetra code; "tetra:mark" marks two groups and hears only those
static tetra_rx_t sim_tetra;
static tetra_view_t sim_tetra_view;
static bool sim_tetra_none;

// The codeplug's keys for the memories, saved at once
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"
static struct { uint16_t key; int len; uint8_t rec[TETRA_MEM_REC]; } sim_kv[TETRA_MEMS];

static void sim_tetra_reset(void) { memset(sim_kv, 0, sizeof sim_kv); }

static int sim_tetra_kv_get(uint16_t key, void *buf, uint16_t max)
{
	for (unsigned i = 0; i < TETRA_MEMS; i++)
		if (sim_kv[i].key == key) {
			memcpy(buf, sim_kv[i].rec, (size_t)sim_kv[i].len < max ? (size_t)sim_kv[i].len : max);
			return sim_kv[i].len;
		}
	return -1;
}

bool codeplug_kv_set(uint16_t key, const void *value, uint16_t len)
{
	unsigned i = key % TETRA_MEMS;

	sim_kv[i].key = key;
	sim_kv[i].len = len;
	memcpy(sim_kv[i].rec, value, len);
	return true;
}

bool codeplug_kv_remove(uint16_t key)
{
	sim_kv[key % TETRA_MEMS].key = 0;
	return true;
}

bool codeplug_kv_write(const codeplug_kv_op_t *ops, uint8_t n)
{
	for (unsigned i = 0; i < n; ++i)
		if (ops[i].len != CODEPLUG_KV_REMOVE && ops[i].len > sizeof sim_kv[0].rec)
			return false;
	for (unsigned i = 0; i < n; ++i) {
		if (ops[i].len == CODEPLUG_KV_REMOVE)
			codeplug_kv_remove(ops[i].key);
		else
			codeplug_kv_set(ops[i].key, ops[i].value, ops[i].len);
	}
	return true;
}

bool storage_job_busy(void) { return false; }
bool storage_job_post(storage_job_fn fn, void *ctx)
{
	fn(ctx);
	return true;
}

static void sim_tetra_set(const char *what)
{
	static const struct { uint32_t ssi, party, ago_s; bool enc; } heard[] = {
		{ 10201, 1002003, 4, false }, { 10305, 1002117, 48, false }, { 10202, 1002044, 130, false },
		{ 10410, 0, 260, true }, { 12001, 1003001, 700, false }, { 10307, 1002120, 1500, false },
	};
	tetra_view_t *v = &sim_tetra_view;

	sim_tetra_none = strcmp(what, "none") == 0;
	if (!sim_tetra.heard[0].ssi) {
		for (unsigned i = 0; i < sizeof heard / sizeof heard[0]; i++)
			sim_tetra.heard[i] = (tetra_heard_t){ .ssi = heard[i].ssi, .party = heard[i].party, .heard = true,
				.enc = heard[i].enc, .ms = now_ms - heard[i].ago_s * 1000u };
	}
	if (strcmp(what, "mark") == 0) {
		tetra_rx_mark(&sim_tetra, 10201, true);
		tetra_rx_mark(&sim_tetra, 10305, true);
		tetra_rx_mark(&sim_tetra, 20001, true);		// never heard
		tetra_rx_filter(&sim_tetra, true);
		return;
	}
	*v = (tetra_view_t){ .state = TETRA_CAMPED, .voice = true, .cell = true, .sysinfo = true, .air_enc = true, .quality = 99, .cc = 5,
		.mcc = 999, .mnc = 12, .la = 1021, .hz = 391012500, .main_hz = 391012500, .rssi_dbm = -78, .off_hz = -140,
		.last_ssi = 10305, .last_party = 1002117, .last_ms = now_ms - 48000u, .nb_n = 4,
		.nb_hz = { 390512500, 391262500, 392037500, 393487500 }, .nb_la = { 1022, 1023, 1024, 1025 } };
	v->vfo_last = true;	// the setting's default: from the VFO on the last cell
	if (strcmp(what, "call") == 0) {
		v->state = TETRA_FOLLOWING;
		v->follow = v->playing = true;
		v->hz = 391737500;
		v->quality = 93;
		v->ssi = 10201;
		v->party = 1002003;
	} else if (strcmp(what, "enc") == 0) {
		v->ssi = 10410;
		v->enc = true;
	} else if (strcmp(what, "private") == 0) {
		v->individual = true;
	} else if (strcmp(what, "privateplay") == 0) {
		tetra_rx_private(&sim_tetra, true);
		v->individual = v->playing = true;
		v->ssi = 1002117;
		v->party = 1002003;
	} else if (strncmp(what, "novoice", 7) == 0) {	// "novoicecall": with a call that would be heard
		v->voice = false;
		if (what[7]) {
			v->playing = true;
			v->ssi = 10201;
			v->party = 1002003;
		}
	} else if (strncmp(what, "direct", 6) == 0) {
		*v = (tetra_view_t){ .state = TETRA_CAMPED, .voice = true, .direct = true, .quality = 100, .hz = 433500000,
			.rssi_dbm = -84, .off_hz = 310, .last_ssi = 10305, .last_party = 1002117, .last_ms = now_ms - 48000u };
		if (strcmp(what, "directcall") == 0 || strcmp(what, "directheld") == 0) {
			v->cell = true;
			v->mcc = 999;
			v->mnc = 12;
			v->calls = 1;
			v->comm = 1;
			v->relay = 677;
			v->ssi = 10201;
			v->held = what[6] == 'h';
			v->playing = !v->held;
			v->party = v->held ? 0 : 1002003;
		} else if (strcmp(what, "directhidden") == 0) {
			v->enc = true;
		} else if (strcmp(what, "directnet") == 0) {
			v->network = true;
		}
	} else if (strcmp(what, "search") == 0) {
		v->state = TETRA_LOST;
		v->cell = v->sysinfo = false;
		v->quality = 0xFF;
		v->nb_n = 0;
		v->scan = TETRA_SCAN_LEVELS;
		v->scan_percent = 37;
		v->hz = 391850000;
	} else if (strcmp(what, "unmarked") == 0) {
		v->ssi = 12001;
	} else if (strcmp(what, "trying") == 0 || strcmp(what, "lost") == 0) {
		v->state = what[0] == 't' ? TETRA_TRYING : TETRA_LOST;
		v->cell = v->sysinfo = false;
		v->quality = 0xFF;
		v->nb_n = 0;
	}
}

bool ui_svc_tetra_view(tetra_view_t *v)
{
	if (sim_tetra_none)
		return false;
	if (!sim_tetra.heard[0].ssi)
		sim_tetra_set("idle");
	*v = sim_tetra_view;
	if (radio_mode_tetra(view.ch.mode)) {
		v->direct = view.ch.mode == RADIO_MODE_TETRA_DMO;
		v->hz = view.ch.rx_hz;
	}
	v->filter = sim_tetra.filter;
	v->private_calls = sim_tetra.follow.private_calls;
	for (unsigned i = 0; i < TETRA_HEARD_MAX; i++)
		v->marks = (uint8_t)(v->marks + sim_tetra.heard[i].mark);
	return true;
}

bool ui_svc_tetra_group(uint8_t i, tetra_heard_t *g) { return tetra_rx_group(&sim_tetra, i, g); }
bool ui_svc_tetra_mark(uint32_t ssi, bool on) { return tetra_rx_mark(&sim_tetra, ssi, on); }
void ui_svc_tetra_filter(bool on) { tetra_rx_filter(&sim_tetra, on); }
void ui_svc_tetra_private(bool on) { tetra_rx_private(&sim_tetra, on); }
void ui_svc_tetra_direct(bool on) { sim_tetra_set(on ? "direct" : "idle"); }
void ui_svc_tetra_tune(uint32_t hz)
{
	sim_tetra_view.hz = hz;
	sim_tetra_view.scan = TETRA_SCAN_OFF;
}
bool ui_svc_tetra_search(const uint32_t *hz, uint8_t n)
{
	if (sim_tetra_view.direct) {
		sim_tetra_view.scan = TETRA_SCAN_ROUND;
		sim_tetra_view.hz = n ? hz[0] : tetra_bands[sim_tetra_view.band].lo_hz;
	} else {
		bool by_itself = sim_tetra_view.search;
		sim_tetra_set("search");
		sim_tetra_view.search = by_itself;
	}
	return true;
}
void ui_svc_tetra_search_stop(void) { sim_tetra_view.scan = TETRA_SCAN_OFF; }
void ui_svc_tetra_search_skip(void) { sim_tetra_view.scan = TETRA_SCAN_ROUND; }
void ui_svc_tetra_search_auto(bool on) { sim_tetra_view.search = on; }
void ui_svc_tetra_vfo_last(bool on) { sim_tetra_view.vfo_last = on; }
bool ui_svc_tetra_band(uint8_t i) { return i < TETRA_BANDS; }
void ui_svc_tetra_band_set(uint8_t i) { sim_tetra_view.band = i; }
void ui_svc_tetra_cells(void) { sim_tetra_view.scan = TETRA_SCAN_DONE; }
bool ui_svc_tetra_cell(uint8_t i, tetra_scan_cell_t *c)
{
	static const tetra_scan_cell_t found[] = { { .hz = 391012500, .mcc = 999, .mnc = 12, .la = 1021, .dbm = -78, .cc = 5 },
						   { .hz = 393487500, .mcc = 999, .mnc = 40, .la = 7, .dbm = -97, .cc = 1 } };

	if (sim_tetra_view.scan != TETRA_SCAN_DONE || i >= sizeof found / sizeof *found)
		return false;
	*c = found[i];
	return true;
}
bool ui_svc_tetra_now(tetra_mem_t *m)
{
	memset(m, 0, sizeof *m);
	m->hz = sim_tetra_view.hz;
	m->direct = sim_tetra_view.direct;
	return true;
}
void ui_svc_tetra_recall(const tetra_mem_t *m)
{
	sim_tetra_set(m->direct ? "direct" : "idle");
	sim_tetra_view.hz = m->hz;
}
#endif
