/* SPDX-License-Identifier: MIT */
/*
 * The terminal body (fw89/ui.h, "Terminal"): scrolling output over a command line typed with
 * the editor's multi-tap keys (ui/widgets/mtline.c, doc/ui/README.md, "Multi-tap editor"). The
 * app prints with fw89_terminal_print and gets each finished line through the def's submit. The
 * widget keeps the output, the line, the input history and the scroll position across rebuilds;
 * only the objects of the screen in front exist.
 */
#include <errno.h>
#include <fw89/system/ui.h>
#include <errno.h>
#ifdef FW89_DIAGNOSTICS
#include <pthread.h>
#include <stdarg.h>
#endif
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include "ui/core.h"
#include "ui/ui.h"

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
	lv_obj_update_layout(t->inbox);
	int32_t input = lv_obj_get_height(t->inbox);
	int32_t strip = t->m.pend < 0 ? 0 : lv_obj_get_height(t->strip);
	int32_t room = ui_body_height(s) - input - strip;
	int32_t vh = t->out_h < room ? t->out_h : room;
	lv_obj_set_height(t->outbox, vh);
	lv_obj_set_y(t->inbox, vh);
	lv_obj_set_y(t->strip, vh + input);
	int32_t max = t->out_h - vh, off;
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
	/* The prompt occupies the final empty line after a newline. */
	bool newline = t->len && t->out[t->len - 1] == '\n';
	if (newline)
		t->out[t->len - 1] = 0;
	lv_label_set_text(t->outlab, t->out);
	if (newline)
		t->out[t->len - 1] = '\n';
	lv_obj_update_layout(t->outlab);
	t->out_h = t->len ? lv_obj_get_height(t->outlab) : 0;
	place(s);
}

/* --- The command line ---------------------------------------------------------------------- */

static void draw_line(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!t->f.label)
		return;
	const lv_font_t *font = terminal_font(t->m.text, true);
	/* The keys' alphabet and case stand before the prompt while they aren't the commands'. */
	char prompt[32];
	bool usual = t->m.lang == MT_EN && t->m.mode == MT_LOWER;
	snprintf(prompt, sizeof(prompt), "%s%s", usual ? "" : mt_mode_label(&t->m),
	        t->prompt && t->prompt[0] ? t->prompt
	        : usual                   ? ""
	                                  : " ");
	if (terminal_font(prompt, true) == UI_FONT_CAPTION)
		font = UI_FONT_CAPTION;
	if (lv_obj_get_style_text_font(t->f.label, 0) != font) {
		lv_obj_set_style_text_font(t->f.label, font, 0);
		t->f.scroll = 0;
	}
	ui_mtfield_draw(&t->f, &t->m, prompt, UI_C_ACCENT_SECONDARY);
	int32_t line = lv_font_get_line_height(font);
	int32_t lines = lv_obj_get_height(t->f.label) / line;
	if (lines > 3)
		lines = 3;
	if (lines < 1)
		lines = 1;
	lv_obj_set_height(t->inbox, lines * line);
	lv_obj_set_hidden(t->strip, t->m.pend < 0);
	if (t->m.pend >= 0)
		ui_mtstrip_letters(t->strip, &t->m);

	if (s->header)
		fw89_screen_set_title_badge(s, mt_mode_label(&t->m));
	ui_strset(&s->sk_right, ui_tr(t->m.len ? "ui.clear" : "ui.back"));
	ui_screen_refresh_softkeys(s);
	place(s);
	ui_changed();
}

/* Echo and remember the whole line, including text after the cursor. */
static void submit(fw89_screen *s) {
	struct ui_term *t = s->term;
	char line[MT_TEXT_MAX];

	mt_commit(&t->m);
	uint8_t mode = t->m.mode;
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
	t->m.autocase = false;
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
	fw89_terminal_set_input(s, t->hist[index], ~0u);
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
		else if (k->type == FW89_KEY_LONG_PRESS && m->pend == d && m->mode != MT_DIGITS) {
			mt_hold_digit(m, d);
		} else
			return true;
		draw_line(s);
		return true;
	}
	if (k->code == FW89_KEY_CODE_HASH) {
		if (press)
			mt_next_mode(m, false);
		else if (k->type == FW89_KEY_LONG_PRESS)
			mt_set_lang(m, m->lang == MT_RU ? MT_EN : MT_RU);
		else
			return true;
		draw_line(s);
		return true;
	}
	if (k->code == FW89_KEY_CODE_STAR) {
		if (press) {
			mt_commit(m);
			draw_line(s);
			ui_symbols_open(s);
		} else if (k->type == FW89_KEY_LONG_PRESS) {
			mt_commit(m);
			draw_line(s);
			if (t->complete)
				t->complete(s);
		}
		return true;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (m->len == 0)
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
		case FW89_KEY_ROLE_DOWN:
			if (nav) {
				if (k->role == FW89_KEY_ROLE_UP)
					t->back += SCROLL_LINES;
				else
					t->back = t->back > SCROLL_LINES ? t->back - SCROLL_LINES : 0;
				place(s);
				ui_changed();
			}
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (press)
				history(s);
			return true;
		case FW89_KEY_ROLE_CENTER:
			if (press)
				submit(s);
			return true;
		default:
			return false;
	}
	draw_line(s);
	return true;
}

