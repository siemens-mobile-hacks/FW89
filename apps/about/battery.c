/* SPDX-License-Identifier: MIT */
/* 7cmOS power statistics adapted to FW89's CPU wait counters and powerd. */
#include <stdio.h>
#include <fw89/fw89.h>
#include <fw89/system/battery.h>
#include "battery.h"

static const char *const categories[BATTERY_ACTIVITIES] = {
        "history.screen", "history.calls", "history.audio", "history.background", "history.mixed"};
static const char *const awake[BATTERY_AWAKES] = {"history.awake_dsp", "history.awake_charge",
        "history.screen", "history.awake_flash", "history.awake_card", "history.awake_motor",
        "history.awake_keys", "history.awake_radio", "history.awake_apps", "history.awake_timer",
        "history.awake_watchdog", "history.awake_serial", "history.awake_bluetooth",
        "history.sleep_usb", "history.sleep_cable", "history.awake_other"};

static struct stat {
	uint8_t kind;
	const char *label, *sub;
	char value[40];
} rows[12 + BATTERY_ACTIVITIES + BATTERY_AWAKES];
static unsigned nrows, focus;

static struct stat *add(enum fw89_row_kind kind, const char *label, const char *sub) {
	struct stat *r = &rows[nrows++];
	*r = (struct stat){.kind = (uint8_t)kind, .label = label, .sub = sub};
	return r;
}

static void duration(char out[40], uint64_t seconds) {
	if (seconds < 60)
		fw89_trn("history.seconds", (long)seconds, out, 40);
	else
		snprintf(out, 40, "%llu:%02u", (unsigned long long)(seconds / 3600),
		        (unsigned)(seconds / 60 % 60));
}

/* One row for each value that isn't 0, the largest first: its share of them all, or as seconds. */
static void add_ranked(const char *const labels[], const uint32_t values[], unsigned n, bool seconds) {
	unsigned order[BATTERY_AWAKES], count = 0;
	uint64_t total = 0;
	_Static_assert((int)BATTERY_AWAKES >= (int)BATTERY_ACTIVITIES, "order[]");
	for (unsigned i = 0; i < n; i++) {
		if (!values[i])
			continue;
		total += values[i];
		unsigned j = count++;
		for (; j && values[order[j - 1]] < values[i]; j--)
			order[j] = order[j - 1];
		order[j] = i;
	}
	for (unsigned i = 0; i < count; i++) {
		struct stat *r = add(FW89_ROW_SINGLE, labels[order[i]], NULL);
		if (seconds)
			duration(r->value, values[order[i]]);
		else
			snprintf(r->value, sizeof(r->value), "%u%%",
			        (unsigned)(((uint64_t)values[order[i]] * 100 + total / 2) / total));
	}
}

static bool any(const uint32_t values[], unsigned n) {
	while (n--)
		if (values[n])
			return true;
	return false;
}

static void add_sleep(void) {
	struct battery_sleep z;
	fw89_battery_sleep(&z);
	if (!z.known)
		return;
	add(FW89_ROW_SECTION, "history.since_start", NULL);
	snprintf(add(FW89_ROW_SINGLE, "history.sleep", NULL)->value, sizeof(rows[0].value), "%u%%",
	        z.percent);
	duration(add(FW89_ROW_SINGLE, "history.slept", NULL)->value, z.seconds);
	if (z.off)
		add(FW89_ROW_DOUBLE, "history.sleep_off", "history.sleep_off_until");
	if (z.usb || z.cable)
		add(FW89_ROW_DOUBLE, "history.sleep_blocked",
		        z.usb ? "history.sleep_usb" : "history.sleep_cable");
	if (any(z.awake, BATTERY_AWAKES)) {
		add(FW89_ROW_DOUBLE, "history.awake", "history.awake_idle");
		add_ranked(awake, z.awake, BATTERY_AWAKES, true);
	}
}

static void stats_row(fw89_screen *s, unsigned i, struct fw89_row *row) {
	(void)s;
	const struct stat *r = &rows[i];
	row->kind = r->kind;
	row->label = fw89_tr(r->label);
	if (r->sub)
		row->sub = fw89_tr(r->sub);
	if (r->value[0]) {
		row->tail = FW89_TAIL_VALUE;
		row->value = r->value;
	}
}

