// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Tools > Position with CONFIG_GPS_SKY (docs/spec/ui.md 2.3): the board GPS on four pages, Up / Down (the knob, the
// digits) to turn them. Status: the fix, satellites, position, altitude, speed, dilution, time. Sky: where each
// satellite is (a polar plot, north up), filled when the fix uses it. Signal: each satellite with a signal as a bar. Grid:
// the Maidenhead locator large, the position in degrees, minutes and seconds. Nothing is kept: every draw reads the
// service again, the satellites one at a time.
#include "config.h"
#if CONFIG_GPS_SKY
#include <string.h>
#if CONFIG_GPS_UTM
#endif
#include "ui_nav.h"
#include "fmt.h"
#include "i18n.h"

enum { PG_STATUS, PG_SKY, PG_SIGNAL, PG_GRID, PG_CLOCK, PG_COUNT };
static const tr_id_t page_names[PG_COUNT] = { TRN(GPS_TITLE_STATUS, "Status"), TRN(GPS_TITLE_SKY, "Sky"),
	TRN(GPS_TITLE_SIGNAL, "Signal"), TRN(WORD_GRID, "Grid"), TRN(GPS_TITLE_CLOCK, "Clock") };
static const char sys_letter[UI_GNSS_COUNT] = { 'G', 'R', 'E', 'C', 'J' };
static const char *const sys_names[UI_GNSS_COUNT] = { "GPS", "GLONASS", "Galileo", "BeiDou", "QZSS" };
static const char *const sys_short[UI_GNSS_COUNT] = { "GPS", "GLO", "GAL", "BDS", "QZS" };
#define SNR_FULL	50	// dB-Hz for a full bar: a strong satellite under open sky

static uint8_t page;

// A tall panel has room for the grid on Status, without a separate Grid page
static uint8_t page_count(void)
{
	return gfx_height() >= UI_TALL_PX ? PG_COUNT - 1 : PG_COUNT;
}

// A system's color; every one is also named in the legend (P5). Ink on a monochrome panel
static color_t sys_color(uint8_t sys)
{
	static const color_t dark[UI_GNSS_COUNT] = {
		RGB565(0x40, 0xA0, 0xFF), RGB565(0xFF, 0x60, 0x60), RGB565(0xF0, 0xC8, 0x30), RGB565(0x40, 0xD8, 0x80),
		RGB565(0xC8, 0x88, 0xFF),
	};
	static const color_t light[UI_GNSS_COUNT] = {
		RGB565(0x00, 0x58, 0xC8), RGB565(0xC0, 0x18, 0x18), RGB565(0x98, 0x70, 0x00), RGB565(0x00, 0x80, 0x38),
		RGB565(0x78, 0x30, 0xC0),
	};
	if (!CONFIG_UI_COLOR || gfx_bpp() == 1 || sys >= UI_GNSS_COUNT)
		return ui_col.fg;
	bool light_bg = ((ui_col.bg >> 5) & 0x3Fu) > 0x20u;
	return light_bg ? light[sys] : dark[sys];
}

// sin x 256 of a whole degree, from a 6 degree table
static int isin(int deg)
{
	static const uint16_t q[16] = { 0, 27, 53, 79, 104, 128, 150, 171, 190, 207, 222, 234, 243, 250, 255, 256 };
	deg %= 360;
	if (deg < 0)
		deg += 360;
	int sign = deg >= 180 ? -1 : 1;
	deg %= 180;
	if (deg > 90)
		deg = 180 - deg;
	int i = deg / 6, r = deg % 6;
	int v = q[i] + (i < 15 ? (q[i + 1] - q[i]) * r / 6 : 0);
	return sign * v;
}

