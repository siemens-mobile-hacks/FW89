/* SPDX-License-Identifier: MIT */
/*
 * The chrome (doc/ui/README.md): status bar, header and softkey bar, as in the mockups' .sb,
 * .hd and .sk.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/bus.h>
#include <fw89/system/bluetooth.h>
#include <fw89/settings.h>
#include <platform/cpu.h>

#include "ui/core.h"
#include "../appmgr/idle.h"
#include "ui/sounds.h"

/* The battery (doc/ui/README.md, "Status bar"): a pack's picture for the level, or FW89's own drawn on the
 * pixel grid, filled in proportion to the charge, with a bolt beside it while it charges. With the
 * percentage in it (FW89_SYSTEM_SETTING_BATTERY_PERCENT) it is always FW89's own: larger, and the fill is soft, so that
 * the digits stand out from the filled and from the empty part. */

#define BATTERY_LOW_PCT 20 /* in the critical colour up to here */

enum {
	BATTERY_W = UI_DENSITY_COMPACT ? 13 : 17,
	BATTERY_H = UI_DENSITY_COMPACT ? 8 : 10,
	BATTERY_NUB_W = UI_DENSITY_COMPACT ? 1 : 2,
	BATTERY_NUB_H = 4,
	BATTERY_FILL_W = BATTERY_W - 4, /* a line around it and a gap: a step per pixel */
	NUMBERED_W = UI_DENSITY_COMPACT ? 13 : 23,
	NUMBERED_H = UI_DENSITY_COMPACT ? 9 : 13,
	NUMBERED_NUB_H = 5,
	NUMBERED_FILL_OPA = 90,
	DIGIT_H = UI_DENSITY_COMPACT ? 5 : 9,
	BOLT_W = UI_DENSITY_COMPACT ? 4 : 5,
	BOLT_H = 8,
	BOLT_GAP = 1
};
static const uint8_t bolt[BOLT_H] = { /* its rows, the leftmost pixel in bit BOLT_W - 1 */
#if UI_DENSITY_COMPACT
        0x1, 0x2, 0x6, 0xE, 0x7, 0x6, 0x4, 0x8
#else
        0x01, 0x03, 0x06, 0x0F, 0x1E, 0x0C, 0x18, 0x10
#endif
};

/* FW89's own digits for it, drawn here and not a font: only 0 to 9, and at most "100". */
static const struct digit {
	uint8_t w, rows[DIGIT_H]; /* the leftmost pixel in bit w - 1 */
} digits[10] = {
#if UI_DENSITY_COMPACT
        {3, {0x07, 0x05, 0x05, 0x05, 0x07}},
        {1, {0x01, 0x01, 0x01, 0x01, 0x01}},
        {3, {0x07, 0x01, 0x07, 0x04, 0x07}},
        {3, {0x07, 0x01, 0x07, 0x01, 0x07}},
        {3, {0x05, 0x05, 0x07, 0x01, 0x01}},
        {3, {0x07, 0x04, 0x07, 0x01, 0x07}},
        {3, {0x07, 0x04, 0x07, 0x05, 0x07}},
        {3, {0x07, 0x01, 0x01, 0x01, 0x01}},
        {3, {0x07, 0x05, 0x07, 0x05, 0x07}},
        {3, {0x07, 0x05, 0x07, 0x01, 0x07}},
#else
        {6, {0x1E, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E}},
        {4, {0x03, 0x07, 0x0F, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03}},
        {6, {0x1E, 0x33, 0x03, 0x03, 0x06, 0x0C, 0x18, 0x30, 0x3F}},
        {6, {0x1E, 0x33, 0x03, 0x03, 0x0E, 0x03, 0x03, 0x33, 0x1E}},
        {6, {0x06, 0x0E, 0x0E, 0x16, 0x16, 0x26, 0x3F, 0x06, 0x06}},
        {6, {0x3F, 0x30, 0x30, 0x3E, 0x03, 0x03, 0x03, 0x33, 0x1E}},
        {6, {0x0E, 0x18, 0x30, 0x3E, 0x33, 0x33, 0x33, 0x33, 0x1E}},
        {6, {0x3F, 0x03, 0x03, 0x06, 0x06, 0x0C, 0x0C, 0x18, 0x18}},
        {6, {0x1E, 0x33, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x33, 0x1E}},
        {6, {0x1E, 0x33, 0x33, 0x33, 0x1F, 0x03, 0x03, 0x06, 0x1C}},
#endif
};

static enum ui_color battery_color(void) {
	return ui_status.charging                      ? UI_C_SEMANTIC_SUCCESS
	       : ui_status.battery <= BATTERY_LOW_PCT ? UI_C_STATUSBAR_CRITICAL
	                                               : UI_C_STATUSBAR_FOREGROUND;
}

