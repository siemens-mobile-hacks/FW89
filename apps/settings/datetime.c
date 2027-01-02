/* SPDX-License-Identifier: MIT */
/*
 * Settings > Date and time: the network's time on or off, the date and the time with their editors,
 * the 24-hour clock, the time zone, and one question to an internet time server (doc/ui/README.md).
 * Setting the date, the time or the offset by hand turns the network's time off. The zone is a
 * region from a list (Centre) or an offset without summer time (Left and Right). The editors are
 * panels of fields: Left and Right move between them, Up and Down step the value, digits type it (a
 * field moves on when it is full); while typing the right softkey erases the last digit, else it
 * goes back. The left softkey or Centre sets the clock. Two digits of a year are 20xx; any other value
 * that is unfinished or doesn't exist is refused.
 */
#include <fw89/system/app.h>
#include <fw89/system/clock.h>
#include <fw89/clock.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "settings.h"

#define TZ_MIN  (-720)
#define TZ_MAX  840
#define TZ_STEP 30

#define SYNC_POLL_MS 250

static const char *date_text(char *buf, size_t len, int mday, int mon, int year) {
	snprintf(buf, len, "%02d.%02d.%04d", mday, mon, year);
	return buf;
}

const char *datetime_now_text(char *buf, size_t len) {
	struct fw89_date_time t;
	char d[16], c[16];
	fw89_clock_get(&t);
	fw89_format_current_time(c, sizeof(c));
	snprintf(buf, len, "%s · %s", date_text(d, sizeof(d), t.day, t.month, t.year), c);
	return buf;
}

/* "UTC+03:00", "UTC−05:30" (a minus sign, not a hyphen). */
static const char *tz_text(char *buf, size_t len, int32_t min) {
	int32_t a = min < 0 ? -min : min;
	snprintf(buf, len, "UTC%s%02ld:%02ld", min < 0 ? "−" : "+", (long)(a / 60), (long)(a % 60));
	return buf;
}

/* --- Editors -------------------------------------------------------------------------------- */

struct editor {
	bool date;  /* else the time */
	int v[3];   /* day, month, year; or hour, minute */
	int before; /* the focused field's value before typing */
	int field;  /* the focused one */
	int typed;  /* digits typed into it */
	fw89_element val[3], up[3], down[3], sub;
};

static int fields(const struct editor *e) {
	return e->date ? 3 : 2;
}

static int width(const struct editor *e, int f) {
	return e->date && f == 2 ? 4 : 2;
}

static int days_in(int mon, int year) {
	static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	return days[mon - 1] + (mon == 2 && leap);
}

static void range(const struct editor *e, int f, int *lo, int *hi) {
	if (!e->date) {
		*lo = 0;
		*hi = f == 0 ? 23 : 59;
	} else if (f == 0) {
		*lo = 1;
		*hi = days_in(e->v[1], e->v[2]);
	} else {
		*lo = f == 1 ? 1 : 2000;
		*hi = f == 1 ? 12 : 2099;
	}
}

static int clamp(int v, int lo, int hi) {
	return v < lo ? lo : v > hi ? hi : v;
}

