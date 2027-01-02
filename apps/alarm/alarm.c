/* SPDX-License-Identifier: MIT */
/* The alarm clock (doc/ui/README.md, "Alarm"): the alarms and how they ring. The UI rings them. */
#include <fw89/system/idle.h>
#include <fw89/system/alarm.h>
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/sound.h>
#include <fw89/clock.h>
#include <fw89/event.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/fw89.h>

#define WORKDAYS 0x1F
#define WEEKEND  0x60
#define ALL_DAYS 0x7F

static struct fw89_alarm alarms[FW89_ALARM_MAX_COUNT];
static unsigned count;
static struct fw89_alarm draft, original; /* original: as the editor found it */
static int edited; /* -1: a new one */
static fw89_screen *view;

static bool saved(int err) {
	if (err < 0)
		fw89_error_show(fw89_tr(err == -ENOSPC ? "files.err_phone_full" : "alarm.save_failed"));
	return err >= 0;
}

static void refresh(void) {
	int n = fw89_alarm_list(alarms, FW89_ALARM_MAX_COUNT);
	count = n < 0 ? 0 : (unsigned)n;
	for (unsigned i = 1; i < count; i++) {
		struct fw89_alarm a = alarms[i];
		unsigned j = i;
		for (; j && alarms[j - 1].minute_of_day > a.minute_of_day; j--)
			alarms[j] = alarms[j - 1];
		alarms[j] = a;
	}
}

/* A text with its {v} filled in. */
static void filled(char *buf, size_t len, const char *form, const char *value) {
	const char *at = strstr(form, "{v}");
	snprintf(buf, len, "%.*s%s%s", at ? (int)(at - form) : (int)strlen(form), form,
	        at ? value : "", at ? at + 3 : "");
}

static void time_text(char *buf, size_t len, unsigned minute) {
	int32_t h24 = 1;
	unsigned h = minute / 60;
	fw89_system_setting_get(FW89_SYSTEM_SETTING_CLOCK_24H, &h24);
	if (h24)
		snprintf(buf, len, "%02u:%02u", h, minute % 60);
	else
		snprintf(buf, len, "%u:%02u %s", h % 12 ? h % 12 : 12, minute % 60, h < 12 ? "AM" : "PM");
}

/* bit 0 is Monday, the tables of names begin with Sunday. */
static const char *day_name(const char *table, unsigned day) {
	char key[32];
	snprintf(key, sizeof(key), "%s.%u", table, (day + 1) % 7);
	return fw89_tr(key);
}

static void days_text(char *buf, size_t len, uint8_t days) {
	const char *all = !days              ? "alarm.once"
	                  : days == ALL_DAYS ? "alarm.every_day"
	                  : days == WORKDAYS ? "alarm.workdays"
	                  : days == WEEKEND  ? "alarm.weekend"
	                                     : NULL;
	buf[0] = '\0';
	if (all) {
		snprintf(buf, len, "%s", fw89_tr(all));
		return;
	}
	for (unsigned d = 0; d < 7; d++) {
		size_t n = strlen(buf);
		if (days >> d & 1)
			snprintf(buf + n, len - n, "%s%s", n ? " " : "", day_name("ui.weekdays", d));
	}
}

/* --- Which days ----------------------------------------------------------------------------- */

static void repeat_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = day_name("settings.weekdays", i);
	r->tail = FW89_ROW_TAIL_TOGGLE;
	r->on = draft.days >> i & 1;
}

