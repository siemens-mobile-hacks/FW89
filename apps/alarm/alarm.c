/* SPDX-License-Identifier: MIT */
/* The alarm clock (doc/ui/README.md, "Alarm"): the alarms and how they ring. The UI rings them. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/fw89.h>

#define WORKDAYS 0x1F
#define WEEKEND  0x60
#define ALL_DAYS 0x7F

static struct fw89_alarm alarms[FW89_ALARMS];
static unsigned count;
static struct fw89_alarm draft;
static int edited; /* -1: a new one */

static bool saved(int err) {
	if (err < 0)
		fw89_error(fw89_tr("alarm.save_failed"));
	return err >= 0;
}

static bool store(void) {
	bool ok = saved(fw89_alarms_set(alarms, count));
	if (!ok)
		count = fw89_alarms_get(alarms);
	return ok;
}

/* An alarm that rang once was switched off meanwhile. */
static void refresh(void) {
	count = fw89_alarms_get(alarms);
}

static void time_text(char *buf, size_t len, unsigned minute) {
	int32_t h24 = 1;
	unsigned h = minute / 60;
	fw89_sys_get(FW89_SYS_CLOCK_24H, &h24);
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
	r->tail = FW89_TAIL_TOGGLE;
	r->on = draft.days >> i & 1;
}

static void repeat_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("alarm.repeat"));
	fw89_list(s, 7, FW89_ROW_SINGLE, repeat_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void repeat_activate(fw89_screen *s, unsigned i) {
	draft.days ^= (uint8_t)(1u << i);
	fw89_list_set_focus(s, i);
}

static const struct fw89_screen_def repeat_def = {
        .id = "repeat", .build = repeat_build, .activate = repeat_activate};

/* --- One alarm ------------------------------------------------------------------------------ */

enum { A_TIME, A_REPEAT, A_LABEL, A_COUNT };

static void edit_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static const char *const labels[A_COUNT] = {"alarm.time", "alarm.repeat", "alarm.label"};
	static char sub[2][64];
	r->kind = FW89_ROW_DOUBLE;
	r->label = fw89_tr(labels[i]);
	r->tail = FW89_TAIL_NEXT;
	if (i == A_TIME) {
		time_text(sub[0], sizeof(sub[0]), draft.minute);
		r->sub = sub[0];
	} else if (i == A_REPEAT) {
		days_text(sub[1], sizeof(sub[1]), draft.days);
		r->sub = sub[1];
	} else {
		r->sub = draft.label[0] ? draft.label : fw89_tr("alarm.no_label");
		r->flags = draft.label[0] ? FW89_ROW_DATA2 : 0;
	}
}

static void edit_build(fw89_screen *s) {
	fw89_title(s, fw89_tr(edited < 0 ? "alarm.new" : "alarm.name"));
	fw89_list(s, A_COUNT, FW89_ROW_DOUBLE, edit_row, 0);
	fw89_softkeys(s, fw89_tr("alarm.save"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}

static bool time_done(fw89_screen *s, const char *text, const char **why) {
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
	draft.minute = (uint16_t)(h * 60 + m);
	return true;
}

static bool label_done(fw89_screen *s, const char *text, const char **why) {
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
		struct fw89_editor_def e = {.title = fw89_tr("alarm.time_format"), .text = "",
		        .digits = true, .max = 5, .done = time_done};
		fw89_editor_push(app, &e, NULL);
	} else if (i == A_REPEAT) {
		fw89_screen_push(app, &repeat_def, NULL);
	} else {
		struct fw89_editor_def e = {.title = fw89_tr("alarm.label"), .text = draft.label,
		        .max = FW89_ALARM_LABEL - 1, .done = label_done};
		fw89_editor_push(app, &e, NULL);
	}
}

/* How far the clocks move between two UTC minutes. */
static int zone_change(int64_t from, int64_t to) {
	struct fw89_datetime a, b;
	if (fw89_local_time((uint32_t)(from * 60), &a) || fw89_local_time((uint32_t)(to * 60), &b))
		return 0;
	int moved = (int)((b.hour * 60 + b.min - to - (a.hour * 60 + a.min - from)) % 1440);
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
	struct fw89_datetime t;
	fw89_now(&t);
	int now = t.hour * 60 + t.min;
	for (int d = 0; d <= 8; d++) {
		int left = real_minutes(d * 1440 + a->minute - now);
		if (left > 0 && (!a->days || a->days >> (t.wday + 6 + d) % 7 & 1))
			return (unsigned)left;
	}
	return 0;
}

static bool edit_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focus(s);
	if (f == A_TIME && (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) &&
	        (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT)) {
		draft.minute = (uint16_t)((draft.minute + (k->role == FW89_ROLE_RIGHT ? 1 : 1439)) % 1440);
		fw89_list_set_focus(s, f);
		return true;
	}
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	draft.on = true;
	refresh();
	alarms[edited < 0 ? count++ : (unsigned)edited] = draft;
	if (store()) {
		char left[24], text[96];
		unsigned next = rings_in(&draft);
		snprintf(left, sizeof(left), "%u:%02u", next / 60, next % 60);
		const char *form = fw89_tr("alarm.rings_in"), *at = strstr(form, "{v}");
		snprintf(text, sizeof(text), "%.*s%s%s", at ? (int)(at - form) : (int)strlen(form), form,
		        at ? left : "", at ? at + 3 : "");
		fw89_screen_pop(s);
		fw89_toast(text, FW89_ICON_ALARM);
	}
	return true;
}

