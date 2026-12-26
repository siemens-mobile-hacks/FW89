/* SPDX-License-Identifier: MIT */
/*
 * What test/ui/menu.walk's targets lead to: an installed app, "puzzle", and a Java program, "Duel",
 * that come and go, and a stand-in for the Java app. "ui model ..." lines:
 *   reset              no saved layout and speed dial, the package and the program there
 *   restart            forgets the layout in memory, as a restart
 *   puzzle on|off, duel on|off
 *   place N TARGET     puts it at that place of the menu
 *   listed LABEL       for "until": the list in front has that row
 *   pages              opens every page of Settings by itself, and leaves it with Back
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/program.h>
#include <fw89/system/jars.h>
#include <fw89/system/speed.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>

#include "../../../ui/sdk/menu_store.h"
#include "sdk_port.h"
#include "ui/core.h"

static bool puzzle;

static const char *root(void) {
	const char *dir = getenv("MENU_MODEL_DIR");
	return dir ? dir : MENU_MODEL_DIR;
}

static const char *jar(void) {
	static char path[400];
	snprintf(path, sizeof(path), "%s/duel.jar", root());
	return path;
}

int __wrap_fw89_store_item(int index, struct fw89_store_item *out);
int __wrap_fw89_store_item(int index, struct fw89_store_item *out) {
	if (index || !puzzle)
		return -ENOENT;
	*out = (struct fw89_store_item){.name = "puzzle",
	        .title = "Puzzle",
	        .bundle = "puzzle",
	        .version = "1.2",
	        .missing = "",
	        .icon = FW89_ICON_CARDS,
	        .kind = FW89_MODULE_UI,
	        .size = 40960};
	return 0;
}

int __wrap_fw89_store_find(const char *name);
int __wrap_fw89_store_find(const char *name) {
	return puzzle && !strcmp(name, "puzzle") ? 0 : -ENOENT;
}

int __wrap_ui_file_launch(const char *path, char *why, size_t len);
int __wrap_ui_file_launch(const char *path, char *why, size_t len) {
	snprintf(why, len, "%s", path);
	return strcmp(path, "/app/bin/puzzle") ? -ENOENT : ui_app_launch("model", NULL, false);
}

int __wrap_jars_scan(const char *dir, bool card, const atomic_bool *stop, struct java_jar **out);
int __wrap_jars_scan(const char *dir, bool card, const atomic_bool *stop, struct java_jar **out) {
	(void)dir, (void)card, (void)stop;
	*out = calloc(1, sizeof(**out));
	if (access(jar(), F_OK))
		return 0;
	snprintf((*out)->path, sizeof((*out)->path), "%s", jar());
	snprintf((*out)->name, sizeof((*out)->name), "duel");
	snprintf((*out)->title, sizeof((*out)->title), "Duel");
	return 1;
}

static void set_duel(bool on) {
	if (on)
		close(open(jar(), O_WRONLY | O_CREAT, 0644));
	else
		unlink(jar());
}

static int pages(void) {
	const struct fw89_settings_page *p;
	struct fw89_target t = {0};
	char before[96], at[96], after[96];
	int bad = 0;
	ui_front_path(before, sizeof(before));
	for (unsigned i = 0; (p = fw89_settings_page_at(i)); i++) {
		snprintf(t.id, sizeof(t.id), FW89_TARGET_PAGE "%s", p->id);
		int err = fw89_target_open(&t);
		ui_front_path(at, sizeof(at));
		/* At most two steps: Bluetooth is under its page of this phone. */
		for (int k = 0; k < 2 && ui_front(); k++) {
			ui_front_path(after, sizeof(after));
			if (!strcmp(after, before))
				break;
			fw89_screen_pop(ui_front());
		}
		ui_front_path(after, sizeof(after));
		bool own = strcmp(at, before) && strcmp(at, "settings/settings") &&
		           (!strcmp(p->id, "about") || strcmp(at, "about/about"));
		printf("page %s: %s\n", p->id, at);
		if (err || !own || strcmp(after, before)) {
			printf("page %s: FAIL %d, %s, back at %s\n", p->id, err, at, after);
			bad = -1;
		}
	}
	return bad;
}

static int place(char *argv[]) {
	struct fw89_target t = {0};
	snprintf(t.id, sizeof(t.id), "%s", argv[2]);
	return fw89_menu_set((unsigned)atoi(argv[1]), &t);
}

static int listed(const char *label) {
	fw89_screen *s = ui_front();
	for (unsigned i = 0; s && s->list.row && i < s->list.count; i++) {
		struct fw89_row r = {0};
		s->list.row(s, i, &r);
		if (r.label && !strcmp(r.label, label))
			return 0;
	}
	return 1;
}

static int command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	const char *what = argc ? argv[0] : "";
	bool on = argc > 1 && !strcmp(argv[1], "on");
	if (!strcmp(what, "reset")) {
		mkdir(root(), 0755);
		sdk_port_set_dirs(root(), root());
		menu_store_forget();
		int err = menu_store_reset();
		for (unsigned i = 1; i <= 9; i++)
			err |= speed_write(i, NULL);
		puzzle = true;
		set_duel(true);
		return err;
	}
	if (!strcmp(what, "restart"))
		menu_store_forget();
	else if (!strcmp(what, "puzzle"))
		puzzle = on;
	else if (!strcmp(what, "duel"))
		set_duel(on);
	else if (!strcmp(what, "place") && argc == 3)
		return place(argv);
	else if (!strcmp(what, "listed") && argc == 2)
		return listed(argv[1]);
	else if (!strcmp(what, "pages"))
		return pages();
	else
		return -1;
	return 0;
}

static void probe_build(fw89_screen *s) {
	fw89_title(s, "Probe");
	fw89_softkeys(s, NULL, FW89_ICON_NONE, "Back");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_def def = {.id = "probe", .build = probe_build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

static void open_jar(fw89_app *app, const char *arg) {
	static const struct fw89_screen_def def = {.id = "duel", .build = probe_build};
	if (!strcmp(arg, jar()))
		fw89_screen_push(app, &def, NULL);
}

const struct fw89_app_def fw89_app_model = {.id = "model",
        .name = "apps.name",
        .menu_hidden = true,
        .create = create,
        .command = command};
const struct fw89_app_def fw89_app_j2me = {.id = "j2me",
        .name = "j2me.name",
        .icon = FW89_ICON_COFFEE,
        .menu_hidden = true,
        .create = create,
        .open = open_jar};