static void circle(int cx, int cy, int r, color_t c)
{
	int x = r, y = 0, e = 1 - r;
	while (x >= y) {
		gfx_pixel(cx + x, cy + y, c); gfx_pixel(cx - x, cy + y, c);
		gfx_pixel(cx + x, cy - y, c); gfx_pixel(cx - x, cy - y, c);
		gfx_pixel(cx + y, cy + x, c); gfx_pixel(cx - y, cy + x, c);
		gfx_pixel(cx + y, cy - x, c); gfx_pixel(cx - y, cy - x, c);
		y++;
		if (e < 0) {
			e += 2 * y + 1;
		} else {
			x--;
			e += 2 * (y - x) + 1;
		}
	}
}

static void disc(int cx, int cy, int r, color_t c)
{
	int dx = r;
	for (int dy = 0; dy <= r; dy++) {
		while (dx * dx + dy * dy > r * r + r)
			dx--;
		gfx_hline(cx - dx, cy + dy, 2 * dx + 1, c);
		gfx_hline(cx - dx, cy - dy, 2 * dx + 1, c);
	}
}

// The Maidenhead locator to 6 characters ("FN42li")
static void locator(char out[7], int32_t lat_e7, int32_t lon_e7)
{
	uint32_t lo = (uint32_t)lon_e7 + 1800000000u, la = (uint32_t)lat_e7 + 900000000u;	// unsigned: no overflow east of 34.7 E
	if (lo >= 3600000000u)
		lo = 3599999999u;
	if (la >= 1800000000u)
		la = 1799999999u;
	out[0] = (char)('A' + lo / 200000000u);
	out[1] = (char)('A' + la / 100000000u);
	lo %= 200000000u;
	la %= 100000000u;
	out[2] = (char)('0' + lo / 20000000u);
	out[3] = (char)('0' + la / 10000000u);
	out[4] = (char)('a' + (lo % 20000000u) * 24u / 20000000u);
	out[5] = (char)('a' + (la % 10000000u) * 24u / 10000000u);
	out[6] = 0;
}

// 42 21'36.4"N
static void sb_dms(sbuf_t *b, int32_t e7, char pos, char neg)
{
	uint32_t a = (uint32_t)(e7 < 0 ? -e7 : e7);
	uint64_t m = (uint64_t)(a % 10000000u) * 60u;	// minutes x 1e7
	uint32_t s10 = (uint32_t)((m % 10000000u) * 600u / 10000000u);
	sb_u32(b, a / 10000000u, 1);
	sb_chr(b, ' ');
	sb_u32(b, (uint32_t)(m / 10000000u), 2);
	sb_chr(b, '\'');
	sb_u32(b, s10 / 10u, 2);
	sb_chr(b, '.');
	sb_u32(b, s10 % 10u, 1);
	sb_str(b, "\"");
	sb_chr(b, e7 < 0 ? neg : pos);
}

static void sb_dop(sbuf_t *b, uint16_t d10)
{
	sb_u32(b, d10 / 10u, 1);
	sb_chr(b, '.');
	sb_u32(b, d10 % 10u, 1);
	sb_str(b, d10 <= 20u ? TR(GPS_VALUE_GOOD, " good") : d10 <= 50u ? TR(GPS_VALUE_FAIR, " fair") :
		TR(GPS_VALUE_POOR, " poor"));
}

static const char *fix_word(const ui_position_t *p)
{
	if (p->fix)	// mode 0: no GSA heard, so the receiver didn't say which
		return p->mode == 3 ? TR(GPS_STATE_3D_FIX, "3D Fix") : p->mode == 2 ? TR(GPS_STATE_2D_FIX, "2D Fix") :
			TR(GPS_STATE_FIX, "Fix");
	return p->in_view > 0 ? TR(GPS_STATE_SEARCHING, "Searching") : TR(GPS_STATE_NO_SIGNAL, "No signal");
}

// Satellites the fix uses and those tracked (a signal), per system: the legend's numbers
static void count_sats(uint8_t used[UI_GNSS_COUNT], uint8_t seen[UI_GNSS_COUNT])
{
	ui_gps_sat_t s;
	memset(used, 0, UI_GNSS_COUNT);
	memset(seen, 0, UI_GNSS_COUNT);
	for (uint8_t i = 0; ui_svc_gps_sat(i, &s); i++) {
		if (s.sys >= UI_GNSS_COUNT)
			continue;
		seen[s.sys]++;
		used[s.sys] += s.used;
	}
}