/* Sakamoto's method: 0 is Sunday. */
static int weekday(int d, int m, int y) {
	static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
	y -= m < 3;
	return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void show(fw89_screen *s, struct editor *e) {
	char buf[32];
	for (int f = 0; f < fields(e); f++) {
		bool on = f == e->field;
		if (on && e->typed)
			/* "1_", "20__": what was typed so far. */
			snprintf(buf, sizeof(buf), "%0*d%.*s", e->typed, e->v[f], width(e, f) - e->typed,
			        "____");
		else
			snprintf(buf, sizeof(buf), "%0*d", width(e, f), e->v[f]);
		fw89_element_set_text(s, e->val[f], buf);
		fw89_element_set_color(s, e->val[f], on ? FW89_COLOR_ACCENT : FW89_COLOR_TEXT);
		fw89_element_set_color(s, e->up[f], on ? FW89_COLOR_ACCENT : FW89_COLOR_BACKGROUND);
		fw89_element_set_color(s, e->down[f], on ? FW89_COLOR_ACCENT : FW89_COLOR_BACKGROUND);
	}
	if (e->date && !e->typed) {
		snprintf(buf, sizeof(buf), "settings.weekdays.%d", weekday(e->v[0], e->v[1], e->v[2]));
		fw89_element_set_text(s, e->sub, e->v[0] > days_in(e->v[1], e->v[2]) ? "-" : fw89_tr(buf));
	}
	fw89_screen_set_softkeys(s, fw89_tr("settings.done"), FW89_ICON_CHECK,
	        fw89_tr(e->typed ? "ui.clear" : "ui.back"));
}

static void refuse(const struct editor *e) {
	fw89_error_show(fw89_tr(e->date ? "settings.date_invalid" : "alarm.time_invalid"));
}

/* Ends typing. A value that can't be is taken back with an error. */
static bool settle(struct editor *e) {
	int f = e->field, *v = &e->v[f], lo, hi;
	if (!e->typed)
		return true;
	bool whole = e->typed == width(e, f);
	if (e->date && f == 2 && e->typed == 2) {
		*v += 2000;
		whole = true;
	}
	e->typed = 0;
	range(e, f, &lo, &hi);
	/* The day may be there before its month: 31, then 03, while the clock is in February. */
	if (e->date && f == 0)
		hi = 31;
	if (whole && *v >= lo && *v <= hi)
		return true;
	*v = e->before;
	refuse(e);
	return false;
}

static void editor_build(fw89_screen *s) {
	struct editor *e = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr(e->date ? "settings.date" : "settings.time"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_S);
	fw89_panel_add_box(s, root, FW89_ELEMENT_GROW, FW89_GAP_0);
	fw89_element row = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_FILL, FW89_GAP_XS);
	for (int f = 0; f < fields(e); f++) {
		/* Built with the widest value, so that the field keeps its width. */
		const char *wide = width(e, f) == 4 ? "0000" : "00";
		if (f)
			fw89_panel_add_text(s, row, 0, FW89_TEXT_HEADLINE, FW89_COLOR_TEXT_HINT, e->date ? "." : ":");
		fw89_element col = fw89_panel_add_box(s, row, FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
		e->up[f] = fw89_panel_add_icon(
		        s, col, 0, FW89_ICON_CARET_UP | FW89_ICON_FILL, FW89_ICON_SIZE_SMALL, FW89_COLOR_BACKGROUND);
		e->val[f] = fw89_panel_add_text(s, col, 0, FW89_TEXT_HEADLINE, FW89_COLOR_TEXT, wide);
		e->down[f] = fw89_panel_add_icon(
		        s, col, 0, FW89_ICON_CARET_DOWN | FW89_ICON_FILL, FW89_ICON_SIZE_SMALL, FW89_COLOR_BACKGROUND);
	}
	e->sub = fw89_panel_add_text(s, root, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_BODY, FW89_COLOR_TEXT_SECONDARY,
	        e->date ? "-" : fw89_tr("settings.h24"));
	fw89_panel_add_text(s, root, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_HINT,
	        fw89_tr("settings.type_hint"));
	fw89_panel_add_box(s, root, FW89_ELEMENT_GROW, FW89_GAP_0);
	show(s, e);
}

static void editor_set(fw89_screen *s, struct editor *e) {
	if (!settle(e)) {
		show(s, e);
		return;
	}
	if (e->date && e->v[0] > days_in(e->v[1], e->v[2])) {
		refuse(e);
		return;
	}
	struct fw89_date_time t;
	fw89_clock_get(&t);
	if (e->date) {
		t.day = e->v[0];
		t.month = e->v[1];
		t.year = e->v[2];
	} else {
		t.hour = e->v[0];
		t.minute = e->v[1];
	}
	if (fw89_clock_set(&t) < 0) {
		fw89_error_show(fw89_tr("settings.time_failed"));
		show(s, e);
		return;
	}
	st_set(FW89_SYSTEM_SETTING_AUTOMATIC_TIME, 0);
	fw89_screen_pop(s);
}

static bool editor_key(fw89_screen *s, const struct fw89_key *k) {
	struct editor *e = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	int d = fw89_key_digit(k), lo, hi;
	if (d >= 0 && k->type == FW89_KEY_PRESS) {
		if (!e->typed)
			e->before = e->v[e->field];
		e->v[e->field] = e->typed ? e->v[e->field] * 10 + d : d;
		if (++e->typed == width(e, e->field) && settle(e) && e->field < fields(e) - 1)
			e->field++;
	} else if (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT) {
		int n = fields(e);
		if (settle(e))
			e->field = (e->field + (k->role == FW89_KEY_ROLE_RIGHT ? 1 : n - 1)) % n;
	} else if (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN) {
		if (settle(e)) {
			range(e, e->field, &lo, &hi);
			int v = e->v[e->field] + (k->role == FW89_KEY_ROLE_UP ? 1 : -1);
			e->v[e->field] = v > hi ? lo : v < lo ? hi : v;
			/* The day follows the month. */
			if (e->date)
				e->v[0] = clamp(e->v[0], 1, days_in(e->v[1], e->v[2]));
		}
	} else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT && e->typed) {
		/* Clear: the last digit typed; with none left, the value from before. */
		e->v[e->field] = --e->typed ? e->v[e->field] / 10 : e->before;
	} else if ((k->role == FW89_KEY_ROLE_SOFT_LEFT || k->role == FW89_KEY_ROLE_CENTER) &&
	           k->type == FW89_KEY_PRESS) {
		editor_set(s, e);
		return true;
	} else {
		return false;
	}
	show(s, e);
	return true;
}

