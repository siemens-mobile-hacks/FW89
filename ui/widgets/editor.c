/* SPDX-License-Identifier: MIT */
/*
 * The multi-tap and predictive editor screen (doc/ui/README.md, "Multi-tap editor"; the mockups'
 * .ed): the field with the pending letter and the cursor (ui/widgets/mtline.c), the alphabet and
 * length line, and below them the candidate strip while a letter is pending or the key hints
 * otherwise. Word lookup and text editing are in ui/textinput/.
 */
#include <fw89/system/ui.h>
#include <fw89/system/settings.h>
#include <fw89/system/t9.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include <fw89/settings.h>
#include <fw89/system/market_ui.h>
#include <platform/input.h>

#include "sdk_port.h"
#include "ui/core.h"
#include "ui/qwerty.h"
#include "ui/t9word.h"

enum input {
	PLAIN,
	PROSE,
	SECRET,
	ACCOUNT, /* like LATIN, without a capital by itself */
	LATIN, /* like PLAIN, for text of the GSM alphabet */
	PHONE,
	NAME
};

struct prediction {
	struct t9_word w;
	bool available;
	bool next;             /* words that may follow the text are in w.c */
	unsigned suggestion;   /* the one of them that Right takes */
	char before[T9_BYTES]; /* what they follow (t9w_before), "" when it must be looked up again */
	uint8_t lang;          /* enum mt_lang */
	unsigned space;        /* where a taken word's own space is or was, or 0 */
	bool spaced;           /* it is there */
};

/* Options in the stock's order, so its number keys choose the same; then FW89's own. */
enum option {
	MARK,
	COPY,
	PASTE,
	LANGUAGE,
	ALL,
	CUT,
	NEWLINE,
	OPTION_COUNT
};

struct ui_editor {
	struct mt m;
	struct prediction *t9;
	void *context;
	bool (*done)(fw89_screen *s, const char *text, const char **why, void *context);
	int (*count)(const char *, unsigned *, unsigned *, void *);
	char *title;
	bool prose, selecting, secret, saved_t9, search;
	unsigned anchor;
	bool opened_empty;   /* the left softkey and centre cancel while the field is empty */
	struct ui_mtfield f; /* the field */
	/* objects while in front */
	int8_t star_down; /* * is down and no hold has come: its release opens the sheet */
	/* The letter keyboard's Shift and symbol key: down, and used with another key since. */
	bool shift_down, shift_used, symbol_down, symbol_used;
	bool symbol;      /* the next key types its symbol */
	bool typed;       /* the last letter key put its character in */
	struct mt before; /* the text before the press of Left, Right or Clear that may be a hold */
	int pressed;      /* the code + 1 of the last key pressed here */
	unsigned press;   /* its ui_appmgr_presses() */
	uint8_t held;     /* the role of a held Left, Right or Clear, and its repeats since */
	unsigned repeats;
	uint8_t options[OPTION_COUNT];
	lv_obj_t *field, *meta_l, *meta_r, *choices, *below;
};

static struct ui_editor *ed_of(fw89_screen *s) {
	return s->editor;
}

/* The S66 shell lacks storage. The 8 MiB cable build has no Messages and must
 * leave 3 MiB for the heap, so neither pulls the ROM dictionary into RAM. */
#if defined(FW89_SGOLD_SHELL) || (defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT))
#define HAS_T9 false
#else
#define HAS_T9 true
#endif

/* NULL where there is no T9, so its code and tables are not linked. */
static struct prediction *prediction(const struct ui_editor *e) {
	return HAS_T9 ? e->t9 : NULL;
}

static bool enabled(int id) {
	int32_t value;
	return fw89_system_setting_get(id, &value) == 0 && value;
}

/* The input language picked for the editors, or -1: the interface's. */
static int8_t input_language = -1;

static enum mt_lang language(void) {
	return input_language >= 0           ? (enum mt_lang)input_language
	       : ui_lang_get() == UI_LANG_RU ? MT_RU
	                                     : MT_EN;
}

bool sdk_ui_russian_input(void) {
	return language() == MT_RU;
}

/* Store callbacks can run off the UI thread. Only the editor changes its
 * own state, and it keeps the visible word if a dictionary disappears. */
static bool sync_dictionary(struct ui_editor *e) {
	if (!HAS_T9 || !prediction(e))
		return false;
	bool present = t9_available(e->m.lang == MT_RU);
	if (prediction(e)->available == present)
		return false;
	mt_commit(&e->m);
	t9w_close(&prediction(e)->w, &e->m, false);
	*e->t9 = (struct prediction){.available = present, .w.learn = prediction(e)->w.learn};
	return true;
}

static bool available(const struct ui_editor *e) {
	return prediction(e) && prediction(e)->available;
}

static bool predicting(const struct ui_editor *e) {
	return available(e) && e->m.t9 && e->m.mode != MT_DIGITS;
}

static bool word_open(const struct ui_editor *e) {
	return prediction(e) && prediction(e)->w.open;
}

static void drop_next(struct prediction *t) {
	t->next = false;
	t->before[0] = 0;
}

static void close_word(struct ui_editor *e, bool learn) {
	if (!prediction(e))
		return;
	drop_next(prediction(e));
	t9w_close(&prediction(e)->w, &e->m, learn);
}

static void mode(const struct ui_editor *e, const struct mt *m, char *buf, size_t size) {
	bool t9 = available(e) && m->t9 && m->mode != MT_DIGITS;
	snprintf(buf, size, "%s%s", t9 ? "T9" : "", mt_mode_label(m));
}

static void pill_text(const struct ui_editor *e, char *buf, size_t size) {
	if (e->symbol || e->symbol_down)
		snprintf(buf, size, "@#&");
	else
		mode(e, &e->m, buf, size);
}

/* A next word is offered at the end of the text, where Down and Right do nothing in the stock:
 * after a blank, and in an empty text. A 1 that still cycles is a blank until it is the digit. */