static void repeat_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("alarm.repeat"));
	fw89_screen_set_list(s, 7, FW89_ROW_SINGLE, repeat_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void repeat_activate(fw89_screen *s, unsigned i) {
	draft.days ^= (uint8_t)(1u << i);
	fw89_list_set_focused_row(s, i);
}

static const struct fw89_screen_definition repeat_def = {
        .id = "repeat", .build = repeat_build, .row_chosen = repeat_activate};

/* --- One alarm ------------------------------------------------------------------------------ */

enum { A_TIME, A_REPEAT, A_LABEL, A_COUNT };

static void edit_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static const char *const labels[A_COUNT] = {"alarm.time", "alarm.repeat", "alarm.label"};
	static char sub[2][64];
	r->kind = FW89_ROW_DOUBLE;
	r->label = fw89_tr(labels[i]);
	r->tail = FW89_ROW_TAIL_ARROW;
	if (i == A_TIME) {
		time_text(sub[0], sizeof(sub[0]), draft.minute_of_day);
		r->second_line = sub[0];
	} else if (i == A_REPEAT) {
		days_text(sub[1], sizeof(sub[1]), draft.days);
		r->second_line = sub[1];
	} else {
		r->second_line = draft.label[0] ? draft.label : fw89_tr("alarm.no_label");
		r->second_line_scrolls = draft.label[0];
	}
}

static void edit_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr(edited < 0 ? "alarm.new" : "alarm.name"));
	fw89_screen_set_list(s, A_COUNT, FW89_ROW_DOUBLE, edit_row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("alarm.save"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}

static bool time_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	unsigned h, m;
	int n = 0;
	size_t len = strlen(text);
	bool ok = strspn(text, "0123456789:") == len &&
	          (strchr(text, ':') ? sscanf(text, "%2u:%2u%n", &h, &m, &n) == 2 && !text[n]
	           : len == 3        ? sscanf(text, "%1u%2u", &h, &m) == 2
	                             : len == 4 && sscanf(text, "%2u%2u", &h, &m) == 2);
	if (!ok || h > 23 || m > 59) {
		*why = fw89_tr("alarm.time_invalid");
		return false;
	}
	draft.minute_of_day = (uint16_t)(h * 60 + m);
	return true;
}

static bool label_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	if (strlen(text) >= sizeof(draft.label)) {
		*why = fw89_tr("alarm.label_long");
		return false;
	}
	strcpy(draft.label, text);
	return true;
}

static void edit_activate(fw89_screen *s, unsigned i) {
	fw89_app *app = fw89_screen_app(s);
	if (i == A_TIME) {
		struct fw89_editor_definition e = {.title = fw89_tr("alarm.time_format"), .text = "",
		        .start_with_digits = true, .max_characters = 5, .done = time_done};
		fw89_editor_push(app, &e, NULL);
	} else if (i == A_REPEAT) {
		fw89_screen_push(app, &repeat_def, NULL);
	} else {
		struct fw89_editor_definition e = {.title = fw89_tr("alarm.label"), .text = draft.label,
		        .max_characters = FW89_ALARM_LABEL_SIZE - 1, .done = label_done};
		fw89_editor_push(app, &e, NULL);
	}
}

/* How far the clocks move between two UTC minutes. */
static int zone_change(int64_t from, int64_t to) {
	struct fw89_date_time a, b;
	if (fw89_local_time_from_unix((uint32_t)(from * 60), &a) || fw89_local_time_from_unix((uint32_t)(to * 60), &b))
		return 0;
	int moved = (int)((b.hour * 60 + b.minute - to - (a.hour * 60 + a.minute - from)) % 1440);
	return moved > 720 ? moved - 1440 : moved < -720 ? moved + 1440 : moved;
}

/* Minutes until the local clock is `left` minutes on, as the phone rings: an hour that comes twice
   counts the first time, one that is skipped moves on. */
static int real_minutes(int left) {
	int64_t now = time(NULL) / 60;
	int before = zone_change(now, now + left - 2 * 1440),
	    after = zone_change(now, now + left + 2 * 1440);
	int early = left - before, late = left - after;
	if (before == after || zone_change(now, now + early) == before)
		return early;
	return zone_change(now, now + late) == after ? late : early;
}