#ifdef FW89_DIAGNOSTICS
/* Only the UI thread touches owner. Commands may close the originating screen while running.
   The command thread waits for UI handlers, so the two writers never overlap. */
static struct {
	pthread_mutex_t lock;
	enum {
		IDLE,
		QUEUED,
		RUNNING,
		READY
	} state;
	struct ui_term *owner;
	const char *(*at)(unsigned);
	void (*wake)(void); /* the console thread's: a command is queued */
	pthread_t worker, ui;
	char line[384], reply[OUT_BYTES + 1];
	size_t used;
} console = {.lock = PTHREAD_MUTEX_INITIALIZER};

void ui_console_register(const char *(*at)(unsigned), void (*wake)(void)) {
	pthread_mutex_lock(&console.lock);
	console.at = at;
	console.wake = wake;
	pthread_mutex_unlock(&console.lock);
}

int ui_console_take(char *line, size_t size) {
	pthread_mutex_lock(&console.lock);
	int pending = console.state == QUEUED;
	if (pending) {
		snprintf(line, size, "%s", console.line);
		console.worker = pthread_self();
		console.state = RUNNING;
	}
	pthread_mutex_unlock(&console.lock);
	return pending;
}

void ui_console_done(void) {
	pthread_mutex_lock(&console.lock);
	console.state = READY;
	pthread_mutex_unlock(&console.lock);
}

// The UI task cannot block on a slow remote reader. Copy into the caller's buffer.
static struct {
	pthread_t task;
	char *out;
	size_t left;
} capture;

void ui_console_capture(char *out, size_t size) {
	pthread_mutex_lock(&console.lock);
	capture.task = pthread_self();
	capture.out = out;
	capture.left = size;
	pthread_mutex_unlock(&console.lock);
}

int ui_console_printf(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	pthread_mutex_lock(&console.lock);
	if (capture.out && pthread_equal(capture.task, pthread_self()) && ui_in_command()) {
		int n = vsnprintf(capture.out, capture.left, fmt, ap);
		if (n > 0 && capture.left) {
			size_t wrote = (size_t)n < capture.left ? (size_t)n : capture.left - 1;
			capture.left -= wrote;
			capture.out += wrote;
		}
		pthread_mutex_unlock(&console.lock);
		va_end(ap);
		return n;
	}
	bool capture = console.state == RUNNING &&
	               (pthread_equal(pthread_self(), console.worker) ||
	                       (pthread_equal(pthread_self(), console.ui) && ui_in_command()));
	int rc;
	if (capture) {
		size_t room = sizeof(console.reply) - console.used;
		rc = vsnprintf(console.reply + console.used, room, fmt, ap);
		if (rc > 0)
			console.used += (size_t)rc < room ? (size_t)rc : room - 1;
	}
	pthread_mutex_unlock(&console.lock);
	if (!capture)
		rc = vprintf(fmt, ap);
	va_end(ap);
	return rc;
}
#endif

const char *fw89_console_command_name(unsigned index) {
#ifdef FW89_DIAGNOSTICS
	pthread_mutex_lock(&console.lock);
	const char *name = console.at ? console.at(index) : NULL;
	pthread_mutex_unlock(&console.lock);
	return name;
#else
	(void)index;
	return NULL;
#endif
}

int fw89_terminal_run_console_command(fw89_screen *s, const char *line) {
#ifdef FW89_DIAGNOSTICS
	if (!s->term || !line || strlen(line) >= sizeof(console.line))
		return -EINVAL;
	pthread_mutex_lock(&console.lock);
	int rc = 0;
	if (!console.at)
		rc = -ENOSYS;
	else if (console.state != IDLE && !(console.state == READY && !console.owner))
		rc = -EBUSY;
	else {
		console.owner = s->term;
		console.ui = pthread_self();
		strcpy(console.line, line);
		console.used = 0;
		console.reply[0] = 0;
		console.state = QUEUED;
	}
	void (*wake)(void) = rc == 0 ? console.wake : NULL;
	pthread_mutex_unlock(&console.lock);
	if (wake)
		wake();
	return rc;
#else
	(void)s;
	(void)line;
	return -ENOSYS;
#endif
}

void ui_term_tick(fw89_screen *s) {
#ifdef FW89_DIAGNOSTICS
	if (console.owner == s->term) {
		pthread_mutex_lock(&console.lock);
		bool ready = console.state == READY;
		if (ready) {
			console.owner = NULL;
			console.state = IDLE;
		}
		pthread_mutex_unlock(&console.lock);
		if (ready)
			fw89_terminal_print(s, console.reply);
	}
#endif
	struct ui_term *t = s->term;
	ui_mtfield_tick(&t->f);
	if (!ui_test.hold && mt_tick(&t->m, ui_ms()))
		draw_line(s);
	flush(s);
}

