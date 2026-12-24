/* SPDX-License-Identifier: MIT */
/*
 * The multi-tap and predictive editor screen (doc/ui/README.md, "Multi-tap editor"; the mockups'
 * .ed): the field with the pending letter and the cursor (ui/widgets/mtline.c), the alphabet and
 * length line, and below them the candidate strip while a letter is pending or the key hints
 * otherwise. Word lookup and text editing are in ui/textinput/.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include <fw89/settings.h>

#include "ui/core.h"
#include "ui/t9.h"

struct prediction {
	struct t9_choices matches;
	char digits[T9_LENGTH + 1], previous[T9_BYTES];
	unsigned start, suggested, candidate;
	bool typed, spelling, space_down, next, available;
};

struct ui_editor {
	struct mt m;
	struct prediction *t9;
	bool (*done)(fw89_screen *s, const char *text, const char **why);
	int (*count)(const char *, unsigned *, unsigned *);
	char *title;
	bool prose, selecting, secret;
	unsigned anchor;
	bool opened_empty;   /* the left softkey cancels while the field is empty */
	struct ui_mtfield f; /* the field */
	/* objects while in front */
	int8_t star_down; /* * is down and no hold has come: its release opens the sheet */
	lv_obj_t *field, *meta_l, *meta_r, *below;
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

static bool enabled(int id) {
	int32_t value;
	return fw89_sys_get(id, &value) == 0 && value;
}

/* Store callbacks can run off the UI thread. Only the editor changes its
 * own state, and it keeps the visible word if a dictionary disappears. */
static bool sync_dictionary(struct ui_editor *e) {
	if (!HAS_T9 || !e->t9)
		return false;
	bool present = t9_available(e->m.lang == MT_RU);
	if (e->t9->available == present)
		return false;
	mt_commit(&e->m);
	*e->t9 = (struct prediction){.available = present};
	return true;
}

static bool predicting(const struct ui_editor *e) {
	return e->t9 && e->t9->available && e->m.mode != MT_DIGITS;
}

static const char *mode(struct ui_editor *e, char *buf, size_t size) {
	if (!predicting(e) || e->t9->spelling)
		return mt_mode_label(&e->m);
	snprintf(buf, size, "T9%s", mt_mode_label(&e->m));
	return buf;
}

/* In a prose editor # turns prediction on and off and hold # lists the input modes (D139). */
static bool hash_toggles(const struct ui_editor *e) {
	return HAS_T9 && e->prose;
}

static void legend(struct ui_editor *e) {
	if (hash_toggles(e))
		ui_mtstrip_update(e->below, &e->m, ui_tr(e->t9 ? "t9.off" : "t9.on"), ui_tr("edit.modes"));
	else
		ui_mtstrip_update(e->below, &e->m, NULL, NULL);
}