static void stats_build(fw89_screen *s) {
	const struct battery_history *h = fw89_battery_history();
	nrows = 0;
	struct stat *left = add(FW89_ROW_SINGLE, "history.forecast", NULL);
	if (h->remaining_seconds)
		duration(left->value, h->remaining_seconds);
	else
		snprintf(left->value, sizeof(left->value), "—");
	duration(add(FW89_ROW_SINGLE, "history.idle", NULL)->value, h->idle_seconds);
	duration(add(FW89_ROW_SINGLE, "history.active", NULL)->value, h->active_seconds);
	add(FW89_ROW_DOUBLE, "history.drain",
	        any(h->drain, BATTERY_ACTIVITIES) ? "history.share" : "history.waiting");
	add_ranked(categories, h->drain, BATTERY_ACTIVITIES, false);
	add_sleep();
	fw89_title(s, fw89_tr("history.stats"));
	fw89_list(s, nrows, -1, stats_row, focus < nrows ? focus : nrows - 1);
	fw89_softkeys(s, fw89_tr("history.refresh"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool stats_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	focus = fw89_list_focus(s);
	fw89_screen_rebuild(s);
	return true;
}
static const struct fw89_screen_def stats = {
        .id = "power-statistics", .build = stats_build, .key = stats_key};

static struct fw89_surface *chart;
static fw89_timer *refresh;

static void refresh_chart(void *ctx) {
	fw89_screen_rebuild(ctx);
}
static unsigned zoom;
static const unsigned hours[] = {1, 6, 24};

static void plot(const struct battery_history *h) {
	int w = chart->w, height = chart->h;
	fw89_surface_fill(chart, 0, 0, w, height, fw89_rgb565(FW89_C_SURFACE));
	uint16_t line = fw89_rgb565(FW89_C_LINE);
	for (int i = 1; i < 4; i++) {
		int x = i * (w - 1) / 4, y = i * (height - 1) / 4;
		fw89_surface_line(chart, x, 0, x, height - 1, line);
		fw89_surface_line(chart, 0, y, w - 1, y, line);
	}
	int px = -1, py = 0;
	unsigned intervals = hours[zoom] * 12;
	for (unsigned i = 0; i <= intervals; i++) {
		unsigned ago = intervals - i;
		if (ago >= h->count)
			continue;
		uint8_t level = h->level[(h->head + BATTERY_POINTS - ago) % BATTERY_POINTS];
		if (level == BATTERY_GAP) {
			px = -1;
			continue;
		}
		int x = 2 + (int)i * (w - 5) / (int)intervals;
		int y = 2 + (100 - (level & 127)) * (height - 5) / 100;
		uint16_t color = fw89_rgb565(level & BATTERY_EXTERNAL ? FW89_C_OK : FW89_C_ACCENT);
		if (px >= 0) {
			fw89_surface_line(chart, px, py, x, y, color);
			fw89_surface_line(chart, px, py + 1, x, y + 1, color);
		}
		fw89_surface_fill(chart, x - 1, y - 1, 3, 3, color);
		px = x;
		py = y;
	}
}

static void graph_build(fw89_screen *s) {
	if (!refresh)
		refresh = fw89_timer_start(fw89_screen_app(s), 30000, true, refresh_chart, s);
	const struct battery_history *h = fw89_battery_history();
	int w, height;
	fw89_title(s, fw89_tr("history.name"));
	fw89_softkeys(s, fw89_tr("history.details"), FW89_ICON_CHECK, fw89_tr("ui.back"));
	if (!h->valid) {
		fw89_empty(s, FW89_ICON_BATTERY_MEDIUM, fw89_tr("history.waiting"), NULL);
		return;
	}
	fw89_panel_area(s, &w, &height);
	if (!chart)
		chart = fw89_surface_new(w, height / 2);
	if (!chart) {
		fw89_empty(s, FW89_ICON_WARNING, fw89_tr("history.memory"), NULL);
		return;
	}
	plot(h);
	char text[64];
	fw89_el root = fw89_panel(s, FW89_GAP_XS);
	fw89_el row = fw89_el_box(s, root, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_XS);
	snprintf(text, sizeof(text), "%u%%", h->percent);
	fw89_el_text(s, row, FW89_EL_GROW, FW89_TEXT_TITLE, FW89_C_TEXT, text);
	fw89_trn("history.millivolts", h->mv, text, sizeof(text));
	fw89_el_text(s, row, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, text);
	fw89_el_image(s, root, 0, chart->px, w, chart->h, chart->stride);
	row = fw89_el_box(s, root, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_XS);
	snprintf(text, sizeof(text), "−%u %s", hours[zoom], fw89_tr("history.hour"));
	fw89_el_text(s, row, FW89_EL_GROW, FW89_TEXT_CAPTION, FW89_C_TEXT2, text);
	fw89_el_text(s, row, 0, FW89_TEXT_CAPTION, FW89_C_TEXT2, fw89_tr("history.now"));
	fw89_el_text(s, root, FW89_EL_FILL, FW89_TEXT_CAPTION, h->external ? FW89_C_OK : FW89_C_ACCENT,
	        fw89_tr(h->external ? "history.external" : "history.battery"));
}
static bool graph_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_SOFT_LEFT || k->role == FW89_ROLE_CENTER)
		battery_statistics_open(fw89_screen_app(s));
	else if (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT) {
		zoom = (zoom + (k->role == FW89_ROLE_RIGHT ? 1 : 2)) % 3;
		fw89_screen_rebuild(s);
	} else
		return false;
	return true;
}
static void graph_close(fw89_screen *s) {
	fw89_timer_stop(refresh);
	refresh = NULL;
	(void)s;
	if (chart)
		fw89_surface_free(chart);
	chart = NULL;
}
static const struct fw89_screen_def graph = {
        .id = "battery-history", .build = graph_build, .key = graph_key, .destroy = graph_close};
void battery_statistics_open(fw89_app *app) {
	focus = 0;
	fw89_screen_push(app, &stats, NULL);
}
void battery_open(fw89_app *app) {
	zoom = 2;
	fw89_screen_push(app, &graph, NULL);
}
