/* SPDX-License-Identifier: MIT */
/*
 * Apps from files that close themselves and start another in the same callback (test/ui/modules.walk):
 * "ui messages STEP" plays such a callback with stand-ins for sdk/src/program.c's modules, which
 * say when one is unloaded.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>

#include "module.h"

int module_start_command(fw89_app *app, int argc, char *argv[]);

struct module {
	const struct fw89_app_def *def;
	bool unloaded;
};

static struct module modules[6];
static unsigned loaded;
static fw89_app *app_a, *app_b, *app_own;

static void build(fw89_screen *s) {
	fw89_title(s, "Module");
}

static const struct fw89_screen_def screen = {.id = "main", .build = build};

static int create_a(fw89_app *app) {
	app_a = app;
	return fw89_screen_push(app, &screen, NULL) ? 0 : -1;
}

static int create_b(fw89_app *app) {
	app_b = app;
	return fw89_screen_push(app, &screen, NULL) ? 0 : -1;
}

static const struct fw89_app_def def_a = {.id = "mod-a", .name = "mod-a", .create = create_a};
static int create_own(fw89_app *app) {
	app_own = app;
	return fw89_screen_push(app, &screen, NULL) ? 0 : -1;
}

/* Another version of an app the phone has. */
static const struct fw89_app_def def_own = {.id = "usb", .name = "usb", .create = create_own};
static const struct fw89_app_def def_b = {.id = "mod-b", .name = "mod-b", .create = create_b};

struct module *__wrap_module_load(const char *path, int kind, char *why, size_t len, int *err) {
	(void)kind, (void)why, (void)len;
	*err = 0;
	modules[loaded].def = strstr(path, "/a.elf") ? &def_a : strstr(path, "/own.elf") ? &def_own : &def_b;
	return &modules[loaded++];
}

void __wrap_module_unload(struct module *m) {
	m->unloaded = true;
}

uintptr_t __wrap_module_entry(const struct module *m) {
	return (uintptr_t)m->def;
}

const char *__wrap_module_name(const struct module *m) {
	return m->def->id;
}

void __wrap_module_code(const struct module *m, uintptr_t *start, uintptr_t *end) {
	(void)m;
	*start = *end = 0;
}

static bool start(const char *path) {
	char why[128] = "";
	int err = fw89_app_start_file(path, NULL, why, sizeof(why));
	if (err)
		printf("modules: %s: %d %s\n", path, err, why);
	return !err;
}

static const struct fw89_app_def *phone_app(const char *id) {
	const struct fw89_app_def *def;
	for (unsigned i = 0; (def = fw89_app_at(i)); i++)
		if (def->id && !strcmp(def->id, id))
			return def;
	return NULL;
}

/* Modules 0 to 5 are, in order: a, b, b again from its file, a again, the phone's app from a file,
   which is refused, and again once it is closed. */
static bool step(const char *name) {
	if (!strcmp(name, "other")) {
		if (!start("/data/a.elf"))
			return false;
		fw89_app_close(app_a);
		return start("/data/b.elf") && !modules[0].unloaded;
	}
	if (!strcmp(name, "self")) {
		if (!modules[0].unloaded || modules[1].unloaded)
			return false;
		fw89_app_close(app_b);
		return !fw89_app_start("mod-b", NULL) && loaded == 2;
	}
	if (!strcmp(name, "file")) {
		if (modules[1].unloaded)
			return false;
		fw89_app_close(app_b);
		return start("/data/b.elf") && loaded == 3 && !modules[1].unloaded &&
		       fw89_app_running("mod-b");
	}
	if (!strcmp(name, "close")) {
		if (!modules[1].unloaded || modules[2].unloaded)
			return false;
		fw89_app_close(app_b);
		return !modules[2].unloaded;
	}
	/* Closed by one key, the module is gone before the next key's app loads. */
	if (!strcmp(name, "keys")) {
		if (!modules[2].unloaded || !start("/data/a.elf"))
			return false;
		fw89_app_close(app_a);
		struct fw89_key k = {.type = FW89_KEY_RELEASE};
		void ui_appmgr_key(const struct fw89_key *key);
		ui_appmgr_key(&k);
		return modules[3].unloaded && !fw89_app_running("mod-a");
	}
	/* The file runs in the place of the phone's own app, which must not be open, and comes back. */
	if (!strcmp(name, "own")) {
		const struct fw89_app_def *phone = phone_app("usb");
		char why[128];
		if (!phone || fw89_app_start("usb", NULL) ||
		        fw89_app_start_file("/data/own.elf", NULL, why, sizeof(why)) != -EBUSY ||
		        !strstr(why, fw89_tr("ui.still_open")) || !modules[4].unloaded)
			return false;
		fw89_screen *ui_front(void);
		fw89_app_close(fw89_screen_app(ui_front()));
		if (!start("/data/own.elf") || phone_app("usb") != &def_own || !fw89_app_running("usb"))
			return false;
		fw89_app_close(app_own);
		struct fw89_key k = {.type = FW89_KEY_RELEASE};
		void ui_appmgr_key(const struct fw89_key *key);
		ui_appmgr_key(&k);
		return modules[5].unloaded && phone_app("usb") == phone && !fw89_app_start("usb", NULL);
	}
	return false;
}

int module_start_command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	if (argc == 1 && step(argv[0]))
		return 0;
	printf("modules: FAIL %s\n", argc ? argv[0] : "");
	return -1;
}