static const struct fw89_screen_def edit_def = {
        .id = "edit", .build = edit_build, .key = edit_key, .activate = edit_activate};

static void edit(fw89_app *app, int i) {
	edited = i;
	if (i >= 0) {
		draft = alarms[i];
	} else {
		struct fw89_datetime t;
		fw89_now(&t);
		draft = (struct fw89_alarm){.minute = (uint16_t)((t.hour + 1) % 24 * 60)};
	}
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
	static char v[2][24], name[FW89_NAME_MAX_DATA * 3 + 1];
	struct fw89_alarm_options o;
	fw89_alarm_options_get(&o);
	r->label = fw89_tr(labels[i]);
	if (i == O_LEVEL) {
		snprintf(v[0], sizeof(v[0]), "%u", o.level);
		r->kind = FW89_ROW_SLIDER;
		r->value = v[0];
		r->level = o.level;
		r->max = FW89_VOLUME_MAX;
	} else if (i == O_SNOOZE) {
		r->tail = FW89_TAIL_VALUE;
		r->value = fw89_trn("alarm.minutes", o.snooze, v[1], sizeof(v[1]));
	} else if (i == O_TONE) {
		char tone[FW89_RINGTONE_MAX];
		fw89_ringtone_get(FW89_RINGTONE_ALARM, tone, sizeof(tone));
		fw89_ringtone_name(tone, name, sizeof(name));
		r->kind = FW89_ROW_DOUBLE;
		r->sub = name;
		r->flags = tone[0] == '/' ? FW89_ROW_DATA2 : 0;
		r->tail = FW89_TAIL_NEXT;
	} else if (i == O_VIBRATION) {
		r->kind = FW89_ROW_DOUBLE;
		r->sub = fw89_vibration_name(FW89_RINGTONE_ALARM);
		r->tail = FW89_TAIL_NEXT;
	} else {
		r->tail = FW89_TAIL_TOGGLE;
		r->on = i == O_AUTO ? fw89_alarm_auto_snooze() : i == O_VIBRATE ? o.vibrate : o.rising;
	}
}

static void options_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("alarm.options"));
	fw89_list(s, O_COUNT, -1, options_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool options_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focus(s);
	if (f > O_SNOOZE || (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) ||
	        (k->role != FW89_ROLE_LEFT && k->role != FW89_ROLE_RIGHT))
		return false;
	struct fw89_alarm_options o;
	fw89_alarm_options_get(&o);
	uint8_t *v = f == O_LEVEL ? &o.level : &o.snooze;
	uint8_t max = f == O_LEVEL ? FW89_VOLUME_MAX : 60;
	if (k->role == FW89_ROLE_LEFT ? *v <= 1 : *v >= max)
		return true;
	*v = (uint8_t)(*v + (k->role == FW89_ROLE_RIGHT ? 1 : -1));
	if (saved(fw89_alarm_options_set(&o)) && f == O_LEVEL && k->type == FW89_KEY_PRESS) {
		char tone[FW89_RINGTONE_MAX];
		fw89_ringtone_get(FW89_RINGTONE_ALARM, tone, sizeof(tone));
		fw89_ringtone_try(tone, o.level);
	}
	fw89_list_set_focus(s, f);
	return true;
}

