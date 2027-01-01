/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/device.h>
#include <fw89/system/settings.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/fw89.h>

#include "dense.h"
#include "sim.h"

static const struct fw89_app_definition *entries[1];
static unsigned count;

static bool logging(void) {
	int32_t on;
	return fw89_system_setting_get(FW89_SYSTEM_SETTING_LOGGING, &on) < 0 || on;
}

#define LOG_TAIL 4096

enum {
	KEY_LOG_WRAP = 1,
};

static const struct fw89_setting setting_keys[] = {
        {.id = KEY_LOG_WRAP, .type = FW89_SETTING_BOOL, .name = "log-wrap", .default_value = 1},
};
static const struct fw89_settings_definition settings_def = {
        .name = "developer", .version = 1, .settings = setting_keys, .count = 1};
static bool log_nowrap, log_shown;

/* The system log's newest lines (fw89_system_log_read): what dmesg.log gets, also when /data is not
   mounted. Built again when the screen comes back. */
static void log_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("developer.log"));
	char *text = logging() ? malloc(LOG_TAIL) : NULL;
	log_shown = text && fw89_system_log_read(text, LOG_TAIL);
	if (log_shown) {
		fw89_textview_log(s, text);
		fw89_text_view_set_line_wrap(s, !log_nowrap);
	} else if (!logging())
		fw89_textview(s, fw89_tr("developer.log_off"));
	else
		fw89_textview(s, fw89_tr("developer.log_empty"));
	free(text);
	fw89_screen_set_softkeys(s, log_shown ? fw89_tr("ui.options") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void log_option(fw89_screen *s, int index) {
	if (index != 0)
		return;
	log_nowrap = !log_nowrap;
	fw89_text_view_set_line_wrap(s, !log_nowrap);
	fw89_settings *st;
	fw89_settings_open(&settings_def, &st);
	if (st) {
		fw89_settings_set_bool(st, KEY_LOG_WRAP, !log_nowrap);
		fw89_settings_close(st);
	}
}

static bool log_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT || !log_shown)
		return false;
	const char *items[] = {fw89_tr(log_nowrap ? "ui.wrap_lines" : "ui.no_wrap")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 1, 0, log_option);
	return true;
}

static const struct fw89_screen_definition log_def = {
        .id = "developer-log", .build = log_build, .key = log_key};

static const struct {
	const char *label;
	uint16_t strength;
	uint16_t ms;
} pulses[] = {
        {"developer.vibra_weak", 30, 500},
        {"developer.vibra_medium", 60, 500},
        {"developer.vibra_strong", 100, 500},
        {"developer.vibra_long", 100, 3000},
        {"developer.vibra_20", 100, 20},
        {"developer.vibra_50", 100, 50},
        {"developer.vibra_100", 100, 100},
        {"developer.vibra_java_100", 100 | FW89_VIBRATE_JAVA, 100},
        {"developer.vibra_java_500", 100 | FW89_VIBRATE_JAVA, 500},
        {"developer.vibra_stock", FW89_VIBRATE_TEST, 10000},
};
#define PULSES    (sizeof(pulses) / sizeof(pulses[0]))
#define DRIVE_MAX 84           /* the PMIC's full drive */
static char drive[PULSES][16]; /* what each row's last pulse gave the motor */

static void vibra_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = FW89_ICON_DEVICE_MOBILE;
	r->label = fw89_tr(pulses[i].label);
	r->second_line = *drive[i] ? drive[i] : NULL;
}