/* Minutes. In the minute it is set for it rings the next time. */
static unsigned rings_in(const struct fw89_alarm *a) {
	struct fw89_date_time t;
	fw89_clock_get(&t);
	int now = t.hour * 60 + t.minute;
	for (int d = 0; d <= 8; d++) {
		int left = real_minutes(d * 1440 + a->minute_of_day - now);
		if (left > 0 && (!a->days || a->days >> (t.weekday + 6 + d) % 7 & 1))
			return (unsigned)left;
	}
	return 0;
}

static bool changed(void) {
	return draft.minute_of_day != original.minute_of_day || draft.days != original.days ||
	       strcmp(draft.label, original.label);
}

static void discard(fw89_screen *s, bool yes) {
	if (yes)
		fw89_screen_pop(s);
}

static bool edit_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focused_row(s);
	if (f == A_TIME && (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) &&
	        (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT)) {
		draft.minute_of_day = (uint16_t)((draft.minute_of_day + (k->role == FW89_KEY_ROLE_RIGHT ? 1 : 1439)) % 1440);
		fw89_list_set_focused_row(s, f);
		return true;
	}
	if (k->type == FW89_KEY_PRESS && changed() &&
	        (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("contacts.discard"),
		        .accept_label = fw89_tr("contacts.discard_ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = discard};
		fw89_dialog_show(s, &d);
		return true;
	}
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	draft.enabled = true;
	if (saved(fw89_alarm_save(&draft))) {
		refresh();
		char left[24], text[96];
		unsigned next = rings_in(&draft);
		snprintf(left, sizeof(left), "%u:%02u", next / 60, next % 60);
		filled(text, sizeof(text), fw89_tr("alarm.rings_in"), left);
		fw89_screen_pop(s);
		for (unsigned i = 0; i < count; i++)
			if (alarms[i].id == draft.id)
				fw89_list_set_focused_row(view, i);
		fw89_toast_show(text, FW89_ICON_ALARM);
	}
	return true;
}

static const struct fw89_screen_definition edit_def = {
        .id = "edit", .build = edit_build, .key = edit_key, .row_chosen = edit_activate};

static void edit(fw89_app *app, int i) {
	edited = i;
	if (i >= 0) {
		draft = alarms[i];
	} else {
		struct fw89_date_time t;
		fw89_clock_get(&t);
		draft = (struct fw89_alarm){.minute_of_day = (uint16_t)((t.hour + 1) % 24 * 60)};
	}
	original = draft;
	fw89_screen_push(app, &edit_def, NULL);
}

/* --- How they ring -------------------------------------------------------------------------- */

enum {
	O_LEVEL,
	O_SNOOZE,
	O_AUTO,
	O_TONE,
	O_VIBRATE,
	O_VIBRATION,
	O_RISING,
	O_COUNT
};

static void options_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static const char *const labels[O_COUNT] = {"alarm.volume", "alarm.snooze_for",
	        "alarm.auto_snooze", "alarm.tone", "sound.vibrate", "sound.vibration_alarm", "sound.rising"};
	static char v[2][24], name[FW89_FILE_NAME_MAX_UTF16_UNITS * 3 + 1];
	struct fw89_alarm_options o;
	fw89_alarm_get_options(&o);
	r->label = fw89_tr(labels[i]);
	if (i == O_LEVEL) {
		snprintf(v[0], sizeof(v[0]), "%u", o.volume);
		r->kind = FW89_ROW_SLIDER;
		r->value = v[0];
		r->slider_level = o.volume;
		r->slider_max = FW89_VOLUME_MAX;
	} else if (i == O_SNOOZE) {
		r->tail = FW89_ROW_TAIL_VALUE;
		r->value = fw89_trn("alarm.minutes", o.snooze_minutes, v[1], sizeof(v[1]));
	} else if (i == O_TONE) {
		char tone[FW89_RINGTONE_SIZE];
		fw89_ringtone_get(FW89_RINGTONE_ALARM, tone, sizeof(tone));
		fw89_ringtone_get_name(tone, name, sizeof(name));
		r->kind = FW89_ROW_DOUBLE;
		r->second_line = name;
		r->second_line_scrolls = tone[0] == '/';
		r->tail = FW89_ROW_TAIL_ARROW;
	} else if (i == O_VIBRATION) {
		r->kind = FW89_ROW_DOUBLE;
		r->second_line = fw89_vibration_pattern_name(FW89_RINGTONE_ALARM);
		r->tail = FW89_ROW_TAIL_ARROW;
	} else {
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = i == O_AUTO ? o.auto_snooze : i == O_VIBRATE ? o.vibrate : o.rising_volume;
	}
}