// "label  value" rows from y; false once the next would run into the hint row
static bool row(int *y, const char *label, const char *value, color_t vc)
{
	const font_t *f = ui_layout.small;
	if (*y + f->h > ui_layout.hint_y)
		return false;
	int x = gfx_text(f, 0, *y, label, ui_col.dim);
	gfx_text(f, x + f->w, *y, value, vc);
	*y += f->h + (ui_layout.row_h > f->h ? 1 : 0);
	return true;
}

#if CONFIG_GPS_UTM
typedef struct {
	uint8_t zone;
	uint32_t east, north;
} gps_utm_t;

// N2UGS: sine, cosine and square root for the projection without libm, whose double sin and cos carry an argument
// reduction for any angle (about 5 KB). Here |x| <= 1.47 rad (latitude up to 84 degrees): Taylor series to x^19 / x^18
// are exact to double precision there; the root's argument (1 - e2 sin^2) lies in 0.993..1, where Newton from 1 settles
// in a few steps
static double utm_sin(double x)
{
	double x2 = x * x, t = x, s = x;
	for (int n = 2; n < 20; n += 2) {
		t *= -x2 / (double)(n * (n + 1));
		s += t;
	}
	return s;
}

static double utm_cos(double x)
{
	double x2 = x * x, t = 1.0, s = 1.0;
	for (int n = 1; n < 19; n += 2) {
		t *= -x2 / (double)(n * (n + 1));
		s += t;
	}
	return s;
}

static double utm_sqrt(double v)
{
	double r = 1.0;
	for (int i = 0; i < 6; i++)
		r = 0.5 * (r + v / r);
	return r;
}

// WGS 84. Snyder, USGS PP 1395, equations (8-9), (8-10), (3-21).
static bool project_utm(int32_t lat_e7, int32_t lon_e7, gps_utm_t *utm)
{
	if (lat_e7 < -800000000 || lat_e7 > 840000000 || lon_e7 < -1800000000 || lon_e7 > 1800000000)
		return false;
	unsigned zone = lon_e7 == 1800000000 ? 60u : (uint32_t)(lon_e7 + 1800000000LL) / 60000000u + 1u;
	if (lat_e7 >= 560000000 && lat_e7 < 640000000 && lon_e7 >= 30000000 && lon_e7 < 120000000)
		zone = 32;
	if (lat_e7 >= 720000000 && lon_e7 >= 0 && lon_e7 < 420000000)
		zone = lon_e7 < 90000000 ? 31 : lon_e7 < 210000000 ? 33 : lon_e7 < 330000000 ? 35 : 37;
	const double rad = 0.017453292519943295;
	const double a = 6378137.0, k = 0.9996;
	const double e2 = 0.0066943799901413165, e4 = e2 * e2, e6 = e4 * e2;
	const double ep2 = e2 / (1.0 - e2);
	double phi = lat_e7 * (1e-7 * rad);
	double dlambda = (lon_e7 * 1e-7 - ((int)zone * 6 - 183)) * rad;
	double s = utm_sin(phi), c = utm_cos(phi), s2 = s * s, c2 = c * c;
	double t = s2 / c2, ecc = ep2 * c2;
	double v = a / utm_sqrt(1.0 - e2 * s2);
	double d = dlambda * c, d2 = d * d, d4 = d2 * d2;
	// sin(2 phi), sin(4 phi), and sin(6 phi) from the same sine and cosine.
	double s2p = 2.0 * s * c, s4p = 2.0 * s2p * (c2 - s2);
	double s6p = s2p * (3.0 - 4.0 * s2p * s2p);
	double m = a * ((1.0 - e2 / 4.0 - 3.0 * e4 / 64.0 - 5.0 * e6 / 256.0) * phi
		 - (3.0 * e2 / 8.0 + 3.0 * e4 / 32.0 + 45.0 * e6 / 1024.0) * s2p
		 + (15.0 * e4 / 256.0 + 45.0 * e6 / 1024.0) * s4p - (35.0 * e6 / 3072.0) * s6p);
	double east = 500000.0 + k * v * d * (1.0 + (1.0 - t + ecc) * d2 / 6.0
		 + (5.0 - 18.0 * t + t * t + 72.0 * ecc - 58.0 * ep2) * d4 / 120.0);
	double north = k * (m + v * (s / c) * d2 * (0.5 + (5.0 - t + 9.0 * ecc + 4.0 * ecc * ecc) * d2 / 24.0
		 + (61.0 - 58.0 * t + t * t + 600.0 * ecc - 330.0 * ep2) * d4 / 720.0));
	if (lat_e7 < 0)
		north += 10000000.0;
	utm->zone = (uint8_t)zone;
	utm->east = (uint32_t)(east + 0.5);
	utm->north = (uint32_t)(north + 0.5);
	return true;
}

