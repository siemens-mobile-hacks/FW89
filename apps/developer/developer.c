/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

static const struct fw89_app_def *entries[1];
static unsigned count;

static bool logging(void) {
	int32_t on;
	return fw89_sys_get(FW89_SYS_LOGGING, &on) < 0 || on;
}

#define LOG_TAIL 4096

/* The system log's newest lines (fw89_system_log): what dmesg.log gets, also when /data is not
   mounted. Built again when the screen comes back. */
static void log_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.log"));
	char *text = logging() ? malloc(LOG_TAIL) : NULL;
	if (text && fw89_system_log(text, LOG_TAIL))
		fw89_textview_log(s, text);
	else if (!logging())
		fw89_textview(s, fw89_tr("developer.log_off"));
	else
		fw89_textview(s, fw89_tr("developer.log_empty"));
	free(text);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def log_def = {.id = "developer-log", .build = log_build};

static void developer_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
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
	fw89_list(s, count + 2, FW89_ROW_MENU, developer_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void developer_activate(fw89_screen *s, unsigned row) {
	if (row == count + 1) {
		if (fw89_sys_set(FW89_SYS_LOGGING, !logging()) < 0)
			fw89_toast(fw89_tr("developer.logging_failed"), FW89_ICON_WARNING);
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