/* The icon packs' names for the level. */
static uint16_t battery_icon(void) {
	uint8_t b = ui_status.battery;
	return ui_status.charging ? FW89_ICON_BATTERY_CHARGING
	       : b <= 10          ? FW89_ICON_BATTERY_WARNING
	       : b <= 25          ? FW89_ICON_BATTERY_LOW
	       : b <= 50          ? FW89_ICON_BATTERY_MEDIUM
	       : b <= 80          ? FW89_ICON_BATTERY_HIGH
	                          : FW89_ICON_BATTERY_FULL;
}

/* Of the inside's columns those that are filled: none only at 0 %, all of them only from 95 %. */
static int32_t battery_fill(unsigned pct, int32_t inside) {
	int32_t w = ((int32_t)pct * inside + 50) / 100;
	if (!w && pct)
		return 1;
	return w >= inside && pct < 95 ? inside - 1 : LV_MIN(w, inside);
}

static void pixels(lv_event_t *e, const lv_draw_rect_dsc_t *d, int32_t x, int32_t y, int32_t w, int32_t h) {
	lv_area_t a;
	if (w <= 0 || h <= 0)
		return;
	lv_obj_get_coords(lv_event_get_current_target_obj(e), &a);
	a.x1 += x;
	a.y1 += y;
	a.x2 = a.x1 + w - 1;
	a.y2 = a.y1 + h - 1;
	lv_draw_rect(lv_event_get_layer(e), d, &a);
}

static void outline(lv_event_t *e, const lv_draw_rect_dsc_t *d, int32_t x, int32_t y, int32_t w, int32_t h) {
	pixels(e, d, x, y, w, 1);
	pixels(e, d, x, y + h - 1, w, 1);
	pixels(e, d, x, y + 1, 1, h - 2);
	pixels(e, d, x + w - 1, y + 1, 1, h - 2);
}

static void pixel_paint(lv_event_t *e, lv_draw_rect_dsc_t *d) {
	lv_draw_rect_dsc_init(d);
	d->bg_color = lv_obj_get_style_text_color(lv_event_get_current_target_obj(e), 0);
}

static void bitmap(lv_event_t *e, const lv_draw_rect_dsc_t *d, int32_t x, int32_t y, const uint8_t *rows,
        int32_t w, int32_t h) {
	for (int32_t row = 0; row < h; row++)
		for (int32_t col = 0, end; col < w; col = end + 1) {
			for (end = col; end < w && rows[row] >> (w - 1 - end) & 1; end++)
				;
			pixels(e, d, x + col, y + row, end - col, 1);
		}
}

static void battery_number(lv_event_t *e, const lv_draw_rect_dsc_t *d, int32_t x, unsigned pct) {
	const struct digit *g[3];
	int n = 0;
	int32_t w = -1;
	for (unsigned v = LV_MIN(pct, 100u), more = 1; more; v /= 10, more = v) {
		g[n] = &digits[v % 10];
		w += g[n++]->w + 1;
	}
	x += (NUMBERED_W - w + 1) / 2;
	while (n--) {
		bitmap(e, d, x, (NUMBERED_H - DIGIT_H) / 2, g[n]->rows, g[n]->w, DIGIT_H);
		x += g[n]->w + 1;
	}
}

enum { /* battery_draw()'s state, above the level */
	BATTERY_BOLT = 0x100,
	BATTERY_NUMBERED = 0x200
};

static void battery_draw(lv_event_t *e) {
	lv_draw_rect_dsc_t d;
	const unsigned state = (unsigned)(uintptr_t)lv_event_get_user_data(e);
	const bool numbered = state & BATTERY_NUMBERED;
	const unsigned pct = state & 0xFF;
	const int32_t w = numbered ? NUMBERED_W : BATTERY_W, h = numbered ? NUMBERED_H : BATTERY_H;
	const int32_t nub = numbered ? NUMBERED_NUB_H : BATTERY_NUB_H;
	int32_t x = 0;
	pixel_paint(e, &d);
	if (state & BATTERY_BOLT) {
		bitmap(e, &d, 0, (h - BOLT_H) / 2, bolt, BOLT_W, BOLT_H);
		x = BOLT_W + BOLT_GAP;
	}
	outline(e, &d, x, 0, w, h);
	pixels(e, &d, x + w, (h - nub) / 2, BATTERY_NUB_W, nub);
	if (pct == FW89_BATTERY_UNKNOWN)
		return;
	if (!numbered) {
		pixels(e, &d, x + 2, 2, battery_fill(pct, BATTERY_FILL_W), h - 4);
		return;
	}
	lv_draw_rect_dsc_t soft = d;
	soft.bg_opa = NUMBERED_FILL_OPA;
	pixels(e, &soft, x + 1, 1, battery_fill(pct, w - 2), h - 2);
	battery_number(e, &d, x, pct);
}

