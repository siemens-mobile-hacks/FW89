/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <fw89/fw89.h>
#include <fw89/system/speed.h>

static char numbers[9][FW89_NUMBER_MAX + 1], names[9][49], title[64];
static const char *const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
static unsigned selected;
static bool editing;
static fw89_screen *list;

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->num = digits[i];
	r->label = names[i][0]     ? names[i]
	           : numbers[i][0] ? numbers[i]
	                           : fw89_tr("speeddial.empty");
	r->flags = names[i][0] ? FW89_ROW_DATA : 0;
	r->tail = FW89_TAIL_NEXT;
}

static void build(fw89_screen *s) {
	editing = false;
	for (unsigned i = 0; i < 9; i++)
		fw89_contact_find(numbers[i], names[i], sizeof(names[i]), NULL);
	fw89_title(s, fw89_tr("speeddial.name"));
	fw89_list(s, 9, FW89_ROW_SINGLE, row, selected);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const char *store(const char *number) {
	int err = *number ? speed_write(selected + 1, number) : -EINVAL;
	if (err)
		return fw89_tr(err == -EINVAL ? "speeddial.invalid" : "tools.failed");
	snprintf(numbers[selected], sizeof(numbers[selected]), "%s", number);
	return NULL;
}

static bool done(fw89_screen *s, const char *number, const char **why) {
	(void)s;
	const char *error = store(number);
	if (error)
		*why = error;
	return !error;
}

static bool chosen(fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx) {
	(void)s;
	(void)c;
	(void)ctx;
	const char *error = store(number);
	if (error)
		fw89_error(error);
	return !error;
}

static void set_title(void) {
	snprintf(title, sizeof(title), "%s %u", fw89_tr("speeddial.key"), selected + 1);
}

static void edit(fw89_screen *s) {
	set_title();
	struct fw89_editor_def ed = {.title = title,
	        .text = numbers[selected],
	        .max = FW89_NUMBER_MAX,
	        .digits = true,
	        .done = done};
	editing = fw89_editor_push(fw89_screen_app(s), &ed, NULL) != NULL;
}

static void pick(fw89_screen *s) {
	set_title();
	struct fw89_contact_pick p = {.title = title, .done = chosen};
	editing = fw89_contact_pick(fw89_screen_app(s), &p, NULL) != NULL;
}

static void source_chosen(fw89_screen *s, int index) {
	if (index == 0)
		pick(s);
	if (index == 1)
		edit(s);
}

/* An unassigned key: from the contacts or typed; without contacts the editor opens at once. */
static void assign(fw89_screen *s) {
	if (fw89_contact_count() <= 0) {
		edit(s);
		return;
	}
	const char *items[] = {fw89_tr("contacts.from"), fw89_tr("contacts.enter_number")};
	set_title();
	fw89_sheet(s, title, items, 2, 0, source_chosen);
}

static void clear(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	if (speed_write(selected + 1, ""))
		fw89_error(fw89_tr("tools.failed"));
	else {
		numbers[selected][0] = names[selected][0] = 0;
		fw89_list_refresh(s);
	}
}

static void choose(fw89_screen *s, int index) {
	if (index == 0)
		edit(s);
	if (index == 2)
		pick(s);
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
		assign(s);
		return;
	}
	const char *options[] = {fw89_tr("tools.edit"), fw89_tr("ui.clear"), fw89_tr("contacts.from")};
	fw89_sheet(s, numbers[i], options, fw89_contact_count() > 0 ? 3 : 2, 0, choose);
}

static const struct fw89_screen_def def = {.id = "speed", .build = build, .activate = activate};

static int create(fw89_app *app) {
	selected = 0;
	for (unsigned i = 0; i < 9; i++)
		speed_read(i + 1, numbers[i]);
	list = fw89_screen_push(app, &def, NULL);
	return list ? 0 : -ENOMEM;
}

static void open_key(fw89_app *app, const char *arg) {
	(void)app;
	if (editing) {
		fw89_toast(fw89_tr("speeddial.finish"), FW89_ICON_INFO);
		return;
	}
	if (*arg >= '1' && *arg <= '9' && !arg[1]) {
		selected = *arg - '1';
		fw89_list_set_focus(list, selected);
		assign(list);
	}
}

const struct fw89_app_def fw89_app_speeddial = {.id = "speeddial",
        .name = "speeddial.name",
        .icon = FW89_ICON_DEVICE_MOBILE,
        .create = create,
        .open = open_key};