static void editor_destroy(fw89_screen *s) {
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition date_def = {
        .id = "date", .build = editor_build, .key = editor_key, .destroy = editor_destroy};
static const struct fw89_screen_definition time_def = {
        .id = "time", .build = editor_build, .key = editor_key, .destroy = editor_destroy};

static void editor_push(fw89_app *app, bool date) {
	struct editor *e = calloc(1, sizeof(*e));
	if (!e)
		return;
	struct fw89_date_time t;
	fw89_clock_get(&t);
	e->date = date;
	if (date) {
		e->v[0] = t.day;
		e->v[1] = t.month;
		e->v[2] = clamp(t.year, 2000, 2099);
	} else {
		e->v[0] = t.hour;
		e->v[1] = t.minute;
	}
	if (!fw89_screen_push(app, date ? &date_def : &time_def, e))
		free(e);
}

/* --- The region ----------------------------------------------------------------------------- */

static unsigned regions(void) {
	static unsigned n;
	while (fw89_time_region_at(n))
		n++;
	return n;
}

static void region_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char offset[24];
	r->kind = FW89_ROW_SINGLE;
	if (!i) {
		r->label = fw89_tr("settings.no_region");
		return;
	}
	unsigned region = fw89_time_region_at(i - 1);
	r->label = fw89_time_region_city(region);
	r->tail = FW89_ROW_TAIL_VALUE;
	/* "+01:00": the title says what it is. */
	r->value = tz_text(offset, sizeof(offset), fw89_time_region_offset_minutes(region)) + 3;
}

/* On the region of now, or else on the first with the offset of now. */
static unsigned region_focus(void) {
	unsigned now = (unsigned)st_get(FW89_SYSTEM_SETTING_TIME_REGION), near = 0;
	for (unsigned i = 0; i < regions(); i++) {
		unsigned region = fw89_time_region_at(i);
		if (region == now)
			return i + 1;
		if (!near && fw89_time_region_offset_minutes(region) == st_get(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES))
			near = i + 1;
	}
	return near;
}

static void region_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.time_zone"));
	fw89_screen_set_list(s, regions() + 1, FW89_ROW_SINGLE, region_row, region_focus());
	fw89_screen_set_softkeys(s, fw89_tr("ui.select"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void region_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYSTEM_SETTING_TIME_REGION, row ? (int32_t)fw89_time_region_at(row - 1) : 0) >= 0)
		fw89_screen_pop(s);
}

static const struct fw89_screen_definition region_def = {
        .id = "time-zone", .build = region_build, .row_chosen = region_activate};

void datetime_zone_push(fw89_app *app) {
	fw89_screen_push(app, &region_def, NULL);
}

/* --- Date and time -------------------------------------------------------------------------- */

enum {
	T_AUTO,
	T_DATE,
	T_TIME,
	T_24H,
	T_ZONE,
	T_SYNC,
	T_COUNT
};

static bool syncing;
static int sync_timer;

static void datetime_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[T_COUNT][24], zone[80];
	struct fw89_date_time t;
	const char *region;
	switch (i) {
		case T_AUTO:
			r->kind = FW89_ROW_SINGLE;
			r->label = fw89_tr("settings.time_auto");
			r->tail = FW89_ROW_TAIL_TOGGLE;
			r->on = st_get(FW89_SYSTEM_SETTING_AUTOMATIC_TIME);
			return;
		case T_SYNC:
			r->icon = FW89_ICON_GLOBE;
			r->label = fw89_tr("settings.time_sync");
			r->second_line = fw89_tr(syncing ? "settings.time_sync_busy" : "settings.time_sync_sub");
			break;
		case T_DATE:
			fw89_clock_get(&t);
			r->icon = FW89_ICON_CALENDAR_BLANK;
			r->label = fw89_tr("settings.date");
			r->second_line = date_text(sub[i], sizeof(sub[i]), t.day, t.month, t.year);
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case T_TIME:
			fw89_format_current_time(sub[i], sizeof(sub[i]));
			r->icon = FW89_ICON_CLOCK;
			r->label = fw89_tr("settings.time");
			r->second_line = sub[i];
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case T_24H:
			r->kind = FW89_ROW_SINGLE;
			r->label = fw89_tr("settings.clock_24h");
			r->tail = FW89_ROW_TAIL_TOGGLE;
			r->on = st_get(FW89_SYSTEM_SETTING_CLOCK_24H);
			return;
		default:
			r->icon = FW89_ICON_GLOBE;
			r->label = fw89_tr("settings.time_zone");
			r->second_line = tz_text(sub[i], sizeof(sub[i]), st_get(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES));
			r->tail = FW89_ROW_TAIL_ARROW;
			region = fw89_time_region_city((unsigned)st_get(FW89_SYSTEM_SETTING_TIME_REGION));
			if (region) {
				snprintf(zone, sizeof(zone), "%s, %s", region, sub[i] + 3);
				r->second_line = zone;
			}
			break;
	}
	r->kind = FW89_ROW_DOUBLE;
}

