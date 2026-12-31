/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/settings.h>
#include <fw89/timer.h>
#include <fw89/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct city {
	const char *label;
	const uint32_t *zones;
	unsigned count;
};

#include "zones.inc"

enum {
	CITY_COUNT = sizeof(cities) / sizeof(*cities),
	FAVORITES = 1
};
static const struct fw89_setting keys[] = {
        {FAVORITES, FW89_SETTING_INT, "cities", 1, (1 << CITY_COUNT) - 1, 63, 0, NULL}};
static const struct fw89_settings_definition prefs = {
        .name = "world-time", .version = 1, .settings = keys, .count = 1};
static fw89_settings *store;
static fw89_screen *home;
static int refresh;
static unsigned bits, visible[CITY_COUNT];
static int64_t shown_minute;

static int offset(unsigned index, time_t now) {
	const struct city *city = &cities[index];
	unsigned lo = 0, hi = city->count;
	while (hi > lo + 1) {
		unsigned mid = (lo + hi) / 2;
		if ((city->zones[mid] >> 5) <= (int64_t)now / 60)
			lo = mid;
		else
			hi = mid;
	}
	return offsets[city->zones[lo] & 31];
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char detail[60];
	unsigned index = visible[i];
	time_t now = time(NULL);
	int minutes = offset(index, now);
	time_t local = now + minutes * 60;
	struct tm t = {0};
	gmtime_r(&local, &t);
	int32_t h24 = 1;
	fw89_system_setting_get(FW89_SYSTEM_SETTING_CLOCK_24H, &h24);
	size_t n = strftime(detail, sizeof(detail), h24 ? "%H:%M · %d.%m" : "%I:%M %p · %d.%m", &t);
	unsigned delta = abs(minutes);
	bool narrow = fw89_theme_size(FW89_SIZE_SCREEN_W) < 240;
	n += (size_t)snprintf(detail + n, sizeof(detail) - n, narrow ? " · %c%u" : " · UTC%c%02u",
	        minutes < 0 ? '-' : '+', delta / 60);
	if (!narrow || delta % 60)
		snprintf(detail + n, sizeof(detail) - n, ":%02u", delta % 60);
	r->label = fw89_tr(cities[index].label);
	r->second_line = detail;
}

static void build(fw89_screen *s) {
	unsigned count = 0;
	for (unsigned i = 0; i < CITY_COUNT; i++)
		if (bits & (1u << i))
			visible[count++] = i;
	fw89_screen_set_title(s, fw89_tr("world_time.name"));
	fw89_screen_set_list(s, count, FW89_ROW_DOUBLE, row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("world.cities"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void picker_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = fw89_tr(cities[i].label);
	r->tail = FW89_ROW_TAIL_TOGGLE;
	r->on = (bits & (1u << i)) != 0;
}

static void picker_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("world.cities"));
	fw89_screen_set_list(s, CITY_COUNT, FW89_ROW_SINGLE, picker_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void picker_toggle(fw89_screen *s, unsigned index) {
	unsigned next = bits ^ (1u << index);
	if (!next) {
		fw89_toast_show(fw89_tr("world.keep_one"), FW89_ICON_INFO);
		return;
	}
	if (!fw89_settings_set_int(store, FAVORITES, next)) {
		bits = next;
		fw89_list_refresh_visible_rows(s);
	} else
		fw89_error_show(fw89_tr("tools.failed"));
}

static const struct fw89_screen_definition picker = {
        .id = "cities", .build = picker_build, .row_chosen = picker_toggle};

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	fw89_screen_push(fw89_screen_app(s), &picker, NULL);
	return true;
}

static void update(void *ctx) {
	(void)ctx;
	int64_t minute = time(NULL) / 60;
	if (minute != shown_minute) {
		shown_minute = minute;
		fw89_list_refresh_visible_rows(home);
	}
}

static void pause_refresh(fw89_app *app) {
	(void)app;
	fw89_timer_stop(refresh);
	refresh = 0;
}

static void resume_refresh(fw89_app *app) {
	if (refresh <= 0)
		refresh = fw89_timer_start_repeating(app, 1000, update, NULL);
}

static void close_tool(fw89_screen *s) {
	(void)s;
	/* The app manager owns the timer and frees it when this app closes. */
	refresh = 0;
	home = NULL;
	fw89_settings_close(store);
	store = NULL;
}
static const struct fw89_screen_definition screen = {
        .destroy = close_tool, .id = "world-time", .build = build, .key = key};

static int create(fw89_app *app) {
	fw89_settings_open(&prefs, &store);
	if (!store)
		return -EIO;
	int32_t favorites = 0;
	fw89_settings_get_int(store, FAVORITES, &favorites);
	bits = favorites;
	home = fw89_screen_push(app, &screen, NULL);
	if (!home) {
		fw89_settings_close(store);
		store = NULL;
		return -ENOMEM;
	}
	resume_refresh(app);
	return 0;
}

const struct fw89_app_definition fw89_app_world_time = {.id = "world_time",
        .name = "world_time.name",
        .icon = FW89_ICON_GLOBE_HEMISPHERE_WEST,
        .create = create,
        .pause = pause_refresh,
        .resume = resume_refresh};
