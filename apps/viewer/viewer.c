/* SPDX-License-Identifier: MIT */
/*
 * The viewer Files opens a file of no known type in (doc/ui/README.md, "Viewer"; D79): the file
 * as text when its first 4 KB are text (UTF-8, UTF-16 with a BOM, Windows-1251), otherwise as hex
 * rows. Only the lines on the screen are laid out, from a window of the file (tv.h), so a file of
 * any size opens at once and takes the same memory.
 */
#include <fw89/system/app.h>
#include <fw89/system/card.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/fw89.h>

#include "tv.h"

#define ROWS_MAX 40

enum mode {
	MODE_AUTO,
	MODE_TEXT,
	MODE_HEX,
};

/* The encodings the user can choose, in the menu's order. */
enum choice {
	CH_AUTO,
	CH_UTF8,
	CH_CP1251,
	CH_UTF16,
	CH_COUNT,
};

enum opt {
	OPT_MODE,
	OPT_ENCODING,
	OPT_START,
	OPT_END,
	OPT_OFFSET,
	OPT_WRAP, /* text only */
	OPT_SIZE,
	OPT_COLOR,
	OPT_CHAPTER,
	OPT_SEARCH,
	OPT_EDIT,
	OPT_UNDO,
	OPT_COUNT,
};

enum {
	KEY_WRAP = 1,
};

static const struct fw89_setting setting_keys[] = {
        {.id = KEY_WRAP, .type = FW89_SETTING_BOOL, .name = "wrap", .default_value = 1},
};
static const struct fw89_settings_definition settings_def = {
        .name = "viewer", .version = 1, .settings = setting_keys, .count = 1};

struct viewer {
	bool large, chapters, line_start;
	unsigned color;
	char query[128];
	uint64_t scan_at, match_at;
	int scan;
	struct edit *edit;
	uint8_t rows_of_options[OPT_COUNT]; /* enum opt of each row of the options sheet */
	fw89_screen *field; /* the editor of the file's text while it is open */
	char *next;         /* viewer_open()'s argument, until the changed text there is saved or dropped */
	fw89_app *app;
	fw89_screen *s;
	char path[512];
	int fd;
	int err;      /* opening or reading, a negative errno */
	bool away;    /* the file is closed until its card is back */
	bool changed; /* it came back with other contents: said once the viewer is in front */
	bool front;
	uint64_t size;
	time_t mtime;
	struct tv_win win;
	struct tv_detect det;
	uint8_t choice; /* enum choice */
	bool hex;
	struct tv_text text;
	struct tv_hex hx;
	bool spread; /* the characters of a hex row stand in every other cell */
	fw89_settings *settings; /* NULL: the choice lasts until the app closes */
	bool nowrap;
	int skip;   /* pixels scrolled to the right while lines don't wrap */
	int widest; /* of the lines on screen */
	/* What the screen shows: the first line's offset; snap: it is any offset, to be moved to the
	   start of its line (or row) at the next build. */
	uint64_t top;
	bool snap;
	unsigned rows;
	uint64_t starts[ROWS_MAX + 1]; /* of the lines on screen; starts[rows]: past the last */
	uint64_t last;                 /* the top of the last screen; valid while last_ok */
	bool last_ok;
	uint32_t took_ms; /* the last layout (a build or a scroll), for "fw89 viewer state" */
	fw89_element el[ROWS_MAX][3];
	char line[TV_LINE];
};

static struct viewer *viewer_of(fw89_app *app) {
	return fw89_app_data(app);
}

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static const char *const enc_names[] = {
        [TV_UTF8] = "UTF-8",
        [TV_CP1251] = "Windows-1251",
        [TV_UTF16LE] = "UTF-16LE",
        [TV_UTF16BE] = "UTF-16BE",
};

static enum tv_enc enc_of(const struct viewer *v) {
	switch (v->choice) {
		case CH_UTF8:
			return TV_UTF8;
		case CH_CP1251:
			return TV_CP1251;
		case CH_UTF16:
			return v->det.enc == TV_UTF16BE ? TV_UTF16BE : TV_UTF16LE;
		default:
			return (enum tv_enc)v->det.enc;
	}
}

static int measure(void *ctx, const char *utf8, size_t len) {
	struct viewer *v = ctx;
	return fw89_text_part_width(v->large ? FW89_TEXT_BODY : FW89_TEXT_CAPTION, utf8, len);
}

/* --- The file -------------------------------------------------------------------------------- */

static void close_file(struct viewer *v) {
	tv_win_close(&v->win);
	if (v->fd >= 0)
		close(v->fd);
	v->fd = -1;
}

/* Opens the file at path; v->err says how it went. */
static void load(struct viewer *v) {
	struct stat st;
	close_file(v);
	v->err = 0;
	v->size = 0;
	v->snap = true;
	v->last_ok = false;
	v->det = (struct tv_detect){.text = true};
	v->fd = fw89_file_open_read(v->path);
	if (v->fd < 0) /* a leftover on a read-only drive, or such a file itself (fs.h) */
		v->fd = open(v->path, O_RDONLY);
	if (v->fd < 0 || fstat(v->fd, &st) != 0) {
		v->err = -errno;
		close_file(v);
		return;
	}
	v->size = (uint64_t)st.st_size;
	v->mtime = st.st_mtime;
	if (tv_win_open(&v->win, v->fd, v->size)) {
		v->err = -ENOMEM;
		close_file(v);
		return;
	}
	size_t n = 0;
	const uint8_t *sample = tv_win_at(&v->win, 0, TV_SAMPLE, &n);
	if (!sample && v->win.err) {
		v->err = v->win.err;
		close_file(v);
		return;
	}
	n = n < TV_SAMPLE ? n : TV_SAMPLE;
	tv_detect(sample, n, v->size > n, &v->det);
}

static void from_start(struct viewer *v, enum mode mode) {
	v->choice = CH_AUTO;
	v->top = 0;
	v->skip = 0;
	v->hex = mode == MODE_HEX || (mode == MODE_AUTO && !v->det.text);
}

