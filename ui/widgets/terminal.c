/* SPDX-License-Identifier: MIT */
/*
 * The terminal body (fw89/ui.h, "Terminal"): scrolling output over a command line typed with
 * the editor's multi-tap keys (ui/widgets/mtline.c, doc/ui/README.md, "Multi-tap editor"). The
 * app prints with fw89_term_print and gets each finished line through the def's submit. The
 * widget keeps the output, the line, the input history and the scroll position across rebuilds;
 * only the objects of the screen in front exist.
 */
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include "ui/core.h"

/* The scrollback keeps this many bytes of UTF-8; when it is full, whole lines go from the front. */
#define OUT_BYTES 8192
#define HISTORY   10
/* Characters of a command line. */
#define LINE_CHARS 120
/* Joystick steps of the output, in lines. */
#define SCROLL_LINES 3

/* LVGL uses a single line height per label. Give tall scripts a full caption line. */
static const lv_font_t *terminal_font(const char *text, bool input) {
#if UI_DENSITY_COMPACT
	(void)input;
	while (*text) {
		uint32_t cp = tx_utf8_next(&text);
		lv_font_glyph_dsc_t glyph;
		if (cp >= 128 && !lv_font_get_glyph_dsc(&ui_font_terminal, &glyph, cp, 0))
			return UI_FONT_CAPTION;
	}
	return &ui_font_terminal;
#else
	(void)text;
	return input ? UI_FONT_BODY : UI_FONT_CAPTION;
#endif
}

struct ui_term {
	struct mt m;
	char *out;
	size_t len;        /* bytes, without the terminator */
	bool pending_draw; /* the output changed since the label was set */
	void (*submit)(fw89_screen *s, const char *line);
	void (*complete)(fw89_screen *s);
	char *prompt;
	char *hist[HISTORY]; /* the last commands, most recent first */
	unsigned hist_n;
	unsigned back; /* lines the output is scrolled up from its end */
	struct ui_mtfield f;
	/* objects while in front */
	lv_obj_t *outbox, *outlab, *bar, *thumb, *inbox, *strip;
	int32_t out_h; /* height of the output text */
};

/* --- Output -------------------------------------------------------------------------------- */

/* Discard complete lines where possible. A single long line keeps its UTF-8 suffix. */
static void trim(struct ui_term *t) {
	if (t->len <= OUT_BYTES)
		return;
	size_t cut = t->len - OUT_BYTES;
	const char *nl = memchr(t->out + cut, '\n', OUT_BYTES / 2);
	if (nl)
		cut = (size_t)(nl - t->out) + 1;
	else
		while (((unsigned char)t->out[cut] & 0xC0) == 0x80)
			cut++;
	t->len -= cut;
	memmove(t->out, t->out + cut, t->len);
	t->out[t->len] = 0;
}

static void append(struct ui_term *t, const char *text, size_t n) {
	for (size_t i = 0; i < n;) {
		size_t len;
		uint32_t c = tx_utf8_decode((const uint8_t *)text + i, n - i, &len);
		i += len;
		if (c == '\t')
			c = ' ';
		if (c == TX_REPLACEMENT || c == 0x7F || (c < 0x20 && c != '\n'))
			continue;
		if (t->len + 4 > OUT_BYTES * 2)
			trim(t);
		char enc[4];
		size_t bytes = tx_utf8_encode(c, enc);
		memcpy(t->out + t->len, enc, bytes);
		t->len += bytes;
	}
	t->out[t->len] = 0;
}

/* Short output starts at the top. Longer output follows the last line until scrolled. */
static void place(fw89_screen *s) {
	struct ui_term *t = s->term;
	lv_obj_update_layout(t->outbox);
	int32_t vh = lv_obj_get_height(t->outbox), max = t->out_h - vh, off;
	if (max < 0)
		max = 0;
	int32_t line = lv_font_get_line_height(lv_obj_get_style_text_font(t->outlab, 0));
	off = (int32_t)t->back * line;
	if (off > max) {
		off = max;
		t->back = (unsigned)(off / line);
	}
	lv_obj_set_y(t->outlab, off - max);
	if (off > 0) {
		int32_t th = (vh * vh + t->out_h / 2) / t->out_h;
		if (th < 8)
			th = 8;
		lv_obj_set_hidden(t->bar, false);
		lv_obj_set_height(t->thumb, th);
		lv_obj_set_y(t->thumb, ((vh - th) * (max - off) + max / 2) / max);
	} else {
		lv_obj_set_hidden(t->bar, true);
	}
}

static void flush(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!t->pending_draw || !t->outlab)
		return;
	t->pending_draw = false;
	lv_obj_set_style_text_font(t->outlab, terminal_font(t->out, false), 0);
	lv_label_set_text(t->outlab, t->out);
	lv_obj_update_layout(t->outlab);
	t->out_h = lv_obj_get_height(t->outlab);
	place(s);
}

/* --- The command line ---------------------------------------------------------------------- */

