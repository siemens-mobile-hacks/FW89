/* SPDX-License-Identifier: MIT */
#include <errno.h>

#include <fw89/fw89.h>

static void developer_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i) {
		r->icon = i == 1 ? FW89_ICON_DEVICE_MOBILE : FW89_ICON_SQUARES_FOUR;
		r->label = fw89_tr(i == 1 ? "hello.name" : "uidemo.name");
		r->sub = fw89_tr(i == 1 ? "hello.status" : "uidemo.status");
		return;
	}
	r->icon = FW89_ICON_DEVICE_MOBILE;
	r->label = fw89_tr("cellmon.name");
	r->sub = fw89_tr("cellmon.status");
}

static void developer_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.name"));
	fw89_list(s, 3, FW89_ROW_MENU, developer_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void developer_activate(fw89_screen *s, unsigned row) {
	(void)s;
	fw89_app_start(row == 0 ? "cellmon" : row == 1 ? "hello" : "uidemo", NULL);
}

static const struct fw89_screen_def developer_def = {
        .id = "developer", .build = developer_build, .activate = developer_activate};

static int developer_create(fw89_app *app) {
	return fw89_screen_push(app, &developer_def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_def fw89_app_developer = {
        .id = "developer",
        .name = "developer.name",
        .status = "cellmon.name",
        .icon = FW89_ICON_WAVEFORM,
        .create = developer_create,
};