struct bookmark {
	uint64_t size, top;
	int64_t mtime;
	uint32_t key;
	uint8_t choice, large, color;
};
static void bookmark(struct viewer *v, bool save) {
	if (!v->path[0] || v->hex || v->err || v->away || !v->size)
		return;
	uint32_t key = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)v->path; *p; p++)
		key = (key ^ *p) * 16777619u;
	char path[128], name[24];
	snprintf(name, sizeof(name), "position%u", (unsigned)(key % 32));
	if (fw89_app_get_path(name, path, sizeof(path)))
		return;
	struct bookmark b = {0};
	int fd = fw89_file_open_read(path);
	bool have = false;
	if (fd >= 0) {
		have = read(fd, &b, sizeof(b)) == sizeof(b);
		close(fd);
	}
	if (save) {
		if (!v->top && !v->choice && !v->large && !v->color && (!have || b.key != key))
			return;
		struct bookmark now = {.size = v->size,
		        .mtime = v->mtime,
		        .key = key,
		        .top = v->top,
		        .choice = v->choice,
		        .large = v->large,
		        .color = v->color};
		if (!have || memcmp(&b, &now, sizeof(b)))
			fw89_file_replace(path, &now, sizeof(now));
	} else if (have && b.key == key && b.size == v->size && b.mtime == v->mtime &&
	           b.top < v->size && b.choice < CH_COUNT && b.color < 3) {
		v->top = b.top;
		v->choice = b.choice;
		v->large = b.large != 0;
		v->color = b.color;
	}
}
static void stop_scan(struct viewer *v) {
	if (v->scan > 0) {
		fw89_timer_stop(v->scan);
		v->scan = 0;
	}
}
static bool prefix(struct viewer *v, uint64_t at, const char *word) {
	size_t n = strlen(word);
	while (n) {
		size_t got;
		const uint8_t *p = tv_win_at(&v->win, at, 4, &got);
		if (!p)
			return false;
		uint32_t a, b;
		at += tv_decode(enc_of(v), p, got, &a);
		unsigned used = tv_decode(TV_UTF8, (const uint8_t *)word, n, &b);
		if (a != b)
			return false;
		word += used;
		n -= used;
	}
	return true;
}
static void scan_step(void *ctx) {
	struct viewer *v = ctx;
	if (v->away || v->err || !v->s) {
		stop_scan(v);
		return;
	}
	uint64_t end = v->scan_at + 4096;
	while (v->scan_at < v->size && v->scan_at < end) {
		size_t n;
		const uint8_t *p = tv_win_at(&v->win, v->scan_at, 4, &n);
		if (!p)
			break;
		uint32_t cp;
		unsigned len = tv_decode(enc_of(v), p, n, &cp);
		bool found = v->chapters ? (v->line_start && (prefix(v, v->scan_at, "Chapter ") ||
		                                                     prefix(v, v->scan_at, "CHAPTER ") ||
		                                                     prefix(v, v->scan_at, "Глава ") ||
		                                                     prefix(v, v->scan_at, "ГЛАВА ") ||
		                                                     prefix(v, v->scan_at, "# ")))
		                         : prefix(v, v->scan_at, v->query);
		if (found) {
			stop_scan(v);
			v->top = v->scan_at;
			v->match_at = v->scan_at;
			v->snap = true;
			v->skip = 0;
			fw89_screen_rebuild(v->s);
			return;
		}
		v->line_start = cp == '\n' || cp == '\r' || cp == '\f';
		v->scan_at += len;
	}
	if (v->scan_at >= v->size || v->win.err) {
		stop_scan(v);
		fw89_toast_show(fw89_tr(v->win.err ? "viewer.cant_read" : "extras.none"), FW89_ICON_INFO);
	}
}
static void scan(struct viewer *v, bool chapters) {
	stop_scan(v);
	v->chapters = chapters;
	v->line_start = false;
	v->scan_at = v->top;
	if (v->match_at >= v->top && v->match_at < v->starts[v->rows])
		v->scan_at = v->match_at;
	if (!chapters && v->scan_at == v->match_at) {
		size_t n;
		const uint8_t *p = tv_win_at(&v->win, v->scan_at, 4, &n);
		uint32_t cp;
		if (p)
			v->scan_at += tv_decode(enc_of(v), p, n, &cp);
	}
	v->scan = fw89_timer_start_repeating(v->app, 10, scan_step, v);
	if (v->scan <= 0)
		fw89_error_show(fw89_tr("tools.failed"));
}
static bool search_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct viewer *v = fw89_screen_data(s);
	if (!*text || strlen(text) >= sizeof(v->query) || v->away || v->err) {
		*why = fw89_tr("tools.failed");
		return false;
	}
	if (strcmp(v->query, text))
		v->match_at = UINT64_MAX;
	strcpy(v->query, text);
	scan(v, false);
	return true;
}

/* The editor speaks UTF-8. One input byte (LF) can become four bytes of UTF-16 CRLF.
   Keep the section and one I/O block in RAM regardless of the file size. */
#define EDIT_BLOCK 4096
enum edit_op {
	CHECK_TEXT,
	SAVE_TEXT,
	UNDO_TEXT
};

struct section {
	uint64_t begin, end, size;
	uint32_t hash;
};

struct edit {
	struct section current, undo_range;
	char undo[512], pending[512];
	uint32_t undo_hash;
	enum tv_enc enc;
	char newline[3], text[1024];
	size_t used, length, carry;
	uint8_t replacement[4096];

	enum edit_op op;
	int err; /* of writing, a negative errno; 0 when the file isn't the one that was read */
	int timer;
	fw89_screen *screen;
	fw89_file_update *output;
	int source, scratch;
	uint64_t at;
	uint32_t input_hash, output_hash, removed_hash;
	uint8_t block[EDIT_BLOCK + 8]; /* look ahead across a character or CRLF */
};

static uint32_t checksum(uint32_t hash, const uint8_t *p, size_t n) {
	while (n--)
		hash = (hash ^ *p++) * 16777619u;
	return hash;
}

static void discard_record(char *path) {
	if (*path)
		unlink(path);
	*path = 0;
}