static void draw_line(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!t->f.label)
		return;
	const lv_font_t *font = terminal_font(t->m.text, true);
	if (t->prompt && terminal_font(t->prompt, true) == UI_FONT_CAPTION)
		font = UI_FONT_CAPTION;
	if (lv_obj_get_style_text_font(t->f.label, 0) != font) {
		lv_obj_set_style_text_font(t->f.label, font, 0);
		t->f.scroll = 0;
	}
	ui_mtfield_draw(&t->f, &t->m, t->prompt, UI_C_ACCENT, NULL);
	int32_t line = lv_font_get_line_height(font);
	int32_t pad = UI_SPACE_XS, lines = lv_obj_get_height(t->f.label) / line;
	if (lines > 3)
		lines = 3;
	if (lines < 1)
		lines = 1;
	lv_obj_set_height(t->inbox, lines * line + 2 * pad + 2);
	ui_mtstrip_update(t->strip, &t->m, true);

	ui_strset(&s->pill, mt_mode_label(&t->m));
	if (s->header)
		lv_label_set_text(lv_obj_get_child(s->header, -1), s->pill);
	ui_strset(&s->sk_right, ui_tr(t->m.len ? "ui.clear" : "ui.back"));
	ui_screen_refresh_chrome(s);
	place(s);
	ui_changed();
}

/* Echo and remember the whole line, including text after the cursor. */
static void submit(fw89_screen *s) {
	struct ui_term *t = s->term;
	char line[MT_TEXT_MAX];
	uint8_t mode = t->m.mode;

	mt_commit(&t->m);
	tx_utf8_copy(line, sizeof(line), t->m.text);
	append(t, t->prompt, t->prompt ? strlen(t->prompt) : 0);
	append(t, line, strlen(line));
	append(t, "\n", 1);
	trim(t);
	if (line[0]) {
		/* Most recent first, and a command is listed once. */
		unsigned i = 0;
		while (i < t->hist_n && strcmp(t->hist[i], line))
			i++;
		if (i < t->hist_n) {
			lv_free(t->hist[i]);
		} else {
			i = t->hist_n < HISTORY ? t->hist_n : HISTORY - 1;
			lv_free(t->hist[i]);
			if (t->hist_n < HISTORY)
				t->hist_n++;
		}
		for (unsigned j = i; j > 0; j--)
			t->hist[j] = t->hist[j - 1];
		t->hist[0] = ui_strdup(line);
	}
	mt_init(&t->m, "", t->m.lang, LINE_CHARS, false);
	t->m.mode = mode;
	t->pending_draw = true;
	t->back = 0;
	draw_line(s);
	/* The app may close its screen here: nothing of t or s is used after this. */
	if (t->submit)
		t->submit(s, line);
}

static void history_done(fw89_screen *s, int index) {
	struct ui_term *t = s->term;
	if (index < 0 || (unsigned)index >= t->hist_n)
		return;
	fw89_term_set_line(s, t->hist[index], ~0u);
}

static void history(fw89_screen *s) {
	struct ui_term *t = s->term;
	mt_commit(&t->m);
	draw_line(s);
	if (!t->hist_n) {
		ui_toast_show(ui_tr("terminal.no_history"), FW89_ICON_INFO | FW89_ICON_FILL);
		return;
	}
	fw89_sheet(
	        s, ui_tr("terminal.history"), (const char *const *)t->hist, t->hist_n, 0, history_done);
}

bool ui_term_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_term *t = s->term;
	struct mt *m = &t->m;
	int d = fw89_key_digit(k);
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;

	flush(s);
	if (d >= 0) {
		if (press)
			mt_digit(m, d, ui_ms(), UI_MOTION_MULTITAP_COMMIT_MS);
		else if (k->type == FW89_KEY_LONG && m->pend == d && m->mode != MT_DIGITS) {
			char dig[2] = {(char)('0' + d), 0};
			mt_erase(m);
			mt_insert(m, dig);
		} else
			return true;
		draw_line(s);
		return true;
	}
	if (k->code == FW89_KC_HASH) {
		if (press)
			mt_next_mode(m);
		else if (k->type == FW89_KEY_LONG)
			mt_next_lang(m);
		else
			return true;
		draw_line(s);
		return true;
	}
	if (k->code == FW89_KC_STAR) {
		if (press) {
			mt_commit(m);
			draw_line(s);
			ui_symbols_open(s);
		} else if (k->type == FW89_KEY_LONG) {
			mt_commit(m);
			draw_line(s);
			if (t->complete)
				t->complete(s);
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
		case FW89_ROLE_DOWN:
			if (nav) {
				if (k->role == FW89_ROLE_UP)
					t->back += SCROLL_LINES;
				else
					t->back = t->back > SCROLL_LINES ? t->back - SCROLL_LINES : 0;
				place(s);
				ui_changed();
			}
			return true;
		case FW89_ROLE_SOFT_LEFT:
			if (press)
				history(s);
			return true;
		case FW89_ROLE_CENTER:
			if (press)
				submit(s);
			return true;
		default:
			return false;
	}
	draw_line(s);
	return true;
}

void ui_term_tick(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!ui_test.hold && mt_tick(&t->m, ui_ms()))
		draw_line(s);
	flush(s);
}

