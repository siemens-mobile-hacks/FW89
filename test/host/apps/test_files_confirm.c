/* SPDX-License-Identifier: MIT */
/* Exercise the dialog target checks against a folder refreshed behind the dialog. */
#include <assert.h>
#include "files.h"

static struct files files = {.dialog_path = "/data/first"};
static struct files_entry rows[] = {{.name = "first"}, {.name = "second"}};
static struct files_folder folder = {.path = "/data", .e = rows, .n = 2};
static unsigned focus;

static struct files_entry *confirmed(void) {
	return files_confirmed_target(&files, &folder, focus);
}

int main(void) {
	assert(confirmed() == &rows[0]);
	focus = 1;
	assert(!confirmed());
	focus = 0;
	rows[0].name = "replacement";
	assert(!confirmed());
	rows[0].name = "first";
	rows[0].dir = true;
	assert(!confirmed());
	files.confirmed_dir = true;
	assert(confirmed() == &rows[0]);
	strcpy(folder.path, "/cache");
	assert(!confirmed());
	folder.n = 0;
	assert(!confirmed());
	return 0;
}