const struct mt *ui_term_mt(fw89_screen *s) {
	return s->term ? &s->term->m : NULL;
}

void ui_term_insert(fw89_screen *s, const char *sym) {
	struct ui_term *t = s->term;
	if (mt_insert(&t->m, sym))
		draw_line(s);
}

void ui_term_build(fw89_screen *s) {
	struct ui_term *t = s->term;
	t->outbox = ui_box(s->bodyobj);
	lv_obj_set_size(t->outbox, UI_SCREEN_W, 0);
	int32_t text_w = UI_SCREEN_W - UI_SCROLLBAR;
	t->outlab = ui_label(t->outbox, UI_T_CAPTION, UI_C_TERMINAL_FOREGROUND, "");
	ui_label_wrap(t->outlab, 0);
	lv_obj_set_width(t->outlab, text_w);
	t->bar = ui_box(t->outbox);
	lv_obj_set_size(t->bar, UI_SCROLLBAR, LV_PCT(100));
	lv_obj_align(t->bar, LV_ALIGN_TOP_RIGHT, 0, 0);
	lv_obj_set_style_radius(t->bar, 2, 0);
	ui_set_bg(t->bar, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
	t->thumb = ui_box(t->bar);
	lv_obj_set_size(t->thumb, UI_SCROLLBAR, 8);
	lv_obj_set_style_radius(t->thumb, 2, 0);
	ui_set_bg(t->thumb, UI_C_SCROLLBAR_THUMB, LV_OPA_COVER);
	lv_obj_set_hidden(t->bar, true);

	t->inbox = ui_box(s->bodyobj);
	lv_obj_set_size(t->inbox, UI_SCREEN_W, lv_font_get_line_height(terminal_font(t->m.text, true)));
	ui_set_bg(t->inbox, UI_C_INPUT_BACKGROUND, LV_OPA_COVER);
	ui_mtfield_init(&t->f, t->inbox, 3);

	t->strip = ui_mtstrip_create(s->bodyobj);
	t->pending_draw = true;
	flush(s);
	draw_line(s);
}

void ui_term_free(fw89_screen *s) {
	struct ui_term *t = s->term;
	if (!t)
		return;
#ifdef FW89_DIAGNOSTICS
	if (console.owner == t)
		console.owner = NULL;
#endif
	for (unsigned i = 0; i < t->hist_n; i++)
		lv_free(t->hist[i]);
	lv_free(t->prompt);
	lv_free(t->out);
	lv_free(t);
	s->term = NULL;
}

/* --- fw89/ui.h: the terminal ---------------------------------------------------------------- */

void fw89_screen_set_terminal(fw89_screen *s, const struct fw89_terminal_definition *def) {
	s->body = UI_BODY_TERMINAL;
	if (!s->term) {
		struct ui_term *t = lv_malloc_zeroed(sizeof(*t));
		LV_ASSERT_MALLOC(t);
		mt_init(&t->m, "", MT_EN, LINE_CHARS, false);
		t->m.mode = MT_LOWER;
		t->m.autocase = false;
		t->out = lv_malloc(OUT_BYTES * 2 + 1);
		LV_ASSERT_MALLOC(t->out);
		t->out[0] = '\0';
		s->term = t;
	}
	s->term->submit = def->line_entered;
	s->term->complete = def->complete_word;
	ui_strset(&s->term->prompt, def->prompt);
}

void fw89_terminal_print(fw89_screen *s, const char *text) {
	if (!s->term || !text)
		return;
	append(s->term, text, strlen(text));
	trim(s->term);
	s->term->pending_draw = true;
	s->term->back = 0;
	ui_changed();
}

void fw89_terminal_clear(fw89_screen *s) {
	if (!s->term)
		return;
	s->term->len = 0;
	s->term->out[0] = '\0';
	s->term->pending_draw = true;
	s->term->back = 0;
	ui_changed();
}

int fw89_terminal_get_input(fw89_screen *s, unsigned *cursor, char *buf, size_t len) {
	if (!s || !s->term || !cursor || !buf || !len)
		return -EINVAL;
	if (strlen(s->term->m.text) >= len)
		return -ENOSPC;
	tx_utf8_copy(buf, len, s->term->m.text);
	*cursor = s->term->m.cur;
	return 0;
}

void fw89_terminal_set_input(fw89_screen *s, const char *text, unsigned cursor) {
	if (!s->term)
		return;
	struct ui_term *t = s->term;
	uint8_t mode = t->m.mode;
	mt_init(&t->m, text, t->m.lang, LINE_CHARS, false);
	t->m.mode = mode;
	t->m.autocase = false;
	t->m.cur = cursor < t->m.len ? cursor : t->m.len;
	draw_line(s);
}