static void end_progress(struct edit *e) {
	if (e->timer > 0) {
		fw89_timer_stop(e->timer);
		e->timer = 0;
		fw89_progress_dialog_close(e->screen);
	}
}

static void forget_next(struct viewer *v) {
	free(v->next);
	v->next = NULL;
}

static void stop_edit(struct viewer *v) {
	struct edit *e = v->edit;
	if (!e)
		return;
	if (e->timer > 0)
		forget_next(v);
	end_progress(e);
	if (e->output)
		fw89_file_update_cancel(e->output);
	e->output = NULL;
	if (e->source >= 0)
		close(e->source);
	if (e->scratch >= 0)
		close(e->scratch);
	e->source = e->scratch = -1;
	discard_record(e->pending);
}

static void forget_edit(struct viewer *v) {
	if (!v->edit)
		return;
	stop_edit(v);
	discard_record(v->edit->undo);
	free(v->edit);
	v->edit = NULL;
}

/* The previous undo record stays until the replacement has succeeded. Two names are enough, and
   one left by a power loss is written over. */
static bool new_record(struct edit *e) {
	for (unsigned i = 0; i < 2; i++) {
		if (fw89_app_get_large_path(i ? "undo1" : "undo0", e->pending, sizeof(e->pending)))
			break;
		if (!strcmp(e->pending, e->undo))
			continue;
		e->scratch = open(e->pending, O_CREAT | O_TRUNC | O_WRONLY, 0600);
		if (e->scratch >= 0)
			return true;
		e->err = -errno;
		break;
	}
	*e->pending = 0;
	return false;
}

static bool check_text(struct edit *e, size_t n, size_t *consumed) {
	size_t i = 0;
	if (!e->at) {
		i = tv_bom(e->enc, e->block, n);
		if (e->current.begin < i)
			e->current.begin = i;
		e->current.end = e->current.begin;
	}
	while (i < n && i < EDIT_BLOCK) {
		uint32_t cp;
		uint8_t check[4];
		const uint8_t *p = e->block + i;
		unsigned len = tv_decode(e->enc, p, n - i, &cp);
		if (!cp || tv_encode(e->enc, cp, check) != len || memcmp(check, p, len))
			return false;
		if (cp == '\r' || cp == '\n') {
			const char *nl = cp == '\n' ? "\n" : "\r";
			if (cp == '\r' && i + len < n) {
				uint32_t next;
				unsigned extra = tv_decode(e->enc, p + len, n - i - len, &next);
				if (next == '\n') {
					len += extra;
					nl = "\r\n";
				}
			}
			if (!*e->newline)
				strcpy(e->newline, nl);
			else if (strcmp(e->newline, nl))
				return false;
			cp = '\n';
		}
		/* Leave room to type even on a long line. */
		if (e->at + i == e->current.end && e->used < 768) {
			e->used += tv_encode(TV_UTF8, cp, (uint8_t *)e->text + e->used);
			e->current.end += len;
		}
		i += len;
	}
	*consumed = i;
	return true;
}

static bool emit(struct edit *e, const uint8_t *p, size_t n) {
	if (n && (e->err = fw89_file_update_write(e->output, p, n)))
		return false;
	e->output_hash = checksum(e->output_hash, p, n);
	return true;
}

/* Insert once at begin, even for an empty section at EOF. */
static bool splice_block(struct edit *e, size_t n) {
	const struct section *r = e->op == SAVE_TEXT ? &e->current : &e->undo_range;
	uint64_t end = e->at + n;
	size_t first = r->begin <= e->at ? 0 : r->begin < end ? r->begin - e->at : n;
	size_t last = r->end <= e->at ? 0 : r->end < end ? r->end - e->at : n;
	if (!emit(e, e->block, first))
		return false;
	if (r->begin >= e->at && (r->begin < end || end == r->size) &&
	        !emit(e, e->replacement, e->length))
		return false;
	if (e->op == SAVE_TEXT && last > first) {
		size_t count = last - first;
		ssize_t put = write(e->scratch, e->block + first, count);
		if (put != (ssize_t)count) {
			e->err = put < 0 ? -errno : -ENOSPC;
			return false;
		}
		e->removed_hash = checksum(e->removed_hash, e->block + first, count);
	}
	return emit(e, e->block + last, n - last);
}

static bool same_file(struct viewer *v) {
	struct stat st;
	return !v->away && !v->err && !stat(v->path, &st) && (uint64_t)st.st_size == v->size &&
	       st.st_mtime == v->mtime;
}

static bool edited(fw89_screen *s, const char *text, const char **why, void *context);

static bool finish_edit(struct viewer *v) {
	struct edit *e = v->edit;
	if (!same_file(v))
		return false;
	if (e->op == CHECK_TEXT) {
		if (e->current.end == e->current.begin && e->current.begin != v->size)
			return false;
		e->current.hash = e->input_hash;
		if (!*e->newline)
			strcpy(e->newline, "\n");
		e->text[e->used] = 0;
		struct fw89_editor_definition def = {
		        .title = fw89_tr(
		                e->current.end < v->size || v->top ? "extras.section" : "tools.edit"),
		        .text = e->text,
		        .max_characters = sizeof(e->text) - 1,
		        .done = edited};
		v->field = fw89_prose_push(v->app, &def, v);
		if (v->field)
			fw89_editor_go_to_start(v->field);
		return v->field;
	}
	const struct section *r = e->op == SAVE_TEXT ? &e->current : &e->undo_range;
	if (e->input_hash != r->hash)
		return false;
	if (e->scratch >= 0) {
		e->err = close(e->scratch) ? -errno : 0;
		e->scratch = -1;
		if (e->err)
			return false;
	}
	close_file(v);
	e->err = fw89_file_update_commit(e->output);
	e->output = NULL;
	load(v);
	if (e->err)
		return false;
	discard_record(e->undo);
	if (e->op == SAVE_TEXT) {
		strcpy(e->undo, e->pending);
		*e->pending = 0;
		e->undo_hash = e->removed_hash;
		e->undo_range = (struct section){.begin = r->begin,
		        .end = r->begin + e->length,
		        .size = r->size - (r->end - r->begin) + e->length,
		        .hash = e->output_hash};
	}
	if (v->top >= v->size)
		v->top = 0;
	v->match_at = UINT64_MAX;
	return true;
}

