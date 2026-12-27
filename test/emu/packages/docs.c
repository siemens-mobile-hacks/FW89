/* SPDX-License-Identifier: MIT */
/*
 * The documents app (apps/documents) built outside the firmware as a package of its own
 * (test/emu/packages_test.py): this file only gives it an id the built-in one doesn't hold.
 */
#include <fw89/fw89.h>
#include <fw89/package.h>

extern const struct fw89_app_def fw89_app_documents;

static int create(fw89_app *app) {
	return fw89_app_documents.create(app);
}

static void open_document(fw89_app *app, const char *arg) {
	fw89_app_documents.open(app, arg);
}

static void destroy(fw89_app *app) {
	fw89_app_documents.destroy(app);
}

const struct fw89_app_def docs_app = {.id = "docs",
        .name = "documents.name",
        .icon = FW89_ICON_FILE_TEXT,
        .create = create,
        .open = open_document,
        .destroy = destroy};

FW89_UI_APP("docs", "1.0", docs_app);
FW89_FILE_EXTENSION("zip");