static bool draw_utm(const ui_position_t *p, int *y)
{
	static int32_t lat, lon;
	static bool valid, cached;
	static gps_utm_t u;
	if (!cached || lat != p->lat_e7 || lon != p->lon_e7) {
		lat = p->lat_e7;
		lon = p->lon_e7;
		valid = project_utm(lat, lon, &u);
		cached = true;
	}
	if (!valid)
		return row(y, "UTM", "-", ui_col.dim);

	char buf[24];
	sbuf_t b;
	sb_init(&b, buf, sizeof buf);
	sb_u32(&b, u.zone, 1);
	sb_chr(&b, lat < 0 ? 'S' : 'N');
	sb_chr(&b, ' ');
	sb_u32(&b, u.east, 1);
	sb_chr(&b, 'E');
	if (!row(y, "UTM", buf, ui_col.fg))
		return false;
	sb_init(&b, buf, sizeof buf);
	sb_u32(&b, u.north, 1);
	sb_chr(&b, 'N');
	return row(y, "", buf, ui_col.fg);
}
#endif

static bool draw_coordinates(const ui_position_t *p, int *y, int32_t format, bool grid_in_heading)
{
#if CONFIG_GPS_UTM
	if (format == UI_POS_UTM)
		return draw_utm(p, y);
#endif
	if (format == UI_POS_GRID) {
		if (grid_in_heading)
			return true;
		char loc[7];
		locator(loc, p->lat_e7, p->lon_e7);
		return row(y, TR(WORD_GRID, "Grid"), loc, ui_col.fg);
	}
	void (*coord)(sbuf_t *, int32_t, char, char) = format == UI_POS_DMS ? sb_dms : sb_coord;
	char buf[24];
	sbuf_t b;
	sb_init(&b, buf, sizeof buf);
	coord(&b, p->lat_e7, 'N', 'S');
	if (!row(y, TR(GPS_LABEL_LAT, "Lat"), buf, ui_col.fg))
		return false;
	sb_init(&b, buf, sizeof buf);
	coord(&b, p->lon_e7, 'E', 'W');
	return row(y, TR(GPS_LABEL_LON, "Lon"), buf, ui_col.fg);
}