static bool battery_shown(void) {
	return ui_status.charging || ui_status.battery != FW89_BATTERY_UNKNOWN;
}

static int32_t battery_width(bool numbered, bool with_bolt) {
	return !numbered && ui_icon_in_pack(battery_icon(), UI_IS_STATUS)
	               ? ui_icon_art_px(UI_IS_STATUS)
	               : (numbered ? NUMBERED_W : BATTERY_W) + BATTERY_NUB_W +
	                         (with_bolt ? BOLT_W + BOLT_GAP : 0);
}

static void battery(lv_obj_t *bar, bool numbered, bool with_bolt) {
	if (!numbered && ui_icon_in_pack(battery_icon(), UI_IS_STATUS)) {
		ui_icon(bar, battery_icon() | FW89_ICON_FILL, UI_IS_STATUS,
		        ui_status.charging || ui_status.battery <= 10 ? battery_color()
		                                                       : UI_C_STATUSBAR_FOREGROUND);
		return;
	}
	lv_obj_t *o = ui_box(bar);
	lv_obj_set_size(o, battery_width(numbered, with_bolt), numbered ? NUMBERED_H : BATTERY_H);
	ui_set_text_color(o, battery_color(), LV_OPA_COVER);
	lv_obj_add_event_cb(o, battery_draw, LV_EVENT_DRAW_MAIN,
	        (void *)(uintptr_t)(ui_status.battery | (with_bolt ? BATTERY_BOLT : 0u) |
	                            (numbered ? BATTERY_NUMBERED : 0u)));
}

void ui_clock_text(char *buf, size_t len) {
	int h, m, wd, md, mo, y;
	ui_now(&h, &m, &wd, &md, &mo, &y);
	ui_time_text(buf, len, h, m);
}

void ui_time_text(char *buf, size_t len, int h, int m) {
	if (ui_status.h24)
		snprintf(buf, len, "%02d:%02d", h, m);
	else
		snprintf(buf, len, "%d:%02d %s", h % 12 ? h % 12 : 12, m, h < 12 ? "AM" : "PM");
}

/* The status bar's children are rebuilt on every update: it has at most seven. */
/* The signal (doc/ui/README.md, "Status bar"): four bars, the first ui_status.signal of them in
 * the text colour, the rest dim. Without service (no SIM, searching, or a cell camped on without a
 * registration: limited service, or a phone that may not transmit) an empty triangle as large as the bars,
 * so that nothing moves when the phone registers. GSM turned off: the airplane instead. Nothing
 * without GSM in this build. */
static bool in_service(void) {
	return ui_status.registration == FW89_REG_REGISTERED || ui_status.registration == FW89_REG_ROAMING;
}

static int32_t signal_bar_h(int i) {
	return ui_icon_px(UI_IS_STATUS) * (5 + 3 * i) / 14;
}

static int32_t signal_width(void) {
	return !ui_status.gsm                                 ? 0
	       : ui_status.registration == FW89_REG_RADIO_OFF ? ui_icon_art_px(UI_IS_STATUS)
	       : 4 * ((ui_icon_px(UI_IS_STATUS) - 3) / 4) + 3;
}

static void no_signal_draw(lv_event_t *e) {
	const int32_t w = signal_width(), h = ui_icon_px(UI_IS_STATUS);
	lv_draw_rect_dsc_t d;
	pixel_paint(e, &d);
	for (int32_t x = 0, below = 0; x < w - 1; x++) {
		int32_t top = ((x + 1) * h + w / 2) / w;
		pixels(e, &d, x, h - top, 1, LV_MAX(top - below, 1));
		below = top;
	}
	pixels(e, &d, w - 1, 0, 1, h);
	pixels(e, &d, 0, h - 1, w, 1);
}

