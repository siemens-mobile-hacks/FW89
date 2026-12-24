/* SPDX-License-Identifier: MIT */
/*
 * The prose editor and the terminal's line for test/ui/editor.walk: "ui editor STEP". Texts in the
 * walk have _ for a space.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/settings.h>
#include <fw89/t9.h>

#include "ui/core.h"
#include "ui/t9.h"

static void blank_build(fw89_screen *s) {
	fw89_title(s, "Editor");
}

static void line_build(fw89_screen *s) {
	fw89_terminal(s, &(struct fw89_term_def){.prompt = "> "});
}

static bool uncover(fw89_screen *s, const struct fw89_key *k) {
	if (k->type == FW89_KEY_PRESS)
		fw89_screen_pop(s);
	return true;
}

static int text_is(const char *want) {
	char line[256] = "";
	const char *text = line;
	unsigned cursor;
	if (ui_front()->term)
		fw89_term_line(ui_front(), line, sizeof(line), &cursor);
	else if (ui_editor_mt(ui_front()))
		text = ui_editor_mt(ui_front())->text;
	if (!strcmp(text, want))
		return 0;
	printf("editor: FAIL text \"%s\", not \"%s\"\n", text, want);
	return -1;
}

static bool learned(const char *word) {
	char known[FW89_T9_BYTES];
	for (unsigned i = 0; fw89_t9_word(i, known, sizeof(known)); i++)
		if (!strcmp(known, word))
			return true;
	return false;
}

/* next follows prev among the pairs learned: the dictionary has no such pair of its own. */
static bool paired(const char *prev, const char *next) {
	struct t9_choices c;
	t9_next(prev, &c);
	for (unsigned i = 0; i < c.count; i++)
		if (!strcmp(c.word[i], next))
			return true;
	return false;
}

static int command(fw89_app *app, int argc, char *argv[]) {
	static const struct fw89_screen_def line = {.id = "line", .build = line_build};
	static const struct fw89_screen_def cover = {
	        .id = "cover", .build = blank_build, .key = uncover};
	const char *step = argv[0];
	char arg[128];
	snprintf(arg, sizeof(arg), "%s", argc > 1 ? argv[1] : "");
	for (char *p = arg; *p; p++)
		if (*p == '_')
			*p = ' ';
	if (!strcmp(step, "open")) {
		struct fw89_editor_def def = {.title = "Text", .text = arg, .max = 100};
		fw89_sys_set(FW89_SYS_T9, 1);
		return fw89_prose_push(app, &def, NULL) ? 0 : -1;
	}
	if (!strcmp(step, "line"))
		return fw89_screen_push(app, &line, NULL) ? 0 : -1;
	if (!strcmp(step, "cover"))
		return fw89_screen_push(app, &cover, NULL) ? 0 : -1;
	if (!strcmp(step,
	            "symbol")) { /* the table's cursor to it: each screen size has its own order */
		const struct mt_symbol_table *t = UI_SCREEN_W >= 240 ? &mt_symbols_240 : &mt_symbols_132;
		for (unsigned i = 0; i < t->count; i++)
			if (!strcmp(t->sym[i], strcmp(arg, "newline") ? arg : "\n")) {
				ui_front()->sym_focus = i;
				return 0;
			}
		return -1;
	}
	if (!strcmp(step, "front"))
		return fw89_app_start("editor", NULL);
	if (!strcmp(step, "learn"))
		return fw89_sys_set(FW89_SYS_T9_LEARN, arg[0] == '1');
	if (!strcmp(step, "text"))
		return text_is(arg);
	if (!strcmp(step, "learned"))
		return learned(arg) ? 0 : -1;
	if (!strcmp(step, "unknown"))
		return learned(arg) ? -1 : 0;
	if (!strcmp(step, "paired") && argc > 2)
		return paired(arg, argv[2]) ? 0 : -1;
	if (!strcmp(step, "unpaired") && argc > 2)
		return paired(arg, argv[2]) ? -1 : 0;
	return -1;
}

static int create(fw89_app *app) {
	static const struct fw89_screen_def def = {.id = "main", .build = blank_build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_def fw89_app_editor = {
        .id = "editor", .name = "about.name", .create = create, .command = command};