static void draw_status(const ui_position_t *p, int y)
{
	char buf[32];
	sbuf_t b;
	const font_t *big = gfx_width() >= 200 ? ui_layout.large : ui_layout.medium;
	bool grid = gfx_height() >= UI_TALL_PX && p->fix;	// tall panels have no separate Grid page
	gfx_text(big, 0, y, fix_word(p), p->fix ? ui_col.rx : ui_col.warn);
	if (grid) {
		char loc[7];
		locator(loc, p->lat_e7, p->lon_e7);
		gfx_text(big, gfx_width() - gfx_text_width(big, loc) - 2, y, loc, ui_col.fg);
	}
	y += big->h + 1;
	// Keep the speed and coordinates above secondary data on displays with few rows.
	if (p->fix && p->speed_kmh != 0xFFFFu) {
		sb_init(&b, buf, sizeof buf);
		sb_u32(&b, p->speed_kmh, 1);
		sb_str(&b, " km/h");
		if (p->course != 0xFFFFu) {
			sb_chr(&b, ' ');
			sb_compass(&b, p->course);
		}
		if (!row(&y, TR(LABEL_SPEED, "Speed"), buf, ui_col.fg))
			return;
	}
	if (p->fix && !draw_coordinates(p, &y, ui_svc_setting_get(UI_SET_POS_FORMAT), grid))
		return;
	sb_init(&b, buf, sizeof buf);
	sb_u32(&b, p->sats, 1);
	sb_str(&b, TR(GPS_BODY_USED, " used, "));
	sb_u32(&b, p->in_view, 1);
	sb_str(&b, TR(GPS_BODY_SEEN, " seen"));
	if (!row(&y, TR(GPS_LABEL_SATS, "Sats"), buf, ui_col.fg))
		return;
	if (p->fix && p->alt_ok) {
		sb_init(&b, buf, sizeof buf);
		sb_i32(&b, p->alt_m);
		sb_str(&b, " m");
		if (!row(&y, TR(GPS_LABEL_ALT, "Alt"), buf, ui_col.fg))
			return;
	}
	if (p->hdop10 != 0xFFFFu && p->fix) {
		sb_init(&b, buf, sizeof buf);
		sb_dop(&b, p->hdop10);
		if (!row(&y, "HDOP", buf, ui_col.fg))
			return;
	}
	if (p->fix && p->utc_hms != 0xFFFFFFFFu) {	// the time of the last fix: stale once it's lost
		sb_init(&b, buf, sizeof buf);
		sb_u32(&b, p->utc_hms / 10000u, 2);
		sb_chr(&b, ':');
		sb_u32(&b, p->utc_hms / 100u % 100u, 2);
		sb_chr(&b, ':');
		sb_u32(&b, p->utc_hms % 100u, 2);
		row(&y, "UTC", buf, ui_col.fg);
	}
}

// The systems heard: "GPS 6/9" (used / seen) in their colors, one a line in cols columns of col_w from x, y
static void legend(int x, int y, int cols, int col_w, const uint8_t used[], const uint8_t seen[])
{
	const font_t *f = ui_layout.small;
	bool full = gfx_text_width(f, "GLONASS 10/10") <= col_w;
	char buf[16];
	sbuf_t b;
	int k = 0;
	for (uint8_t s = 0; s < UI_GNSS_COUNT; s++) {
		if (seen[s] == 0)
			continue;
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, full ? sys_names[s] : sys_short[s]);
		sb_chr(&b, ' ');
		sb_u32(&b, used[s], 1);
		sb_chr(&b, '/');
		sb_u32(&b, seen[s], 1);
		int ly = y + (k / cols) * (f->h + 1);
		if (ly + f->h > ui_layout.hint_y)
			return;
		gfx_text(f, x + (k % cols) * col_w, ly, buf, sys_color(s));
		k++;
	}
}

// Where a satellite sits on a sky plot of radius r around cx, cy; false without a known position
static bool sky_xy(const ui_gps_sat_t *s, int cx, int cy, int r, int *x, int *y)
{
	if (s->elev == 0xFFu || s->az == 0xFFFFu)
		return false;
	int d = r * (90 - s->elev) / 90;
	*x = cx + d * isin(s->az) / 256;
	*y = cy - d * isin(s->az + 90) / 256;
	return true;
}

// "G12": the system's letter and the number
static void sat_label(char lb[4], const ui_gps_sat_t *s)
{
	sbuf_t b;
	lb[0] = sys_letter[s->sys < UI_GNSS_COUNT ? s->sys : 0];
	sb_init(&b, lb + 1, 3);
	sb_u32(&b, s->num, 1);
}

