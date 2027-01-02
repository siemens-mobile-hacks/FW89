/* SPDX-License-Identifier: MIT */
/*
 * Apps on the host for test/ui/apps.walk: a store with a few packages, and a folder of Java
 * programs (APPS_MODEL_DIR) made from test/java's jars, shown as the card's. The app "model" has the
 * walk's commands:
 *   setup FROM  makes the folder from the jars in FROM, and has Apps read it
 *   pull, put   the card goes and comes back
 *   add FROM FILE, remove FILE  FILE is copied from the first folder, or deleted, behind Apps' back
 *   run FILE    FILE is the jar that runs ("" for none)
 *   rows N      fails unless the list in front has N rows
 *   there PATH, gone PATH   fails unless PATH is there, or gone
 *   start ID    starts an app
 * "viewer" is a package that isn't installed, "market" a stand-in for the Store.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>
#include <fw89/system/program.h>
#include <fw89/system/fop.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>

#include "ui/core.h"
#include "ui/port.h"

static const char *root(void) {
	const char *dir = getenv("APPS_MODEL_DIR"); /* tests that run at once */
	return dir ? dir : APPS_MODEL_DIR;
}

/* --- The store ------------------------------------------------------------------------------ */

static const struct {
	const char *name, *title, *bundle;
	uint16_t icon;
	uint8_t kind, state;
	bool hidden, system;
	const char *library; /* that it uses */
} packages[] = {
        {"calculator", "Calculator", "calculator", FW89_ICON_CARDS, FW89_MODULE_UI, 0, false, false, NULL},
        {"disk_usage", "Disk usage", "disk_usage", FW89_ICON_FOLDER_SIMPLE, FW89_MODULE_UI, 0, false,
                false, NULL},
        {"ffmpeg", "FFmpeg video decoders", "ffmpeg", FW89_ICON_NONE, FW89_MODULE_LIBRARY, 0, false, false,
                NULL},
        {"j2me", "phoneME Java", "j2me", FW89_ICON_COFFEE, FW89_MODULE_UI, 0, true, false,
                "javavm"},
        {"j2me", "phoneME Java", "j2me", FW89_ICON_NONE, FW89_STORE_FILES, 0, false, false, NULL},
        {"javavm", NULL, "j2me", FW89_ICON_NONE, FW89_MODULE_LIBRARY, 0, false, false, NULL},
        {"notes", "Notes", "documents", FW89_ICON_NONE, FW89_MODULE_UI, FW89_STORE_WAITING, false, false,
                NULL},
        {"t9en", "English T9 dictionary", "t9en", FW89_ICON_NONE, FW89_MODULE_LIBRARY, 0, false, true, NULL},
        {"textlib", "Text library", "textlib", FW89_ICON_NONE, FW89_MODULE_LIBRARY, 0, false, false, NULL},
        {"video", "Video", "video", FW89_ICON_PLAY, FW89_MODULE_UI, 0, true, false, "ffmpeg"},
};
#define N_PACKAGES (sizeof(packages) / sizeof(packages[0]))
static bool uninstalled[N_PACKAGES];

bool __wrap_fw89_store_available(void);
bool __wrap_fw89_store_available(void) {
	return true;
}

int __wrap_fw89_store_item(int index, struct fw89_store_item *out);
int __wrap_fw89_store_item(int index, struct fw89_store_item *out) {
	for (unsigned i = 0; i < N_PACKAGES; i++) {
		if (uninstalled[i] || index-- != 0)
			continue;
		memset(out, 0, sizeof(*out));
		out->name = packages[i].name;
		out->title = packages[i].title;
		out->bundle = packages[i].bundle;
		out->version = "1.2";
		out->missing = packages[i].state ? "libtext" : "";
		out->icon = packages[i].icon;
		out->kind = packages[i].kind;
		out->state = packages[i].state;
		out->hidden = packages[i].hidden;
		out->system = packages[i].system;
		out->files = packages[i].kind == FW89_STORE_FILES ? 3 : 0;
		out->size = 40960;
		out->code_size = 30000;
		out->data_size = 512;
		return 0;
	}
	return -ENOENT;
}