static void suggest_next(struct ui_editor *e) {
	struct prediction *t = prediction(e);
	const struct mt *m = &e->m;
	if (!t)
		return;
	if (!predicting(e) || t->w.open || e->selecting || m->cur != m->len || m->len >= m->max ||
	        m->pend > 1 || m->pend == 0 || (m->len && !mt_blank(mt_char(m, m->len - 1)))) {
		drop_next(t);
		return;
	}
	char before[T9_BYTES];
	t9w_before(m, m->cur, before);
	if (t->lang == m->lang && !strcmp(t->before, before))
		return;
	strcpy(t->before, before);
	t->lang = m->lang;
	t9_next(before, m->lang == MT_RU, &t->w.c);
	t->suggestion = 0;
	t->next = t->w.c.count != 0;
}

/* The hints stay under a T9 word and a next word: they tell the mode. */
static void strip(struct ui_editor *e) {
	struct prediction *t = prediction(e);
	bool next = t && t->next;
	bool choices = next || (e->m.pend < 0 && word_open(e) && t->w.c.count);
	char now[16];
	mode(e, &e->m, now, sizeof(now));
	if (e->search) {
		if (e->m.pend >= 0)
			ui_mtstrip_letters(e->below, &e->m);
		else {
			lv_obj_clean(e->below);
			lv_obj_set_flex_flow(e->below, LV_FLEX_FLOW_ROW);
			lv_obj_set_style_pad_column(e->below, UI_SPACE_S, 0);
			ui_keycap(e->below, "#", false);
			lv_obj_t *label = ui_label(e->below, UI_T_CAPTION, UI_C_TEXT2, now);
			lv_obj_set_flex_grow(label, 1);
			ui_keycap(e->below, "*", false);
			ui_label(e->below, UI_T_CAPTION, UI_C_TEXT2, ui_tr("ui.symbols"));
		}
		return;
	}
	if (choices || e->m.pend < 0)
		ui_mtstrip_hints(e->below, &e->m, now, choices && UI_SCREEN_W < 240);
	else
		ui_mtstrip_letters(e->below, &e->m);
	/* The square screen has room for one of the two lines. */
	if (UI_SQUARE)
		lv_obj_set_hidden(lv_obj_get_parent(e->meta_l), choices || e->m.pend >= 0);
	lv_obj_set_hidden(e->choices, !choices);
	if (!choices)
		return;
	const struct t9_choices *c = &t->w.c;
	unsigned choice = next ? t->suggestion : t->w.choice;
	lv_obj_clean(e->choices);
	char label[64];
	if (choice < c->count)
		snprintf(label, sizeof(label), "%s%u/%u", next && c->count > 1 ? "↓ " : "", choice + 1,
		        c->count);
	else
		snprintf(label, sizeof(label), "–/%u", c->count);
	ui_label(e->choices, UI_T_CAPTION, UI_C_TEXT2, label);
	lv_point_t size;
	lv_text_get_size(&size, label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	int room = UI_SCREEN_W - 2 * UI_PAD - size.x - UI_SPACE_S;
	for (unsigned i = 0; choice + i < c->count && i < 3; i++) {
		unsigned index = choice + i;
		snprintf(label, sizeof(label), "%s%s", c->word[index],
		        next && !i         ? " →"
		        : index < c->exact ? ""
		                           : "…");
		lv_text_get_size(
		        &size, label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		if (i && size.x > room)
			break;
		lv_obj_t *word =
		        ui_label(e->choices, UI_T_CAPTION, i ? UI_C_TEXT2 : UI_C_ACCENT_SECONDARY, label);
		if (size.x > room)
			lv_obj_set_width(word, room);
		room -= size.x + UI_SPACE_S;
	}
}

/* With the cursor at the start the right softkey leaves the editor. Prose stays: a held Clear
 * must not drop a message with text after the cursor. */
static bool nothing_to_clear(const struct ui_editor *e) {
	return e->m.len == 0 || (e->m.cur == 0 && !e->prose);
}

static const char *right_key(const struct ui_editor *e) {
	return !nothing_to_clear(e) ? "ui.clear" : e->m.len ? "ui.cancel" : "ui.back";
}

/* A password as the field shows it: a star for each character but the one being chosen. */
static void draw_secret(struct ui_editor *e) {
	struct mt shown = e->m;
	const char *p = e->m.text;
	char *q = shown.text;
	for (unsigned i = 0; *p; i++) {
		const char *at = p;
		tx_utf8_next(&p);
		if (e->m.pend >= 0 && i + 1 == e->m.cur) {
			memcpy(q, at, (size_t)(p - at));
			q += p - at;
		} else {
			*q++ = '*';
		}
	}
	*q = '\0';
	ui_mtfield_draw(&e->f, &shown, NULL, UI_C_TEXT);
}

static void redraw(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	if (!e->f.label)
		return;
	suggest_next(e);
	if (e->prose)
		lv_label_set_recolor(e->f.label, !e->selecting);
	if (e->secret)
		draw_secret(e);
	else
		ui_mtfield_draw(&e->f, m, NULL, UI_C_TEXT);
	if (e->prose) {
		lv_obj_t *label = e->f.label;
		lv_label_set_text_selection_start(
		        label, e->selecting ? LV_MIN(m->cur, e->anchor) : LV_LABEL_TEXT_SELECTION_OFF);
		lv_label_set_text_selection_end(
		        label, e->selecting ? LV_MAX(m->cur, e->anchor) : LV_LABEL_TEXT_SELECTION_OFF);
	}

	char n[24];
	ui_label_update(e->meta_l, e->selecting ? ui_tr("edit.mark") : mt_lang_label(m->lang));
	unsigned used = m->len, limit = m->max;
	if (e->count)
		e->count(m->text, &used, &limit, e->context);
	snprintf(n, sizeof(n), "%u/%u", used, limit);
	ui_label_update(e->meta_r, n);
	lv_obj_set_style_text_color(e->meta_r,
	        ui_color(used > limit ? UI_C_SEMANTIC_ERROR : e->search ? UI_C_TEXT2 : UI_C_TEXT3), 0);
	strip(e);

	if (!e->search) {
		char pill[16];
		pill_text(e, pill, sizeof(pill));
		ui_strset(&s->pill, pill);
		if (s->header)
			ui_label_update(lv_obj_get_child(s->header, -1), s->pill);
	}
	bool cancel = e->opened_empty && m->len == 0;
	const char *action = e->search && m->len ? e->title : ui_tr("ui.done");
	ui_strset(&s->sk_left, word_open(e) ? ui_tr("t9.cycle") : cancel ? ui_tr("ui.cancel") : action);
	s->sk_icon = cancel                ? FW89_ICON_X
	             : e->search && m->len ? FW89_ICON_MAGNIFYING_GLASS_PLUS
	                                   : FW89_ICON_CHECK;
	ui_strset(&s->sk_right,
	        ui_tr(prediction(e) && t9w_blank(&prediction(e)->w) ? "t9.spell" : right_key(e)));
	ui_screen_refresh_softkeys(s);
	ui_changed();
}

void ui_editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	lv_obj_t *parent = e->search ? ui_overlay_area(s->obj, true, LV_FLEX_ALIGN_END) : s->bodyobj;
	lv_obj_t *col = ui_col(parent, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_S);
	lv_obj_set_size(col, UI_SCREEN_W, e->search ? LV_SIZE_CONTENT : ui_body_height(s));
	lv_obj_set_style_pad_top(col, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_M, 0);
	lv_obj_set_style_pad_bottom(col, UI_SQUARE ? 0 : UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(col, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(col, LV_FLEX_ALIGN_START, 0);

	if (e->search) {
		ui_set_bg(col, UI_C_DIALOG_BACKGROUND, LV_OPA_COVER);
		lv_obj_t *row = ui_row(col, UI_SPACE_S);
		lv_obj_set_width(row, LV_PCT(100));
		ui_icon(row, FW89_ICON_MAGNIFYING_GLASS_PLUS, UI_IS_INLINE, UI_C_ACCENT_SECONDARY);
		lv_obj_t *title = ui_label(row, UI_T_BODY_STRONG, UI_C_TEXT, e->title);
		lv_obj_set_flex_grow(title, 1);
		e->meta_l = ui_label(row, UI_T_CAPTION, UI_C_TEXT2, "");
		e->meta_r = ui_label(row, UI_T_CAPTION, UI_C_TEXT2, "");
	}
	e->field = ui_box(col);
	int32_t pad = UI_SQUARE ? 1 : UI_SPACE_S;
	unsigned lines = e->search ? 1 : UI_SQUARE ? 2 : 3;
	lv_obj_set_size(e->field, LV_PCT(100), lines * UI_TYPE_BODY_LINE + 2 * pad + 2);
	ui_set_bg(e->field, UI_C_INPUT_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_border_width(e->field, 1, 0);
	lv_obj_set_style_border_color(e->field, ui_color(UI_C_INPUT_FOCUS_BORDER), 0);
	lv_obj_set_style_radius(e->field, UI_RADIUS_M, 0);
	lv_obj_set_style_pad_ver(e->field, pad, 0);
	lv_obj_set_style_pad_hor(e->field, UI_SPACE_M, 0);
	ui_mtfield_init(&e->f, e->field, lines);
	e->pressed = e->star_down = 0;
	e->shift_down = e->symbol_down = e->symbol = false;
	if (e->prose) {
		lv_obj_set_style_bg_color(e->f.label, ui_color(UI_C_ACCENT), LV_PART_SELECTED);
		lv_obj_set_style_text_color(e->f.label, ui_color(UI_C_ON_ACCENT), LV_PART_SELECTED);
	}

	if (e->search) {
		e->below = ui_mtstrip_create(col);
		lv_obj_set_style_flex_cross_place(e->below, LV_FLEX_ALIGN_CENTER, 0);
		redraw(s);
		return;
	}
	lv_obj_t *meta = ui_row(col, UI_SPACE_S);
	lv_obj_set_width(meta, LV_PCT(100));
	lv_obj_set_flex_align(
	        meta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	e->meta_l = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");
	e->meta_r = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");

	e->choices = ui_mtstrip_create(col);
	lv_obj_set_style_pad_column(e->choices, UI_SPACE_S, 0);
	e->below = ui_mtstrip_create(col);
	redraw(s);
}

/* The method last used is the one later editors start with, as in the stock. */
static void remember_method(struct ui_editor *e) {
	if (!available(e) || e->m.mode == MT_DIGITS || e->m.t9 == e->saved_t9)
		return;
	e->saved_t9 = e->m.t9;
	if (fw89_system_setting_set(FW89_SYSTEM_SETTING_T9, e->m.t9))
		ui_error_show(ui_tr("t9.failed"));
}

void ui_editor_keep_words(fw89_screen *s) {
	if (HAS_T9 && s && s->editor && prediction(ed_of(s)))
		t9_flush();
}

void ui_editor_free(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	remember_method(e);
	if (HAS_T9 && prediction(e))
		lv_free(prediction(e));
	lv_free(e->title);
	lv_free(e);
	s->editor = NULL;
}

static void fit_space(struct ui_editor *e);

/* Ends the marking. False if it held no text to delete. */
static bool erase_marked(struct ui_editor *e) {
	unsigned first = LV_MIN(e->anchor, e->m.cur), last = LV_MAX(e->anchor, e->m.cur);
	bool marked = e->selecting && first < last;
	e->selecting = false;
	return marked && mt_replace_range(&e->m, first, last, "");
}

static const char *full(const struct mt *m) {
	return ui_tr(m->phone && !m->code ? "ui.dial_long" : "edit.full");
}

bool ui_editor_insert(fw89_screen *s, const char *sym) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return false;
	erase_marked(e);
	if (!mt_insert(&e->m, sym)) {
		ui_toast_show(full(&e->m), FW89_ICON_WARNING);
		return false;
	}
	fit_space(e);
	redraw(s);
	return true;
}

const struct mt *ui_editor_mt(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	return e ? &e->m : NULL;
}

bool ui_editor_secret(fw89_screen *s) {
	return s && s->editor && s->editor->secret;
}

bool ui_editor_prose(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	return e && e->prose;
}

void ui_editor_tick(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	ui_mtfield_tick(&e->f);
	if (sync_dictionary(e) || (!ui_test.hold && mt_tick(&e->m, ui_ms())))
		redraw(s);
}

static void save(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	char text[MT_TEXT_MAX + 64];
	const char *why = NULL;
	close_word(e, true);
	mt_commit(&e->m);
	if (e->opened_empty && e->m.len == 0) {
		fw89_screen_pop(s);
		return;
	}
	snprintf(text, sizeof(text), "%s", e->m.text);
	if (!e->done || e->done(s, text, &why, e->context)) {
		fw89_screen_pop(s);
		return;
	}
	redraw(s);
	if (why)
		ui_error_show(why);
}

static fw89_screen *push(
        fw89_app *app, const struct fw89_editor_definition *def, void *ctx, enum input input);

static bool spelled(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	fw89_screen *parent = fw89_screen_data(s);
	struct ui_editor *e = ed_of(parent);
	struct t9_word *w = &prediction(e)->w;
	if (!*text)
		return true;
	if (!mt_replace_range(&e->m, e->m.cur - w->shown, e->m.cur, text)) {
		*why = ui_tr("edit.full");
		return false;
	}
	t9w_forget(w);
	int rc = fw89_t9_dictionary_add_word(text); /* -EINVAL: not a word of one alphabet, which is no failure */
	if (rc && rc != -EINVAL)
		ui_error_show(ui_tr("t9.failed"));
	return true;
}

/* The stock's Spell: a field of its own, whose word replaces the one without a candidate. */
static void spell(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	bool capital = prediction(e)->w.capitals & 1;
	t9w_unblank(&prediction(e)->w, &e->m);
	redraw(s);
	struct fw89_editor_definition def = {.title = ui_tr("t9.spell_word"), .max_characters = 32, .done = spelled};
	fw89_screen *field = push(s->app, &def, s, PLAIN);
	if (!field)
		return;
	struct mt *m = &ed_of(field)->m;
	mt_set_lang(m, e->m.lang);
	m->autocase = false;
	mt_set_mode(m, capital ? MT_ONCE : MT_LOWER);
}

static void accept_next(struct ui_editor *e) {
	struct t9_word *w = &prediction(e)->w;
	struct mt *m = &e->m;
	const char *word = w->c.word[prediction(e)->suggestion];
	uint32_t capitals = m->mode == MT_UPPER ? ~0u : m->mode == MT_ONCE;
	char before[T9_BYTES];
	t9w_before(m, m->cur, before);
	if (!mt_replace_word(m, 0, word, capitals))
		return;
	mt_recase(m, false);
	if (w->learn)
		t9_learn(before, word);
	if (mt_insert(m, " ")) {
		prediction(e)->space = m->cur - 1;
		prediction(e)->spaced = true;
	}
}

/* A mark typed straight after the space of a taken word stands in its place. The key may go on to
 * a character that needs the space, as "(" does. */
static void fit_space(struct ui_editor *e) {
	struct prediction *t = prediction(e);
	struct mt *m = &e->m;
	if (!t || !t->space)
		return;
	bool there = !t->spaced || mt_char(m, t->space) == ' ';
	if (there && t->spaced && m->cur == t->space + 1)
		return;
	if (!there || m->cur != t->space + t->spaced + 1) {
		t->space = 0;
		return;
	}
	uint32_t c = mt_char(m, m->cur - 1);
	bool wanted = c >= 0x80 || !strchr(".,!?:;)", (int)c);
	if (wanted != t->spaced && mt_space_at(m, t->space, wanted))
		t->spaced = wanted;
}

/* Down steps through the next words, Right takes one, any other key goes on as if they weren't
 * there. */
static bool suggestion_key(struct ui_editor *e, const struct fw89_key *k) {
	struct prediction *t = prediction(e);
	bool press = k->type == FW89_KEY_PRESS;
	if (!t->next || (!press && k->type != FW89_KEY_REPEAT))
		return false;
	if (k->role == FW89_KEY_ROLE_DOWN) {
		t->suggestion = (t->suggestion + 1) % t->w.c.count;
		return true;
	}
	if (!press)
		return false;
	drop_next(t);
	if (k->role != FW89_KEY_ROLE_RIGHT)
		return false;
	accept_next(e);
	return true;
}

/* False: the ordinary keys go on with it. */
static bool prediction_key(fw89_screen *s, const struct fw89_key *k, int d) {
	struct ui_editor *e = ed_of(s);
	struct t9_word *w = &prediction(e)->w;
	struct mt *m = &e->m;
	bool press = k->type == FW89_KEY_PRESS;
	if (suggestion_key(e, k))
		return true;
	if (d == 1) {
		if (press)
			t9w_close(w, m, true);
		return false;
	}
	if (d >= 0) {
		if (press)
			t9w_digit(w, m, d, ui_ms(), UI_MOTION_MULTITAP_COMMIT_MS);
		else if (k->type == FW89_KEY_LONG_PRESS)
			t9w_hold_digit(w, m, d);
		return true;
	}
	if (!press)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (!w->open)
				return false;
			t9w_next(w, m);
			return true;
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (t9w_blank(w)) {
				spell(s);
				return true;
			}
			if (t9w_clear(w, m))
				return true;
			t9w_forget(w);
			return false;
		case FW89_KEY_ROLE_LEFT:
			if (e->selecting)
				return false;
			t9w_left(w, m);
			return true;
		case FW89_KEY_ROLE_RIGHT:
			if (e->selecting)
				return false;
			t9w_right(w, m);
			return true;
		default:
			t9w_close(w, m, k->role == FW89_KEY_ROLE_CENTER);
			return false;
	}
}

/* A held Left, Right or Clear works by words, in place of what its press did. The stock's next
 * step comes about 1.2 s later. */
#define WORD_REPEATS 8

static bool held_key(struct ui_editor *e, const struct fw89_key *k) {
	bool clear = k->role == FW89_KEY_ROLE_SOFT_RIGHT;
	if (!clear && k->role != FW89_KEY_ROLE_LEFT && k->role != FW89_KEY_ROLE_RIGHT)
		return false;
	switch (k->type) {
		case FW89_KEY_PRESS:
			e->held = 0;
			e->before = e->m;
			if (prediction(e) && t9w_blank(&prediction(e)->w))
				mt_replace_word(&e->before, prediction(e)->w.shown, "", 0);
			return false;
		case FW89_KEY_LONG_PRESS:
			e->held = k->role;
			e->repeats = 0;
			e->m = e->before;
			if (prediction(e)) {
				drop_next(prediction(e));
				t9w_forget(&prediction(e)->w);
			}
			break;
		case FW89_KEY_REPEAT:
			if (e->held != k->role || ++e->repeats % WORD_REPEATS)
				return true;
			break;
		default:
			e->held = 0;
			return true;
	}
	if (clear)
		mt_erase_word(&e->m);
	else if (k->role == FW89_KEY_ROLE_LEFT)
		mt_word_left(&e->m);
	else
		mt_word_right(&e->m);
	return true;
}

/* The clipboard owns its copy even when the source package is unloaded. */
static char *clipboard;

int fw89_clipboard_set_text(const char *text) {
	if (!text || strlen(text) >= MT_TEXT_MAX || !tx_utf8_valid(text, strlen(text)))
		return -1;
	char *copy = ui_strdup(text);
	if (!copy)
		return -1;
	lv_free(clipboard);
	clipboard = copy;
	return 0;
}

/* The digits of a text and a + before them. False if they don't fit. */
static bool take_number(const char *text, char *number, size_t size) {
	size_t n = 0;
	for (; *text; text++) {
		if (!(*text >= '0' && *text <= '9') && !(*text == '+' && !n))
			continue;
		if (n + 1 == size)
			return false;
		number[n++] = *text;
	}
	number[n] = 0;
	return true;
}

static void move_line(struct ui_editor *e, int step) {
	struct mt *m = &e->m;
	mt_commit(m);
	lv_obj_t *label = e->f.label;
	lv_label_set_recolor(label, false);
	lv_label_set_text(label, m->text);
	lv_obj_update_layout(label);
	lv_point_t at;
	lv_label_get_letter_pos(label, m->cur, &at);
	int line = lv_font_get_line_height(lv_obj_get_style_text_font(label, 0)) +
	           lv_obj_get_style_text_line_space(label, 0);
	at.y += step * line + line / 2;
	m->cur = at.y < 0 ? 0
	         : at.y >= lv_obj_get_height(label)
	                 ? m->len
	                 : LV_MIN(m->len, lv_label_get_letter_on(label, &at, true));
	lv_label_set_recolor(label, true);
}

/* Hold #: the stock's list and order (doc/ui/stock-t9.md, "Entry modes"). */
static const struct variant {
	uint8_t mode; /* enum mt_mode */
	bool t9;
} variants[] = {
        {MT_LOWER, false},
        {MT_ONCE, false},
        {MT_UPPER, false},
        {MT_LOWER, true},
        {MT_ONCE, true},
        {MT_UPPER, true},
        {MT_DIGITS, false},
};
#define VARIANTS (sizeof(variants) / sizeof(variants[0]))

/* The variants of this editor: without a dictionary the T9 ones are left out. */
static unsigned variants_of(const struct ui_editor *e, const struct variant *out[VARIANTS]) {
	unsigned n = 0;
	for (unsigned i = 0; i < VARIANTS; i++)
		if (!variants[i].t9 || available(e))
			out[n++] = &variants[i];
	return n;
}

static void mode_chosen(fw89_screen *s, int choice) {
	struct ui_editor *e = ed_of(s);
	const struct variant *v[VARIANTS];
	if (choice < 0 || choice >= (int)variants_of(e, v))
		return;
	if (v[choice]->mode != MT_DIGITS)
		e->m.t9 = v[choice]->t9;
	mt_set_mode(&e->m, v[choice]->mode);
	remember_method(e);
	redraw(s);
}

static void mode_menu(fw89_screen *s, struct ui_editor *e) {
	static char labels[VARIANTS][12];
	const char *items[VARIANTS];
	const struct variant *v[VARIANTS];
	unsigned focus = 0, n = variants_of(e, v);
	close_word(e, false);
	mt_commit(&e->m);
	bool t9 = predicting(e);
	for (unsigned i = 0; i < n; i++) {
		struct mt m = {.lang = e->m.lang, .mode = v[i]->mode, .t9 = v[i]->t9};
		mode(e, &m, labels[i], sizeof(labels[i]));
		items[i] = labels[i];
		if (v[i]->mode == e->m.mode && v[i]->t9 == t9)
			focus = i;
	}
	redraw(s);
	fw89_sheet(s, ui_tr("edit.modes"), items, n, focus, mode_chosen);
}

static void language_chosen(fw89_screen *s, int choice) {
	struct ui_editor *e = ed_of(s);
	if (choice < 0)
		return;
	input_language = (int8_t)(choice - 1);
	mt_set_lang(&e->m, language());
	sync_dictionary(e);
	redraw(s);
}

static void language_menu(fw89_screen *s) {
	const char *items[] = {ui_tr("edit.automatic"), "English", "Русский"};
	fw89_sheet(
	        s, ui_tr("edit.language"), items, 3, (unsigned)(input_language + 1), language_chosen);
}

static void edit_action(fw89_screen *s, int choice) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	unsigned first = e->selecting ? LV_MIN(e->anchor, m->cur) : m->cur;
	unsigned last = e->selecting ? LV_MAX(e->anchor, m->cur) : m->cur;
	if (choice < 0)
		return;
	choice = e->options[choice];
	if (choice == LANGUAGE) {
		language_menu(s);
		return;
	}
	if (choice == MARK) {
		e->selecting = !e->selecting;
		e->anchor = m->cur;
	} else if (choice == ALL) {
		e->selecting = true;
		e->anchor = 0;
		m->cur = m->len;
	} else {
		if ((choice == COPY || choice == CUT) && !m->len) {
			ui_toast_show(ui_tr("edit.nothing"), FW89_ICON_INFO);
			return;
		}
		if ((choice == COPY || choice == CUT) && first == last) {
			first = 0;
			last = m->len;
		}
		size_t start = mt_offset(m, first), end = mt_offset(m, last);
		if (choice == COPY || choice == CUT) {
			char saved = m->text[end];
			m->text[end] = 0;
			int rc = fw89_clipboard_set_text(m->text + start);
			m->text[end] = saved;
			if (rc) {
				ui_error_show(ui_tr("tools.failed"));
				return;
			}
			ui_toast_show(ui_tr("tools.calc_copied"), FW89_ICON_CHECK);
		}
		if (choice != COPY) {
			const char *insert = choice == CUT ? "" : choice == NEWLINE ? "\n" : clipboard;
			char number[FW89_PHONE_NUMBER_MAX + 1] = "";
			bool fits = true;
			if (insert && m->phone) {
				fits = take_number(insert, number, sizeof(number));
				insert = number;
			}
			if (!insert || (m->phone && fits && !*insert)) {
				ui_toast_show(ui_tr(insert ? "edit.no_number" : "edit.empty"), FW89_ICON_INFO);
				return;
			}
			if (!fits || !mt_replace_range(m, first, last, insert)) {
				ui_error_show(full(m));
				return;
			}
		}
		e->selecting = false;
	}
	redraw(s);
}

static void edit_menu(fw89_screen *s, struct ui_editor *e) {
	static const char *const names[OPTION_COUNT] = {[MARK] = "edit.mark",
	        [COPY] = "edit.copy",
	        [PASTE] = "edit.paste",
	        [LANGUAGE] = "edit.language",
	        [ALL] = "edit.all",
	        [CUT] = "edit.cut",
	        [NEWLINE] = "edit.newline"};
	const char *items[OPTION_COUNT];
	unsigned n = 0;
	close_word(e, false);
	mt_commit(&e->m);
	for (unsigned i = 0; i < OPTION_COUNT; i++) {
		if (!e->prose && i != (e->m.phone ? PASTE : LANGUAGE))
			continue;
		items[n] = ui_tr(i == MARK && e->selecting ? "edit.unmark" : names[i]);
		e->options[n++] = (uint8_t)i;
	}
	redraw(s);
	fw89_sheet(s, ui_tr("ui.options"), items, n, 0, edit_action);
}

/* --- The letter keyboard (doc/ui/README.md, "Letter keyboard") */

/* The capitals of Shift alone: one, then all, then none. A sentence's own capital is taken back. */
static void shift_tapped(struct mt *m) {
	mt_set_mode(m, m->mode == MT_UPPER                 ? MT_LOWER
	               : m->mode == MT_ONCE && m->manual ? MT_UPPER
	               : m->mode == MT_ONCE              ? MT_LOWER
	                                                 : MT_ONCE);
}

/* A key that works with others while it is down, and for the next one after a tap. True: a tap. */
static bool modifier(const struct fw89_key *k, bool *down, bool *used) {
	if (k->type == FW89_KEY_PRESS) {
		*down = true;
		*used = false;
	} else if (k->type == FW89_KEY_RELEASE && *down) {
		*down = false;
		return !*used;
	}
	return false;
}

static void type_letter(struct ui_editor *e, int key) {
	struct mt *m = &e->m;
	const char *text = key == ' ' ? " "
	                              : qw_text(key, m->lang == MT_RU, input_letters_ru(), e->symbol || e->symbol_down);
	char letter[5] = "";
	e->typed = false;
	e->symbol = false;
	e->symbol_used = e->shift_used = true;
	if (!text || !mt_symbol_allowed(m, text))
		return;
	erase_marked(e);
	close_word(e, true);
	mt_commit(m);
	uint32_t c = tx_utf8_next(&text);
	if (e->shift_down || m->mode == MT_ONCE || m->mode == MT_UPPER)
		c = mt_upper(c);
	letter[tx_utf8_encode(c, letter)] = 0;
	e->typed = mt_insert(m, letter);
	if (!e->typed)
		ui_toast_show(full(m), FW89_ICON_WARNING);
}

/* The letter that shares the key, in place of the one its press typed. */
static void hold_letter(struct ui_editor *e) {
	struct mt *m = &e->m;
	uint32_t c = e->typed && m->cur ? mt_char(m, m->cur - 1) : 0;
	bool capital = mt_is_upper(c);
	const char *held = qw_held(capital && c >= 0x410 && c <= 0x42F ? c + 32 : c);
	if (held && mt_symbol_allowed(m, held) && mt_replace_word(m, 1, held, capital))
		mt_recase(m, false);
}

/* False: not one of its keys. */
static bool letter_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	int key = k->role == FW89_KEY_ROLE_NONE ? input_letter(k->code) : 0;
	bool press = k->type == FW89_KEY_PRESS;
	if (!key)
		return false;
	if (press)
		m->cycling = false;
	switch (key) {
		case INPUT_LETTER_SHIFT:
			if (modifier(k, &e->shift_down, &e->shift_used) && !m->phone)
				shift_tapped(m);
			break;
		case INPUT_LETTER_SYMBOL:
			if (modifier(k, &e->symbol_down, &e->symbol_used))
				e->symbol = true;
			else if (press && e->symbol) /* a second tap ends it */
				e->symbol = false, e->symbol_used = true;
			break;
		case INPUT_LETTER_ALT:
			if (!press || m->phone)
				return true;
			close_word(e, true);
			input_language = m->lang == MT_RU ? MT_EN : MT_RU;
			mt_set_lang(m, (enum mt_lang)input_language);
			sync_dictionary(e);
			break;
		case INPUT_LETTER_ENTER:
			if (!press)
				return true;
			if (!e->prose) {
				save(s);
				return true;
			}
			erase_marked(e);
			close_word(e, true);
			if (!mt_insert(m, "\n"))
				ui_toast_show(full(m), FW89_ICON_WARNING);
			break;
		default:
			if (press)
				type_letter(e, key);
			else if (k->type == FW89_KEY_LONG_PRESS)
				hold_letter(e);
			else
				return true;
			fit_space(e);
	}
	redraw(s);
	return true;
}

bool ui_editor_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_editor *e = ed_of(s);
	struct fw89_key clear;
	/* Backspace is Clear that never leaves the editor or opens Spell. */
	if (k->role == FW89_KEY_ROLE_NONE && input_letter(k->code) == INPUT_LETTER_BACKSPACE) {
		if (nothing_to_clear(e))
			return true;
		if (k->type == FW89_KEY_PRESS && prediction(e) && t9w_blank(&prediction(e)->w))
			t9w_unblank(&prediction(e)->w, &e->m);
		clear = *k;
		clear.role = FW89_KEY_ROLE_SOFT_RIGHT;
		k = &clear;
	}
	struct mt *m = &e->m;
	int d = fw89_key_digit(k);
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;

	sync_dictionary(e);
	if (press) {
		e->pressed = k->code + 1;
		e->press = ui_appmgr_presses();
	} else if ((nav || k->type == FW89_KEY_LONG_PRESS) && k->code != FW89_KEY_CODE_HASH &&
	           (e->pressed != k->code + 1 || e->press != ui_appmgr_presses())) {
		return true; /* its press went to a menu, a call or another screen */
	}
	if (letter_key(s, k))
		return true;
	if (e->prose && press && k->role == FW89_KEY_ROLE_SEND) {
		edit_menu(s, e);
		return true;
	}
	if (!s->app && press && k->role == FW89_KEY_ROLE_SEND) {
		save(s);
		return true;
	}
	if (nav && k->role == FW89_KEY_ROLE_SOFT_RIGHT && erase_marked(e)) {
		e->pressed = 0;
		redraw(s);
		return true;
	}
	if (m->phone && (k->code == FW89_KEY_CODE_HASH || (k->code == FW89_KEY_CODE_STAR && m->code)))
		return true; /* no letters: nothing to choose */
	if (m->phone && d == 0 && k->type == FW89_KEY_LONG_PRESS) {
		if (!m->code)
			mt_hold_zero(m);
		redraw(s);
		return true;
	}
	if (press && d >= 0)
		erase_marked(e);
	if (k->code == FW89_KEY_CODE_HASH) {
		if (press) {
			e->selecting = false;
			bool t9 = predicting(e);
			mt_next_mode(m, available(e));
			if (predicting(e) != t9)
				close_word(e, true);
		} else if (k->type == FW89_KEY_LONG_PRESS) {
			mode_menu(s, e);
			return true;
		}
		redraw(s);
		return true;
	}
	if (press) {
		m->cycling = false;
		remember_method(e);
	}
	if (held_key(e, k) || (predicting(e) && prediction_key(s, k, d))) {
		if (press && d >= 0 && !prediction(e)->w.added && m->pend < 0 && m->len >= m->max)
			ui_toast_show(full(m), FW89_ICON_WARNING);
		fit_space(e);
		redraw(s);
		return true;
	}
	if (d >= 0) {
		if (press) {
			if (!mt_digit(m, d, ui_ms(), UI_MOTION_MULTITAP_COMMIT_MS))
				ui_toast_show(full(m), FW89_ICON_WARNING);
		} else if (k->type == FW89_KEY_LONG_PRESS && m->mode != MT_DIGITS) {
			mt_hold_digit(m, d);
		} else {
			return true;
		}
		fit_space(e);
		redraw(s);
		return true;
	}
	if (k->code == FW89_KEY_CODE_STAR) {
		/* A press may become a hold (Options), so the sheet opens on the release; the pending
		 * letter is committed at once, as the sheet would. */
		if (press) {
			mt_commit(m);
			e->star_down = 1;
			redraw(s);
		} else if (k->type == FW89_KEY_LONG_PRESS) {
			e->star_down = 0;
			edit_menu(s, e);
		} else if (k->type == FW89_KEY_RELEASE && e->star_down) {
			e->star_down = 0;
			ui_symbols_open(s);
		}
		return true;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (nothing_to_clear(e))
				return !press; /* back: the convention pops the screen */
			if (nav)
				mt_erase(m);
			break;
		case FW89_KEY_ROLE_LEFT:
			if (nav)
				mt_left(m);
			break;
		case FW89_KEY_ROLE_RIGHT:
			if (nav)
				mt_right(m);
			break;
		case FW89_KEY_ROLE_UP:
			if (nav && e->prose)
				move_line(e, -1);
			else if (press)
				mt_home(m);
			break;
		case FW89_KEY_ROLE_DOWN:
			if (nav && e->prose)
				move_line(e, 1);
			else if (press)
				mt_end(m);
			break;
		case FW89_KEY_ROLE_SOFT_LEFT:
		case FW89_KEY_ROLE_CENTER:
			if (press)
				save(s);
			return true;
		default:
			return false;
	}
	fit_space(e);
	redraw(s);
	return true;
}