/* Run a bounded amount of work before returning to the UI. */
static bool edit_step(struct viewer *v) {
	struct edit *e = v->edit;
	size_t limit = e->op == CHECK_TEXT ? sizeof(e->block) : EDIT_BLOCK;
	uint64_t left = v->size - e->at;
	size_t n = left < limit ? (size_t)left : limit;
	for (size_t got = e->carry; got < n;) {
		ssize_t len = read(e->source, e->block + got, n - got);
		if (len < 0 && errno == EINTR)
			continue;
		if (len <= 0)
			goto fail;
		got += len;
	}
	if (e->op == CHECK_TEXT) {
		size_t available = n;
		if (!check_text(e, available, &n))
			goto fail;
		e->carry = available - n;
	} else if (!splice_block(e, n)) {
		goto fail;
	}
	e->input_hash = checksum(e->input_hash, e->block, n);
	e->at += n;
	if (e->carry)
		memmove(e->block, e->block + n, e->carry);
	if (e->at < v->size) {
		fw89_progress_update(e->screen, fw89_path_file_name(v->path), NULL, e->at * 100 / v->size, NULL);
		return true;
	}
	close(e->source);
	e->source = -1;
	end_progress(e);
	if (finish_edit(v))
		return true;
fail:
	stop_edit(v);
	return false;
}

static void open_next(struct viewer *v);

/* Why the file wasn't saved. */
static const char *cant_save(const struct viewer *v) {
	bool card = fw89_path_is_within(v->path, FW89_FOLDER_CARD);
	const char *missing = card ? fw89_card_missing(false, NULL) : NULL;
	int err = v->edit ? v->edit->err : 0;
	if (missing)
		return missing;
	return fw89_tr(err == -ENOSPC          ? (card ? "files.err_card_full" : "files.err_phone_full")
	               : err == -EROFS && card ? "files.err_readonly"
	                                       : "extras.cant_save");
}

static void edit_tick(void *ctx) {
	struct viewer *v = ctx;
	struct edit *e = v->edit;
	if (!edit_step(v)) {
		forget_next(v);
		fw89_error_show(e->op == CHECK_TEXT ? fw89_tr("extras.cant_edit") : cant_save(v));
	} else if (e->timer <= 0 && e->op == SAVE_TEXT && v->next)
		open_next(v);
	else if (e->timer <= 0 && e->op == SAVE_TEXT)
		fw89_screen_pop(e->screen);
	else if (e->timer <= 0 && e->op == UNDO_TEXT)
		fw89_screen_rebuild(v->s);
}

static void cancel_edit(fw89_screen *s) {
	stop_edit(fw89_screen_data(s));
}

static bool start_edit(struct viewer *v, fw89_screen *s, enum edit_op op) {
	struct edit *e = v->edit;
	if (e->timer > 0 || !same_file(v))
		return false;
	e->op = op;
	e->err = 0;
	e->screen = s;
	e->at = e->carry = 0;
	e->input_hash = e->output_hash = e->removed_hash = 2166136261u;
	e->source = open(v->path, O_RDONLY);
	if (e->source < 0)
		return false;
	if (op != CHECK_TEXT) {
		char path[sizeof(v->path) + 4];
		struct stat st;
		snprintf(path, sizeof(path), "%s.tmp", v->path);
		if (stat(path, &st) == 0 || errno != ENOENT || (op == SAVE_TEXT && !new_record(e)))
			goto fail;
		if ((e->err = fw89_file_update_begin(v->path, &e->output)))
			goto fail;
	}
	if (v->size <= EDIT_BLOCK)
		return edit_step(v);
	e->timer = fw89_timer_start_repeating(v->app, 1, edit_tick, v);
	if (e->timer <= 0)
		goto fail;
	fw89_progress_dialog_show(s, FW89_ICON_FILE_TEXT,
	        fw89_tr(op == UNDO_TEXT ? "extras.undo" : "tools.edit"), cancel_edit);
	return true;
fail:
	stop_edit(v);
	return false;
}

static bool edited(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct viewer *v = fw89_screen_data(s);
	struct edit *e = v->edit;
	*why = fw89_tr("extras.cant_save");
	if (!e || e->timer > 0 || e->current.size != v->size)
		return false;
	if (!strcmp(e->text, text))
		return true;
	size_t n = strlen(text);
	if (n >= sizeof(e->text))
		return false;
	e->length = 0;
	while (n) {
		uint32_t cp;
		unsigned len = tv_decode(TV_UTF8, (const uint8_t *)text, n, &cp);
		text += len;
		n -= len;
		if (cp == '\n') {
			for (const char *p = e->newline; *p; p++)
				e->length += tv_encode(e->enc, *p, e->replacement + e->length);
		} else {
			size_t written = tv_encode(e->enc, cp, e->replacement + e->length);
			if (!written) {
				*why = fw89_tr("extras.loss");
				return false;
			}
			e->length += written;
		}
	}
	if (!start_edit(v, s, SAVE_TEXT)) {
		*why = cant_save(v);
		return false;
	}
	/* Keep the draft open until commit. Cancel and I/O errors leave it editable. */
	*why = NULL;
	return e->timer <= 0;
}

static bool begin_edit(struct viewer *v) {
	if (v->away || v->err || v->hex)
		return false;
	struct edit *e = v->edit;
	if (!e) {
		v->edit = e = calloc(1, sizeof(*e));
		if (!e)
			return false;
		e->source = e->scratch = -1;
	}
	if (e->timer > 0)
		return false;
	e->current = (struct section){.begin = v->top, .size = v->size};
	e->enc = enc_of(v);
	e->used = 0;
	*e->newline = 0;
	return start_edit(v, v->s, CHECK_TEXT);
}

static bool can_undo(const struct viewer *v) {
	return v->edit && *v->edit->undo;
}

