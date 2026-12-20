/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <fw89/fw89.h>
#include <fw89/system/speed.h>

static char numbers[9][FW89_NUMBER_MAX + 1], title[64];
static const char *const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
static unsigned selected;
static bool editing;
static fw89_screen *list;

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->num = digits[i];
	r->label = numbers[i][0] ? numbers[i] : fw89_tr("speeddial.empty");
	r->tail = FW89_TAIL_NEXT;
}

static void build(fw89_screen *s) {
	editing = false;
	fw89_title(s, fw89_tr("speeddial.name"));
	fw89_list(s, 9, FW89_ROW_SINGLE, row, selected);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool done(fw89_screen *s, const char *number, const char **why) {
	(void)s;
	int err = *number ? speed_write(selected + 1, number) : -EINVAL;
	if (err) {
		*why = fw89_tr(err == -EINVAL ? "speeddial.invalid" : "tools.failed");
		return false;
	}
	snprintf(numbers[selected], sizeof(numbers[selected]), "%s", number);
	return true;
}

static void edit(fw89_screen *s) {
	snprintf(title, sizeof(title), "%s %u", fw89_tr("speeddial.key"), selected + 1);
	struct fw89_editor_def ed = {.title = title,
	        .text = numbers[selected],
	        .max = FW89_NUMBER_MAX,
	        .digits = true,
	        .done = done};
	editing = fw89_editor_push(fw89_screen_app(s), &ed, NULL) != NULL;
}

static void clear(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	if (speed_write(selected + 1, ""))
		fw89_toast(fw89_tr("tools.failed"), FW89_ICON_WARNING);
	else {
		numbers[selected][0] = 0;
		fw89_list_refresh(s);
	}
}

static void choose(fw89_screen *s, int index) {
	if (index == 0)
		edit(s);
	if (index == 1) {
		struct fw89_dialog d = {.title = fw89_tr("speeddial.clear"),
		        .name = numbers[selected],
		        .left = fw89_tr("ui.clear"),
		        .right = fw89_tr("ui.cancel"),
		        .done = clear};
		fw89_dialog_show(s, &d);
	}
}

static void activate(fw89_screen *s, unsigned i) {
	selected = i;
	if (!numbers[i][0]) {
		edit(s);
		return;
	}
	const char *options[] = {fw89_tr("tools.edit"), fw89_tr("ui.clear")};
	fw89_sheet(s, numbers[i], options, 2, 0, choose);
}

static const struct fw89_screen_def def = {.id = "speed", .build = build, .activate = activate};

static int create(fw89_app *app) {
	selected = 0;
	for (unsigned i = 0; i < 9; i++)
		speed_read(i + 1, numbers[i]);
	list = fw89_screen_push(app, &def, NULL);
	return list ? 0 : -ENOMEM;
}

static void assign(fw89_app *app, const char *arg) {
	(void)app;
	if (editing) {
		fw89_toast(fw89_tr("speeddial.finish"), FW89_ICON_INFO);
		return;
	}
	if (*arg >= '1' && *arg <= '9' && !arg[1]) {
		selected = *arg - '1';
		fw89_list_set_focus(list, selected);
		edit(list);
	}
}

const struct fw89_app_def fw89_app_speeddial = {.id = "speeddial",
        .name = "speeddial.name",
        .icon = FW89_ICON_DEVICE_MOBILE,
        .create = create,
        .open = assign};
