/* SPDX-License-Identifier: MIT */
/*
 * What test/ui/menu.walk's targets lead to: an installed app, "puzzle", and a Java program, "Duel",
 * that come and go, and a stand-in for the Java app. "ui model ..." lines:
 *   reset              no saved layout and speed dial, the package and the program there
 *   restart            forgets the layout and the keys' choices in memory, as a restart
 *   puzzle on|off, duel on|off
 *   full on|off        no file can be written any more, for a full disk
 *   place N TARGET     puts it at that place of the menu
 *   fill-folder        fill the first user folder with twelve different pages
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
#include <fw89/system/program.h>
#include <fw89/system/jars.h>
#include <fw89/system/speed.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>

#include <safefile/safefile.h>

#include "../../../ui/sdk/menu_store.h"
#include "sdk_port.h"
#include "ui/core.h"
#include "ui/keys.h"

static bool puzzle, full;

int __real_safefile_begin(struct safefile *f, const char *path);
int __wrap_safefile_begin(struct safefile *f, const char *path);
int __wrap_safefile_begin(struct safefile *f, const char *path) {
	return full ? -ENOSPC : __real_safefile_begin(f, path);
}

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

static void copy_file(const char *from, const char *to) {
	char buf[4096];
	FILE *in = fopen(from, "rb"), *out = fopen(to, "wb");
	for (size_t n; in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0;)
		fwrite(buf, 1, n, out);
	if (in)
		fclose(in);
	if (out)
		fclose(out);
}

/* The main menu's picture of the program is there. */
static int icon_read(void) {
	struct ui_image *im = ui_java_icon(jar(), UI_DENSITY_COMPACT ? 24 : 40);
	ui_image_release(im);
	return im ? 0 : 1;
}

static void set_duel(bool on) {
	char jad[400];
	snprintf(jad, sizeof(jad), "%s/duel.jad", root());
	if (on) {
		copy_file(MENU_MODEL_JAR, jar());
		FILE *f = fopen(jad, "w");
		if (f) {
			fputs("MIDlet-Name: Duel\nMIDlet-Icon: /icons/ring.png\n", f);
			fclose(f);
		}
	} else {
		unlink(jar());
		unlink(jad);
	}
	jars_check();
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

static int fill_folder(void) {
	static const char *const targets[] = {"sound", "sound/equalizer", "display", "display/backlight",
	        "display/switcher", "language", "lock", "storage", "processor", "time", "keys",
	        "display/widgets"};
	struct fw89_target items[FW89_MENU_PLACES] = {0};
	char path[128];
	if (fw89_app_get_file_path("mainmenu", "folder0", path, sizeof(path)))
		return -1;
	for (unsigned i = 0; i < FW89_MENU_PLACES; i++)
		snprintf(items[i].id, sizeof(items[i].id), "set:%s", targets[i]);
	return fw89_file_replace(path, items, sizeof(items));
}

/* A power cut in the folder's save, before the new file had its name. */
static int cut_folder(void) {
	char path[128], left[136];
	if (fw89_app_get_file_path("mainmenu", "folder0", path, sizeof(path)))
		return -1;
	snprintf(left, sizeof(left), "%s.~fw", path);
	return rename(path, left);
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
		set_duel(true); /* before the first scan of the folder */
		sdk_port_set_dirs(root(), root());
		jars_roots(root(), root(), root());
		jars_dir(root());
		menu_store_forget();
		ui_keys_forget();
		int err = menu_store_reset(0, FW89_PLACES) | fw89_keys_reset();
		/* The stand-ins are for the idle screen's softkeys: the menu's walks do without them. */
		err |= fw89_menu_set(7, NULL) | fw89_menu_set(10, NULL);
		for (unsigned i = 1; i <= 9; i++)
			err |= speed_write(i, NULL);
		puzzle = true;
		return err;
	}
	if (!strcmp(what, "fill-folder"))
		return fill_folder();
	if (!strcmp(what, "cut-folder"))
		return cut_folder();
	if (!strcmp(what, "restart")) {
		menu_store_forget();
		ui_keys_forget();
		return 0;
	}
	if (!strcmp(what, "puzzle"))
		puzzle = on;
	else if (!strcmp(what, "full"))
		full = on;
	else if (!strcmp(what, "duel"))
		set_duel(on);
	else if (!strcmp(what, "place") && argc == 3)
		return place(argv);
	else if (!strcmp(what, "listed") && argc == 2)
		return listed(argv[1]);
	else if (!strcmp(what, "icon"))
		return icon_read();
	else if (!strcmp(what, "pages"))
		return pages();
	else
		return -1;
	return 0;
}

static void probe_build(fw89_screen *s) {
	fw89_screen_set_title(s, "Probe");
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, "Back");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "probe", .build = probe_build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

static void open_jar(fw89_app *app, const char *arg) {
	static const struct fw89_screen_definition def = {.id = "duel", .build = probe_build};
	if (!strcmp(arg, jar()))
		fw89_screen_push(app, &def, NULL);
}

const struct fw89_app_definition fw89_app_model = {.id = "model",
        .name = "apps.name",
        .hidden_in_menu = true,
        .create = create,
        .console_command = command};
const struct fw89_app_definition fw89_app_j2me = {.id = "j2me",
        .name = "j2me.name",
        .icon = FW89_ICON_COFFEE,
        .hidden_in_menu = true,
        .create = create,
        .open = open_jar};