static void undo_edit(struct viewer *v) {
	struct edit *e = v->edit;
	if (!can_undo(v))
		return;
	e->err = 0;
	if (e->timer > 0 || e->undo_range.size != v->size)
		goto fail;
	int fd = open(e->undo, O_RDONLY);
	if (fd < 0)
		goto fail;
	struct stat st;
	ssize_t n = read(fd, e->replacement, sizeof(e->replacement));
	bool valid = n >= 0 && !fstat(fd, &st) && st.st_size == n &&
	             checksum(2166136261u, e->replacement, n) == e->undo_hash;
	close(fd);
	if (!valid)
		goto fail;
	e->length = n;
	if (!start_edit(v, v->s, UNDO_TEXT))
		goto fail;
	if (e->timer <= 0)
		fw89_screen_rebuild(v->s);
	return;
fail:
	fw89_error_show(cant_save(v));
}

static void open_file(struct viewer *v, const char *path, enum mode mode) {
	bookmark(v, true);
	stop_scan(v);
	forget_edit(v);
	v->large = false;
	v->color = 0;
	v->match_at = UINT64_MAX;
	snprintf(v->path, sizeof(v->path), "%s", path);
	v->away = v->changed = false;
	load(v);
	from_start(v, mode);
	bookmark(v, false);
}

static void say_changed(void *ctx) {
	struct viewer *v = ctx;
	if (v->changed && v->front)
		fw89_toast_show(fw89_tr("viewer.changed"), FW89_ICON_INFO | FW89_ICON_FILL);
	if (v->front)
		v->changed = false;
}

/* An open file would keep the card from a PC. It opens again where it was once the card is back;
   a file with other contents from its start. */
static void on_card(const struct fw89_event *ev, void *ctx) {
	struct viewer *v = ctx;
	if (ev->data.card.state != FW89_CARD_MOUNTED) {
		if (v->fd < 0 || !fw89_path_is_within(v->path, FW89_FOLDER_CARD))
			return;
		stop_edit(v);
		close_file(v);
		v->away = true;
	} else if (v->away) {
		uint64_t size = v->size;
		time_t mtime = v->mtime;
		v->away = false;
		load(v);
		if (!v->err && (v->size != size || v->mtime != mtime)) {
			from_start(v, v->hex ? MODE_HEX : MODE_AUTO);
			v->changed = true;
			say_changed(v);
		}
	} else {
		return;
	}
	if (v->s)
		fw89_screen_rebuild(v->s);
}

/* --- The screen ------------------------------------------------------------------------------ */

static uint64_t hex_last(const struct viewer *v) {
	uint64_t rows = (v->size + v->hx.bytes - 1) / v->hx.bytes;
	return rows > v->rows ? (rows - v->rows) * v->hx.bytes : 0;
}

static uint64_t last_top(struct viewer *v) {
	if (!v->last_ok) {
		v->last = v->hex ? hex_last(v) : tv_back(&v->text, v->size, v->rows);
		v->last_ok = true;
	}
	return v->last;
}

/* Moves top to the start of its line or row, no further than the last screen's. */
static void snap_top(struct viewer *v) {
	uint64_t last = last_top(v);
	if (v->hex)
		v->top -= v->top % v->hx.bytes;
	else
		v->top = tv_line_of(&v->text, v->top);
	if (v->top > last)
		v->top = last;
	v->snap = false;
}

static void set_pill(struct viewer *v) {
	char pill[8];
	uint64_t shown = v->starts[v->rows];
	unsigned pct = v->size ? (unsigned)((shown >= v->size ? v->size : shown) * 100 / v->size) : 100;
	snprintf(pill, sizeof(pill), "%u%%", pct);
	fw89_screen_set_title_badge(v->s, pill);
}

/* " abc" to " a b c ": the caption's "W" and "@" are wider than a cell. */
static void spread(char *chars) {
	for (size_t i = strlen(chars); i-- > 1;) {
		chars[2 * i] = ' ';
		chars[2 * i - 1] = chars[i];
	}
}

/* Lays out the lines from top and puts them in the elements; false after a read error. */
static bool render(struct viewer *v) {
	uint64_t p = v->top;
	v->widest = 0;
	for (unsigned r = 0; r < v->rows; r++) {
		v->starts[r] = p;
		if (v->hex) {
			char offs[17], hex[49], chars[34] = {0};
			size_t got = 0;
			const uint8_t *b = p < v->size ? tv_win_at(&v->win, p, v->hx.bytes, &got) : NULL;
			if (b) {
				tv_hex_row(&v->hx, p, b, got < v->hx.bytes ? got : v->hx.bytes, offs, hex, chars);
				if (v->spread)
					spread(chars);
				p += got < v->hx.bytes ? got : v->hx.bytes;
			} else {
				offs[0] = hex[0] = chars[0] = '\0';
			}
			fw89_element_set_text(v->s, v->el[r][0], offs);
			fw89_element_set_text(v->s, v->el[r][1], hex);
			fw89_element_set_text(v->s, v->el[r][2], chars);
		} else {
			v->line[0] = '\0';
			if (p < v->size) {
				p = tv_line(&v->text, p, v->line);
				if (v->text.line_w > v->widest)
					v->widest = v->text.line_w;
			}
			fw89_element_set_text(v->s, v->el[r][0], v->line);
		}
	}
	v->starts[v->rows] = p;
	if (v->win.err) {
		v->err = v->win.err;
		return false;
	}
	set_pill(v);
	return true;
}