// A label box clear of every other dot and of the labels drawn so far, each found again from its satellite: the stack
// is too tight for a table of boxes
static bool label_clear(uint8_t i, uint32_t labeled, uint32_t left, int lx, int ly, int lw, int cx, int cy, int r,
	int dot)
{
	const font_t *t = ui_layout.tiny;
	ui_gps_sat_t o;
	for (uint8_t j = 0; ui_svc_gps_sat(j, &o); j++) {
		int ox, oy;
		if (j == i || !sky_xy(&o, cx, cy, r, &ox, &oy))
			continue;
		if (lx <= ox + dot && ox - dot < lx + lw && ly <= oy + dot && oy - dot < ly + t->h)
			return false;
		if (j < 32 && ((labeled >> j) & 1u)) {
			char ol[4];
			sat_label(ol, &o);
			int ow = gfx_text_width(t, ol);
			int olx = (left >> j) & 1u ? ox - dot - 1 - ow : ox + dot + 1, oly = oy - t->h / 2;
			if (lx <= olx + ow && olx <= lx + lw && ly <= oly + t->h && oly <= ly + t->h)	// a pixel apart
				return false;
		}
	}
	return true;
}

static void draw_sky(const ui_position_t *p, int y)
{
	int w = gfx_width(), h = ui_layout.hint_y - y - 1;
	uint8_t used[UI_GNSS_COUNT], seen[UI_GNSS_COUNT];
	count_sats(used, seen);
	int systems = 0;
	for (uint8_t i = 0; i < UI_GNSS_COUNT; i++)
		systems += seen[i] > 0;
	bool below = gfx_height() > w;		// a tall panel: the legend under the plot, two columns
	int side = below ? w : (h < w ? h : w);
	int legend_h = (systems + 1) / 2 * (ui_layout.small->h + 1) + 3;
	if (below && side > h - legend_h)
		side = h - legend_h;
	int r = side / 2 - 1;
	int cx = below ? w / 2 : r + 1, cy = y + r + 1;
	const font_t *t = ui_layout.tiny;
	circle(cx, cy, r, ui_col.line);
	circle(cx, cy, r / 2, ui_col.line);	// 45 degrees
	gfx_hline(cx - r, cy, 2 * r + 1, ui_col.line);
	gfx_vline(cx, cy - r, 2 * r + 1, ui_col.line);
	gfx_text(t, cx + 2, cy - r, "N", ui_col.dim);
	int dot = r >= 40 ? 3 : 2;
	bool labels = r >= 40;
	ui_gps_sat_t s;
	uint8_t drawn = 0;
	uint32_t labeled = 0, left = 0;	// bit i: satellite i has its label, on the left of its dot
	int right = below ? w : cx + r + 3;	// labels stay off the legend
	for (uint8_t i = 0; ui_svc_gps_sat(i, &s); i++) {
		int sx, sy;
		if (!sky_xy(&s, cx, cy, r, &sx, &sy))
			continue;
		color_t c = s.snr == 0 ? ui_col.dim : sys_color(s.sys);
		if (s.used)
			disc(sx, sy, dot, c);
		else
			circle(sx, sy, dot, c);
		if (labels && i < 32) {
			char lb[4];
			sat_label(lb, &s);
			int lw = gfx_text_width(t, lb), ly = sy - t->h / 2;
			for (uint32_t on_left = 0; on_left < 2; on_left++) {	// right of the dot, else left
				int lx = on_left ? sx - dot - 1 - lw : sx + dot + 1;
				if (lx >= 0 && lx + lw <= right && label_clear(i, labeled, left, lx, ly, lw, cx, cy, r, dot)) {
					gfx_text(t, lx, ly, lb, c);
					labeled |= 1u << i;
					left |= on_left << i;
					break;
				}
			}
		}
		drawn++;
	}
	if (drawn == 0)
		gfx_text(ui_layout.small, 0, y, p->in_view ? TR(GPS_EMPTY_NO_POSITIONS, "No positions yet") :
			TR(GPS_EMPTY_NO_SATELLITES, "No satellites yet"),
			 ui_col.dim);
	if (below)
		legend(0, cy + r + 3, 2, w / 2, used, seen);
	else
		legend(cx + r + 4, y, 1, w - (cx + r + 4), used, seen);
}

