/* SPDX-License-Identifier: MIT */
/* A package installed, closed and removed while the idle screen is visible. */
#include <errno.h>
#include <string.h>
#include <fw89/system/store.h>
#include "ui/core.h"
#include "../../../ui/appmgr/idle.h"

static bool installed;
static unsigned revision;
static const struct fw89_app_definition def = {.id = "sample"};
static fw89_app app = {.def = &def, .running = true};

unsigned __wrap_fw89_store_revision(void) {
	return revision;
}

bool __wrap_fw89_store_widgets(fw89_widget_visitor visit) {
	if (installed)
		visit("sample", "inbox:large:Inbox", FW89_ICON_BELL);
	return true;
}

bool widget_command(const char *action) {
	struct fw89_idle_layout layout;
	if (!strcmp(action, "install")) {
		installed = true;
		revision++;
		fw89_idle_read(&layout);
		strcpy(layout.row[0].key, "sample:inbox");
		return fw89_idle_save(&layout) == 0;
	}
	if (!strcmp(action, "publish"))
		return fw89_app_widget_set(&app, "unknown", "Hello", NULL) == -ENOENT &&
		       fw89_app_widget_set(&app, "inbox", "Alice", "Hello\nSecond") == 0;
	if (!strcmp(action, "close")) {
		ui_idle_closed(&app);
		return ui_idle_text("sample:inbox", false) == NULL;
	}
	if (!strcmp(action, "remove")) {
		ui_idle_closed(&app);
		installed = false;
		revision++;
		return true;
	}
	if (!strcmp(action, "absent")) {
		fw89_idle_read(&layout);
		return !fw89_idle_find("sample:inbox") && !*layout.row[0].key && !*layout.row[1].key &&
		       layout.row[0].size == 1 && layout.row[1].size == 1 &&
		       !strcmp(layout.row[4].key, "music:player") &&
		       fw89_app_widget_set(&app, "inbox", "Hello", NULL) == -ENOENT;
	}
	return false;
}