static void view_build(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	v->field = NULL;
	fw89_title_data(s, fw89_path_file_name(v->path));
	if (v->away) {
		const char *hint, *why = fw89_card_missing(false, &hint);
		fw89_screen_set_empty_message(s, FW89_ICON_SIM_CARD, why ? why : fw89_tr("files.no_card"), hint);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (v->err) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE, fw89_tr(v->fd < 0 ? "viewer.cant_open" : "viewer.cant_read"),
		        v->err == -ENOENT ? fw89_tr("files.err_gone") : NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (!v->size) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE_TEXT, fw89_tr("viewer.empty"), NULL);
		fw89_screen_set_softkeys(s,
		        v->hex ? NULL : fw89_tr(can_undo(v) ? "extras.undo" : "tools.edit"),
		        FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	size_t got;
	if (!tv_win_at(&v->win, v->top < v->size ? v->top : 0, 1, &got)) {
		v->err = v->win.err ? v->win.err : -EIO;
		view_build(s);
		return;
	}
	uint32_t t0 = now_ms();
	int style = v->hex ? FW89_TEXT_MONOSPACE : v->large ? FW89_TEXT_BODY : FW89_TEXT_CAPTION, w, h;
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_0);
	fw89_panel_get_inner_size(s, &w, &h);
	unsigned rows = (unsigned)(h / fw89_text_line_height(style));
	v->rows = rows < 1 ? 1 : rows > ROWS_MAX ? ROWS_MAX : rows;
	if (v->hex) {
		int cell = fw89_text_part_width(FW89_TEXT_MONOSPACE, "0", 1);
		unsigned cols = (unsigned)(w / (cell > 0 ? cell : 1));
		tv_hex_layout(&v->hx, v->size, cols);
		v->spread = tv_hex_cells(&v->hx) + v->hx.bytes <= cols;
	} else {
		/* A pixel to spare: a label applies kerning, the layout adds single glyphs. */
		tv_text_init(&v->text, &v->win, enc_of(v), w - 1, measure, v);
		v->text.nowrap = v->nowrap;
		v->text.skip = v->skip;
	}
	v->last_ok = false;
	if (v->snap)
		snap_top(v);
	for (unsigned r = 0; r < v->rows; r++) {
		if (v->hex) {
			fw89_element row = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_0);
			v->el[r][0] = fw89_panel_add_text(s, row, 0, style, FW89_COLOR_TEXT_HINT, "");
			v->el[r][1] = fw89_panel_add_text(s, row, 0, style, FW89_COLOR_TEXT, "");
			v->el[r][2] = fw89_panel_add_text(s, row, 0, style, FW89_COLOR_TEXT_SECONDARY, "");
		} else {
			v->el[r][0] = fw89_panel_add_text(s, root, 0, style,
			        v->color == 1   ? FW89_COLOR_ACCENT
			        : v->color == 2 ? FW89_COLOR_TEXT_SECONDARY
			                        : FW89_COLOR_TEXT,
			        "");
		}
	}
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
	render(v);
	v->took_ms = now_ms() - t0;
}

static void redraw(struct viewer *v) {
	if (!render(v))
		fw89_screen_rebuild(v->s);
}

static void scroll_sideways(struct viewer *v, bool right) {
	int step = v->text.width / 3;
	int skip = right ? (v->widest > v->skip + v->text.width ? v->skip + step : v->skip)
	                 : (v->skip > step ? v->skip - step : 0);
	if (skip == v->skip)
		return;
	v->skip = v->text.skip = skip;
	redraw(v);
}

/* Up and Down: a line. Left and Right: a page. */
static void scroll(struct viewer *v, int role) {
	uint32_t t0 = now_ms();
	uint64_t top = v->top, last = last_top(v);
	switch (role) {
		case FW89_KEY_ROLE_DOWN:
			if (top < last)
				top = v->starts[1];
			break;
		case FW89_KEY_ROLE_RIGHT:
			top = v->starts[v->rows] < last ? v->starts[v->rows] : last;
			break;
		case FW89_KEY_ROLE_UP:
			if (v->hex)
				top = top >= v->hx.bytes ? top - v->hx.bytes : 0;
			else
				top = tv_back(&v->text, top, 1);
			break;
		default:
			if (v->hex)
				top = top >= (uint64_t)v->rows * v->hx.bytes ? top - (uint64_t)v->rows * v->hx.bytes
				                                             : 0;
			else
				top = tv_back(&v->text, top, v->rows);
			break;
	}
	if (top == v->top)
		return;
	v->top = top;
	redraw(v);
	v->took_ms = now_ms() - t0;
}

/* --- Options --------------------------------------------------------------------------------- */

static void encoding_label(const struct viewer *v, unsigned choice, char *buf, size_t len) {
	if (choice == CH_AUTO)
		snprintf(buf, len, "%s (%s)", fw89_tr("viewer.auto"),
		        v->det.text ? enc_names[v->det.enc] : enc_names[TV_UTF8]);
	else if (choice == CH_UTF16)
		snprintf(buf, len, "UTF-16");
	else
		snprintf(buf, len, "%s", enc_names[choice == CH_UTF8 ? TV_UTF8 : TV_CP1251]);
}

static void encoding_chosen(fw89_screen *s, int index) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (index < 0 || index >= CH_COUNT)
		return;
	v->choice = (uint8_t)index;
	v->hex = false;
	v->snap = true;
	fw89_screen_rebuild(s);
}

/* "1234", "0x4d2" or "4d2" (hex digits), "50%". */
static bool parse_offset(const struct viewer *v, const char *text, uint64_t *off) {
	const char *p = text;
	uint64_t n = 0;
	bool hex = false, any = false;
	while (*p == ' ')
		p++;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		hex = true;
		p += 2;
	}
	for (const char *q = p; *q && *q != '%' && *q != ' '; q++)
		if ((*q >= 'a' && *q <= 'f') || (*q >= 'A' && *q <= 'F'))
			hex = true;
	for (; *p && *p != '%' && *p != ' '; p++) {
		int d = *p >= '0' && *p <= '9'   ? *p - '0'
		        : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10
		        : *p >= 'A' && *p <= 'F' ? *p - 'A' + 10
		                                 : -1;
		if (d < 0 || d >= (hex ? 16 : 10) || n > (UINT64_MAX >> 4))
			return false;
		n = n * (hex ? 16 : 10) + (uint64_t)d;
		any = true;
	}
	if (*p == '%') {
		if (hex || n > 100)
			return false;
		n = v->size * n / 100;
		p++;
	}
	while (*p == ' ')
		p++;
	*off = n;
	return any && !*p;
}