static void strip(struct ui_editor *e) {
	struct prediction *t = e->t9;
	struct mt *m = &e->m;
	if (!predicting(e) || m->pend >= 0 || (!t->matches.count && !t->spelling)) {
		legend(e);
		return;
	}
	lv_obj_clean(e->below);
	lv_obj_set_flex_flow(e->below, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(e->below, UI_SPACE_S, 0);
	char label[64];
	if (!t->matches.count) {
		snprintf(label, sizeof(label), "%s  %s", mt_mode_label(m), ui_tr("t9.resume"));
		lv_obj_t *hint = ui_label(e->below, UI_T_CAPTION, UI_C_TEXT2, label);
		lv_obj_set_width(hint, LV_PCT(100));
		return;
	}
	snprintf(label, sizeof(label), "%s%u/%u", t->next ? "> " : "", t->candidate + 1,
	        t->matches.count);
	ui_label(e->below, UI_T_CAPTION, UI_C_TEXT2, label);
	lv_point_t size;
	lv_text_get_size(&size, label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	int room = UI_SCREEN_W - 2 * UI_PAD - size.x - UI_SPACE_S;
	for (unsigned i = 0; i < t->matches.count && i < 3; i++) {
		unsigned index = (t->candidate + i) % t->matches.count;
		snprintf(label, sizeof(label), "%s%s", t->matches.word[index],
		        index < t->matches.exact ? "" : "…");
		lv_text_get_size(
		        &size, label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		if (i && size.x > room)
			break;
		lv_obj_t *word =
		        ui_label(e->below, UI_T_CAPTION, i ? UI_C_TEXT2 : UI_C_ACCENT_SECONDARY, label);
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

/* The left softkey in a predictive editor, as in the stock's T9 editor (doc/ui/stock-t9.md). */
enum left {
	LEFT_DONE,
	LEFT_NEXT,  /* the next candidate word */
	LEFT_SPELL, /* the typed keys have no other word: spell it by multi-tap */
	LEFT_SAVE   /* the spelled word goes to My dictionary */
};

static enum left left_action(const struct ui_editor *e) {
	const struct prediction *t = e->t9;
	if (!predicting(e))
		return LEFT_DONE;
	if (t->spelling)
		return t->typed && e->m.cur > t->start ? LEFT_SAVE : LEFT_DONE;
	if (t->matches.count > 1)
		return LEFT_NEXT;
	return *t->digits ? LEFT_SPELL : LEFT_DONE;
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
		e->count(m->text, &used, &limit);
	snprintf(n, sizeof(n), "%u/%u", used, limit);
	ui_label_update(e->meta_r, n);
	strip(e);

	char pill[16];
	ui_strset(&s->pill, mode(e, pill, sizeof(pill)));
	if (s->header)
		ui_label_update(lv_obj_get_child(s->header, -1), s->pill);
	static const char *const keys[] = {
	        [LEFT_NEXT] = "t9.cycle", [LEFT_SPELL] = "t9.spell", [LEFT_SAVE] = "t9.save"};
	enum left left = left_action(e);
	bool cancel = e->opened_empty && m->len == 0;
	ui_strset(&s->sk_left, ui_tr(left != LEFT_DONE ? keys[left]
	                               : cancel        ? "ui.cancel"
	                                               : "ui.done"));
	s->sk_icon = cancel ? FW89_ICON_X : FW89_ICON_CHECK;
	ui_strset(&s->sk_right, ui_tr(right_key(e)));
	ui_screen_refresh_softkeys(s);
	ui_changed();
}

void ui_editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	lv_obj_t *col = ui_col(s->bodyobj, UI_SPACE_S);
	lv_obj_set_size(col, UI_SCREEN_W, ui_body_height(s));
	lv_obj_set_style_pad_top(col, UI_SPACE_M, 0);
	lv_obj_set_style_pad_bottom(col, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(col, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(col, LV_FLEX_ALIGN_START, 0);

	e->field = ui_box(col);
	lv_obj_set_size(e->field, LV_PCT(100), 3 * UI_TYPE_BODY_LINE + 2 * UI_SPACE_S + 2);
	ui_set_bg(e->field, UI_C_INPUT_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_border_width(e->field, 1, 0);
	lv_obj_set_style_border_color(e->field, ui_color(UI_C_INPUT_FOCUS_BORDER), 0);
	lv_obj_set_style_radius(e->field, UI_RADIUS_M, 0);
	lv_obj_set_style_pad_ver(e->field, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(e->field, UI_SPACE_M, 0);
	ui_mtfield_init(&e->f, e->field, 3);
	if (e->prose) {
		lv_obj_set_style_bg_color(e->f.label, ui_color(UI_C_ACCENT), LV_PART_SELECTED);
		lv_obj_set_style_text_color(e->f.label, ui_color(UI_C_ON_ACCENT), LV_PART_SELECTED);
	}

	lv_obj_t *meta = ui_row(col, UI_SPACE_S);
	lv_obj_set_width(meta, LV_PCT(100));
	lv_obj_set_flex_align(
	        meta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	e->meta_l = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");
	e->meta_r = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");

	e->below = ui_mtstrip_create(col);
	redraw(s);
}

void ui_editor_free(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	if (HAS_T9 && e->t9) {
		t9_flush();
		lv_free(e->t9);
	}
	lv_free(e->title);
	lv_free(e);
	s->editor = NULL;
}

static void reset(struct prediction *t) {
	t->digits[0] = 0;
	t->matches.count = t->suggested = t->candidate = 0;
	t->typed = t->next = t->space_down = t->spelling = false;
}

void ui_editor_insert(fw89_screen *s, const char *sym) {
	struct ui_editor *e = ed_of(s);
	if (e && e->t9) {
		reset(e->t9);
		e->t9->previous[0] = 0;
	}
	if (e && mt_insert(&e->m, sym))
		redraw(s);
}

const struct mt *ui_editor_mt(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	return e ? &e->m : NULL;
}

bool ui_editor_prose(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	return e && e->prose;
}

void ui_editor_tick(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (e && (sync_dictionary(e) || (!ui_test.hold && mt_tick(&e->m, ui_ms()))))
		redraw(s);
}

static void save(fw89_screen *s, bool soft) {
	struct ui_editor *e = ed_of(s);
	char text[MT_TEXT_MAX + 64];
	const char *why = NULL;
	mt_commit(&e->m);
	if (soft && e->opened_empty && e->m.len == 0) {
		fw89_screen_pop(s);
		return;
	}
	snprintf(text, sizeof(text), "%s", e->m.text);
	if (!e->done || e->done(s, text, &why)) {
		fw89_screen_pop(s);
		return;
	}
	redraw(s);
	if (why)
		ui_error_show(why);
}

/* Learn only a complete span entered here, never text from the initial draft. */
static void finish(struct ui_editor *e, bool space) {
	struct mt *m = &e->m;
	struct prediction *t = e->t9;
	char current[T9_BYTES] = {0};
	if (t->typed && m->cur > t->start && m->cur - t->start <= T9_LENGTH) {
		size_t a = mt_offset(m, t->start), b = mt_offset(m, m->cur);
		const char *sep = " \t\n.,?!:;()";
		if ((!a || strchr(sep, m->text[a - 1])) && (!m->text[b] || strchr(sep, m->text[b])) &&
		        b - a < T9_BYTES) {
			char word[T9_BYTES];
			memcpy(word, m->text + a, b - a);
			word[b - a] = 0;
			if (!t9_normalize(word, current))
				current[0] = 0;
			else if (enabled(FW89_SYS_T9_LEARN))
				t9_learn(t->previous, current);
		}
	}
	reset(t);
	t->previous[0] = 0;
	if (space && mt_insert(m, " ") && *current && m->cur == m->len && enabled(FW89_SYS_T9_NEXT)) {
		strcpy(t->previous, current);
		t9_next(current, &t->matches);
		t->next = t->matches.count != 0;
	}
}

static void predict(struct ui_editor *e) {
	struct prediction *t = e->t9;
	t->candidate = 0;
	t9_lookup(t->digits, e->m.lang == MT_RU, &t->matches);
	if (*t->digits && !t->matches.count) {
		/* Keep the visible prefix and let the user spell the rest. */
		t->digits[0] = 0;
		t->suggested = 0;
		t->spelling = true;
		ui_toast_show(ui_tr("t9.unknown"), FW89_ICON_WARNING);
		return;
	}
	if (!mt_replace_word(&e->m, t->suggested, *t->digits ? t->matches.word[0] : "")) {
		reset(t);
		t->previous[0] = 0;
		return;
	}
	t->suggested = strlen(t->digits);
}

/* Drop the suggested word and enter it again letter by letter. */
static void spell(struct ui_editor *e) {
	struct prediction *t = e->t9;
	mt_replace_word(&e->m, t->suggested, "");
	reset(t);
	t->spelling = true;
}

/* The stock's Save after Spell: the word joins My dictionary, also with learning off. */
static void save_word(struct ui_editor *e) {
	struct mt *m = &e->m;
	struct prediction *t = e->t9;
	mt_commit(m);
	size_t a = mt_offset(m, t->start), b = mt_offset(m, m->cur);
	char word[T9_BYTES];
	if (b - a < sizeof(word)) {
		memcpy(word, m->text + a, b - a);
		word[b - a] = 0;
		int rc = fw89_t9_add(word);
		if (rc)
			ui_error_show(ui_tr(rc == -EINVAL ? "t9.invalid" : "t9.failed"));
	} else
		ui_error_show(ui_tr("t9.invalid"));
	finish(e, false);
}

/* Return false to continue with the standard multi-tap and navigation handlers. */
static bool prediction_key(struct ui_editor *e, const struct fw89_key *k, int d) {
	struct prediction *t = e->t9;
	struct mt *m = &e->m;
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;
	if (d == 1) {
		if (press)
			t->space_down = true;
		else if (t->space_down && k->type == FW89_KEY_LONG) {
			if (t->spelling)
				finish(e, false);
			else
				spell(e);
		} else if (t->space_down && k->type == FW89_KEY_RELEASE)
			finish(e, true);
		return true;
	}
	if (press && k->role == FW89_ROLE_SOFT_LEFT) {
		switch (left_action(e)) {
			case LEFT_NEXT:
				t->candidate = (t->candidate + 1) % t->matches.count;
				if (!t->next)
					mt_replace_word(m, t->suggested, t->matches.word[t->candidate]);
				return true;
			case LEFT_SPELL:
				spell(e);
				return true;
			case LEFT_SAVE:
				save_word(e);
				return true;
			case LEFT_DONE:
				break;
		}
	}
	if (t->next && k->role == FW89_ROLE_RIGHT && nav) {
		const char *word = t->matches.word[t->candidate];
		if (press && m->len + tx_utf8_length(word) < m->max &&
		        strlen(m->text) + strlen(word) + 1 < sizeof(m->text)) {
			t->start = m->cur;
			t->typed = mt_replace_word(m, 0, word);
			finish(e, true);
		}
		return true;
	}
	if (d >= 2) {
		if (press) {
			if (t->next)
				reset(t);
			if (!t->typed) {
				t->typed = true;
				t->start = m->cur;
			}
			if (!t->spelling) {
				size_t len = strlen(t->digits);
				if (len == T9_LENGTH)
					ui_toast_show(ui_tr("t9.limit"), FW89_ICON_WARNING);
				else {
					t->digits[len] = '0' + d;
					t->digits[len + 1] = 0;
					predict(e);
				}
			}
		}
		return !t->spelling;
	}
	if (nav && k->role == FW89_ROLE_SOFT_RIGHT) {
		size_t len = strlen(t->digits);
		if (len) {
			t->digits[len - 1] = 0;
			predict(e);
			return true;
		}
		if (t->typed && m->cur > t->start)
			return false;
	}
	if (press && (d == 0 || k->role == FW89_ROLE_CENTER || k->role == FW89_ROLE_SOFT_LEFT))
		finish(e, false);
	else if (nav && (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_LEFT ||
	                        k->role == FW89_ROLE_RIGHT || k->role == FW89_ROLE_UP ||
	                        k->role == FW89_ROLE_DOWN || k->code == FW89_KC_STAR)) {
		reset(t);
		t->previous[0] = 0;
	}
	return false;
}

/* The clipboard owns its copy even when the source package is unloaded. */
static char *clipboard;

int fw89_copy_text(const char *text) {
	if (!text || strlen(text) >= MT_TEXT_MAX || !tx_utf8_valid(text, strlen(text)))
		return -1;
	char *copy = ui_strdup(text);
	if (!copy)
		return -1;
	lv_free(clipboard);
	clipboard = copy;
	return 0;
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

/* # and Options turn prediction on or off here and for later editors, as the Settings switch. */
static void set_prediction(struct ui_editor *e, bool on) {
	if (!HAS_T9 || on == (e->t9 != NULL))
		return;
	mt_commit(&e->m);
	if (on && !t9_available(e->m.lang == MT_RU)) {
		ui_error_show(ui_tr("edit.missing"));
		return;
	}
	if (on) {
		e->t9 = lv_malloc_zeroed(sizeof(*e->t9));
		sync_dictionary(e);
	} else {
		t9_flush();
		lv_free(e->t9);
		e->t9 = NULL;
	}
	if (fw89_sys_set(FW89_SYS_T9, on))
		ui_error_show(ui_tr("t9.failed"));
}

/* Hold #: the stock's input variants in the order its short # steps through them
 * (doc/ui/stock-t9.md, fact 8). There is no ABC among them. */
static const struct variant {
	uint8_t mode; /* enum mt_mode */
	bool t9;
} variants[] = {
        {MT_LOWER, false},
        {MT_SENTENCE, false},
        {MT_LOWER, true},
        {MT_SENTENCE, true},
        {MT_DIGITS, false},
};
#define VARIANTS (sizeof(variants) / sizeof(variants[0]))

static void mode_chosen(fw89_screen *s, int choice) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	if (choice < 0 || choice >= (int)VARIANTS)
		return;
	const struct variant *v = &variants[choice];
	if (v->mode != MT_DIGITS)
		set_prediction(e, v->t9);
	else if (m->mode != MT_DIGITS)
		m->before_digits = m->mode;
	m->mode = v->mode;
	redraw(s);
}

static void mode_menu(fw89_screen *s, struct ui_editor *e) {
	static char labels[VARIANTS][12];
	const char *items[VARIANTS];
	uint8_t was = e->m.mode, now = was == MT_UPPER ? MT_SENTENCE : was;
	unsigned focus = 0;
	mt_commit(&e->m);
	if (HAS_T9 && e->t9) {
		reset(e->t9);
		e->t9->previous[0] = 0;
	}
	for (unsigned i = 0; i < VARIANTS; i++) {
		e->m.mode = variants[i].mode;
		snprintf(labels[i], sizeof(labels[i]), "%s%s", variants[i].t9 ? "T9" : "",
		        mt_mode_label(&e->m));
		items[i] = labels[i];
		if (variants[i].mode == now && (now == MT_DIGITS || variants[i].t9 == (e->t9 != NULL)))
			focus = i;
	}
	e->m.mode = was;
	redraw(s);
	fw89_sheet(s, ui_tr("edit.modes"), items, VARIANTS, focus, mode_chosen);
}

enum {
	MARK,
	ALL,
	COPY,
	CUT,
	PASTE,
	NEWLINE,
	PREDICT
};

static void edit_action(fw89_screen *s, int choice) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	unsigned first = e->selecting ? LV_MIN(e->anchor, m->cur) : m->cur;
	unsigned last = e->selecting ? LV_MAX(e->anchor, m->cur) : m->cur;
	if (choice < 0)
		return;
	if (choice == MARK) {
		e->selecting = !e->selecting;
		e->anchor = m->cur;
	} else if (choice == ALL) {
		e->selecting = true;
		e->anchor = 0;
		m->cur = m->len;
	} else if (choice == PREDICT) {
		set_prediction(e, !e->t9);
	} else {
		if ((choice == COPY || choice == CUT) && first == last) {
			first = 0;
			last = m->len;
		}
		size_t start = mt_offset(m, first), end = mt_offset(m, last);
		if (choice == COPY || choice == CUT) {
			char saved = m->text[end];
			m->text[end] = 0;
			int rc = fw89_copy_text(m->text + start);
			m->text[end] = saved;
			if (rc) {
				ui_error_show(ui_tr("tools.failed"));
				return;
			}
			ui_toast_show(ui_tr("tools.calc_copied"), FW89_ICON_CHECK);
		}
		if (choice != COPY) {
			const char *insert = choice == CUT ? "" : choice == NEWLINE ? "\n" : clipboard;
			if (!insert) {
				ui_toast_show(ui_tr("edit.empty"), FW89_ICON_INFO);
				return;
			}
			if (!mt_replace_range(m, first, last, insert)) {
				ui_error_show(ui_tr("edit.full"));
				return;
			}
		}
		e->selecting = false;
	}
	redraw(s);
}

static void edit_menu(fw89_screen *s, struct ui_editor *e) {
	mt_commit(&e->m);
	if (HAS_T9 && e->t9) {
		reset(e->t9);
		e->t9->previous[0] = 0;
	}
	const char *items[] = {ui_tr(e->selecting ? "edit.unmark" : "edit.mark"), ui_tr("edit.all"),
	        ui_tr("edit.copy"), ui_tr("edit.cut"), ui_tr("edit.paste"), ui_tr("edit.newline"),
	        ui_tr(e->t9 ? "edit.off" : "edit.on")};
	redraw(s);
	fw89_sheet(s, ui_tr("ui.options"), items, HAS_T9 ? 7 : 6, 0, edit_action);
}

bool ui_editor_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	int d = fw89_key_digit(k);
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;

	sync_dictionary(e);
	if (e->prose && press && k->role == FW89_ROLE_SEND) {
		edit_menu(s, e);
		return true;
	}
	if (e->selecting && nav && k->role == FW89_ROLE_SOFT_RIGHT && m->cur != e->anchor) {
		mt_replace_range(m, LV_MIN(m->cur, e->anchor), LV_MAX(m->cur, e->anchor), "");
		e->selecting = false;
		redraw(s);
		return true;
	}
	if (press && (d >= 0 || k->code == FW89_KC_STAR || k->code == FW89_KC_HASH))
		e->selecting = false;
	if (hash_toggles(e) && k->code == FW89_KC_HASH) {
		if (press) {
			set_prediction(e, !e->t9);
			redraw(s);
		} else if (k->type == FW89_KEY_LONG)
			mode_menu(s, e);
		return true;
	}
	if (HAS_T9 && e->t9 && e->t9->available && m->mode != MT_DIGITS && prediction_key(e, k, d)) {
		redraw(s);
		return true;
	}
	if (d >= 0) {
		if (press)
			mt_digit(m, d, ui_ms(), UI_MOTION_MULTITAP_COMMIT_MS);
		else if (k->type == FW89_KEY_LONG && m->pend == d && m->mode != MT_DIGITS) {
			char dig[2] = {(char)('0' + d), 0};
			mt_erase(m);
			mt_insert(m, dig);
		} else
			return true;
		redraw(s);
		return true;
	}
	if (k->code == FW89_KC_HASH) {
		if (press)
			mt_next_mode(m);
		else if (k->type == FW89_KEY_LONG)
			mt_toggle_digits(m);
		else
			return true;
		redraw(s);
		return true;
	}
	if (k->code == FW89_KC_STAR) {
		/* A press may become a hold (the other alphabet), so the sheet opens on the
		 * release; the pending letter is committed at once, as the sheet would. */
		if (press) {
			mt_commit(m);
			e->star_down = 1;
			redraw(s);
		} else if (k->type == FW89_KEY_LONG) {
			e->star_down = 0;
			mt_next_lang(m);
			sync_dictionary(e);
			redraw(s);
		} else if (k->type == FW89_KEY_RELEASE && e->star_down) {
			e->star_down = 0;
			ui_symbols_open(s);
		}
		return true;
	}
	switch (k->role) {
		case FW89_ROLE_SOFT_RIGHT:
			if (nothing_to_clear(e))
				return !press; /* back: the convention pops the screen */
			if (nav)
				mt_erase(m);
			break;
		case FW89_ROLE_LEFT:
			if (nav)
				mt_left(m);
			break;
		case FW89_ROLE_RIGHT:
			if (nav)
				mt_right(m);
			break;
		case FW89_ROLE_UP:
			if (nav && e->prose)
				move_line(e, -1);
			else if (press)
				mt_home(m);
			break;
		case FW89_ROLE_DOWN:
			if (nav && e->prose)
				move_line(e, 1);
			else if (press)
				mt_end(m);
			break;
		case FW89_ROLE_SOFT_LEFT:
		case FW89_ROLE_CENTER:
			if (press)
				save(s, k->role == FW89_ROLE_SOFT_LEFT);
			return true;
		default:
			return false;
	}
	redraw(s);
	return true;
}

static void editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	sync_dictionary(e);
	fw89_title(s, e->title);
	char pill[16];
	fw89_title_pill(s, mode(e, pill, sizeof(pill)));
	bool cancel = e->opened_empty && e->m.len == 0;
	fw89_softkeys(s, ui_tr(cancel ? "ui.cancel" : "ui.done"),
	        cancel ? FW89_ICON_X : FW89_ICON_CHECK, ui_tr(right_key(e)));
	s->body = UI_BODY_EDITOR;
}

static const struct fw89_screen_def editor_def = {.id = "editor", .build = editor_build};

enum input {
	PLAIN,
	PROSE,
	SECRET
};

static fw89_screen *push(
        fw89_app *app, const struct fw89_editor_def *def, void *ctx, enum input input) {
	struct ui_editor *e = lv_malloc_zeroed(sizeof(*e));
	LV_ASSERT_MALLOC(e);
	bool ext = def->ext && def->ext[0];
	size_t size = (def->text ? strlen(def->text) : 0) + (ext ? strlen(def->ext) : 0) + 1;
	char *whole = lv_malloc(size);
	LV_ASSERT_MALLOC(whole);
	lv_snprintf(whole, size, "%s%s", def->text ? def->text : "", ext ? def->ext : "");
	e->secret = input == SECRET;
	mt_init(&e->m, whole, ui_lang_get() == UI_LANG_RU && !e->secret ? MT_RU : MT_EN,
	        def->max ? def->max : 1, def->fat_name);
	lv_free(whole);
	if (ext)
		e->m.cur = (unsigned)tx_utf8_length(def->text ? def->text : "");
	if (e->secret) /* no capital where a sentence would have one */
		e->m.mode = MT_LOWER;
	if (def->digits)
		mt_toggle_digits(&e->m);
	e->prose = input == PROSE && !def->digits && !def->fat_name && !ext;
	if (HAS_T9 && e->prose && enabled(FW89_SYS_T9))
		e->t9 = lv_malloc_zeroed(sizeof(*e->t9));
	e->count = def->count;
	e->done = def->done;
	e->title = ui_strdup(def->title);
	e->opened_empty = !def->text || !def->text[0];
	return ui_screen_push_with(app, &editor_def, ctx, e);
}

fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return push(app, def, ctx, PLAIN);
}

fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return push(app, def, ctx, PROSE);
}

fw89_screen *fw89_secret_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return push(app, def, ctx, SECRET);
}
