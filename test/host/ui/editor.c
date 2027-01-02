/* SPDX-License-Identifier: MIT */
/*
 * The prose editor and the terminal's line for test/ui/editor.walk: "ui editor STEP". Texts in the
 * walk have _ for a space.
 */
#include <fw89/system/ui.h>
#include <fw89/system/settings.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/settings.h>
#include <fw89/system/t9.h>
#include <platform/input.h>

#include "ui/core.h"
#include "ui/t9.h"

static void blank_build(fw89_screen *s) {
	fw89_screen_set_title(s, "Editor");
}

static void line_build(fw89_screen *s) {
	fw89_screen_set_terminal(s, &(struct fw89_terminal_definition){.prompt = "> "});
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
		fw89_terminal_get_input(ui_front(), &cursor, line, sizeof(line));
	else if (ui_editor_mt(ui_front()))
		text = ui_editor_mt(ui_front())->text;
	if (!strcmp(text, want))
		return 0;
	printf("editor: FAIL text \"%s\", not \"%s\"\n", text, want);
	return -1;
}

static bool learned(const char *word) {
	char known[FW89_T9_BYTES];
	for (unsigned i = 0; fw89_t9_dictionary_get_word(i, known, sizeof(known)); i++)
		if (!strcmp(known, word))
			return true;
	return false;
}

/* next follows prev among the pairs learned: the dictionary has no such pair of its own. */
static bool paired(const char *prev, const char *next) {
	struct t9_choices c;
	t9_next(prev, (unsigned char)*prev >= 128, &c);
	for (unsigned i = 0; i < c.count; i++)
		if (!strcmp(c.word[i], next))
			return true;
	return false;
}

/* The text beside the first # of the key hints; NULL where there is none. */
static const char *hash_hint(lv_obj_t *o) {
	for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
		lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
		if (lv_obj_is_hidden(c))
			continue;
		/* The keycap holds the glyph. The hint is beside the keycap. */
		lv_obj_t *glyph = lv_obj_get_child(c, 0);
		if (glyph && !lv_obj_is_hidden(glyph) && lv_obj_check_type(glyph, &lv_label_class) &&
		        !strcmp(lv_label_get_text(glyph), "#")) {
			lv_obj_t *hint = lv_obj_get_child(o, (int32_t)i + 1);
			if (hint && !lv_obj_is_hidden(hint) && lv_obj_check_type(hint, &lv_label_class))
				return lv_label_get_text(hint);
		}
		const char *found = hash_hint(c);
		if (found)
			return found;
	}
	return NULL;
}

/* The header's pill and the hint of # both say want; with a letter still cycling its letters are
 * in the hints' place. */
static int mode_is(const char *want) {
	fw89_screen *s = ui_front();
	const char *hint = hash_hint(s->bodyobj);
	bool hidden = ui_editor_mt(s)->pend >= 0 || ui_editor_mt(s)->phone;
	if (!strcmp(s->pill, want) && (hint ? !strcmp(hint, want) : hidden))
		return 0;
	printf("editor: FAIL pill \"%s\", # \"%s\", not \"%s\"\n", s->pill, hint ? hint : "", want);
	return -1;
}

/* The next word offered first, which the strip marks with an arrow; NULL without one. */
static const char *offered(lv_obj_t *o) {
	static char word[64];
	for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
		lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
		if (lv_obj_is_hidden(c))
			continue;
		if (lv_obj_check_type(c, &lv_label_class)) {
			char *arrow;
			snprintf(word, sizeof(word), "%s", lv_label_get_text(c));
			if ((arrow = strstr(word, " →"))) {
				*arrow = 0;
				return word;
			}
		}
		const char *found = offered(c);
		if (found)
			return found;
	}
	return NULL;
}

/* "none", "any", or the word. */
static int next_is(const char *want) {
	const char *got = offered(ui_front()->bodyobj);
	if (!strcmp(want, "none") ? !got : got && (!strcmp(want, "any") || !strcmp(got, want)))
		return 0;
	printf("editor: FAIL offers \"%s\", not \"%s\"\n", got ? got : "", want);
	return -1;
}

static bool refuse(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)s, (void)text, (void)context;
	*why = "Refused";
	return false;
}

static fw89_screen *field(fw89_app *app, const char *kind, const char *text) {
	struct fw89_editor_definition def = {.title = "Text", .text = text, .max_characters = 100};
	if (!strcmp(kind, "checked")) { /* of five characters, and refused whatever is in it */
		def.max_characters = 5;
		def.done = refuse;
	}
	if (!strcmp(kind, "secret"))
		return fw89_secret_push(app, &def, NULL);
	if (!strcmp(kind, "number"))
		return fw89_number_push(app, &def, NULL);
	if (!strcmp(kind, "name"))
		def.kind = FW89_EDITOR_FILE_NAME;
	def.start_with_digits = !strcmp(kind, "digits");
	return fw89_editor_push(app, &def, NULL);
}

static int command(fw89_app *app, int argc, char *argv[]) {
	static const struct fw89_screen_definition line = {.id = "line", .build = line_build};
	static const struct fw89_screen_definition cover = {
	        .id = "cover", .build = blank_build, .key = uncover};
	const char *step = argv[0];
	char arg[128];
	snprintf(arg, sizeof(arg), "%s", argc > 1 ? argv[1] : "");
	for (char *p = arg; *p; p++)
		if (*p == '_')
			*p = ' ';
	if (!strcmp(step, "open")) {
		struct fw89_editor_definition def = {.title = "Text", .text = arg, .max_characters = 100};
		fw89_system_setting_set(FW89_SYSTEM_SETTING_T9, 1);
		return fw89_prose_push(app, &def, NULL) ? 0 : -1;
	}
	if (!strcmp(step, "prose")) { /* with multi-tap until a T9 mode is chosen */
		struct fw89_editor_definition def = {.title = "Text", .text = arg, .max_characters = 100};
		fw89_system_setting_set(FW89_SYSTEM_SETTING_T9, 0);
		return fw89_prose_push(app, &def, NULL) ? 0 : -1;
	}
	if (!strcmp(step, "field"))
		return field(app, arg, argc > 2 ? argv[2] : "") ? 0 : -1;
	if (!strcmp(step, "keycaps")) {
		input_letters_set_ru(!strcmp(arg, "ru"));
		return 0;
	}
	if (!strcmp(step, "pill")) {
		if (!strcmp(ui_front()->pill, arg))
			return 0;
		printf("editor: FAIL pill \"%s\", not \"%s\"\n", ui_front()->pill, arg);
		return -1;
	}
	if (!strcmp(step, "forget")) {
		(void)fw89_t9_delete(NULL); /* the host may have no place for the file */
		return 0;
	}
	if (!strcmp(step, "next"))
		return next_is(arg);
	if (!strcmp(step, "mode"))
		return mode_is(arg);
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
		return fw89_system_setting_set(FW89_SYSTEM_SETTING_T9_LEARNING, arg[0] == '1');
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
	static const struct fw89_screen_definition def = {.id = "main", .build = blank_build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_definition fw89_app_editor = {
        .id = "editor", .name = "about.name", .create = create, .console_command = command};