static bool offset_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct viewer *v = fw89_screen_data(s);
	uint64_t off;
	if (!parse_offset(v, text, &off)) {
		*why = fw89_tr("viewer.bad_offset");
		return false;
	}
	v->top = off < v->size ? off : v->size - 1;
	v->snap = true;
	return true;
}

static void option_chosen(fw89_screen *s, int index) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	switch (index) {
		case OPT_EDIT:
			if (!begin_edit(v))
				fw89_error_show(fw89_tr("extras.cant_edit"));
			break;
		case OPT_UNDO:
			undo_edit(v);
			break;
		case OPT_SEARCH: {
			struct fw89_editor_definition ed = {.title = fw89_tr("extras.search"),
			        .text = v->query,
			        .max_characters = 31,
			        .done = search_done};
			fw89_editor_push(v->app, &ed, v);
			break;
		}
		case OPT_CHAPTER:
			scan(v, true);
			break;
		case OPT_SIZE:
			v->large = !v->large;
			v->snap = true;
			v->skip = 0;
			fw89_screen_rebuild(s);
			break;
		case OPT_COLOR:
			v->color = (v->color + 1) % 3;
			fw89_screen_rebuild(s);
			break;
		case OPT_MODE:
			v->hex = !v->hex;
			v->snap = true;
			fw89_screen_rebuild(s);
			break;
		case OPT_ENCODING: {
			char labels[CH_COUNT][40];
			const char *items[CH_COUNT];
			for (unsigned i = 0; i < CH_COUNT; i++) {
				encoding_label(v, i, labels[i], sizeof(labels[i]));
				items[i] = labels[i];
			}
			fw89_sheet(s, fw89_tr("viewer.encoding"), items, CH_COUNT, v->choice, encoding_chosen);
			break;
		}
		case OPT_START:
			v->top = 0;
			v->snap = true;
			fw89_screen_rebuild(s);
			break;
		case OPT_END:
			v->top = v->size;
			v->snap = true;
			fw89_screen_rebuild(s);
			break;
		case OPT_OFFSET: {
			struct fw89_editor_definition def = {.title = fw89_tr("viewer.go_offset"),
			        .text = "",
			        .extension = "",
			        .max_characters = 20,
			        .done = offset_done};
			fw89_editor_push(v->app, &def, v);
			break;
		}
		case OPT_WRAP:
			v->nowrap = !v->nowrap;
			v->skip = 0;
			v->snap = true;
			if (v->settings)
				fw89_settings_set_bool(v->settings, KEY_WRAP, !v->nowrap);
			fw89_screen_rebuild(s);
			break;
		default:
			break;
	}
}

static void row_chosen(fw89_screen *s, int index) {
	if (index >= 0)
		option_chosen(s, viewer_of(fw89_screen_app(s))->rows_of_options[index]);
}

/* The sheet's title names the encoding the text is shown in: "Options · UTF-8". */
static void options(struct viewer *v) {
	/* Up is for wrapping and Up twice for offsets. */
	static const uint8_t text[] = {OPT_MODE, OPT_ENCODING, OPT_START, OPT_END, OPT_SIZE, OPT_COLOR,
	        OPT_CHAPTER, OPT_SEARCH, OPT_EDIT, OPT_UNDO, OPT_OFFSET, OPT_WRAP};
	static const uint8_t hex[] = {OPT_MODE, OPT_ENCODING, OPT_START, OPT_END, OPT_OFFSET};
	char title[64];
	const char *items[OPT_COUNT], *rows[OPT_COUNT];
	if (v->hex)
		snprintf(title, sizeof(title), "%s", fw89_tr("ui.options"));
	else
		snprintf(title, sizeof(title), "%s · %s", fw89_tr("ui.options"), enc_names[enc_of(v)]);
	items[OPT_SIZE] = fw89_tr(v->large ? "extras.small" : "extras.large");
	items[OPT_COLOR] = fw89_tr("extras.color");
	items[OPT_CHAPTER] = fw89_tr("extras.chapter");
	items[OPT_SEARCH] = fw89_tr("extras.search");
	items[OPT_EDIT] = fw89_tr("tools.edit");
	items[OPT_UNDO] = fw89_tr("extras.undo");
	items[OPT_MODE] = fw89_tr(v->hex ? "viewer.show_text" : "viewer.show_hex");
	items[OPT_ENCODING] = fw89_tr("viewer.encoding");
	items[OPT_START] = fw89_tr("viewer.go_start");
	items[OPT_END] = fw89_tr("viewer.go_end");
	items[OPT_OFFSET] = fw89_tr("viewer.go_offset");
	items[OPT_WRAP] = fw89_tr(v->nowrap ? "ui.wrap_lines" : "ui.no_wrap");
	const uint8_t *order = v->hex ? hex : text;
	unsigned n = 0, count = v->hex ? sizeof(hex) : sizeof(text);
	for (unsigned i = 0; i < count; i++) {
		if (order[i] == OPT_UNDO && !can_undo(v))
			continue;
		v->rows_of_options[n] = order[i];
		rows[n++] = items[order[i]];
	}
	fw89_sheet(v->s, title, rows, n, 0, row_chosen);
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v->edit && v->edit->timer)
		return true;
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	stop_scan(v);
	if (v->away || v->err)
		return false;
	if (!v->size) {
		if (!v->hex && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
			if (can_undo(v))
				undo_edit(v);
			else if (!begin_edit(v))
				fw89_error_show(fw89_tr("extras.cant_edit"));
			return true;
		}
		return false;
	}
	int digit = fw89_key_digit(k);
	if (digit == 3 || digit == 9) {
		scroll(v, digit == 3 ? FW89_KEY_ROLE_LEFT : FW89_KEY_ROLE_RIGHT);
		return true;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (k->type == FW89_KEY_PRESS)
				options(v);
			return true;
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_RIGHT:
			if (v->nowrap && !v->hex) {
				scroll_sideways(v, k->role == FW89_KEY_ROLE_RIGHT);
				return true;
			}
			/* fall through */
		case FW89_KEY_ROLE_UP:
		case FW89_KEY_ROLE_DOWN:
			scroll(v, k->role);
			return true;
		default:
			return false;
	}
}