static void editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	sync_dictionary(e);
	if (prediction(e)) /* Settings may have changed it meanwhile */
		prediction(e)->w.learn = enabled(FW89_SYSTEM_SETTING_T9_LEARNING);
	fw89_screen_set_title(s, e->title);
	char pill[16];
	mode(e, &e->m, pill, sizeof(pill));
	fw89_screen_set_title_badge(s, pill);
	bool cancel = e->opened_empty && e->m.len == 0;
	fw89_screen_set_softkeys(s, ui_tr(cancel ? "ui.cancel" : "ui.done"),
	        cancel ? FW89_ICON_X : FW89_ICON_CHECK, ui_tr(right_key(e)));
	s->body = UI_BODY_EDITOR;
}

static const struct fw89_screen_definition editor_def = {.id = "editor", .build = editor_build};

static struct ui_editor *make(const struct fw89_editor_definition *def, enum input input) {
	struct ui_editor *e = lv_malloc_zeroed(sizeof(*e));
	LV_ASSERT_MALLOC(e);
	bool ext = def->extension && def->extension[0];
	size_t size = (def->text ? strlen(def->text) : 0) + (ext ? strlen(def->extension) : 0) + 1;
	char *whole = lv_malloc(size);
	LV_ASSERT_MALLOC(whole);
	lv_snprintf(whole, size, "%s%s", def->text ? def->text : "", ext ? def->extension : "");
	e->secret = input == SECRET;
	mt_init(&e->m, whole, e->secret || input == LATIN || input == ACCOUNT ? MT_EN : language(), def->max_characters ? def->max_characters : 1, def->kind == FW89_EDITOR_FILE_NAME);
	lv_free(whole);
	if (ext)
		e->m.cur = (unsigned)tx_utf8_length(def->text ? def->text : "");
	if (ext)
		mt_recase(&e->m, false);
	if (e->secret || input == ACCOUNT) { /* no capital where a sentence would have one */
		e->m.autocase = false;
		mt_set_mode(&e->m, MT_LOWER);
	}
	if (input == NAME) {
		e->m.names = true;
		mt_recase(&e->m, false);
	}
	e->m.code = e->secret && def->start_with_digits;
	e->m.phone = input == PHONE || e->m.code; /* no letters */
	e->m.tones = input == PHONE && def->max_characters >= FW89_PHONE_NUMBER_MAX;
	if (def->start_with_digits || e->m.phone)
		mt_set_mode(&e->m, MT_DIGITS);
	e->prose = input == PROSE && !def->start_with_digits && def->kind != FW89_EDITOR_FILE_NAME && !ext;
	e->m.multiline = e->prose;
	if (HAS_T9 && e->prose) {
		e->t9 = lv_malloc_zeroed(sizeof(*e->t9));
		LV_ASSERT_MALLOC(e->t9);
		e->m.t9 = e->saved_t9 = enabled(FW89_SYSTEM_SETTING_T9);
	}
	e->count = def->count;
	e->done = def->done;
	e->title = ui_strdup(def->title);
	e->opened_empty = (!def->text || !def->text[0]) && !(def->kind & FW89_EDITOR_OPTIONAL);
	return e;
}

