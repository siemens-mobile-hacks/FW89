/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/fw89.h>

static const struct fw89_app_def *entries[1];
static unsigned count;

static bool logging(void) {
	int32_t on;
	return fw89_sys_get(FW89_SYS_LOGGING, &on) < 0 || on;
}

#define LOG_TAIL 4096

enum {
	KEY_LOG_WRAP = 1,
};

static const struct fw89_setting setting_keys[] = {
        {.id = KEY_LOG_WRAP, .type = FW89_SETTING_BOOL, .name = "log-wrap", .def = 1},
};
static const struct fw89_settings_def settings_def = {
        .name = "developer", .version = 1, .keys = setting_keys, .count = 1};
static bool log_nowrap, log_shown;

/* The system log's newest lines (fw89_system_log): what dmesg.log gets, also when /data is not
   mounted. Built again when the screen comes back. */
static void log_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.log"));
	char *text = logging() ? malloc(LOG_TAIL) : NULL;
	log_shown = text && fw89_system_log(text, LOG_TAIL);
	if (log_shown) {
		fw89_textview_log(s, text);
		fw89_textview_wrap(s, !log_nowrap);
	} else if (!logging())
		fw89_textview(s, fw89_tr("developer.log_off"));
	else
		fw89_textview(s, fw89_tr("developer.log_empty"));
	free(text);
	fw89_softkeys(s, log_shown ? fw89_tr("ui.options") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void log_option(fw89_screen *s, int index) {
	if (index != 0)
		return;
	log_nowrap = !log_nowrap;
	fw89_textview_wrap(s, !log_nowrap);
	fw89_settings *st = fw89_settings_open(&settings_def);
	if (st) {
		fw89_settings_set_bool(st, KEY_LOG_WRAP, !log_nowrap);
		fw89_settings_close(st);
	}
}

static bool log_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT || !log_shown)
		return false;
	const char *items[] = {fw89_tr(log_nowrap ? "ui.wrap_lines" : "ui.no_wrap")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 1, 0, log_option);
	return true;
}

static const struct fw89_screen_def log_def = {
        .id = "developer-log", .build = log_build, .key = log_key};

static const struct {
	const char *label;
	uint8_t strength;
	uint16_t ms;
} pulses[] = {
        {"developer.vibra_weak", 30, 500},
        {"developer.vibra_medium", 60, 500},
        {"developer.vibra_strong", 100, 500},
        {"developer.vibra_long", 100, 3000},
};

static void vibra_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = FW89_ICON_DEVICE_MOBILE;
	r->label = fw89_tr(pulses[i].label);
}