static void options_activate(fw89_screen *s, unsigned i) {
	struct fw89_alarm_options o;
	if (i == O_TONE) {
		fw89_ringtone_pick(fw89_screen_app(s), FW89_RINGTONE_ALARM);
		return;
	}
	if (i == O_VIBRATION) {
		fw89_vibration_pick(fw89_screen_app(s), FW89_RINGTONE_ALARM);
		return;
	}
	if (i < O_AUTO)
		return;
	if (i == O_AUTO) {
		saved(fw89_alarm_auto_snooze_set(!fw89_alarm_auto_snooze()));
		fw89_list_set_focus(s, i);
		return;
	}
	fw89_alarm_options_get(&o);
	if (i == O_VIBRATE)
		o.vibrate = !o.vibrate;
	else
		o.rising = !o.rising;
	saved(fw89_alarm_options_set(&o));
	fw89_list_set_focus(s, i);
}

static void options_destroy(fw89_screen *s) {
	(void)s;
	fw89_ringtone_stop();
}

static const struct fw89_screen_def options_def = {.id = "options",
        .build = options_build,
        .key = options_key,
        .activate = options_activate,
        .destroy = options_destroy};

/* --- The list ------------------------------------------------------------------------------- */

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[24], sub[128];
	if (i >= count) {
		bool add = i == count && count < FW89_ALARMS;
		r->icon = add ? FW89_ICON_ALARM : FW89_ICON_GEAR_SIX;
		r->label = fw89_tr(add ? "alarm.new" : "alarm.options");
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	refresh();
	const struct fw89_alarm *a = &alarms[i];
	char days[64];
	time_text(label, sizeof(label), a->minute);
	days_text(days, sizeof(days), a->days);
	snprintf(sub, sizeof(sub), "%s%s%s", days, a->label[0] ? " \xC2\xB7 " : "", a->label);
	r->kind = FW89_ROW_DOUBLE;
	r->label = label;
	r->sub = sub;
	r->flags = a->label[0] ? FW89_ROW_DATA2 : 0;
	r->tail = FW89_TAIL_TOGGLE;
	r->on = a->on;
}

static void build(fw89_screen *s) {
	refresh();
	fw89_title(s, fw89_tr("alarm.name"));
	fw89_list(s, count + 1 + (count < FW89_ALARMS), -1, row, 0);
	fw89_softkeys(s, count ? fw89_tr("ui.options") : NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void activate(fw89_screen *s, unsigned i) {
	refresh();
	if (i < count) {
		alarms[i].on = !alarms[i].on;
		store();
		fw89_list_set_focus(s, i);
	} else if (i == count && count < FW89_ALARMS) {
		edit(fw89_screen_app(s), -1);
	} else {
		fw89_screen_push(fw89_screen_app(s), &options_def, NULL);
	}
}

static void option(fw89_screen *s, int index) {
	unsigned i = fw89_list_focus(s);
	if (i >= count)
		return;
	if (!index) {
		edit(fw89_screen_app(s), (int)i);
	} else if (index == 1) {
		refresh();
		memmove(&alarms[i], &alarms[i + 1], (--count - i) * sizeof(alarms[0]));
		store();
		fw89_screen_rebuild(s);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	unsigned i = fw89_list_focus(s);
	if (i < count) {
		char time[16];
		const char *items[] = {fw89_tr("alarm.change"), fw89_tr("alarm.delete")};
		time_text(time, sizeof(time), alarms[i].minute);
		fw89_sheet(s, time, items, 2, 0, option);
	}
	return true;
}

static const struct fw89_screen_def def = {
        .id = "alarm", .build = build, .key = key, .activate = activate};
static fw89_screen *view;

static int create(fw89_app *app) {
	view = fw89_screen_push(app, &def, NULL);
	return view ? 0 : -ENOMEM;
}

/* An alarm that rang once is off now. */
static void resume(fw89_app *app) {
	(void)app;
	fw89_screen_rebuild(view);
}

const struct fw89_app_def fw89_app_alarm = {.id = "alarm",
        .name = "alarm.name",
        .icon = FW89_ICON_ALARM,
        .create = create,
        .resume = resume};
