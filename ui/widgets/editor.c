/* SPDX-License-Identifier: MIT */
/*
 * The multi-tap and predictive editor screen (doc/ui/README.md, "Multi-tap editor"; the mockups'
 * .ed): the field with the pending letter and the cursor (ui/widgets/mtline.c), the alphabet and
 * length line, and below them the candidate strip while a letter is pending or the key hints
 * otherwise. Word lookup and text editing are in ui/textinput/.
 */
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
	char *title, *ext;
	unsigned ext_len;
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

static const char *mode(struct ui_editor *e) {
	return e->t9 && e->t9->available && !e->t9->spelling && e->m.mode != MT_DIGITS
	               ? "T9"
	               : mt_mode_label(&e->m);
}

static void strip(struct ui_editor *e) {
	struct prediction *t = e->t9;
	struct mt *m = &e->m;
	if (!t || !t->available || m->mode == MT_DIGITS || m->pend >= 0) {
		ui_mtstrip_update(e->below, m);
		return;
	}
	lv_obj_clean(e->below);
	lv_obj_set_flex_flow(e->below, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(e->below, UI_SPACE_S, 0);
	char label[64];
	if (!t->matches.count) {
		snprintf(label, sizeof(label), "%s  %s", mt_mode_label(m),
		        ui_tr(t->spelling ? "t9.resume" : "t9.spell"));
		lv_obj_t *hint = ui_label(e->below, UI_T_CAPTION, UI_C_TEXT2, label);
		lv_obj_set_width(hint, LV_PCT(100));
		return;
	}
	snprintf(label, sizeof(label), "%s#%u/%u", t->next ? "> " : "", t->candidate + 1,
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
		lv_obj_t *word = ui_label(e->below, UI_T_CAPTION, i ? UI_C_TEXT2 : UI_C_ACCENT, label);
		if (size.x > room)
			lv_obj_set_width(word, room);
		room -= size.x + UI_SPACE_S;
	}
}

static void redraw(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	if (!e->f.label)
		return;
	ui_mtfield_draw(&e->f, m, NULL, UI_C_TEXT, e->ext);

	char n[24];
	lv_label_set_text(e->meta_l, mt_lang_label(m->lang));
	unsigned used = m->len + e->ext_len, limit = m->max + e->ext_len;
	if (e->count)
		e->count(m->text, &used, &limit);
	snprintf(n, sizeof(n), "%u/%u", used, limit);
	lv_label_set_text(e->meta_r, n);
	strip(e);

	ui_strset(&s->pill, mode(e));
	if (s->header)
		lv_label_set_text(lv_obj_get_child(s->header, -1), s->pill);
	bool cancel = e->opened_empty && m->len == 0;
	ui_strset(&s->sk_left, ui_tr(cancel ? "ui.cancel" : "ui.done"));
	s->sk_icon = cancel ? FW89_ICON_X : FW89_ICON_CHECK;
	ui_strset(&s->sk_right, ui_tr(m->len ? "ui.clear" : "ui.back"));
	ui_screen_refresh_chrome(s);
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
	ui_set_bg(e->field, UI_C_SURFACE, LV_OPA_COVER);
	lv_obj_set_style_border_width(e->field, 1, 0);
	lv_obj_set_style_border_color(e->field, ui_color(UI_C_ACCENT), 0);
	lv_obj_set_style_radius(e->field, UI_RADIUS_M, 0);
	lv_obj_set_style_pad_ver(e->field, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(e->field, UI_SPACE_M, 0);
	ui_mtfield_init(&e->f, e->field, 3);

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
	lv_free(e->ext);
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
	snprintf(text, sizeof(text), "%s%s", e->m.text, e->ext ? e->ext : "");
	if (!e->done || e->done(s, text, &why)) {
		fw89_screen_pop(s);
		return;
	}
	redraw(s);
	if (why)
		ui_toast_show(why, FW89_ICON_WARNING);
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
			else {
				mt_replace_word(m, t->suggested, "");
				reset(t);
				t->spelling = true;
			}
		} else if (t->space_down && k->type == FW89_KEY_RELEASE)
			finish(e, true);
		return true;
	}
	if (press && k->code == FW89_KC_HASH && t->matches.count) {
		t->candidate = (t->candidate + 1) % t->matches.count;
		if (!t->next)
			mt_replace_word(m, t->suggested, t->matches.word[t->candidate]);
		return true;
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
	else if ((nav && (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_LEFT ||
	                         k->role == FW89_ROLE_RIGHT || k->role == FW89_ROLE_UP ||
	                         k->role == FW89_ROLE_DOWN || k->code == FW89_KC_STAR)) ||
	         (k->code == FW89_KC_HASH && k->type == FW89_KEY_LONG)) {
		reset(t);
		t->previous[0] = 0;
	}
	return false;
}

bool ui_editor_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	int d = fw89_key_digit(k);
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;

	sync_dictionary(e);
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
			if (m->len == 0)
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
			if (press)
				mt_home(m);
			break;
		case FW89_ROLE_DOWN:
			if (press)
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
	fw89_title_pill(s, mode(e));
	bool cancel = e->opened_empty && e->m.len == 0;
	fw89_softkeys(s, ui_tr(cancel ? "ui.cancel" : "ui.done"),
	        cancel ? FW89_ICON_X : FW89_ICON_CHECK, ui_tr(e->m.len ? "ui.clear" : "ui.back"));
	s->body = UI_BODY_EDITOR;
}

static const struct fw89_screen_def editor_def = {.id = "editor", .build = editor_build};

static fw89_screen *push(fw89_app *app, const struct fw89_editor_def *def, void *ctx, bool prose) {
	struct ui_editor *e = lv_malloc_zeroed(sizeof(*e));
	LV_ASSERT_MALLOC(e);
	unsigned ext_len = def->ext ? (unsigned)tx_utf8_length(def->ext) : 0;
	unsigned max = def->max > ext_len ? def->max - ext_len : 1;
	mt_init(&e->m, def->text ? def->text : "", ui_lang_get() == UI_LANG_RU ? MT_RU : MT_EN, max,
	        def->fat_name);
	if (def->digits)
		mt_toggle_digits(&e->m);
	if (HAS_T9 && prose && !def->digits && !def->fat_name && !ext_len && enabled(FW89_SYS_T9))
		e->t9 = lv_malloc_zeroed(sizeof(*e->t9));
	e->count = def->count;
	e->done = def->done;
	e->title = ui_strdup(def->title);
	e->ext = ui_strdup(def->ext);
	e->ext_len = ext_len;
	e->opened_empty = !def->text || !def->text[0];
	return ui_screen_push_with(app, &editor_def, ctx, e);
}

fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return push(app, def, ctx, false);
}

fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return push(app, def, ctx, true);
}