int __wrap_fw89_store_count(void);
int __wrap_fw89_store_count(void) {
	int n = 0;
	for (unsigned i = 0; i < N_PACKAGES; i++)
		n += !uninstalled[i];
	return n;
}

int __wrap_fw89_store_library(int index, unsigned k, char *name, size_t len);
int __wrap_fw89_store_library(int index, unsigned k, char *name, size_t len) {
	for (unsigned i = 0; i < N_PACKAGES; i++)
		if (!uninstalled[i] && index-- == 0 && k == 0 && packages[i].library)
			return snprintf(name, len, "%s", packages[i].library) > 0;
	return 0;
}

int __wrap_fw89_store_find(const char *name);
int __wrap_fw89_store_find(const char *name) {
	struct fw89_store_item it;
	for (int i = 0; __wrap_fw89_store_item(i, &it) == 0; i++)
		if (it.kind != FW89_STORE_FILES && !strcmp(it.name, name))
			return i;
	return -ENOENT;
}

int __wrap_fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why));
int __wrap_fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	char line[80];
	(void)kind;
	for (unsigned i = 0; i < N_PACKAGES; i++)
		if (!strncmp(arg, packages[i].bundle, strcspn(arg, ".")))
			uninstalled[i] = true;
	snprintf(line, sizeof(line), "%s uninstalled", arg);
	done(s, 0, line);
	return 0;
}

/* --- Java ----------------------------------------------------------------------------------- */

static char runs[64]; /* the file that runs */

bool __wrap_java_running(char *path, size_t len);
bool __wrap_java_running(char *path, size_t len) {
	return runs[0] && snprintf(path, len, "%s/Java/%s", root(), runs) < (int)len;
}

int __real_java_data_path(const char *path, unsigned i, char *out, size_t len);
int __wrap_java_data_path(const char *path, unsigned i, char *out, size_t len);
int __wrap_java_data_path(const char *path, unsigned i, char *out, size_t len) {
	char real[256];
	int err = __real_java_data_path(path, i, real, sizeof(real));
	return err ? err : snprintf(out, len, "%s%s", root(), real) < (int)len ? 0 : -ENAMETOOLONG;
}

int __real_unlink(const char *path);
int __wrap_unlink(const char *path);
int __wrap_unlink(const char *path) {
	if (strstr(path, "/Locked/")) {
		errno = EROFS;
		return -1;
	}
	return __real_unlink(path);
}

void __real_fw89_folder_display(char *buf, size_t len, const char *path);
void __wrap_fw89_folder_display(char *buf, size_t len, const char *path);
void __wrap_fw89_folder_display(char *buf, size_t len, const char *path) {
	char card[512];
	size_t n = strlen(root());
	snprintf(card, sizeof(card), "/card%s", !strncmp(path, root(), n) ? path + n : path);
	__real_fw89_folder_display(buf, len, card);
}

/* --- The files ------------------------------------------------------------------------------ */

static int copy(const char *from, const char *file, const char *to) {
	char a[512], b[512], buf[4096];
	snprintf(a, sizeof(a), "%s/%s", from, file);
	snprintf(b, sizeof(b), "%s/Java/%s", root(), to);
	FILE *in = fopen(a, "rb"), *out = fopen(b, "wb");
	size_t n;
	while (in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0)
		fwrite(buf, 1, n, out);
	if (in)
		fclose(in);
	return in && out && fclose(out) == 0 ? 0 : -1;
}

static int text(const char *file, const char *content) {
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", root(), file);
	for (char *at = path + strlen(root()) + 1; (at = strchr(at, '/')); at++) {
		*at = 0;
		mkdir(path, 0755);
		*at = '/';
	}
	FILE *f = fopen(path, "w");
	return f && fputs(content, f) >= 0 && fclose(f) == 0 ? 0 : -1;
}

static char jars_from[512];

