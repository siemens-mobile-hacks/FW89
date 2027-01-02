/* SPDX-License-Identifier: MIT */
/* More of the SDK for the apps with editors, dialogs and files of their own (Notes, Calendar). */
#pragma once

#include <fw89/system/ui.h>
#include "sdk_stand_in.h"

#include <unistd.h>

#include "sdk_port.h"

static const char *work;      /* stands for FW89_FOLDER_APPS */
static const char *card_work; /* its folder on the card, or NULL */
static bool work_card;

const char *sdk_port_apps_dir(void) {
	return work;
}
bool sdk_port_card_is_mounted(void);
bool sdk_port_card_is_mounted(void) {
	return work_card;
}
const char *sdk_port_card_apps_dir(void);
const char *sdk_port_card_apps_dir(void) {
	return work_card ? card_work : NULL;
}

static bool (*editor_done)(fw89_screen *s, const char *text, const char **why, void *context);
static int (*editor_count)(const char *text, unsigned *used, unsigned *limit, void *context);
static char editor_text[2048];
static void (*dialog_done)(fw89_screen *s, bool left);
static const char *dialog_title;
static __attribute__((unused)) struct fw89_dialog dialog_last;
static __attribute__((unused)) char dialog_text[400];

static void nothing(fw89_screen *s) {
	(void)s;
}

static const struct fw89_screen_definition editor_def = {.id = "editor", .build = nothing};

fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	editor_done = def->done;
	editor_count = def->count;
	snprintf(editor_text, sizeof(editor_text), "%s", def->text ? def->text : "");
	return fw89_screen_push(app, &editor_def, ctx);
}

fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return fw89_editor_push(app, def, ctx);
}

void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	dialog_title = d->title;
	dialog_last = *d;
	snprintf(dialog_text, sizeof(dialog_text), "%s", d->text ? d->text : "");
	dialog_done = d->answered;
}

/* Saves text in the editor in front, which closes as the UI's would. */
static inline bool editor_save(const char *text) {
	const char *why = NULL;
	if (!editor_done(the_app.top, text, &why, NULL))
		return false;
	fw89_screen_pop(the_app.top);
	fw89_screen_rebuild(the_app.top);
	return true;
}

static inline void write_all(const char *path, const void *data, size_t len) {
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(data, 1, len, f) == len);
	if (f)
		fclose(f);
}

static inline size_t read_all(const char *path, void *data, size_t cap) {
	FILE *f = fopen(path, "rb");
	size_t n = f ? fread(data, 1, cap, f) : 0;
	if (f)
		fclose(f);
	return n;
}