static void vibra_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("developer.vibra"));
	memset(drive, 0, sizeof(drive));
	fw89_screen_set_list(s, PULSES, FW89_ROW_MENU, vibra_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void vibra_activate(fw89_screen *s, unsigned row) {
	int ret = fw89_app_vibrate(fw89_screen_app(s), pulses[row].strength, pulses[row].ms);
	if (ret < 0) {
		char text[96];
		snprintf(text, sizeof(text), "%s (%d)", fw89_tr("developer.vibra_failed"), ret);
		fw89_error_show(text);
		return;
	}
	snprintf(drive[row], sizeof(drive[row]), "%d/%d", ret, DRIVE_MAX);
	fw89_list_refresh_visible_rows(s);
}

static void vibra_destroy(fw89_screen *s) {
	fw89_app_vibrate(fw89_screen_app(s), 0, 0);
}

static const struct fw89_screen_definition vibra_def = {.id = "developer-vibration",
        .build = vibra_build,
        .row_chosen = vibra_activate,
        .destroy = vibra_destroy};

#define EXITS_MAX 100
#define EXIT_TEXT 24576 /* a FW89 crash with its threads, log lines and dump */

static uint32_t exit_ids[EXITS_MAX], exit_shown;

static bool wide(void) {
	return fw89_theme_size(FW89_SIZE_SCREEN_W) >= 240;
}

/* One turn-off or crash, a FW89 crash with its report. */
static void exit_build(fw89_screen *s) {
	char *text = malloc(EXIT_TEXT), *shown = malloc(EXIT_TEXT);
	int ret = text && shown ? fw89_exit_log_read(exit_shown, NULL, NULL, 0, text, EXIT_TEXT)
	                        : -ENOMEM;
	fw89_screen_set_title(s, fw89_tr("developer.exits"));
	if (ret < 0) {
		fw89_textview(s, fw89_tr("developer.exits_failed"));
	} else {
		dense(text, shown, EXIT_TEXT, wide());
		fw89_textview_dense(s, shown);
	}
	free(text);
	free(shown);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_definition exit_def = {.id = "developer-exit", .build = exit_build};

/* The list: a record a line. On a narrow screen the days are captions, so that what happened still
   fits beside the time. */
static uint8_t exit_rows[2 * EXITS_MAX]; /* a record, or EXIT_DAY | the first record of a day */
static unsigned nexit_rows;
#define EXIT_DAY 0x80u
static_assert(EXITS_MAX <= EXIT_DAY, "a record and the flag in a byte");

/* As in the system log, whose stamps are the clock's own time. */
static void exit_time(char *out, size_t size, uint32_t at, const char *format) {
	const time_t t = (time_t)at;
	struct tm tm;
	if (!at || !gmtime_r(&t, &tm) || !strftime(out, size, format, &tm))
		snprintf(out, size, "–");
}

static void exits_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char line[96];
	char name[72], when[24];
	uint32_t at = 0;
	(void)s;
	int ret = fw89_exit_log_read(
	        exit_ids[exit_rows[i] & ~EXIT_DAY], &at, name, sizeof(name), NULL, 0);
	if (exit_rows[i] & EXIT_DAY) {
		exit_time(line, sizeof(line), at, "%Y-%m-%d");
		r->kind = FW89_ROW_SECTION;
		r->label = line;
		return;
	}
	const uint32_t year = 31556952;
	const time_t now = time(NULL);
	exit_time(when, sizeof(when), at,
	        !wide()                       ? "%H:%M"
	        : now - (time_t)at < year / 2 ? "%m-%d %H:%M"
	                                      : "%Y-%m-%d %H:%M");
	snprintf(line, sizeof(line), "%s %s", when, name);
	r->kind = FW89_ROW_DENSE;
	r->icon = ret == 0 ? FW89_ICON_POWER : FW89_ICON_WARNING;
	r->label = ret < 0 ? fw89_tr("developer.exits_failed") : line;
	r->label_scrolls = true;
}

static void exits_build(fw89_screen *s) {
	int n = fw89_exit_log_get_ids(exit_ids, EXITS_MAX);
	uint32_t day = UINT32_MAX;
	nexit_rows = 0;
	for (int i = 0; i < n; i++) {
		uint32_t at = 0;
		if (!wide() && fw89_exit_log_read(exit_ids[i], &at, NULL, 0, NULL, 0) >= 0 &&
		        at / 86400 != day) {
			day = at / 86400;
			exit_rows[nexit_rows++] = (uint8_t)(EXIT_DAY | (unsigned)i);
		}
		exit_rows[nexit_rows++] = (uint8_t)i;
	}
	fw89_screen_set_title(s, fw89_tr("developer.exits"));
	if (n > 0)
		fw89_screen_set_list(s, nexit_rows, wide() ? FW89_ROW_DENSE : FW89_ROW_MIXED, exits_row, 0);
	else
		fw89_textview(s, fw89_tr(n == 0         ? "developer.exits_empty"
		                         : n == -ENOSYS ? "developer.exits_ram"
		                         : n == -ENODEV ? "developer.exits_none"
		                                        : "developer.exits_failed"));
	fw89_screen_set_softkeys(s, NULL, n > 0 ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void exits_activate(fw89_screen *s, unsigned row) {
	exit_shown = exit_ids[exit_rows[row]];
	fw89_screen_push(fw89_screen_app(s), &exit_def, NULL);
}

static const struct fw89_screen_definition exits_def = {
        .id = "developer-exits", .build = exits_build, .row_chosen = exits_activate};

/* A function of its own, so that the report names it. Nothing is mapped at the address. */
__attribute__((noinline)) static void crash_test(void) {
	printf("developer: crash now\n");
	fflush(stdout); /* so that the report's last lines say it was a test */
	*(volatile uint32_t *)0x30000000u = 0xDEAD;
}

static void crash_done(fw89_screen *s, bool left) {
	(void)s;
	if (left)
		crash_test();
}

static void ask_crash(fw89_screen *s) {
	const struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr("developer.crash_ask"),
	        .text = fw89_tr("developer.crash_text"),
	        .accept_label = fw89_tr("developer.crash_do"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = crash_done};
	fw89_dialog_show(s, &d);
}

static void developer_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == count + 5) {
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("developer.crash");
		return;
	}
	if (i == count + 4) {
		r->icon = FW89_ICON_SIM_CARD;
		r->label = fw89_tr("developer.sim");
		return;
	}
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
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = logging();
		return;
	}
	if (i == count) {
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("developer.log");
		return;
	}
	const struct fw89_app_definition *app = entries[i];
	r->icon = app->icon;
	r->label = fw89_tr(app->name);
	if (app->status_line)
		r->second_line = fw89_tr(app->status_line);
}