static int setup(const char *from) {
	char dir[512];
	snprintf(jars_from, sizeof(jars_from), "%s", from);
	fop_remove_tree(root());
	mkdir(root(), 0755);
	int bad = text("Java/Часы/Часы.jad",
	        "MIDlet-Name: Мои часы\r\nMIDlet-Vendor: Рога и копыта\r\nMIDlet-Version: 1.0.3\r\n"
	        "MIDlet-1: Мои часы, /icon.png, Clock\r\n");
	bad |= copy(from, "icon-midlet.jar", "Часы/Часы.jar");
	bad |= text("data/fw89var/java/rms/Часы/save", "0123456789");
	bad |= text("data/fw89var/java/options/Часы", "options");
	bad |= text("Java/Shared/notes.txt", "mine");
	bad |= copy(from, "icon-jad.jar", "Shared/icon-jad.jar");
	bad |= copy(from, "icon-jad.jad", "Shared/icon-jad.jad");
	bad |= text("Java/Locked/locked.jad", "MIDlet-Name: Locked game\n");
	bad |= copy(from, "hello.jar", "Locked/locked.jar");
	bad |= text("data/fw89var/java/rms/locked/save", "kept");
	bad |= copy(from, "hello-cldc.jar", "hello-cldc.jar");
	bad |= copy(from, "hello-cldc.jad", "hello-cldc.jad");
	bad |= copy(from, "icon-manifest.jar", "icon-manifest.jar"); /* no .jad */
	/* One game for two screens, and a second copy of one of them. */
	bad |= text("Java/Duel/duel-128.jad", "MIDlet-Name: Duel\n");
	bad |= text("Java/Duel/duel-176.jad", "MIDlet-Name: Duel\n");
	bad |= copy(from, "hello.jar", "Duel/duel-128.jar");
	bad |= copy(from, "hello.jar", "Duel/duel-176.jar");
	bad |= copy(from, "hello.jar", "duel-176.jar");
	bad |= text("data/fw89var/java/rms/duel-176/save", "both");
	snprintf(dir, sizeof(dir), "%s/Java", root());
	return bad ? -1 : ui_core_command(3, (char *[]){"apps", "dir", dir});
}

static int card(bool in) {
	char here[512], away[512];
	snprintf(here, sizeof(here), "%s/Java", root());
	snprintf(away, sizeof(away), "%s/away", root());
	return in ? rename(away, here) : rename(here, away);
}

static int command(fw89_app *app, int argc, char *argv[]) {
	char path[512];
	struct stat st;
	(void)app;
	if (argc == 1)
		return card(!strcmp(argv[0], "put"));
	if (!strcmp(argv[0], "setup"))
		return setup(argv[1]);
	if (!strcmp(argv[0], "add") && argc == 3) {
		int bad = copy(jars_from, argv[1], argv[2]);
		jars_check();
		return bad;
	}
	if (!strcmp(argv[0], "start")) {
		fw89_app_start(argv[1], NULL);
		return 0;
	}
	if (!strcmp(argv[0], "rows"))
		return ui_front()->list.count == (unsigned)atoi(argv[1]) ? 0 : -1;
	if (!strcmp(argv[0], "remove")) {
		snprintf(path, sizeof(path), "%s/Java/%s", root(), argv[1]);
		int bad = unlink(path);
		jars_check();
		return bad;
	}
	if (!strcmp(argv[0], "run")) {
		snprintf(runs, sizeof(runs), "%s", strcmp(argv[1], "none") ? argv[1] : "");
		return 0;
	}
	snprintf(path, sizeof(path), "%s/%s", root(), argv[1]);
	return (stat(path, &st) == 0) == !strcmp(argv[0], "there") ? 0 : -1;
}

static void home_build(fw89_screen *s) {
	fw89_screen_set_title(s, "model");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "home", .build = home_build};
	fw89_app_set_keep_running(app, true);
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_definition fw89_app_market = {
        .id = "market", .name = "market.name", .create = create};

const struct fw89_app_definition fw89_app_model = {
        .id = "model", .name = "apps.name", .create = create, .console_command = command};