void ui_term_insert(fw89_screen *s, const char *sym) {
	struct ui_term *t = s->term;
	if (mt_insert(&t->m, sym))
		draw_line(s);
}

void ui_term_build(fw89_screen *s) {
	struct ui_term *t = s->term;
	lv_obj_t *col = ui_col(s->bodyobj, UI_SPACE_XS);
	lv_obj_set_size(col, UI_SCREEN_W, ui_body_height(s));
	lv_obj_set_style_pad_hor(col, UI_PAD, 0);
	lv_obj_set_style_pad_ver(col, UI_SPACE_XS, 0);
	lv_obj_set_style_flex_cross_place(col, LV_FLEX_ALIGN_START, 0);

	t->outbox = ui_box(col);
	lv_obj_set_size(t->outbox, LV_PCT(100), 1);
	lv_obj_set_flex_grow(t->outbox, 1);
	int32_t text_w = UI_SCREEN_W - 2 * UI_PAD - UI_SCROLLBAR - UI_SPACE_XS;
	t->outlab = ui_label(t->outbox, UI_T_CAPTION, UI_C_TEXT, "");
	ui_label_wrap(t->outlab, 0);
	lv_obj_set_width(t->outlab, text_w);
	t->bar = ui_box(t->outbox);
	lv_obj_set_size(t->bar, UI_SCROLLBAR, LV_PCT(100));
	lv_obj_align(t->bar, LV_ALIGN_TOP_RIGHT, 0, 0);
	lv_obj_set_style_radius(t->bar, 2, 0);
	ui_set_bg(t->bar, UI_C_LINE, LV_OPA_COVER);
	t->thumb = ui_box(t->bar);
	lv_obj_set_size(t->thumb, UI_SCROLLBAR, 8);
	lv_obj_set_style_radius(t->thumb, 2, 0);
	ui_set_bg(t->thumb, UI_C_TEXT2, LV_OPA_COVER);
	lv_obj_set_hidden(t->bar, true);

	t->inbox = ui_box(col);
	lv_obj_set_size(t->inbox, LV_PCT(100),
	        lv_font_get_line_height(terminal_font(t->m.text, true)) + 2 * UI_SPACE_XS + 2);
	ui_set_bg(t->inbox, UI_C_SURFACE, LV_OPA_COVER);
	lv_obj_set_style_border_width(t->inbox, 1, 0);
	lv_obj_set_style_border_color(t->inbox, ui_color(UI_C_ACCENT), 0);
	lv_obj_set_style_radius(t->inbox, UI_RADIUS_S, 0);
	lv_obj_set_style_pad_ver(t->inbox, UI_SPACE_XS, 0);
	lv_obj_set_style_pad_hor(t->inbox, UI_SPACE_S, 0);
	ui_mtfield_init(&t->f, t->inbox, 3);

	t->strip = ui_mtstrip_create(col);
	t->pending_draw = true;
	flush(s);
	draw_line(s);
}

void ui_term_free(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!t)
		return;
	for (unsigned i = 0; i < t->hist_n; i++)
		lv_free(t->hist[i]);
	lv_free(t->prompt);
	lv_free(t->out);
	lv_free(t);
	s->term = NULL;
}

/* --- fw89/ui.h: the terminal ---------------------------------------------------------------- */

void fw89_terminal(fw89_screen *s, const struct fw89_term_def *def) {
	s->body = UI_BODY_TERMINAL;
	if (!s->term) {
		struct ui_term *t = lv_malloc_zeroed(sizeof(*t));
		LV_ASSERT_MALLOC(t);
		mt_init(&t->m, "", MT_EN, LINE_CHARS, false);
		t->m.mode = MT_LOWER;
		t->out = lv_malloc(OUT_BYTES * 2 + 1);
		LV_ASSERT_MALLOC(t->out);
		t->out[0] = '\0';
		s->term = t;
	}
	s->term->submit = def->submit;
	s->term->complete = def->complete;
	ui_strset(&s->term->prompt, def->prompt);
}

void fw89_term_print(fw89_screen *s, const char *text) {
	if (!s->term || !text)
		return;
	append(s->term, text, strlen(text));
	trim(s->term);
	s->term->pending_draw = true;
	s->term->back = 0;
	ui_changed();
}

void fw89_term_clear(fw89_screen *s) {
	if (!s->term)
		return;
	s->term->len = 0;
	s->term->out[0] = '\0';
	s->term->pending_draw = true;
	s->term->back = 0;
	ui_changed();
}

void fw89_term_line(fw89_screen *s, char *buf, size_t len, unsigned *cursor) {
	if (!s->term)
		return;
	tx_utf8_copy(buf, len, s->term->m.text);
	*cursor = s->term->m.cur;
}

void fw89_term_set_line(fw89_screen *s, const char *text, unsigned cursor) {
	if (!s->term)
		return;
	struct ui_term *t = s->term;
	uint8_t mode = t->m.mode;
	mt_init(&t->m, text, t->m.lang, LINE_CHARS, false);
	t->m.mode = mode;
	t->m.cur = cursor < t->m.len ? cursor : t->m.len;
	draw_line(s);
}