static const char *view_where(fw89_screen *s) {
	return fw89_path_file_name(viewer_of(fw89_screen_app(s))->path);
}

static void view_destroy(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v->s == s)
		v->s = NULL;
}

static const struct fw89_screen_definition view_def = {.id = "viewer",
        .build = view_build,
        .key = view_key,
        .destroy = view_destroy,
        .switcher_subtitle = view_where};

/* --- The app --------------------------------------------------------------------------------- */

static int viewer_create(fw89_app *app) {
	struct viewer *v = calloc(1, sizeof(*v));
	if (!v)
		return -ENOMEM;
	v->app = app;
	v->fd = -1;
	v->err = -ENOENT;
	v->front = true;
	fw89_settings_open(&settings_def, &v->settings);
	bool wrap = true;
	if (v->settings)
		fw89_settings_get_bool(v->settings, KEY_WRAP, &wrap);
	v->nowrap = !wrap;
	fw89_app_set_data(app, v);
	v->s = fw89_screen_push(app, &view_def, NULL);
	if (!v->s || fw89_event_subscribe(app, FW89_EVENT_CARD, on_card, v) < 0)
		return -ENOMEM;
	return 0;
}

static void viewer_pause(fw89_app *app) {
	bookmark(viewer_of(app), true);
	stop_edit(viewer_of(app));
	stop_scan(viewer_of(app));
	viewer_of(app)->front = false;
}

/* From a timer: when Files brings the viewer back with another file, viewer_open comes first. */
static void viewer_resume(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	v->front = true;
	if (v->changed)
		fw89_timer_start_once(app, 0, say_changed, v);
}

/* PATH, "text:PATH", "hex:PATH", or "edit:PATH": as text, with the editor open. */
static const char *parse_arg(const char *arg, enum mode *mode, bool *edit) {
	*mode = MODE_AUTO;
	*edit = !strncmp(arg, "edit:", 5);
	if (*edit || !strncmp(arg, "text:", 5)) {
		*mode = MODE_TEXT;
		arg += 5;
	} else if (!strncmp(arg, "hex:", 4)) {
		*mode = MODE_HEX;
		arg += 4;
	}
	return arg[0] == '/' ? arg : NULL;
}

/* Closes what is open over the file before it. */
static void open_arg(struct viewer *v, const char *arg) {
	enum mode mode;
	bool edit;
	const char *path = parse_arg(arg, &mode, &edit);
	fw89_screen_pop_to(v->s);
	v->field = NULL;
	open_file(v, path, mode);
	fw89_screen_rebuild(v->s);
	if (edit && !begin_edit(v))
		fw89_error_show(fw89_tr("extras.cant_edit"));
}

static void open_next(struct viewer *v) {
	char *arg = v->next;
	v->next = NULL;
	open_arg(v, arg);
	free(arg);
}

/* What is typed in the open editor, or NULL. The block is free while nothing is read or saved. */
static const char *typed(struct viewer *v) {
	char *text = (char *)v->edit->block;
	return fw89_editor_get_text(v->field, text, sizeof(v->edit->text)) ? NULL : text;
}

/* Of the text that another file waits for. A text that can't be saved stays in its editor. */
static void next_chosen(fw89_screen *s, int index) {
	struct viewer *v = fw89_screen_data(s);
	if (index == 1) {
		open_next(v);
		return;
	}
	if (index == 0) {
		const char *why = fw89_tr("extras.cant_save"), *text = typed(v);
		if (text && edited(s, text, &why, NULL)) {
			open_next(v);
			return;
		}
		if (!why) /* edit_tick() goes on with it */
			return;
		fw89_error_show(why);
	}
	forget_next(v);
}

static void viewer_open(fw89_app *app, const char *arg) {
	struct viewer *v = viewer_of(app);
	enum mode mode;
	bool edit;
	if (!arg || !v->s || !parse_arg(arg, &mode, &edit))
		return;
	stop_edit(v);
	if (v->field && !fw89_screen_pop_to(v->field)) {
		const char *text = typed(v);
		if (!text || strcmp(text, v->edit->text)) {
			const char *items[] = {fw89_tr("files.save"), fw89_tr("contacts.discard_ok")};
			forget_next(v);
			v->next = strdup(arg);
			if (v->next)
				fw89_sheet(v->field, fw89_tr("files.tag_save"), items, 2, 0, next_chosen);
			else
				fw89_error_show(fw89_tr("ui.no_memory"));
			return;
		}
	}
	open_arg(v, arg);
}

static void viewer_destroy(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	if (!v)
		return;
	bookmark(v, true);
	forget_edit(v);
	forget_next(v);
	close_file(v);
	if (v->settings)
		fw89_settings_close(v->settings);
	free(v);
}

/* fw89 viewer open [text:|hex:|edit:]PATH: as Files opens it; fw89 viewer state: what it shows. */
static int viewer_command(fw89_app *app, int argc, char *argv[]) {
	struct viewer *v = viewer_of(app);
	if (argc == 2 && !strcmp(argv[0], "open")) {
		viewer_open(app, argv[1]);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "state")) {
		printf("viewer: %s %s %s detected %s size %llu top %llu rows %u bytes %u err %d ms %u\n",
		        fw89_path_file_name(v->path), v->hex ? "hex" : "text", enc_names[enc_of(v)],
		        v->det.text ? "text" : "binary", (unsigned long long)v->size,
		        (unsigned long long)v->top, v->rows, v->hex ? v->hx.bytes : 0, v->err,
		        (unsigned)v->took_ms);
		return 0;
	}
	return -1;
}

const struct fw89_app_definition fw89_app_viewer = {.id = "viewer",
        .name = "viewer.name",
        .status_line = "viewer.status",
        .icon = FW89_ICON_FILE_TEXT,
        .create = viewer_create,
        .resume = viewer_resume,
        .pause = viewer_pause,
        .destroy = viewer_destroy,
        .open = viewer_open,
        .hidden_in_menu = true,
        .console_command = viewer_command};