static void signal_bars(lv_obj_t *bar) {
	int32_t px = ui_icon_px(UI_IS_STATUS);

	if (!ui_status.gsm)
		return;
	if (ui_status.registration == FW89_REG_RADIO_OFF) {
		ui_icon(bar, FW89_ICON_AIRPLANE | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
		return;
	}
	if (!in_service()) {
		lv_obj_t *o = ui_box(bar);
		lv_obj_set_size(o, signal_width(), px);
		ui_set_text_color(o, UI_C_STATUSBAR_FOREGROUND, LV_OPA_COVER);
		lv_obj_add_event_cb(o, no_signal_draw, LV_EVENT_DRAW_MAIN, NULL);
		return;
	}
	lv_obj_t *g = ui_row(bar, 1);
	lv_obj_set_size(g, signal_width(), px);
	lv_obj_set_flex_align(g, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
	for (int i = 0; i < 4; i++) {
		lv_obj_t *b = ui_box(g);
		lv_obj_set_size(b, (px - 3) / 4, signal_bar_h(i));
		ui_set_bg(b,
		        i < ui_status.signal ? UI_C_STATUSBAR_FOREGROUND : UI_C_STATUSBAR_FOREGROUND_MUTED,
		        LV_OPA_COVER);
	}
}

/* Settings > Display. Both readings share one label and the UI loop's one-second sample.
   The CPU needs two snapshots for an average. Free RAM needs just the current heap. */
enum cpu_fit {
	CPU_NONE,
	CPU_LOAD,
	CPU_FULL
};

static struct {
	lv_obj_t *label;
	enum cpu_fit fit;
	bool ram, ram_valid, sampled;
	uint32_t kib;
	struct cpu_snapshot last;
	uint32_t last_ms;
	bool have, shown;
	struct cpu_load load;
	char text[24];
} stats;

static void cpu_format(char *buf, size_t len, enum cpu_fit fit, const struct cpu_load *l) {
	uint32_t tenths = (l->khz + 50) / 100;

	if (fit == CPU_LOAD)
		snprintf(buf, len, "%u%%", l->pct);
	else if (tenths < 100)
		snprintf(buf, len, "%lu.%lu %u%%", (unsigned long)(tenths / 10),
		        (unsigned long)(tenths % 10), l->pct);
	else
		snprintf(buf, len, "%lu %u%%", (unsigned long)((l->khz + 500) / 1000), l->pct);
}

static int32_t text_w(enum ui_type t, const char *s) {
	lv_point_t sz;
	lv_text_get_size(&sz, s, ui_font(t), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return sz.x;
}

/* The widest text of a kind: each digit as the font's widest. */
static char widest_digit(void) {
	const lv_font_t *f = ui_font(UI_T_CAPTION);
	char d = '0';
	for (char c = '1'; c <= '9'; c++)
		if (lv_font_get_glyph_width(f, (uint32_t)c, 0) > lv_font_get_glyph_width(f, (uint32_t)d, 0))
			d = c;
	return d;
}

/* Measure the whole line. LVGL trims a space measured on its own. */
static int32_t reading_width(enum cpu_fit fit, bool ram, char d) {
	char s[24];
	const char *prefix = fit == CPU_FULL ? "000 000%" : fit == CPU_LOAD ? "000%" : "";
	const char *gap = fit != CPU_NONE && ram ? " " : "";
	snprintf(s, sizeof(s), "%s%s%s", prefix, gap, ram ? "00.0M" : "");
	for (char *c = s; *c; c++)
		if (*c == '0')
			*c = d;
	return text_w(UI_T_CAPTION, s);
}

static void stats_label_deleted(lv_event_t *e) {
	if (lv_event_get_target(e) == stats.label)
		stats.label = NULL;
}

static void stats_show(void) {
	char buf[sizeof(stats.text)] = "";
	if (!stats.label || !stats.sampled)
		return;
	if (stats.fit != CPU_NONE && stats.shown)
		cpu_format(buf, sizeof(buf), stats.fit, &stats.load);
	if (stats.ram && stats.ram_valid) {
		size_t n = strlen(buf);
		if (n)
			buf[n++] = ' ';
		if (stats.kib < 1000)
			snprintf(buf + n, sizeof(buf) - n, "%uk", (unsigned)stats.kib);
		else {
			unsigned t = (stats.kib * 10 + 512) / 1024;
			snprintf(buf + n, sizeof(buf) - n, "%u.%uM", t / 10, t % 10);
		}
	}
	if (strcmp(buf, stats.text)) {
		snprintf(stats.text, sizeof(stats.text), "%s", buf);
		lv_label_set_text_static(stats.label, stats.text);
	}
}

/* Reserve the clock or network and the icons first. Keep load and RAM together ahead of MHz. */
static int32_t stats_width(lv_obj_t *bar, int32_t used) {
	int32_t room = UI_SCREEN_W - 2 * UI_PAD - used;
	room -= (int32_t)(lv_obj_get_child_count(bar) - 1) * UI_SPACE_XS;
	char d = widest_digit();
	int32_t ram = ui_status.ram ? reading_width(CPU_NONE, true, d) : 0;
	stats.ram = ram > 0 && room >= ram;
	stats.fit = CPU_NONE;
	if (ui_status.cpu) {
		for (enum cpu_fit fit = CPU_FULL; fit != CPU_NONE; fit--) {
			int32_t width = reading_width(fit, stats.ram, d);
			if (width <= room) {
				stats.fit = fit;
				return width;
			}
		}
	}
	return stats.ram ? ram : 0;
}

static unsigned bt_icon;

/* Polled while Bluetooth is on and the screen lit: the service publishes no events. Off, it
   changes only from the UI (Settings), which is awake then. */
static uint32_t bluetooth_tick(void) {
	static uint32_t last;
	static struct fw89_bluetooth_radio_status bt;
	if (UI_SHELL_ONLY || ui_power.dark)
		return UI_TICK_NONE;
	if (ui_ms() - last < 500)
		return bt.state == FW89_BT_OFF ? UI_TICK_NONE : 500u - (ui_ms() - last);
	last = ui_ms();
	fw89_bluetooth_get_radio_status(&bt);
	unsigned icon = bt.state == FW89_BT_READY || bt.state == FW89_BT_SCANNING
	                        ? 1u + (bt.link == FW89_BT_CONNECTED) : 0;
	if (icon != bt_icon) {
		bt_icon = icon;
		ui_status_changed();
	}
	return bt.state == FW89_BT_OFF ? UI_TICK_NONE : 500u;
}

static void bluetooth_symbol(lv_obj_t *bar, int32_t px) {
	static const lv_point_precise_t points[] = {
	        {1, 2}, {7, 7}, {4, 9}, {4, 0}, {7, 2}, {1, 7}};
	lv_obj_t *box = ui_box(bar);
	lv_obj_set_size(box, px, px);
	lv_obj_t *line = lv_line_create(box);
	lv_line_set_points(line, points, sizeof(points) / sizeof(points[0]));
	lv_obj_set_style_line_width(line, px >= 14 ? 2 : 1, 0);
	lv_obj_set_style_line_color(
	        line, ui_color(bt_icon == 2 ? UI_C_ACCENT_SECONDARY : UI_C_STATUSBAR_FOREGROUND), 0);
	lv_obj_center(line);
}

uint32_t ui_stats_tick(void) {
	uint32_t next = bluetooth_tick();
	if (!ui_status.ram)
		stats.ram_valid = false;
	if (!ui_status.cpu)
		stats.have = stats.shown = false;
	if (!ui_status.cpu && !ui_status.ram) {
		stats.sampled = false;
		return next;
	}
	if (ui_power.dark)
		return next;
	uint32_t now = ui_ms();
	if (stats.sampled && now - stats.last_ms < 1000)
		return ui_tick_min(next, 1000u - (now - stats.last_ms));
	next = ui_tick_min(next, 1000u);
	if (!UI_SHELL_ONLY && ui_status.cpu) {
		struct cpu_snapshot s;
		cpu_stats_snapshot(&s);
		if (stats.have && cpu_load(&stats.last, &s, &stats.load))
			stats.shown = true;
		stats.last = s;
		stats.have = true;
	}
	if (ui_status.ram && stats.label && stats.ram) {
		stats.kib = ui_heap_free() / 1024;
		stats.ram_valid = true;
	}
	stats.last_ms = now;
	stats.sampled = true;
	stats_show();
	return next;
}

void ui_statusbar_update(lv_obj_t *bar) {
	const fw89_screen *screen = lv_obj_get_user_data(bar);
	bool clock = !screen->noclock;
	bool network = screen->home ? !ui_idle_network() : !clock;
	char buf[16];
	int32_t used = 0, name_w = 0, px = ui_icon_px(UI_IS_STATUS);
	lv_obj_t *left = NULL, *time_label = NULL;
	lv_obj_t *spare[6] = {NULL}; /* what a bar too full for the clock does without, in this order */

	lv_obj_clean(bar);
	if (UI_SHELL_ONLY) {
		ui_label(bar, UI_T_CAPTION_STRONG, UI_C_STATUSBAR_FOREGROUND, "FW89");
		lv_obj_set_flex_grow(ui_box(bar), 1);
		unsigned tenths = (ui_heap_free() * 10 + 524288) / 1048576;
		snprintf(buf, sizeof(buf), "%u.%uM", tenths / 10, tenths % 10);
		ui_label(bar, UI_T_CAPTION, UI_C_STATUSBAR_FOREGROUND_MUTED, buf);
		return;
	}
	signal_bars(bar);
	if (clock) {
		ui_clock_text(buf, sizeof(buf));
		left = time_label = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_STATUSBAR_FOREGROUND, buf);
		used += text_w(UI_T_CAPTION_STRONG, buf);
	}
	if (network && ui_status.registration == FW89_REG_UNREGISTERED && ui_status.limit) {
		/* Camped without a registration: what the phone can do instead of a name it isn't
		 * on, as the stock's "Network search" there (doc/ui/README.md, "Status bar"). */
		static const char *const keys[] = {"", "ui.net_registering", "ui.net_limited",
		                                   "ui.net_no_transmit"};
		const char *text = ui_tr(keys[ui_status.limit < 4 ? ui_status.limit : 2]);

		left = ui_label(bar, UI_T_CAPTION, UI_C_STATUSBAR_FOREGROUND_MUTED, text);
		used += name_w = text_w(UI_T_CAPTION, text);
	} else if (network && ui_status.registration != FW89_REG_OFF && ui_status.network[0]) {
		/* The network label yields space to the clock and icons. */
		left = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_STATUSBAR_FOREGROUND, ui_status.network);
		used += name_w = text_w(UI_T_CAPTION_STRONG, ui_status.network);
	} else if (!left) {
		left = ui_box(bar);
	}
	lv_obj_set_flex_grow(left, 1);
	lv_obj_t *label = (ui_status.cpu || ui_status.ram)
	                          ? ui_label(bar, UI_T_CAPTION, UI_C_STATUSBAR_FOREGROUND_MUTED, "")
	                          : NULL;
	used += signal_width();
	bool call = ui_call_connected();
	if (call)
		ui_icon(bar, FW89_ICON_DEVICE_MOBILE, UI_IS_STATUS, UI_C_ACCENT_SECONDARY);
	if (bt_icon) {
		bluetooth_symbol(bar, px);
		used += px;
	}
	if (ui_status.usb)
		spare[2] = ui_icon(bar, FW89_ICON_USB | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	if (ui_status.playing >= 0)
		spare[1] = ui_icon(bar, (ui_status.playing ? FW89_ICON_PLAY : FW89_ICON_PAUSE) | FW89_ICON_FILL,
		        UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	if (ui_status.voicemail)
		spare[5] = ui_icon(bar, FW89_ICON_VOICEMAIL | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	uint16_t profile = ui_profile_icon();
	bool alarm = ui_alarm_set();
	bool message = ui_status.message || ui_status.message_full;
	if (message)
		ui_icon(bar, FW89_ICON_ENVELOPE_SIMPLE | FW89_ICON_FILL, UI_IS_STATUS,
		        ui_status.message_full ? UI_C_STATUSBAR_CRITICAL : UI_C_STATUSBAR_FOREGROUND);
	if (alarm)
		spare[3] = ui_icon(bar, FW89_ICON_ALARM | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	if (profile != FW89_ICON_NONE)
		spare[4] = ui_icon(bar, profile | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	if (ui_status.locked)
		ui_icon(bar, FW89_ICON_LOCK_SIMPLE | FW89_ICON_FILL, UI_IS_STATUS,
		        UI_C_STATUSBAR_FOREGROUND);
	if (ui_status.card)
		spare[0] = ui_icon(bar, FW89_ICON_SIM_CARD | FW89_ICON_FILL, UI_IS_STATUS, UI_C_STATUSBAR_FOREGROUND);
	used += ui_icon_art_px(UI_IS_STATUS) *
	        (call + (ui_status.playing >= 0) + ui_status.locked + ui_status.card + ui_status.usb +
	         ui_status.voicemail + message + alarm + (profile != FW89_ICON_NONE));
	if (battery_shown()) {
		/* What the others leave it; a network's name gives way. */
		int32_t room = UI_SCREEN_W - 2 * UI_PAD - (used - name_w) -
		               (int32_t)(lv_obj_get_child_count(bar) - (label != NULL)) * UI_SPACE_XS;
		unsigned percent =
		        ui_status.battery != FW89_BATTERY_UNKNOWN ? ui_status.battery_percent : FW89_BATTERY_PERCENT_HIDDEN;
		bool with_bolt = ui_status.charging;
		snprintf(buf, sizeof(buf), "%u%%", ui_status.battery);
		int32_t text = text_w(UI_T_CAPTION_STRONG, buf);
		if (percent == FW89_BATTERY_PERCENT_BESIDE_ICON && room < text + UI_SPACE_XS + battery_width(false, with_bolt))
			percent = FW89_BATTERY_PERCENT_INSIDE_ICON;
		if (percent == FW89_BATTERY_PERCENT_BESIDE_ICON) {
			ui_label(bar, UI_T_CAPTION_STRONG, UI_C_STATUSBAR_FOREGROUND, buf);
			used += text;
			room -= text + UI_SPACE_XS;
		}
		/* A bar too full for all of it does without the bolt (the battery is green) and AM or PM. */
		bool numbered = percent == FW89_BATTERY_PERCENT_INSIDE_ICON;
		with_bolt = with_bolt && room >= battery_width(numbered, true);
		if (clock && !ui_status.h24 && room < battery_width(numbered, with_bolt)) {
			ui_clock_text(buf, sizeof(buf));
			int32_t cut = text_w(UI_T_CAPTION_STRONG, buf);
			buf[strcspn(buf, " ")] = '\0';
			cut -= text_w(UI_T_CAPTION_STRONG, buf);
			used -= cut;
			room += cut;
			lv_label_set_text(time_label, buf);
		}
		for (unsigned i = 0; i < sizeof(spare) / sizeof(spare[0]) &&
		                     room < battery_width(numbered, with_bolt); i++) {
			if (!spare[i])
				continue;
			lv_obj_delete(spare[i]);
			used -= ui_icon_art_px(UI_IS_STATUS);
			room += ui_icon_art_px(UI_IS_STATUS) + UI_SPACE_XS;
		}
		/* A few letters of a name say nothing. */
		if (name_w && room - battery_width(numbered, with_bolt) <
		                      LV_MIN(name_w / 2, text_w(UI_T_CAPTION, "000000")))
			lv_label_set_text(left, "");
		battery(bar, numbered, with_bolt);
		used += battery_width(numbered, with_bolt);
	}
	if (screen->wall)
		ui_wallpaper_outline(bar);
	if (!label)
		return;
	int32_t width = stats_width(bar, used);
	if (!width) {
		lv_obj_delete(label);
		return;
	}
	/* A fixed width: a new text redraws only the label's own area. */
	stats.label = label;
	lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
	lv_obj_set_width(label, width);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_add_event_cb(label, stats_label_deleted, LV_EVENT_DELETE, NULL);
	stats.text[0] = '\0';
	stats_show();
}

lv_obj_t *ui_statusbar_create(fw89_screen *s) {
	lv_obj_t *bar = ui_row(s->obj, UI_SPACE_XS);
	lv_obj_set_size(bar, UI_SCREEN_W, UI_BAR_STATUS);
	lv_obj_set_pos(bar, 0, 0);
	lv_obj_set_style_pad_hor(bar, UI_PAD, 0);
	lv_obj_set_user_data(bar, s);
	ui_statusbar_update(bar);
	return bar;
}

lv_obj_t *ui_header_create(fw89_screen *s) {
	lv_obj_t *hd = ui_row(s->obj, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_S);
	lv_obj_set_size(hd, UI_SCREEN_W, UI_BAR_HEADER);
	lv_obj_set_pos(hd, 0, UI_SQUARE ? 0 : UI_BAR_STATUS);
	lv_obj_set_style_pad_hor(hd, UI_PAD - (UI_MAX_W - UI_SCREEN_W) / 2, 0);
	lv_obj_set_style_border_side(hd, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(hd, 1, 0);
	lv_obj_set_style_border_color(hd, ui_color(UI_C_HEADER_SEPARATOR), 0);
	if (s->tabs) {
		for (unsigned i = 0; i < 2; i++) {
			bool active = s->second_tab == i;
			lv_obj_t *tab = ui_label(hd, UI_T_CAPTION_STRONG,
			        active ? UI_C_HEADER_BADGE_FOREGROUND : UI_C_HEADER_SECONDARY_FOREGROUND,
			        i ? s->pill : s->title);
			if (active)
				ui_set_bg(tab, UI_C_HEADER_BADGE_BACKGROUND, LV_OPA_COVER);
			lv_obj_set_style_radius(tab, UI_RADIUS_S, 0);
			lv_obj_set_style_pad_hor(tab, UI_SPACE_XS, 0);
		}
	} else {
		lv_obj_t *t = ui_label(hd, UI_T_TITLE, UI_C_HEADER_FOREGROUND, s->title);
		lv_obj_set_flex_grow(t, 1);
		if (s->title_data)
			ui_label_data(t, false);
	}
	s->counter = ui_label(hd, UI_T_CAPTION, UI_C_HEADER_SECONDARY_FOREGROUND, "");
	lv_obj_set_hidden(s->counter, true);
	if (s->tabs) {
		lv_obj_set_flex_grow(s->counter, 1);
		lv_obj_set_style_text_align(s->counter, LV_TEXT_ALIGN_RIGHT, 0);
	} else if (s->pill && *s->pill) {
		lv_obj_t *p = ui_label(hd, UI_T_CAPTION_STRONG, UI_C_HEADER_BADGE_FOREGROUND, s->pill);
		ui_set_bg(p, UI_C_HEADER_BADGE_BACKGROUND, LV_OPA_COVER);
		lv_obj_set_style_radius(p, UI_RADIUS_S, 0);
		lv_obj_set_style_pad_hor(p, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_S, 0);
	}
	return hd;
}

void ui_header_progress(fw89_screen *s) {
	const int32_t height = UI_SCREEN_W >= 240 ? 3 : 2;
	if (!s->title_done || !s->header) {
		if (s->title_bar)
			lv_obj_delete(s->title_bar);
		s->title_bar = NULL;
		return;
	}
	if (!s->title_bar) {
		s->title_bar = ui_box(s->obj);
		lv_obj_set_size(s->title_bar, UI_SCREEN_W, height);
		lv_obj_set_pos(s->title_bar, 0, lv_obj_get_style_y(s->header, 0) + UI_BAR_HEADER - height);
		ui_set_bg(s->title_bar, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
		lv_obj_t *fill = ui_box(s->title_bar);
		lv_obj_set_size(fill, 0, height);
		ui_set_bg(fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
	}
	lv_obj_set_width(lv_obj_get_child(s->title_bar, 0), UI_SCREEN_W * (s->title_done - 1) / 1000);
}

static int32_t softkey_width(const char *text) {
	lv_point_t size;
	lv_text_get_size(&size, text, ui_font(UI_T_CAPTION_STRONG), 0, 0, LV_COORD_MAX,
	        LV_TEXT_FLAG_NONE);
	return size.x;
}

void ui_softkeys_set(lv_obj_t *bar, const char *left, uint16_t icon, const char *right) {
	lv_obj_t *l = lv_obj_get_child(bar, 0), *ic = lv_obj_get_child(bar, 1);
	lv_obj_t *r = lv_obj_get_child(bar, 2);
	left = left ? left : "";
	right = right ? right : "";
	ui_label_update(l, left);
	ui_label_update(r, right);
	int32_t wl = (UI_SCREEN_W - 2 * UI_PAD - UI_ICON_INLINE - 2 * UI_SPACE_S) / 2, wr = wl;
	if (icon == FW89_ICON_NONE) {
		ui_label_update(ic, "");
		/* Without the icon a long label takes the room that the other one leaves. */
		int32_t room = UI_SCREEN_W - 2 * UI_PAD - UI_SPACE_S, nl = softkey_width(left);
		int32_t nr = softkey_width(right);
		wl = nl <= room / 2 ? nl : nr <= room / 2 ? LV_MIN(nl, room - nr) : room / 2;
		wr = room - wl;
	} else {
		ui_icon_set(ic, icon | FW89_ICON_FILL);
	}
	lv_obj_set_hidden(ic, icon == FW89_ICON_NONE);
	lv_obj_set_width(l, wl);
	lv_obj_set_width(r, wr);
}

lv_obj_t *ui_softkeys_create(lv_obj_t *parent, const char *left, uint16_t icon, const char *right) {
	lv_obj_t *bar = ui_row(parent, UI_SPACE_S);
	lv_obj_set_size(bar, UI_SCREEN_W, UI_BAR_SOFTKEY);
	lv_obj_set_pos(bar, 0, UI_SCREEN_H - UI_BAR_SOFTKEY);
	lv_obj_set_style_pad_hor(bar, UI_PAD, 0);
	ui_set_bg(bar, UI_C_SOFTBAR_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
	lv_obj_set_style_border_width(bar, 1, 0);
	lv_obj_set_style_border_color(bar, ui_color(UI_C_SOFTBAR_SEPARATOR), 0);
	ui_label(bar, UI_T_CAPTION_STRONG, UI_C_SOFTBAR_FOREGROUND, "");
	ui_icon(bar, FW89_ICON_NONE, UI_IS_INLINE, UI_C_SOFTBAR_CENTER_ICON);
	lv_obj_t *r = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_SOFTBAR_FOREGROUND, "");
	lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_RIGHT, 0);
	ui_softkeys_set(bar, left, icon, right);
	return bar;
}

lv_obj_t *ui_keycap(lv_obj_t *parent, const char *text, bool hold) {
	/* Centre the ink, not the baseline. In particular * and # have very different
	 * ascenders. A separate frame also keeps the border out of the label's padding. */
	lv_obj_t *k = ui_box(parent);
	const lv_font_t *font = ui_font(UI_T_CAPTION_STRONG);
	int height = UI_TYPE_CAPTION_LINE + 3;
	lv_point_t size;
	lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	int width = size.x + 4;
	if (width < (UI_TYPE_CAPTION_SIZE * 3 + 1) / 2)
		width = (UI_TYPE_CAPTION_SIZE * 3 + 1) / 2;
	lv_obj_set_size(k, width, height);
	lv_obj_set_style_border_width(k, 1, 0);
	lv_obj_set_style_border_color(k, ui_color(UI_C_TEXT2), 0);
	lv_obj_set_style_radius(k, UI_RADIUS_S, 0);
	lv_obj_t *l = ui_label(k, UI_T_CAPTION_STRONG, UI_C_TEXT, text);
	lv_obj_set_height(l, font->line_height);
	int y = 0, x = 0;
	lv_font_glyph_dsc_t g;
	if (text[0] && !text[1] && lv_font_get_glyph_dsc(font, &g, (unsigned char)*text, 0)) {
		int ink = font->line_height - font->base_line - g.ofs_y - g.box_h;
		y = (height - g.box_h) / 2 - (height - font->line_height) / 2 - ink;
		x = ((int)g.adv_w - (int)g.box_w) / 2 - g.ofs_x;
	}
	lv_obj_align(l, LV_ALIGN_CENTER, x, y - (hold ? 1 : 0));
	if (hold) {
		lv_obj_t *bar = ui_box(k);
		lv_obj_set_size(bar, LV_PCT(80), 1);
		lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -1);
		ui_set_bg(bar, UI_C_TEXT2, LV_OPA_COVER);
	}
	return k;
}