static void draw_signal(const ui_position_t *p, int y)
{
	int w = gfx_width();
	const font_t *t = ui_layout.tiny;
	char buf[40];	// room for a translation longer than "12 of 14 in the fix"
	sbuf_t b;
	sb_init(&b, buf, sizeof buf);
	sb_u32(&b, p->sats, 1);
	sb_str(&b, TR(PART_OF, " of "));
	sb_u32(&b, p->in_view, 1);
	sb_str(&b, TR(GPS_BODY_IN_THE_FIX, " in the fix"));
	gfx_text(ui_layout.small, 0, y, buf, ui_col.fg);
	y += ui_layout.small->h + 2;
	ui_gps_sat_t s;
	uint8_t n = 0;		// bars: the satellites with a signal (one without has no bar to show)
	for (uint8_t i = 0; ui_svc_gps_sat(i, &s); i++)
		n += s.snr > 0;
	if (n == 0)
		return;
	int pitch = w / n;
	if (pitch > 24)
		pitch = 24;
	if (pitch < 3)
		pitch = 3;
	// The numbers under the bars: one row where two digits fit a bar, else two rows taking turns (each number
	// then has two bars' width), else none
	int need = t->w * 2 + 2;
	int rows = pitch >= need ? 1 : 2 * pitch >= need ? 2 : 0;
	int base = ui_layout.hint_y - 2 - rows * t->h;
	int hmax = base - y;
	if (hmax < 4)
		return;
	uint8_t k = 0;
	for (uint8_t i = 0; k < n && (k + 1) * pitch <= w && ui_svc_gps_sat(i, &s); i++) {
		if (s.snr == 0)
			continue;
		int x = k++ * pitch, bw = pitch - 1;
		int bh = s.snr * hmax / SNR_FULL;
		bh = bh > hmax ? hmax : bh < 1 ? 1 : bh;
		color_t c = sys_color(s.sys);
		if (s.used)
			gfx_fill(x, base - bh, bw, bh, c);
		else
			gfx_rect(x, base - bh, bw, bh, c);
		if (rows > 0) {
			char lb[4];
			sbuf_t lbb;
			sb_init(&lbb, lb, sizeof lb);
			sb_u32(&lbb, s.num, 1);
			int lx = x + (bw - gfx_text_width(t, lb)) / 2;
			gfx_text(t, lx < 0 ? 0 : lx, base + 1 + (rows == 2 && (k & 1) == 0 ? t->h : 0), lb, c);
		}
	}
	gfx_hline(0, base, w, ui_col.line);
}

static void draw_grid(const ui_position_t *p, int y)
{
	int w = gfx_width();
	char buf[24];
	sbuf_t b;
	if (!p->fix) {
		gfx_text(ui_layout.small, 0, y, TR(GPS_EMPTY_NO_FIX, "No fix yet"), ui_col.warn);
		return;
	}
	char loc[7];
	locator(loc, p->lat_e7, p->lon_e7);
	const font_t *big = gfx_text_width(ui_layout.large, loc) <= w ? ui_layout.large : ui_layout.medium;
	gfx_text(big, (w - gfx_text_width(big, loc)) / 2, y, loc, ui_col.fg);
	y += big->h + 2;
	sb_init(&b, buf, sizeof buf);
	sb_dms(&b, p->lat_e7, 'N', 'S');
	if (!row(&y, "", buf, ui_col.fg))
		return;
	sb_init(&b, buf, sizeof buf);
	sb_dms(&b, p->lon_e7, 'E', 'W');
	if (!row(&y, "", buf, ui_col.fg))
		return;
	sb_init(&b, buf, sizeof buf);
	sb_coord(&b, p->lat_e7, 'N', 'S');
	if (!row(&y, "", buf, ui_col.dim))
		return;
	sb_init(&b, buf, sizeof buf);
	sb_coord(&b, p->lon_e7, 'E', 'W');
	row(&y, "", buf, ui_col.dim);
}

