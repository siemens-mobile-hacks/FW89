/* SPDX-License-Identifier: MIT */
/* 7cmOS power statistics adapted to FW89's CPU wait counters and powerd. */
#include <stdio.h>
#include <fw89/fw89.h>
#include <fw89/system/battery.h>
#include "battery.h"

static const char *const categories[BATTERY_ACTIVITIES] = {
        "history.screen", "history.calls", "history.audio", "history.background", "history.mixed"};
static unsigned ranking[BATTERY_ACTIVITIES], total;
static char durations[3][40];
static char shares[BATTERY_ACTIVITIES][12];

static void duration(char out[40], uint64_t seconds) {
	if (seconds < 60)
		fw89_trn("history.seconds", (long)seconds, out, 40);
	else
		snprintf(out, 40, "%llu:%02u", (unsigned long long)(seconds / 3600),
		        (unsigned)(seconds / 60 % 60));
}

static void stats_row(fw89_screen *s, unsigned i, struct fw89_row *row) {
	(void)s;
	static const char *const labels[] = {"history.forecast", "history.idle", "history.active"};
	row->kind = FW89_ROW_SINGLE;
	if (i == 3) {
		row->kind = FW89_ROW_DOUBLE;
		row->label = fw89_tr("history.drain");
		row->sub = fw89_tr(total ? "history.share" : "history.waiting");
		return;
	}
	row->tail = FW89_TAIL_VALUE;
	if (i < 3) {
		row->label = fw89_tr(labels[i]);
		row->value = durations[i];
	} else {
		row->label = fw89_tr(categories[ranking[i - 4]]);
		row->value = shares[i - 4];
	}
}

static void stats_build(fw89_screen *s) {
	const struct battery_history *h = fw89_battery_history();
	if (h->remaining_seconds)
		duration(durations[0], h->remaining_seconds);
	else
		snprintf(durations[0], sizeof(durations[0]), "—");
	duration(durations[1], h->idle_seconds);
	duration(durations[2], h->active_seconds);
	unsigned count = 0;
	total = 0;
	for (unsigned i = 0; i < BATTERY_ACTIVITIES; i++) {
		if (!h->drain[i])
			continue;
		total += h->drain[i];
		unsigned j = count++;
		while (j && h->drain[ranking[j - 1]] < h->drain[i]) {
			ranking[j] = ranking[j - 1];
			j--;
		}
		ranking[j] = i;
	}
	for (unsigned i = 0; i < count; i++)
		snprintf(shares[i], sizeof(shares[i]), "%u%%",
		        (unsigned)(((uint64_t)h->drain[ranking[i]] * 100 + total / 2) / total));
	fw89_title(s, fw89_tr("history.stats"));
	fw89_list(s, 4 + count, -1, stats_row, 0);
	fw89_softkeys(s, fw89_tr("history.refresh"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool stats_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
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
		fw89_screen_push(fw89_screen_app(s), &stats, NULL);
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
	fw89_screen_push(app, &stats, NULL);
}
void battery_open(fw89_app *app) {
	zoom = 2;
	fw89_screen_push(app, &graph, NULL);
}