static fw89_screen *push(
        fw89_app *app, const struct fw89_editor_definition *def, void *ctx, enum input input) {
	struct ui_editor *e = make(def, input);
	if (!e)
		return NULL;
	e->context = ctx;
	return ui_screen_push_with(app, &editor_def, ctx, e);
}

fw89_screen *ui_editor_system(const struct fw89_editor_definition *def) {
	fw89_screen *s = lv_malloc_zeroed(sizeof(*s));
	LV_ASSERT_MALLOC(s);
	s->def = &editor_def;
	s->sk_icon = FW89_ICON_NONE;
	s->editor = make(def, LATIN);
	return s;
}

/* The market's menu and results both render from app state. Draw the same rows
 * under the search sheet without moving the actual list's cursor. */
static void search_build(fw89_screen *s) {
	s->list = s->below->list;
	s->below->def->build(s);
}

void fw89_market_search(fw89_app *app, const struct fw89_editor_definition *def) {
	static const struct fw89_screen_definition search = {.id = "market-search", .build = search_build};
	struct ui_editor *e = make(def, PLAIN);
	e->search = true;
	ui_screen_push_with(app, &search, NULL, e);
}

fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	static const uint8_t kinds[] = {PLAIN, PROSE, SECRET, PHONE, NAME, PLAIN};
	if (!def)
		return NULL;
	unsigned kind = def->kind & ~(FW89_EDITOR_ACCOUNT | FW89_EDITOR_OPTIONAL);
	if (kind >= sizeof(kinds))
		return NULL;
	return push(app, def, ctx, def->kind & FW89_EDITOR_ACCOUNT ? ACCOUNT : kinds[kind]);
}

fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return push(app, def, ctx, PROSE);
}

fw89_screen *fw89_secret_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return push(app, def, ctx, SECRET);
}

fw89_screen *fw89_name_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return push(app, def, ctx, NAME);
}

fw89_screen *fw89_number_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return push(app, def, ctx, PHONE);
}

void fw89_editor_go_to_start(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	mt_home(&e->m);
	mt_recase(&e->m, false);
	redraw(s);
}

int fw89_editor_get_text(fw89_screen *s, char *buf, size_t len) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return -EINVAL;
	close_word(e, true);
	mt_commit(&e->m);
	if (strlen(e->m.text) >= len)
		return -ENOSPC;
	strcpy(buf, e->m.text);
	return 0;
}