static void draw_clock(const ui_position_t *p, int y)
{
	if (!p->fix || p->utc_hms == 0xFFFFFFFFu) {
		gfx_text(ui_layout.small, 0, y, TR(GPS_EMPTY_NO_FIX, "No fix yet"), ui_col.warn);
		return;
	}
	char text[16];
	sbuf_t b;
	sb_init(&b, text, sizeof text);
	sb_u32(&b, p->utc_hms / 10000u, 2);
	sb_chr(&b, ':');
	sb_u32(&b, p->utc_hms / 100u % 100u, 2);
	sb_chr(&b, ':');
	sb_u32(&b, p->utc_hms % 100u, 2);
	if (!row(&y, "UTC", text, ui_col.fg) || p->utc_date == 0)
		return;
	sb_init(&b, text, sizeof text);
	sb_u32(&b, p->utc_date % 100u + 2000u, 4);
	sb_chr(&b, '-');
	sb_u32(&b, p->utc_date / 100u % 100u, 2);
	sb_chr(&b, '-');
	sb_u32(&b, p->utc_date / 10000u, 2);
	row(&y, TR(GPS_LABEL_DATE, "Date"), text, ui_col.fg);
}

static void gps_draw(void)
{
	ui_position_t p;
	gfx_clear(ui_col.bg);
	uint8_t current = gfx_height() >= UI_TALL_PX && page == PG_GRID ? PG_CLOCK : page;
	int y = ui_draw_top(ui_view(), &ui_st, "GPS", tr(page_names[current])) + 2;
	if (!ui_svc_position(&p)) {
		gfx_text(ui_layout.small, 0, y, TR(GPS_WHY_NO_GPS_OR_OFF, "No GPS, or it is off"), ui_col.warn);
		gfx_text(ui_layout.small, 0, y + ui_layout.small->h + 2,
			TR(GPS_FIX_SETTINGS_LOCATION, "Settings > Location"), ui_col.dim);
	} else {
		switch (current) {
		case PG_SKY: draw_sky(&p, y); break;
		case PG_SIGNAL: draw_signal(&p, y); break;
		case PG_GRID: draw_grid(&p, y); break;
		case PG_CLOCK: draw_clock(&p, y); break;
		default: draw_status(&p, y); break;
		}
	}
	ui_draw_bottom(&ui_st, TR(GPS_HINT, "Up Down page  Back"));
	ui_draw_banner(&ui_st);
}

static bool gps_key(const input_event_t *ev)
{
	int dir = 0;
	if (ev->action == ACT_ENC_STEP) {
		dir = ev->value > 0 ? 1 : ev->value < 0 ? -1 : 0;
	} else if (ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_REPEAT) {
		if (ev->action == ACT_NAV_DOWN || ev->action == ACT_NAV_RIGHT)
			dir = 1;
		else if (ev->action == ACT_NAV_UP || ev->action == ACT_NAV_LEFT)
			dir = -1;
		else if (ev->gesture == GESTURE_PRESS && ev->action >= ACT_DIGIT_1 && ev->action < ACT_DIGIT_1 + page_count()) {
			page = (uint8_t)(ev->action - ACT_DIGIT_1);
			ui_dirty();
			return true;
		}
	}
	if (dir == 0)
		return false;
	uint8_t n = page_count();
	page = (uint8_t)((page + n + dir) % n);
	ui_dirty();
	return true;
}

static void gps_enter(void)
{
	page = PG_STATUS;
}

const ui_scr_def_t ui_gps_screen = {
	.name = "gps", .flags = SF_FIELD, .key = gps_key, .draw = gps_draw, .enter = gps_enter,
};
#endif