static void options_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("alarm.options"));
	fw89_screen_set_list(s, O_COUNT, FW89_ROW_MIXED, options_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool options_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focused_row(s);
	/* The volume keys come here once the tone was tried. */
	bool volume = f == O_LEVEL &&
	              (k->role == FW89_KEY_ROLE_VOLUME_UP || k->role == FW89_KEY_ROLE_VOLUME_DOWN);
	bool more = k->role == FW89_KEY_ROLE_RIGHT || k->role == FW89_KEY_ROLE_VOLUME_UP;
	if (f > O_SNOOZE || (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) ||
	        (k->role != FW89_KEY_ROLE_LEFT && k->role != FW89_KEY_ROLE_RIGHT && !volume))
		return false;
	struct fw89_alarm_options o;
	fw89_alarm_get_options(&o);
	uint8_t *v = f == O_LEVEL ? &o.volume : &o.snooze_minutes;
	uint8_t max = f == O_LEVEL ? FW89_VOLUME_MAX : 60;
	if (more ? *v >= max : *v <= 1)
		return true;
	*v = (uint8_t)(*v + (more ? 1 : -1));
	if (saved(fw89_alarm_set_options(&o)) && f == O_LEVEL && k->type == FW89_KEY_PRESS) {
		char tone[FW89_RINGTONE_SIZE];
		fw89_ringtone_get(FW89_RINGTONE_ALARM, tone, sizeof(tone));
		fw89_ringtone_start_preview(tone, o.volume);
	}
	fw89_list_set_focused_row(s, f);
	return true;
}

static void options_activate(fw89_screen *s, unsigned i) {
	struct fw89_alarm_options o;
	if (i == O_TONE) {
		fw89_ringtone_picker_push(fw89_screen_app(s), FW89_RINGTONE_ALARM);
		return;
	}
	if (i == O_VIBRATION) {
		fw89_vibration_pattern_picker_push(fw89_screen_app(s), FW89_RINGTONE_ALARM);
		return;
	}
	if (i < O_AUTO)
		return;
	if (i == O_AUTO) {
		fw89_alarm_get_options(&o);
		o.auto_snooze = !o.auto_snooze;
		saved(fw89_alarm_set_options(&o));
		fw89_list_set_focused_row(s, i);
		return;
	}
	fw89_alarm_get_options(&o);
	if (i == O_VIBRATE)
		o.vibrate = !o.vibrate;
	else
		o.rising_volume = !o.rising_volume;
	saved(fw89_alarm_set_options(&o));
	fw89_list_set_focused_row(s, i);
}

static void options_destroy(fw89_screen *s) {
	(void)s;
	fw89_ringtone_stop_preview();
}

static const struct fw89_screen_definition options_def = {.id = "options",
        .build = options_build,
        .key = options_key,
        .row_chosen = options_activate,
        .destroy = options_destroy};