static void developer_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("developer.name"));
	fw89_screen_set_list(s, count + 6, FW89_ROW_MENU, developer_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void developer_activate(fw89_screen *s, unsigned row) {
	if (row == count + 5)
		ask_crash(s);
	else if (row == count + 4)
		fw89_screen_push(fw89_screen_app(s), &sim_screen, NULL);
	else if (row == count + 3)
		fw89_screen_push(fw89_screen_app(s), &exits_def, NULL);
	else if (row == count + 2)
		fw89_screen_push(fw89_screen_app(s), &vibra_def, NULL);
	else if (row == count + 1) {
		if (fw89_system_setting_set(FW89_SYSTEM_SETTING_LOGGING, !logging()) < 0)
			fw89_error_show(fw89_tr("developer.logging_failed"));
		fw89_screen_rebuild(s);
	} else if (row == count)
		fw89_screen_push(fw89_screen_app(s), &log_def, NULL);
	else
		fw89_app_start(entries[row]->id, NULL);
}

static const struct fw89_screen_definition developer_def = {
        .id = "developer", .build = developer_build, .row_chosen = developer_activate};

static int developer_create(fw89_app *app) {
	static const char *const ids[] = {"cellmon"};
	fw89_settings *st;
	fw89_settings_open(&settings_def, &st);
	bool wrap = true;
	if (st)
		fw89_settings_get_bool(st, KEY_LOG_WRAP, &wrap);
	log_nowrap = !wrap;
	if (st)
		fw89_settings_close(st);
	count = 0;
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		for (unsigned j = 0; j < fw89_app_count(); j++) {
			const struct fw89_app_definition *def = fw89_app_at(j);
			if (!strcmp(ids[i], def->id)) {
				entries[count++] = def;
				break;
			}
		}
	}
	return fw89_screen_push(app, &developer_def, NULL) ? 0 : -ENOMEM;
}

/* fw89 developer sim, also as "fw89 sim info". */
static int developer_command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	if (argc != 1 || strcmp(argv[0], "sim") != 0) {
		printf("developer: usage developer sim\n");
		return -1;
	}
	sim_print();
	printf("developer: OK\n");
	return 0;
}

const struct fw89_app_definition fw89_app_developer = {
        .id = "developer",
        .name = "developer.name",
        .status_line = "cellmon.name",
        .icon = FW89_ICON_WAVEFORM,
        .create = developer_create,
        .console_command = developer_command,
};