static void vibra_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.vibra"));
	fw89_list(s, sizeof(pulses) / sizeof(pulses[0]), FW89_ROW_MENU, vibra_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void vibra_activate(fw89_screen *s, unsigned row) {
	int ret = fw89_app_vibrate(fw89_screen_app(s), pulses[row].strength, pulses[row].ms);
	if (ret < 0) {
		char text[96];
		snprintf(text, sizeof(text), "%s (%d)", fw89_tr("developer.vibra_failed"), ret);
		fw89_error(text);
	}
}

static void vibra_destroy(fw89_screen *s) {
	fw89_app_vibrate(fw89_screen_app(s), 0, 0);
}

static const struct fw89_screen_def vibra_def = {.id = "developer-vibration",
        .build = vibra_build, .activate = vibra_activate, .destroy = vibra_destroy};

#define EXITS_MAX 100
#define EXIT_TEXT 24576 /* a FW89 crash with its threads, log lines and dump */

static uint32_t exit_ids[EXITS_MAX], exit_shown;

/* One turn-off or crash, a FW89 crash with its report. */
static void exit_build(fw89_screen *s) {
	char *text = malloc(EXIT_TEXT);
	int ret = text ? fw89_exit_log_read(exit_shown, NULL, NULL, 0, text, EXIT_TEXT) : -ENOMEM;
	fw89_title(s, fw89_tr("developer.exits"));
	fw89_textview(s, ret < 0 ? fw89_tr("developer.exits_failed") : text);
	free(text);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def exit_def = {.id = "developer-exit", .build = exit_build};

static void exits_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char name[72], when[24];
	uint32_t at = 0;
	struct tm tm;
	(void)s;
	int ret = fw89_exit_log_read(exit_ids[i], &at, name, sizeof(name), NULL, 0);
	const time_t t = (time_t)at;
	snprintf(when, sizeof(when), "-");
	/* As in the system log, whose stamps are the clock's own time. */
	if (ret >= 0 && at && gmtime_r(&t, &tm))
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
	r->icon = ret == 0 ? FW89_ICON_POWER : FW89_ICON_WARNING;
	r->label = ret < 0 ? fw89_tr("developer.exits_failed") : name;
	r->sub = when;
}

static void exits_build(fw89_screen *s) {
	int n = fw89_exit_log(exit_ids, EXITS_MAX);
	fw89_title(s, fw89_tr("developer.exits"));
	if (n > 0)
		fw89_list(s, (unsigned)n, FW89_ROW_DOUBLE, exits_row, 0);
	else
		fw89_textview(s, fw89_tr(n == 0 ? "developer.exits_empty"
		                      : n == -ENOSYS ? "developer.exits_ram"
		                      : n == -ENODEV ? "developer.exits_none" : "developer.exits_failed"));
	fw89_softkeys(s, NULL, n > 0 ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void exits_activate(fw89_screen *s, unsigned row) {
	exit_shown = exit_ids[row];
	fw89_screen_push(fw89_screen_app(s), &exit_def, NULL);
}

static const struct fw89_screen_def exits_def = {
        .id = "developer-exits", .build = exits_build, .activate = exits_activate};

static void developer_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == count + 3) {
		r->icon = FW89_ICON_POWER;
		r->label = fw89_tr("developer.exits");
		return;
	}
	if (i == count + 2) {
		r->icon = FW89_ICON_DEVICE_MOBILE;
		r->label = fw89_tr("developer.vibra");
		return;
	}
	if (i == count + 1) {
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("developer.logging");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = logging();
		return;
	}
	if (i == count) {
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("developer.log");
		return;
	}
	const struct fw89_app_def *app = entries[i];
	r->icon = app->icon;
	r->label = fw89_tr(app->name);
	if (app->status)
		r->sub = fw89_tr(app->status);
}

static void developer_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.name"));
	fw89_list(s, count + 4, FW89_ROW_MENU, developer_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void developer_activate(fw89_screen *s, unsigned row) {
	if (row == count + 3)
		fw89_screen_push(fw89_screen_app(s), &exits_def, NULL);
	else if (row == count + 2)
		fw89_screen_push(fw89_screen_app(s), &vibra_def, NULL);
	else if (row == count + 1) {
		if (fw89_sys_set(FW89_SYS_LOGGING, !logging()) < 0)
			fw89_error(fw89_tr("developer.logging_failed"));
		fw89_screen_rebuild(s);
	} else if (row == count)
		fw89_screen_push(fw89_screen_app(s), &log_def, NULL);
	else
		fw89_app_start(entries[row]->id, NULL);
}

static const struct fw89_screen_def developer_def = {
        .id = "developer", .build = developer_build, .activate = developer_activate};

static int developer_create(fw89_app *app) {
	static const char *const ids[] = {"cellmon"};
	fw89_settings *st = fw89_settings_open(&settings_def);
	log_nowrap = st && !fw89_settings_get_bool(st, KEY_LOG_WRAP);
	if (st)
		fw89_settings_close(st);
	count = 0;
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		for (unsigned j = 0; j < fw89_app_count(); j++) {
			const struct fw89_app_def *def = fw89_app_at(j);
			if (!strcmp(ids[i], def->id)) {
				entries[count++] = def;
				break;
			}
		}
	}
	return fw89_screen_push(app, &developer_def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_def fw89_app_developer = {
        .id = "developer",
        .name = "developer.name",
        .status = "cellmon.name",
        .icon = FW89_ICON_WAVEFORM,
        .create = developer_create,
};