/* --- The list ------------------------------------------------------------------------------- */

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[24], sub[160];
	if (i >= count) {
		bool add = i == count && count < FW89_ALARM_MAX_COUNT;
		r->icon = add ? FW89_ICON_ALARM : FW89_ICON_GEAR_SIX;
		r->label = fw89_tr(add ? "alarm.new" : "alarm.options");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	refresh();
	const struct fw89_alarm *a = &alarms[i];
	struct fw89_date_time again;
	uint32_t until = fw89_alarm_snoozed_until(a->id);
	char days[96], at[24];
	time_text(label, sizeof(label), a->minute_of_day);
	if (until && !fw89_local_time_from_unix(until, &again)) {
		time_text(at, sizeof(at), again.hour * 60u + again.minute);
		filled(days, sizeof(days), fw89_tr("alarm.rings_again"), at);
	} else {
		days_text(days, sizeof(days), a->days);
	}
	snprintf(sub, sizeof(sub), "%s%s%s", days, a->label[0] ? " \xC2\xB7 " : "", a->label);
	r->kind = FW89_ROW_DOUBLE;
	r->label = label;
	r->second_line = sub;
	r->second_line_scrolls = a->label[0];
	r->tail = FW89_ROW_TAIL_TOGGLE;
	r->on = a->enabled || until;
}

static void build(fw89_screen *s) {
	refresh();
	fw89_screen_set_title(s, fw89_tr("alarm.name"));
	fw89_screen_set_list(s, count + 1 + (count < FW89_ALARM_MAX_COUNT), FW89_ROW_MIXED, row, 0);
	fw89_screen_set_softkeys(s, count ? fw89_tr("ui.options") : NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void activate(fw89_screen *s, unsigned i) {
	refresh();
	if (i < count) {
		/* Only the snooze ends first: an alarm of several days rings on the next one. */
		if (fw89_alarm_end_snooze(alarms[i].id)) {
			alarms[i].enabled = !alarms[i].enabled;
			saved(fw89_alarm_save(&alarms[i]));
		}
		refresh();
		fw89_list_set_focused_row(s, i);
	} else if (i == count && count < FW89_ALARM_MAX_COUNT) {
		edit(fw89_screen_app(s), -1);
	} else {
		fw89_screen_push(fw89_screen_app(s), &options_def, NULL);
	}
}

static uint32_t asked; /* the alarm of the delete question */

static void deleted(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	saved(fw89_alarm_delete(asked));
	refresh();
	fw89_screen_rebuild(s);
}

static void option(fw89_screen *s, int index) {
	unsigned i = fw89_list_focused_row(s);
	if (i >= count)
		return;
	if (!index) {
		edit(fw89_screen_app(s), (int)i);
	} else if (index == 1) {
		static char what[24 + FW89_ALARM_LABEL_SIZE];
		char time[24];
		asked = alarms[i].id;
		time_text(time, sizeof(time), alarms[i].minute_of_day);
		snprintf(what, sizeof(what), "%s%s%s", time, alarms[i].label[0] ? " " : "", alarms[i].label);
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("alarm.delete_ask"),
		        .subject = what,
		        .accept_label = fw89_tr("alarm.delete"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = deleted};
		fw89_dialog_show(s, &d);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	unsigned i = fw89_list_focused_row(s);
	if (i < count) {
		char time[16];
		const char *items[] = {fw89_tr("alarm.change"), fw89_tr("alarm.delete")};
		time_text(time, sizeof(time), alarms[i].minute_of_day);
		fw89_sheet(s, time, items, 2, 0, option);
	}
	return true;
}

static const struct fw89_screen_definition def = {
        .id = "alarm", .build = build, .key = key, .row_chosen = activate};

/* One rang, or its snooze began or ended. */
static void changed_outside(const struct fw89_event *event, void *context) {
	(void)event;
	(void)context;
	refresh();
	fw89_list_refresh_visible_rows(view);
}

static int create(fw89_app *app) {
	view = fw89_screen_push(app, &def, NULL);
	if (!view)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_SCHEDULE, changed_outside, NULL);
	return 0;
}

/* An alarm that rang once is off now. */
static void resume(fw89_app *app) {
	(void)app;
	fw89_screen_rebuild(view);
}

const struct fw89_app_definition fw89_app_alarm = {.id = "alarm",
        .name = "alarm.name",
        .icon = FW89_ICON_ALARM,
        .create = create,
        .resume = resume};

FW89_IMAGE_WIDGET(alarm, "alarm", "both", "extras.alarm");
