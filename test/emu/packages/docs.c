/* SPDX-License-Identifier: MIT */
/*
 * The archives app (apps/archives) built outside the firmware as a package of its own
 * (test/emu/packages_test.py): this file only gives it an id the built-in one doesn't hold.
 */
#include <fw89/fw89.h>
#include <fw89/package.h>

extern const struct fw89_app_definition fw89_app_archives;

static int create(fw89_app *app) {
	return fw89_app_archives.create(app);
}

static void open_document(fw89_app *app, const char *arg) {
	fw89_app_archives.open(app, arg);
}

static void destroy(fw89_app *app) {
	fw89_app_archives.destroy(app);
}

const struct fw89_app_definition docs_app = {.id = "docs",
        .name = "archives.name",
        .icon = FW89_ICON_FILE_TEXT,
        .create = create,
        .open = open_document,
        .destroy = destroy};

FW89_APP("docs", "1.0", docs_app);
FW89_OPENS_FILES_WITH_EXTENSION("zip");