static void sync_poll(void *ctx) {
	fw89_screen *s = ctx;
	int ret = fw89_clock_sync_result();
	sync_timer = 0;
	if (ret == -EAGAIN) {
		sync_timer = fw89_timer_start_once(fw89_screen_app(s), SYNC_POLL_MS, sync_poll, s);
		return;
	}
	syncing = false;
	if (!ret)
		fw89_toast_show(fw89_tr("settings.time_synced"), FW89_ICON_CLOCK);
	else if (ret != -ECANCELED) /* the user set the clock meanwhile */
		fw89_error_show(fw89_tr(ret == -EHOSTUNREACH || ret == -ENETUNREACH ? "settings.time_no_net" :
		                                                                 "settings.time_no_answer"));
	fw89_list_refresh_visible_rows(s);
}

/* Shows how the request goes while this screen is open; without it, it finishes quietly. */
static void sync_watch(fw89_screen *s) {
	syncing = fw89_clock_sync_result() == -EAGAIN;
	if (syncing && sync_timer <= 0)
		sync_timer = fw89_timer_start_once(fw89_screen_app(s), SYNC_POLL_MS, sync_poll, s);
}

static void sync_start(fw89_screen *s) {
	int ret = fw89_clock_sync_start();
	if (ret < 0 && ret != -EBUSY)
		fw89_error_show(fw89_tr("settings.time_failed"));
	else if (sync_timer <= 0) {
		syncing = true;
		sync_timer = fw89_timer_start_once(fw89_screen_app(s), SYNC_POLL_MS, sync_poll, s);
	}
}

static fw89_screen *datetime_open;

static void datetime_build(fw89_screen *s) {
	datetime_open = s;
	sync_watch(s);
	fw89_screen_set_title(s, fw89_tr("settings.date_time"));
	fw89_screen_set_list(s, T_COUNT, FW89_ROW_MIXED, datetime_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void datetime_destroy(fw89_screen *s) {
	(void)s;
	datetime_open = NULL;
	fw89_timer_stop(sync_timer);
	sync_timer = 0;
}

static bool datetime_key(fw89_screen *s, const struct fw89_key *k) {
	if ((k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) || fw89_list_focused_row(s) != T_ZONE ||
	        (k->role != FW89_KEY_ROLE_LEFT && k->role != FW89_KEY_ROLE_RIGHT))
		return false;
	/* The network may have set a quarter of an hour: on to the next step of this list. */
	int32_t from = st_get(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES) - TZ_MIN;
	int32_t tz = TZ_MIN + (k->role == FW89_KEY_ROLE_RIGHT ? from / TZ_STEP + 1 :
	                                                    (from + TZ_STEP - 1) / TZ_STEP - 1) * TZ_STEP;
	if (tz >= TZ_MIN && tz <= TZ_MAX && st_set(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES, tz) >= 0)
		st_set(FW89_SYSTEM_SETTING_AUTOMATIC_TIME, 0);
	fw89_list_set_focused_row(s, T_ZONE);
	return true;
}

/* A setting changed elsewhere: the network sets the time zone. */
void datetime_changed(void) {
	if (datetime_open)
		fw89_list_refresh_visible_rows(datetime_open);
}

static void datetime_activate(fw89_screen *s, unsigned row) {
	if (row == T_DATE || row == T_TIME) {
		editor_push(fw89_screen_app(s), row == T_DATE);
		return;
	}
	if (row == T_ZONE) {
		datetime_zone_push(fw89_screen_app(s));
		return;
	}
	if (row == T_AUTO)
		st_set(FW89_SYSTEM_SETTING_AUTOMATIC_TIME, !st_get(FW89_SYSTEM_SETTING_AUTOMATIC_TIME));
	if (row == T_SYNC)
		sync_start(s);
	if (row == T_24H)
		st_set(FW89_SYSTEM_SETTING_CLOCK_24H, !st_get(FW89_SYSTEM_SETTING_CLOCK_24H));
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition datetime_def = {.id = "date-time",
        .build = datetime_build,
        .key = datetime_key,
        .row_chosen = datetime_activate,
        .destroy = datetime_destroy};

void datetime_edit_push(fw89_app *app, bool date) {
	editor_push(app, date);
}

void datetime_push(fw89_app *app) {
	fw89_screen_push(app, &datetime_def, NULL);
}
