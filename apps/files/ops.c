/* SPDX-License-Identifier: MIT */
/*
 * What the options do (doc/ui/README.md, "file-options", "copy-to", "progress", "delete",
 * "rename", "new-folder", "file-info"): the destination picker, copy, move and delete on the
 * operation thread behind the progress dialog, rename and new folder with the multi-tap editor,
 * and the info screen.
 */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/ui.h>
#include <fw89/system/program.h>
#include <fw89/clock.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/bluetooth.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>
#include <fw89/system/update.h>

#include "install.h"
#include <fw89/system/attributes.h>

/* Below the UI (100) and mediad (90): copying never delays a key or a scan step. */
#define OP_PRIORITY 80
#define POLL_MS     150

static struct files_folder *folder_of(fw89_screen *s) {
	return fw89_screen_data(s);
}

static struct files_entry *focused(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	unsigned i = files_focus(s);
	return i < d->n ? &d->e[i] : NULL;
}

static void path_of(char *buf, size_t len, const char *dir, const char *name) {
	if (snprintf(buf, len, "%s/%s", dir, name) >= (int)len)
		buf[0] = '\0';
}
static void entry_path(char *buf, size_t len, const struct files_folder *d, const char *name) {
	path_of(buf, len, d->path, name);
}

/* key, a text with "{i}" and "{n}" */
static const char *of_n(char *buf, size_t len, const char *key, uint32_t i, uint32_t n) {
	char a[12], b[12], tmp[160];
	snprintf(a, sizeof(a), "%u", (unsigned)i);
	snprintf(b, sizeof(b), "%u", (unsigned)n);
	files_subst(tmp, sizeof(tmp), key, "i", a);
	const char *at = strstr(tmp, "{n}");
	if (!at)
		snprintf(buf, len, "%s", tmp);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - tmp), tmp, b, at + 3);
	return buf;
}

/* The drive to blame for an error: the card when it was involved and is gone. */
static int err_drive(const char *src, const char *dst) {
	if ((files_drive_of(src) == DRIVE_CARD || (dst && files_drive_of(dst) == DRIVE_CARD)) &&
	        !files_drive_ready(DRIVE_CARD))
		return DRIVE_CARD;
	return files_drive_of(dst ? dst : src);
}

/* --- Running an operation ------------------------------------------------------------------- */

static fw89_screen *pick_over(fw89_screen *s);

static const char *op_title(int kind) {
	return fw89_tr(kind == FOP_COPY   ? "files.copying"
	               : kind == FOP_MOVE ? "files.moving"
	                                  : "files.deleting");
}

static void op_show(struct files *f) {
	struct fop_progress p;
	char counts[48], done[24], total[24], bytes[56];
	fop_get(f->op.op, &p);
	uint32_t i = p.index ? p.index : 1;
	unsigned pct;
	if (f->op.kind == FOP_DELETE)
		pct = p.files ? (unsigned)((uint64_t)(p.index ? p.index - 1 : 0) * 100 / p.files) : 0;
	else
		pct = p.total ? (unsigned)(p.done * 100 / p.total) : 0;
	fw89_format_size(done, sizeof(done), p.done);
	fw89_format_size(total, sizeof(total), p.total);
	snprintf(bytes, sizeof(bytes), "%s / %s", done, total);
	fw89_progress_update(f->op.screen, p.item[0] ? p.item : "…",
	        of_n(counts, sizeof(counts), "files.of", i > p.files ? p.files : i, p.files), pct,
	        bytes);
}

static void add_line(char *text, size_t len, const char *line) {
	size_t n = strlen(text);
	snprintf(text + n, len - n, "%s%s", n ? "\n" : "", line);
}

static const char *op_cant(int kind) {
	return kind == FOP_COPY   ? "files.cant_copy"
	       : kind == FOP_MOVE ? "files.cant_move"
	                          : "files.cant_delete";
}

/* What a part of several entries came to: how many are done, and what the first that isn't says. */
static void show_part(const struct files_op *o, const struct fop_progress *p) {
	char text[900] = "", line[400], why[96];
	int err = p->err, drive = err_drive(o->src, o->dst[0] ? o->dst : NULL);
	if (err == -ECANCELED && !p->items_done && !p->copied && !p->partial && !p->old_left[0]) {
		fw89_toast_show(fw89_tr("files.stopped"), FW89_ICON_X);
		return;
	}
	bool marked = false;
	for (unsigned i = 0; i < o->list->n; i++)
		marked |= o->list->items[i].err && o->list->items[i].err != -ENOENT;
	marked &= !o->list->clipboard && files_drive_ready(files_drive_of(o->src));
	of_n(line, sizeof(line), "files.part_items", p->items_done, o->list->n);
	if (marked)
		snprintf(line + strlen(line), sizeof(line) - strlen(line), " %s",
		        fw89_tr("files.still_marked"));
	add_line(text, sizeof(text), line);
	if (err == -ENOTEMPTY && p->removing) {
		add_line(text, sizeof(text), fw89_tr("files.move_left"));
	} else if (err != -ECANCELED) {
		snprintf(line, sizeof(line), "%s: %s", p->failed,
		        files_error_text(why, sizeof(why), err, drive));
		bool all = err == -ENOSPC || err == -ENODEV ||
		           (drive == DRIVE_CARD && !files_drive_ready(drive));
		add_line(text, sizeof(text), all ? files_error_text(why, sizeof(why), err, drive) : line);
		if (p->removing)
			add_line(text, sizeof(text), fw89_tr("files.move_kept"));
	}
	if (p->skipped)
		add_line(text, sizeof(text), fw89_trn("files.skipped", p->skipped, line, sizeof(line)));
	if (p->partial)
		add_line(text, sizeof(text), fw89_tr("files.part_left"));
	if (p->old_left[0])
		add_line(text, sizeof(text),
		        files_subst(line, sizeof(line), "files.old_left", "name", p->old_left));
	files_warn(o->from, fw89_tr(err == -ECANCELED ? "files.stopped" : op_cant(o->kind)), text);
}

/* What a copy or move came to: a toast when all of it is done, else a dialog with what is where. */
static void show_result(const struct files_op *o, const struct fop_progress *p) {
	bool copy = o->kind == FOP_COPY;
	bool mixed = false;
	if (o->list->clipboard) {
		copy = !o->list->items[0].move;
		for (unsigned i = 1; i < o->list->n; i++)
			if (o->list->items[i].move == copy) {
				mixed = true;
				break;
			}
	}
	int err = p->err;
	if (err && o->list->n > 1) {
		show_part(o, p);
		return;
	}
	char title[64], text[600] = "", line[300];
	/* The files that were brought, when the title can say so. */
	fw89_trn(copy || (err && err != -ENOTEMPTY) ? "files.copied" : "files.moved", p->copied, title,
	        sizeof(title));
	if (mixed && !err)
		snprintf(title, sizeof(title), "%s · %s", fw89_tr("files.paste"), fw89_tr("ui.done"));
	if (err == -ENOTEMPTY && p->removing) {
		if (!p->skipped)
			add_line(text, sizeof(text), fw89_tr("files.move_left"));
	} else if (err && p->removing) {
		add_line(text, sizeof(text), fw89_tr("files.move_kept"));
		if (err != -ECANCELED)
			add_line(text, sizeof(text),
			        files_error_text(line, sizeof(line), err, err_drive(o->src, NULL)));
	} else if (err) {
		snprintf(title, sizeof(title), "%s",
		        fw89_tr(err == -ECANCELED ? "files.stopped"
		                : copy            ? "files.cant_copy"
		                                  : "files.cant_move"));
		if (err != -ECANCELED)
			add_line(text, sizeof(text),
			        files_error_text(line, sizeof(line), err, err_drive(o->src, o->dst)));
		if (o->onto == FOP_MERGE && p->copied)
			add_line(text, sizeof(text),
			        of_n(line, sizeof(line),
			                copy                                               ? "files.part_copied"
			                : files_drive_of(o->src) == files_drive_of(o->dst) ? "files.part_moved"
			                                                                   : "files.part_kept",
			                p->copied, p->files));
	}
	if (p->skipped)
		add_line(text, sizeof(text), fw89_trn("files.skipped", p->skipped, line, sizeof(line)));
	if (p->old_gone && err && !p->removing)
		add_line(text, sizeof(text), fw89_tr("files.old_gone"));
	if (p->partial)
		add_line(text, sizeof(text), fw89_tr("files.part_left"));
	if (p->old_left[0])
		add_line(text, sizeof(text),
		        files_subst(line, sizeof(line), "files.old_left", "name", p->old_left));
	bool done = !err || (err == -ENOTEMPTY && p->skipped);
	if (err == -ECANCELED && !text[0]) {
		fw89_toast_show(title, FW89_ICON_X);
	} else if (done && !p->old_left[0]) {
		snprintf(line, sizeof(line), "%s", title);
		if (text[0])
			add_line(line, sizeof(line), text);
		fw89_toast_show(line, FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
	} else {
		files_warn(o->from, title, text);
	}
}

/* Back may arrive after success but before the next poll. Report the worker's actual
   result, even then. */
static void op_end(struct files *f, const struct fop_progress *p) {
	if (f->prefs.keep_lit)
		fw89_app_set_keep_screen_on(f->app, false);
	struct files_op o = f->op;
	int err = p->err;
	f->op.op = NULL;
	f->op.list = NULL;
	fw89_timer_stop(o.poll);
	fw89_progress_dialog_close(o.screen);
	if (o.list->clipboard)
		files_clip_done(f, o.list);
	else
		files_marks_done(folder_of(o.from), o.list);
	files_refresh(f);
	files_media_changed(f, o.src);
	if (o.kind != FOP_DELETE) {
		files_media_changed(f, o.dst);
		/* Back from the picker to the folder. */
		fw89_screen_pop(o.screen);
		if (o.list->direct && !err && !p->skipped) {
			files_switch(o.from);
			struct files_folder *dest = folder_of(o.from);
			snprintf(dest->focus_name, sizeof(dest->focus_name), "%s", fop_list_name(o.list, 0));
			fw89_screen_rebuild(o.from);
		}
		show_result(&o, p);
	} else if (err && o.list->n > 1) {
		show_part(&o, p);
	} else if (err == -ECANCELED) {
		fw89_toast_show(fw89_tr("files.stopped"), FW89_ICON_X);
	} else if (err) {
		files_error(o.from, "files.cant_delete", err, err_drive(o.src, NULL));
	} else {
		fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
	}
	fop_list_put(o.list);
}

static void op_cancelled(fw89_screen *s);
static void op_dialog(struct files *f);

static void both_chosen(fw89_screen *s, int index) {
	struct files *f = files_of(s);
	if (!f->op.op)
		return;
	f->op.asked = false;
	if (index < 0) {
		op_cancelled(s);
		return;
	}
	unsigned i = (unsigned)index, n = f->op.nanswers;
	fop_answer(f->op.op, f->op.answers[i % n], i >= n);
	op_dialog(f);
}

/* Asks about the file or folder that waits: its place is taken. */
static void ask_both(struct files *f, const struct fop_progress *p) {
	static const struct {
		uint8_t answer;
		const char *key, *all;
	} rows[] = {{FOP_INTO, "files.write_into", "files.write_into_all"},
	        {FOP_OVERWRITE, "files.replace", "files.replace_all"},
	        {FOP_SKIP, "files.skip", "files.skip_all"},
	        {FOP_KEEP, "files.keep_both", "files.keep_all"}};
	const char *items[8];
	char title[300];
	uint32_t *left = p->asking_folder ? &f->op.folders : &f->op.both;
	bool all = *left > 1;
	unsigned n = 0;
	if (*left)
		--*left;
	f->op.asked = true;
	for (unsigned i = 0; i < 4; i++) {
		if (rows[i].answer == FOP_INTO ? !p->asking_folder
		                               : rows[i].answer == FOP_OVERWRITE && p->asking_kinds)
			continue;
		f->op.answers[n] = rows[i].answer;
		items[n++] = fw89_tr(rows[i].key);
	}
	f->op.nanswers = (uint8_t)n;
	for (unsigned i = 0; all && i < 4; i++)
		for (unsigned k = 0; k < f->op.nanswers; k++)
			if (f->op.answers[k] == rows[i].answer)
				items[n++] = fw89_tr(rows[i].all);
	fw89_sheet(f->op.screen, files_subst(title, sizeof(title), "files.exists", "name", p->item),
	        items, n, 0, both_chosen);
}

static void op_poll(void *ctx) {
	struct files *f = ctx;
	struct fop_progress p;
	if (!f->op.op)
		return;
	fop_get(f->op.op, &p);
	if (!p.finished) {
		if (p.asking && !f->op.asked && !f->op.cancelled)
			ask_both(f, &p);
		else if (!f->op.scanned && !f->op.cancelled)
			op_show(f);
		return;
	}
	if (f->op.scanned) {
		struct files_op o = f->op;
		struct fop_scan scan;
		int err = fop_finish_scan(o.op, &scan, &f->there);
		f->op.op = NULL;
		f->op.list = NULL;
		fw89_timer_stop(o.poll);
		fw89_progress_dialog_close(o.screen);
		if (o.cancelled)
			pick_over(o.screen);
		else if (err)
			files_error(pick_over(o.screen), o.cant, err, files_drive_of(o.src));
		else
			o.scanned(o.screen, o.src, &scan);
		fop_list_put(o.list);
		return;
	}
	fop_finish(f->op.op);
	if (f->op.job) {
		struct files_op o = f->op;
		f->op.op = NULL;
		f->op.list = NULL;
		fw89_timer_stop(o.poll);
		fw89_progress_dialog_close(o.screen);
		o.job->ended(o.screen, o.list, &p);
		fop_list_put(o.list);
		return;
	}
	op_end(f, &p);
}

/* Right softkey or END on the progress dialog (its overlay is closed already). */
static void op_cancelled(fw89_screen *s) {
	struct files *f = files_of(s);
	if (!f->op.op)
		return;
	fop_cancel(f->op.op);
	/* Cleanup can take many seconds. Keep the screen modal until the next finished poll. */
	f->op.cancelled = true;
	fw89_progress_dialog_show(s, FW89_ICON_X, fw89_tr("files.stopped"), op_cancelled);
}

bool files_busy(struct files *f) {
	return f->op.op != NULL;
}

/* DST is where it is to go (fop_start_list), or NULL. KIND is what it is for: FOP_SCAN for Info. */
static void scan_list(fw89_screen *s, struct fop_list *list, const char *dst, files_scanned done,
        int kind) {
	struct files *f = files_of(s);
	const char *cant = kind == FOP_SCAN ? "files.info_title" : op_cant(kind);
	char first[FOP_PATH_MAX], count[48];
	if (files_busy(f))
		return;
	int err = -ENOMEM;
	fop_list_path(list, 0, first);
	int poll = fw89_app_listen(f->app, op_poll, f);
	fop *op =
	        poll > 0 ? fop_start_list(FOP_SCAN, list, dst, FOP_REFUSE, FOP_ASK, NULL, OP_PRIORITY, &err)
	             : NULL;
	if (!op) {
		fw89_timer_stop(poll);
		files_error(pick_over(s), cant, err, files_drive_of(first));
		return;
	}
	fop_watch(op, fw89_app_post, poll);
	f->op = (struct files_op){.op = op,
	        .poll = poll,
	        .screen = s,
	        .scanned = done,
	        .cant = cant,
	        .list = fop_list_hold(list)};
	strcpy(f->op.src, first);
	fw89_progress_dialog_show(s, FW89_ICON_FOLDER_OPEN,
	        fw89_tr(kind == FOP_COPY     ? "files.copy"
	                : kind == FOP_MOVE   ? "files.move"
	                : kind == FOP_DELETE ? "files.delete"
	                                     : "files.info_title"),
	        op_cancelled);
	fw89_progress_update(s,
	        list->n > 1 ? fw89_trn("files.items", (int)list->n, count, sizeof(count))
	                    : fop_list_name(list, 0),
	        "…", 0, NULL);
}

static void scan_folder(fw89_screen *s, const char *path, files_scanned done, int kind) {
	struct fop_list *list = fop_list_of(path, true);
	if (list)
		scan_list(s, list, NULL, done, kind);
	fop_list_put(list);
}

static void op_dialog(struct files *f) {
	int kind = f->op.kind;
	if (f->op.job) {
		fw89_progress_dialog_show(f->op.screen, f->op.job->icon, fw89_tr(f->op.job->title), op_cancelled);
		op_show(f);
		return;
	}
	fw89_progress_dialog_show(f->op.screen,
	        kind == FOP_COPY   ? FW89_ICON_COPY
	        : kind == FOP_MOVE ? FW89_ICON_ARROW_RIGHT
	                           : FW89_ICON_TRASH,
	        op_title(kind), op_cancelled);
	op_show(f);
}

static void op_start(fw89_screen *s, fw89_screen *from, int kind, struct fop_list *list,
        const char *dst, enum fop_onto onto, const struct fop_scan *scan) {
	struct files *f = files_of(s);
	char src[FOP_PATH_MAX];
	fop_list_path(list, 0, src);
	/* Reserve the completion callback before letting a worker change the filesystem. */
	int poll = fw89_app_listen(f->app, op_poll, f);
	int err = -ENOMEM;
	fop *op = poll > 0 ? fop_start_list(kind, list, dst, onto, FOP_ASK, scan, OP_PRIORITY, &err) : NULL;
	if (!op) {
		fw89_timer_stop(poll);
		int drive = err_drive(src, dst);
		files_error(pick_over(s), op_cant(kind), err, drive);
		return;
	}
	fop_watch(op, fw89_app_post, poll);
	f->op = (struct files_op){.op = op,
	        .poll = poll,
	        .kind = kind,
	        .screen = s,
	        .from = from,
	        .list = fop_list_hold(list),
	        .onto = onto,
	        .both = f->there.both,
	        .folders = f->there.folders};
	if (f->prefs.keep_lit)
		fw89_app_set_keep_screen_on(f->app, true);
	strcpy(f->op.src, src);
	snprintf(f->op.dst, sizeof(f->op.dst), "%s", dst ? dst : "");
	op_dialog(f);
}

void files_run(fw89_screen *s, struct fop_list *list, const struct files_job *job, void *ctx) {
	struct files *f = files_of(s);
	int poll = fw89_app_listen(f->app, op_poll, f);
	int err = -ENOMEM;
	fop *op = NULL;
	if (poll > 0)
		op = fop_start_work(list, job->run, job->release, ctx, OP_PRIORITY, &err);
	else
		job->release(ctx);
	if (!op) {
		fw89_timer_stop(poll);
		files_error(s, job->cant, err, files_drive_of(list->dir));
		return;
	}
	fop_watch(op, fw89_app_post, poll);
	f->op = (struct files_op){.op = op,
	        .poll = poll,
	        .kind = FOP_WORK,
	        .screen = s,
	        .from = s,
	        .list = fop_list_hold(list),
	        .job = job};
	op_dialog(f);
}

/* --- The destination picker ----------------------------------------------------------------- */

static struct files_pick *pick_of(fw89_screen *s) {
	return fw89_screen_data(s);
}

static void free_dirs(struct files_pick *p) {
	for (unsigned i = 0; i < p->ndirs; i++)
		free(p->dirs[i]);
	free(p->dirs);
	p->dirs = NULL;
	p->ndirs = 0;
}

static int by_collate(const void *a, const void *b) {
	return fw89_name_compare(*(char *const *)a, *(char *const *)b);
}

static void load_dirs(struct files_pick *p) {
	char path[FOP_PATH_MAX];
	unsigned cap = 0;
	free_dirs(p);
	DIR *d = opendir(p->at);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		struct stat st;
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (snprintf(path, sizeof(path), "%s/%s", p->at, de->d_name) >= (int)sizeof(path) ||
		        de->d_type == DT_REG ||
		        (de->d_type != DT_DIR && (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))))
			continue;
		if (p->ndirs == cap) {
			cap = cap ? cap * 2 : 16;
			char **nd = realloc(p->dirs, cap * sizeof(*nd));
			if (!nd)
				break;
			p->dirs = nd;
		}
		if (!(p->dirs[p->ndirs] = strdup(de->d_name)))
			break;
		p->ndirs++;
	}
	closedir(d);
	if (p->ndirs > 1)
		qsort(p->dirs, p->ndirs, sizeof(p->dirs[0]), by_collate);
}

/* The drives the picker offers: the phone, and the card while it is in. */
static unsigned pick_drives(void) {
	return files_drive_ready(DRIVE_CARD) ? 2 : 1;
}

static int pick_drive(unsigned row) {
	return row ? DRIVE_CARD : DRIVE_PHONE;
}

static void pick_drive_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[48];
	uint64_t avail, total;
	int drive = pick_drive(i);
	r->icon = drive == DRIVE_CARD ? FW89_ICON_SIM_CARD : FW89_ICON_DEVICE_MOBILE;
	r->label = files_drive_name(drive);
	if (files_space(drive, &avail, &total, NULL)) {
		files_free_text(sub, sizeof(sub), avail);
		r->second_line = sub;
	}
}

static void pick_dir_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct files_pick *p = pick_of(s);
	if (i == 0) {
		r->icon = FW89_ICON_ARROW_UP;
		r->label = fw89_tr("files.up");
		return;
	}
	r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
	r->label_scrolls = true;
	r->accent_icon = true;
	r->label = p->dirs[i - 1];
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void pick_build(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	char path[FOP_PATH_MAX];
	files_front(s);
	int drive = files_drive_of(p->at);
	/* Cache and Config aren't offered here, but a paste can go there. */
	bool offered = drive == DRIVE_PHONE || drive == DRIVE_CARD || files_of(s)->carrier == s;
	if (!offered || !files_drive_ready(drive))
		p->at[0] = '\0';
	fw89_screen_set_title(s, fw89_tr(p->kind == FOP_COPY ? "files.copy_to" : "files.move_to"));
	if (!p->at[0]) {
		free_dirs(p);
		fw89_screen_set_list(s, pick_drives(), FW89_ROW_DOUBLE, pick_drive_row, 0);
		fw89_list_set_path_line(s, fw89_tr("files.choose_drive"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
		return;
	}
	load_dirs(p);
	files_display_path(path, sizeof(path), p->at);
	fw89_screen_set_list(s, p->ndirs + 1, FW89_ROW_SINGLE, pick_dir_row, 0);
	fw89_list_set_path_line(s, path);
	fw89_screen_set_softkeys(s, fw89_tr(p->kind == FOP_COPY ? "files.copy_here" : "files.move_here"),
	        FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
}

static void pick_go(fw89_screen *s, const char *at) {
	struct files_pick *p = pick_of(s);
	char tmp[FOP_PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s", at);
	snprintf(p->at, sizeof(p->at), "%s", tmp);
	fw89_list_set_focused_row(s, 0);
	fw89_screen_rebuild(s);
}

static void pick_up(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	char up[FOP_PATH_MAX];
	if (!p->at[0])
		return;
	if (!strcmp(p->at, files_drive_root(files_drive_of(p->at)))) {
		pick_go(s, "");
		return;
	}
	snprintf(up, sizeof(up), "%.*s", (int)fw89_path_parent_length(p->at), p->at);
	pick_go(s, up);
}

static void pick_activate(fw89_screen *s, unsigned row) {
	struct files_pick *p = pick_of(s);
	char next[FOP_PATH_MAX];
	if (!p->at[0]) {
		pick_go(s, files_drive_root(pick_drive(row)));
	} else if (row == 0) {
		pick_up(s);
	} else if (row <= p->ndirs) {
		if (snprintf(next, sizeof(next), "%s/%s", p->at, p->dirs[row - 1]) < (int)sizeof(next))
			pick_go(s, next);
	}
}

void files_space_dialog(fw89_screen *s, uint64_t need, uint64_t avail) {
	char a[24], b[24], tmp[96], text[96];
	fw89_format_size(a, sizeof(a), need);
	fw89_format_size(b, sizeof(b), avail);
	files_subst(tmp, sizeof(tmp), "files.no_space_text", "need", a);
	const char *at = strstr(tmp, "{free}");
	if (at)
		snprintf(text, sizeof(text), "%.*s%s%s", (int)(at - tmp), tmp, b, at + 6);
	else
		snprintf(text, sizeof(text), "%s", tmp);
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr("files.no_space"),
	        .text = text,
	        .dismiss_label = fw89_tr("ui.ok")};
	fw89_dialog_show(s, &d);
}

static const char *pick_cant(const struct files_pick *p) {
	return op_cant(p->kind);
}

/* A picker that only carries a paste closes when that doesn't start. Returns the screen in front. */
static fw89_screen *pick_over(fw89_screen *s) {
	if (files_of(s)->carrier != s)
		return s;
	fw89_screen *from = pick_of(s)->from;
	fw89_screen_pop(s);
	return from;
}

static void pick_failed(fw89_screen *s, int err, int drive) {
	const char *cant = pick_cant(pick_of(s));
	files_error(pick_over(s), cant, err, drive);
}

/* The card was taken out after "Copy here". The picker shows the drives then: at is empty, dst isn't. */
static bool pick_gone(fw89_screen *s) {
	int to = files_drive_of(pick_of(s)->dst);
	if (files_drive_ready(to))
		return false;
	pick_failed(s, -ENODEV, to);
	return true;
}

static void replace_first(fw89_screen *s, bool left) {
	struct files_pick *p = pick_of(s);
	if (!left)
		pick_over(s);
	else if (!pick_gone(s))
		op_start(s, p->from, p->kind, p->list, p->dst, FOP_REPLACE_FIRST, &p->scan);
}

/* Starts the copy or move if there is room for it. */
static void pick_start(fw89_screen *s, enum fop_onto onto) {
	struct files_pick *p = pick_of(s);
	uint64_t avail, total, bsize;
	int to = files_drive_of(p->dst);
	if (pick_gone(s))
		return;
	bool rename_only = p->kind == FOP_MOVE && files_drive_of(p->src) == to;
	if (!rename_only && files_space(to, &avail, &total, &bsize)) {
		struct fop_scan extra = p->scan;
		extra.files -= p->there.stay_files;
		extra.dirs -= p->there.stay_dirs;
		extra.bytes -= p->there.stay_bytes;
		if (onto == FOP_MERGE || onto == FOP_DECIDE) {
			extra.files -= p->there.both;
			extra.bytes -= p->there.both_bytes;
		}
		uint64_t need = fop_need(&extra, bsize, 1);
		if (need > avail && onto == FOP_REPLACE && need <= avail + p->there.old_bytes) {
			struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
			        .tone = FW89_DIALOG_DANGER,
			        .title = fw89_tr("files.replace_first"),
			        .subject = fw89_path_file_name(p->dst),
			        .text = fw89_tr("files.replace_first_text"),
			        .accept_label = fw89_tr("files.replace"),
			        .dismiss_label = fw89_tr("ui.cancel"),
			        .answered = replace_first};
			fw89_dialog_show(s, &d);
			return;
		}
		if (need > avail) {
			files_space_dialog(pick_over(s), need, avail);
			return;
		}
	}
	op_start(s, p->from, p->kind, p->list, p->dst, onto, &p->scan);
}

static void pick_keep_both(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	char dir[FOP_PATH_MAX];
	snprintf(dir, sizeof(dir), "%.*s", (int)fw89_path_parent_length(p->dst), p->dst);
	int err = fop_unique(dir, fw89_path_file_name(p->src), p->src_dir, p->dst, sizeof(p->dst));
	if (err)
		pick_failed(s, err, files_drive_of(dir));
	else
		pick_start(s, FOP_REFUSE);
}

static void into_chosen(fw89_screen *s, int index) {
	if (index == 0)
		pick_start(s, FOP_MERGE);
	else if (index == 1)
		pick_start(s, FOP_REPLACE);
	else
		pick_over(s);
}

static void replace_chosen(fw89_screen *s, int index) {
	if (index == 0)
		pick_start(s, FOP_REPLACE);
	else if (index == 1)
		pick_keep_both(s);
	else
		pick_over(s);
}

static void keep_chosen(fw89_screen *s, int index) {
	if (index == 0)
		pick_keep_both(s);
	else
		pick_over(s);
}

/* The name is taken at the destination: a folder can be written into, and like replaces like. */
static void pick_ask(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	const char *into[] = {
	        fw89_tr("files.write_into"), fw89_tr("files.replace"), fw89_tr("ui.cancel")};
	const char *both[] = {
	        fw89_tr("files.replace"), fw89_tr("files.keep_both"), fw89_tr("ui.cancel")};
	char title[300];
	files_subst(title, sizeof(title), "files.exists", "name", fw89_path_file_name(p->src));
	if ((p->there.kind == FOP_FOLDER) != p->src_dir || fop_within(p->src, p->dst))
		fw89_sheet(s, title, both + 1, 2, 0, keep_chosen);
	else if (p->src_dir)
		fw89_sheet(s, title, into, 3, 0, into_chosen);
	else
		fw89_sheet(s, title, both, 3, 0, replace_chosen);
}

static void name_dialog(fw89_screen *s, const char *name, const char *why) {
	char copy[300];
	snprintf(copy, sizeof(copy), "%s", name); /* it may go with the picker */
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr(pick_cant(pick_of(s))),
	        .subject = copy,
	        .text = fw89_tr(why),
	        .dismiss_label = fw89_tr("ui.ok")};
	fw89_dialog_show(pick_over(s), &d);
}

static bool same_path(const char *a, const char *b) {
	return fop_within(a, b) && fop_within(b, a);
}

static void pick_scanned(fw89_screen *s, const char *path, const struct fop_scan *scan) {
	struct files_pick *p = pick_of(s);
	if (strcmp(path, p->src) || pick_gone(s))
		return;
	int to = files_drive_of(p->dst);
	p->scan = *scan;
	p->there = files_of(s)->there;
	if (scan->name_max > files_name_max(to))
		name_dialog(s, scan->long_name, "files.err_long");
	else if (to == DRIVE_CARD && scan->bad_name[0])
		name_dialog(s, scan->bad_name, "files.err_name");
	else if (p->list->twice)
		name_dialog(s, fop_list_name(p->list, p->list->twice_at), "files.err_twice");
	else if (p->list->n > 1)
		pick_start(s, FOP_DECIDE);
	else if (same_path(p->dst, p->src))
		pick_keep_both(s); /* a copy in its own folder */
	else if (p->there.kind != FOP_NOTHING)
		pick_ask(s);
	else
		pick_start(s, FOP_REFUSE);
}

static bool into_itself(const struct files_pick *p) {
	char path[FOP_PATH_MAX];
	for (unsigned i = 0; i < p->list->n; i++) {
		fop_list_path(p->list, i, path);
		if (p->list->items[i].dir && fop_within(p->at, path))
			return true;
	}
	return false;
}

static void pick_here(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	char parent[FOP_PATH_MAX];
	struct fop_scan scan;
	if (!p->at[0])
		return;
	snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(p->src), p->src);
	if (p->kind == FOP_MOVE && same_path(parent, p->at)) {
		pick_over(s);
		fw89_toast_show(fw89_tr("files.already_here"), FW89_ICON_INFO | FW89_ICON_FILL);
		return;
	}
	if (into_itself(p)) {
		pick_over(s);
		fw89_error_show(fw89_tr("files.into_itself"));
		return;
	}
	if (p->list->n > 1) {
		strcpy(p->dst, p->at);
		scan_list(s, p->list, p->dst, pick_scanned, p->kind);
		return;
	}
	if (snprintf(p->dst, sizeof(p->dst), "%s/%s", p->at, fw89_path_file_name(p->src)) >=
	        (int)sizeof(p->dst)) {
		pick_failed(s, -ENAMETOOLONG, files_drive_of(p->at));
		return;
	}
	if (p->src_dir || p->list->clipboard) {
		scan_list(s, p->list, p->dst, pick_scanned, p->kind);
		return;
	}
	int err = fop_look(p->src, p->dst, &scan, &files_of(s)->there);
	if (err)
		pick_failed(s, err, err_drive(p->src, p->at));
	else
		pick_scanned(s, p->src, &scan);
}

static bool pick_key(fw89_screen *s, const struct fw89_key *k) {
	if (files_busy(files_of(s)))
		return true;
	struct files_pick *p = pick_of(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			pick_here(s);
			return true;
		case FW89_KEY_ROLE_LEFT:
			pick_up(s);
			return true;
		case FW89_KEY_ROLE_RIGHT:
			if (p->at[0] && fw89_list_focused_row(s) > 0)
				pick_activate(s, fw89_list_focused_row(s));
			return true;
		default:
			return false;
	}
}

static const char *pick_where(fw89_screen *s) {
	return fw89_tr(pick_of(s)->kind == FOP_COPY ? "files.copy_to" : "files.move_to");
}

static void pick_destroy(fw89_screen *s) {
	struct files_pick *p = pick_of(s);
	if (files_of(s)->carrier == s)
		files_of(s)->carrier = NULL;
	files_screen_gone(s);
	free_dirs(p);
	fop_list_put(p->list);
	free(p);
}

static const struct fw89_screen_definition pick_def = {.id = "copy-to",
        .build = pick_build,
        .key = pick_key,
        .row_chosen = pick_activate,
        .destroy = pick_destroy,
        .switcher_subtitle = pick_where};

void files_push_picker(fw89_screen *from, int kind, struct fop_list *list) {
	struct files_pick *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	p->kind = kind;
	p->from = from;
	p->list = fop_list_hold(list);
	p->src_dir = list->items[0].dir;
	fop_list_path(list, 0, p->src);
	snprintf(p->at, sizeof(p->at), "%.*s", (int)fw89_path_parent_length(p->src), p->src);
	if (!fw89_screen_push(fw89_screen_app(from), &pick_def, p)) {
		fop_list_put(p->list);
		free(p);
	}
}

/* --- Delete --------------------------------------------------------------------------------- */

void files_pick_at(fw89_screen *s, int kind, struct fop_list *l, const char *path) {
	struct files *f = files_of(s);
	int drive = files_drive_of(path);
	if (!files_drive_ready(drive)) {
		files_error(s, op_cant(kind), -ENODEV, drive);
		return;
	}
	files_push_picker(s, kind, l);
	if (f->front == s || !f->front)
		return;
	struct files_pick *p = pick_of(f->front);
	if (!p || p->list != l)
		return;
	snprintf(p->at, sizeof(p->at), "%s", path);
	f->carrier = f->front;
	fw89_screen_rebuild(f->front);
	pick_here(f->front);
}

static void remember_target(fw89_screen *s, const char *path, bool dir) {
	struct files *f = files_of(s);
	snprintf(f->dialog_path, sizeof(f->dialog_path), "%s", path);
	f->confirmed_dir = dir;
}

static struct files_entry *confirmed_target(fw89_screen *s) {
	return files_confirmed_target(files_of(s), folder_of(s), files_focus(s));
}

static void delete_done(fw89_screen *s, bool left) {
	struct files_entry *e = left ? confirmed_target(s) : NULL;
	if (!e)
		return;
	const char *path = files_of(s)->dialog_path;
	if (!e->dir) {
		if (unlink(path) != 0) {
			files_error(s, "files.cant_delete", -errno, err_drive(path, NULL));
			return;
		}
		files_refresh(files_of(s));
		files_media_changed(files_of(s), path);
		fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
		return;
	}
	struct fop_list *list = fop_list_of(path, true);
	if (list)
		op_start(s, s, FOP_DELETE, list, NULL, FOP_REFUSE, &files_of(s)->delete_scan);
	fop_list_put(list);
}

static void ask_list(struct files *f, struct fop_list *list) {
	fop_list_put(f->dialog_list);
	f->dialog_list = fop_list_hold(list);
}

static void delete_marked_done(fw89_screen *s, bool left) {
	struct files *f = files_of(s);
	if (left && f->dialog_list && !files_busy(f))
		op_start(s, s, FOP_DELETE, f->dialog_list, NULL, FOP_REFUSE, &f->delete_scan);
}

/* "3 files · 1.2 MB" */
static void scan_meta(char *buf, size_t len, const struct fop_scan *scan) {
	char size[24], count[32];
	fw89_format_size(size, sizeof(size), scan->bytes);
	snprintf(buf, len, "%s · %s", fw89_trn("files.n_files", (int)scan->files, count, sizeof(count)),
	        size);
}

/* One question about all that is marked; the entries are the ones it counted. */
static void ask_delete_marked(fw89_screen *s, const char *path, const struct fop_scan *scan) {
	struct files *f = files_of(s);
	const struct fop_list *list = f->dialog_list;
	char title[64], meta[64], text[200];
	(void)path;
	f->delete_scan = *scan;
	bool one = list->n == 1, dir = list->items[0].dir;
	scan_meta(meta, sizeof(meta), scan);
	snprintf(text, sizeof(text), "%s%s%s",
	        !scan->protected ? ""
	                         : fw89_tr(!one  ? "files.protected_among"
	                                   : dir ? "files.protected_in"
	                                         : "files.err_protected"),
	        scan->protected ? " " : "", fw89_tr("files.cant_undo"));
	if (one)
		snprintf(title, sizeof(title), "%s",
		        fw89_tr(dir ? "files.delete_folder" : "files.delete_file"));
	else
		fw89_trn("files.delete_items", (int)list->n, title, sizeof(title));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = title,
	        .subject = one ? fop_list_name(list, 0) : NULL,
	        .subject_info = meta,
	        .text = text,
	        .accept_label = fw89_tr("files.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_marked_done};
	fw89_dialog_show(s, &dlg);
}

static void ask_delete(fw89_screen *s, const char *path, const struct fop_scan *scan) {
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	char meta[64], text[160];
	if (!e || strcmp(e->name, fw89_path_file_name(path)) || e->dir != (scan != NULL))
		return;
	struct stat st;
	bool protected = scan ? scan->protected : !stat(path, &st) && !(st.st_mode & S_IWUSR);
	snprintf(text, sizeof(text), "%s%s%s",
	        !protected ? "" : fw89_tr(scan ? "files.protected_in" : "files.err_protected"),
	        protected ? " " : "", fw89_tr("files.cant_undo"));
	if (scan) {
		files_of(s)->delete_scan = *scan;
		scan_meta(meta, sizeof(meta), scan);
	} else {
		files_entry_size(d, e, meta, sizeof(meta));
	}
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr(e->dir ? "files.delete_folder" : "files.delete_file"),
	        .subject = e->name,
	        .subject_info = meta[0] ? meta : NULL,
	        .text = text,
	        .accept_label = fw89_tr("files.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_done};
	remember_target(s, path, e->dir);
	fw89_dialog_show(s, &dlg);
}

/* --- Packages (D111) ----------------------------------------------------------------------- */

/* A store write's confirmation: what it closes first (D111), then the text KEY. */
static const char *store_text(char *buf, size_t len, const char *key) {
	fw89_store_close_note(buf, len);
	size_t n = strlen(buf);
	snprintf(buf + n, len - n, "\n%s", fw89_tr(key));
	return buf;
}

static void package_done(fw89_screen *s, int ret, const char *why) {
	if (ret)
		fw89_error_show(why);
	else
		fw89_toast_show(why, FW89_ICON_CHECK);
	files_refresh(files_of(s));
}

/* What a run brought into memory: started, or said to be there when others open it. */
static void ran(fw89_screen *s, int ret, const char *why) {
	int kind;
	const char *name = fw89_store_ran(&kind);
	const struct fw89_app_definition *def = NULL;
	char path[64], err[160] = "";
	files_refresh(files_of(s));
	if (ret) {
		fw89_error_show(why);
		return;
	}
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && !strcmp(def->id, name))
			break;
	if (!name[0] || (def && def->hidden_in_menu)) {
		fw89_toast_show(why, FW89_ICON_CHECK);
		return;
	}
	if (kind == FW89_MODULE_CONSOLE) {
		snprintf(path, sizeof(path), "run:/app/bin/%s", name);
		fw89_app_start("terminal", path);
		return;
	}
	snprintf(path, sizeof(path), "/app/bin/%s", name);
	if (fw89_app_start_from_file(path, NULL, err, sizeof(err)) < 0)
		fw89_error_show(err);
}

void files_run_package(fw89_screen *s, const char *path) {
	fw89_store_run(s, FW89_STORE_JOB_RUN, path, ran);
}

static void member_chosen(fw89_screen *s, int index) {
	struct files *f = files_of(s);
	struct fw89_store_member *m = NULL;
	char arg[FOP_PATH_MAX + 40];
	if (index < 0)
		return;
	if (index < fw89_store_members(f->dialog_path, &m)) {
		snprintf(arg, sizeof(arg), "%s\n%s", f->dialog_path, m[index].name);
		files_run_package(s, arg);
	}
	free(m);
}

/* Runs the package at dialog_path; of a collection, the one the user picks. */
static void run_chosen_file(fw89_screen *s) {
	const char *path = files_of(s)->dialog_path;
	struct fw89_store_member *m = NULL;
	int n = fw89_store_members(path, &m);
	const char **items = n > 0 ? calloc((size_t)n, sizeof(*items)) : NULL;
	if (items) {
		for (int i = 0; i < n; i++)
			items[i] = m[i].title;
		fw89_sheet(s, fw89_tr("files.run"), items, (unsigned)n, 0, member_chosen);
	} else {
		files_run_package(s, path);
	}
	free(items);
	free(m);
}

static void open_package_chosen(fw89_screen *s, int index) {
	if (index == 0)
		run_chosen_file(s);
	else if (index == 1)
		files_ask_install_package(s, files_of(s)->dialog_path);
}

void files_open_package(fw89_screen *s, const char *path) {
	struct files *f = files_of(s);
	char title[96];
	const char *items[] = {fw89_tr("files.run_package"), fw89_tr("files.install_package")};
	snprintf(f->dialog_path, sizeof(f->dialog_path), "%s", path);
	if (!fw89_store_available()) {
		run_chosen_file(s);
		return;
	}
	if (fw89_store_is_library(path)) {
		files_ask_install_package(s, path);
		return;
	}
	if (fw89_store_title(path, title, sizeof(title)))
		snprintf(title, sizeof(title), "%s", fw89_path_file_name(path));
	fw89_sheet(s, title, items, 2, 0, open_package_chosen);
}

static void package_chosen(fw89_screen *s, bool left) {
	if (left)
		fw89_store_run(s, FW89_STORE_JOB_INSTALL, files_of(s)->dialog_path, package_done);
}

void files_ask_install_package(fw89_screen *s, const char *path) {
	struct files *f = files_of(s);
	char meta[80], needs_s[24], free_s[24], text[400], title[96];
	uint32_t needs = fw89_store_needs(path), free_bytes, total;
	if (path != f->dialog_path)
		snprintf(f->dialog_path, sizeof(f->dialog_path), "%s", path);
	fw89_store_space(&free_bytes, &total);
	fw89_format_size(free_s, sizeof(free_s), free_bytes);
	fw89_format_size(needs_s, sizeof(needs_s), needs);
	const char *dot = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200 ? "·" : " · ";
	snprintf(meta, sizeof(meta), "%s%s%s %s", needs ? needs_s : "", needs ? dot : "", free_s,
	        fw89_tr("files.apps_free"));
	struct fw89_dialog d = {.icon = FW89_ICON_SQUARES_FOUR,
	        .tone = FW89_DIALOG_NORMAL,
	        .title = fw89_tr("files.install_package_title"),
	        .subject = fw89_store_title(path, title, sizeof(title)) ? fw89_path_file_name(path) : title,
	        .subject_info = meta,
	        .text = store_text(text, sizeof(text), "files.install_package_text"),
	        .accept_label = fw89_tr("files.install"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = package_chosen};
	fw89_dialog_show(s, &d);
}

/* --- Firmware updates (doc/updates.md) ------------------------------------------------------ */

static void update_chosen(fw89_screen *s, bool left) {
	const char *why;
	if (left && fw89_update_install(files_of(s)->dialog_path, &why) < 0)
		fw89_error_show(why);
}

void files_ask_update(fw89_screen *s, const char *path) {
	struct files *f = files_of(s);
	struct fw89_update_info u;
	const char *why;
	char name[100], size[24], text[1000];
	if (fw89_update_read(path, &u, &why) < 0) {
		fw89_error_show(why);
		return;
	}
	snprintf(f->dialog_path, sizeof(f->dialog_path), "%s", path);
	snprintf(name, sizeof(name), "%s %s", u.name, u.version);
	fw89_format_size(size, sizeof(size), u.size);
	snprintf(text, sizeof(text), "%s%s%s", u.description, u.description[0] ? "\n" : "", u.note);
	struct fw89_dialog d = {.icon = FW89_ICON_DEVICE_MOBILE,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr("files.update_title"),
	        .subject = name,
	        .subject_info = size,
	        .text = text,
	        .accept_label = fw89_tr("files.install"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = update_chosen};
	fw89_dialog_show(s, &d);
}

static char uninstalled_title[64]; /* asked for: its files can't tell it once it is gone */

static void uninstalled(fw89_screen *s, int ret, const char *why) {
	char line[200];
	if (ret)
		fw89_error_show(why);
	else
		fw89_toast_show(fw89_store_titled(uninstalled_title, fw89_path_file_name(files_of(s)->dialog_path),
		                   why, line, sizeof(line)),
		        FW89_ICON_TRASH);
	files_refresh(files_of(s));
}

static void uninstall_done(fw89_screen *s, bool left) {
	struct files_entry *e = left ? confirmed_target(s) : NULL;
	char list[4];
	if (e)
		fw89_store_run(s,
		        fw89_store_users(e->name, list, sizeof(list)) ? FW89_STORE_JOB_UNINSTALL_USERS
		                                                      : FW89_STORE_JOB_UNINSTALL,
		        e->name, uninstalled);
}

static void ask_uninstall(fw89_screen *s, struct files_entry *e, const char *path) {
	char text[600], title[96];
	unsigned users = fw89_store_uninstall_text(e->name, text, sizeof(text));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("files.uninstall_title"),
	        .subject = fw89_store_title(path, title, sizeof(title)) ? e->name : title,
	        .text = text,
	        .accept_label = fw89_tr(users ? "store.uninstall_all" : "files.uninstall"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = uninstall_done};
	snprintf(uninstalled_title, sizeof(uninstalled_title), "%s", dlg.subject);
	remember_target(s, path, e->dir);
	fw89_dialog_show(s, &dlg);
}

/* --- Rename and new folder ------------------------------------------------------------------ */

struct files_edit *files_edit_new(struct files_folder *d) {
	struct files_edit *ed = calloc(1, sizeof(*ed));
	if (!ed) {
		fw89_error_show(fw89_tr("ui.no_memory"));
		return NULL;
	}
	strcpy(ed->dir, d->path);
	files_edit_free(d->edit);
	return d->edit = ed;
}
void files_edit_free(struct files_edit *ed) {
	if (ed)
		fop_list_put(ed->list);
	free(ed);
}

/* Checks a name typed in the editor for the folder; NULL if it can be used. */
static const char *bad_name(const struct files_edit *ed, char *name) {
	size_t b = strlen(name), s = 0;
	while (s < b && name[s] == ' ')
		s++;
	while (b > s && name[b - 1] == ' ')
		b--;
	memmove(name, name + s, b - s);
	name[b - s] = 0;
	if (b == s || !strcmp(name, ".") || !strcmp(name, ".."))
		return fw89_tr("files.name_empty");
	if (ed->file && !strcasecmp(name, ".txt"))
		return fw89_tr("files.name_empty");
	if (strlen(name) > 255 || fw89_file_name_utf16_units(name) > files_name_max(files_drive_of(ed->dir)))
		return fw89_tr("files.name_long");
	/* Not the screen's list: it can show another folder by now, and it leaves files out. */
	DIR *dir = opendir(ed->dir);
	if (!dir)
		return NULL; /* edit_done() finds out why */
	bool taken = false;
	struct dirent *de;
	while (!taken && (errno = 0, de = readdir(dir)))
		taken = strcmp(de->d_name, ed->old) && fw89_name_equals(de->d_name, name);
	int err = errno;
	closedir(dir);
	return taken ? fw89_tr("files.name_taken") : err ? fw89_tr("files.err_io") : NULL;
}

static void edit_failed(void *ctx) {
	struct files *f = ctx;
	if (f->folders)
		files_error(f->folders->screen, f->edit_cant, f->edit_err, f->edit_drive);
}

static void open_created(fw89_screen *s, bool yes) {
	struct files *f = files_of(s);
	if (!yes)
		return;
	char arg[FOP_PATH_MAX + 6];
	snprintf(arg, sizeof(arg), "edit:%s", f->dialog_path);
	if (fw89_app_start("viewer", arg) < 0)
		fw89_error_show(fw89_tr("files.cant_open"));
}
static void offer_editor(void *ctx) {
	struct files *f = ctx;
	if (!f->folders || f->front != f->folders->screen)
		return;
	struct fw89_dialog dlg = {.icon = FW89_ICON_FILE_TEXT,
	        .title = fw89_tr("files.file_created"),
	        .subject = fw89_path_file_name(f->dialog_path),
	        .text = fw89_tr("files.open_editor"),
	        .accept_label = fw89_tr("ui.ok"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = open_created};
	fw89_dialog_show(f->front, &dlg);
}
static bool edit_done(fw89_screen *s, const char *text, const char **why, void *context) {
	static char err_text[96];
	struct files *f = files_of(s);
	struct files_edit *ed = context;
	char name[256], from[FOP_PATH_MAX], to[FOP_PATH_MAX];
	if (strlen(text) >= sizeof(name)) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	snprintf(name, sizeof(name), "%s", text);
	if ((*why = bad_name(ed, name)))
		return false;
	if (ed->old[0] && !strcmp(name, ed->old))
		return true;
	path_of(to, sizeof(to), ed->dir, name);
	if (!to[0]) {
		*why = fw89_tr("files.err_path");
		return false;
	}
	int r;
	if (!files_drive_ready(files_drive_of(ed->dir))) {
		/* Under the mount point of a card that is gone it would be made in RAM. */
		errno = ENODEV;
		r = -1;
	} else if (ed->old[0]) {
		path_of(from, sizeof(from), ed->dir, ed->old);
		r = rename(from, to);
	} else if (ed->file) {
		int fd = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644);
		r = fd < 0 ? -1 : close(fd);
	} else {
		r = mkdir(to, 0755);
	}
	if (r != 0) {
		int err = -errno;
		/* A name the user can change stays in the editor; otherwise the editor closes and the
		   folder shows why, once it is in front again. */
		if (err == -EEXIST || err == -ENAMETOOLONG || err == -EINVAL) {
			*why = files_error_text(err_text, sizeof(err_text), err, err_drive(to, NULL));
			return false;
		}
		if (err == -ENOENT)
			files_refresh(f);
		f->edit_cant = ed->old[0] ? "files.cant_rename"
		               : ed->file ? "files.cant_create_file"
		                          : "files.cant_create";
		f->edit_err = err;
		f->edit_drive = err_drive(to, NULL);
		fw89_timer_start_once(f->app, 1, edit_failed, f);
		return true;
	}
	if (!ed->old[0])
		snprintf(f->previous[ed->file], 256, "%s", name);
	for (struct files_folder *d = f->folders; d; d = d->next) {
		if (strcmp(d->path, ed->dir))
			continue;
		if (ed->file)
			d->panel->mask[0] = 0;
		strcpy(d->focus_name, name);
	}
	files_refresh(f);
	files_media_changed(f, to);
	if (ed->file) {
		strcpy(f->dialog_path, to);
		fw89_timer_start_once(f->app, 1, offer_editor, f);
		return true;
	}
	fw89_toast_show(fw89_tr(ed->old[0] ? "files.renamed"
	                   : ed->file ? "files.file_created"
	                              : "files.folder_created"),
	        FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
	return true;
}

static void edit_name(fw89_screen *s, struct files_entry *e, bool file) {
	struct files *f = files_of(s);
	struct files_folder *d = folder_of(s);
	struct files_edit *ed = files_edit_new(d);
	char base[256];
	const char *ext = "";
	if (!ed)
		return;
	ed->file = file;
	if (e) {
		snprintf(ed->old, sizeof(ed->old), "%s", e->name);
		const char *dot = e->dir ? NULL : strrchr(e->name, '.');
		if (dot && dot != e->name)
			ext = dot;
		snprintf(base, sizeof(base), "%.*s", (int)(strlen(e->name) - strlen(ext)), e->name);
	} else {
		const char *last = f->previous[file];
		const char *dot = file ? strrchr(last, '.') : NULL;
		if (dot)
			ext = dot;
		else if (file && !*last)
			ext = ".txt";
		snprintf(base, sizeof(base), "%.*s", dot ? (int)(dot - last) : 255, last);
	}
	struct fw89_editor_definition def = {.title = fw89_tr(e      ? "files.rename_title"
	                                               : file ? "files.new_file"
	                                                      : "files.new_folder"),
	        .text = base,
	        .extension = ext,
	        .max_characters = (unsigned)files_name_max(files_drive_of(d->path)),
	        .kind = FW89_EDITOR_FILE_NAME,
	        .done = edit_done};
	fw89_editor_push(fw89_screen_app(s), &def, ed);
}

void files_new_file(fw89_screen *s) {
	edit_name(s, NULL, true);
}
static void edit(fw89_screen *s, struct files_entry *e) {
	edit_name(s, e, false);
}
/* Files explicitly selected here go to one paired recipient, one transfer after the other. */
struct send_file {
	struct fop_list *list;
	fw89_screen *from; /* the folder screen */
	unsigned at;       /* the file being sent */
	uint32_t until;    /* id 0: tries to start its transfer until then */
	char peers[64][18], names[64][64];
	bool push[64];
	unsigned count, id, target, session;
	int progress;
	int poll;
};

static void recipient(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct send_file *f = fw89_screen_data(s);
	r->label = f->names[i][0] ? f->names[i] : fw89_tr("settings.bt_paired");
	r->second_line = f->push[i] && f->names[i][0] ? fw89_tr("files.push") : f->peers[i];
	r->label_scrolls = true;
	r->second_line_scrolls = true;
}

#define LINK_MS 10000 /* for the last transfer's connection to go */

static int send_start(struct send_file *f, unsigned session) {
	char path[FOP_PATH_MAX];
	fop_list_path(f->list, f->at, path);
	return fw89_bluetooth_start(f->peers[f->target], FW89_BT_PUSH, path, session);
}

/* The transfers ended, with result for the last one: 100 or a negative errno. */
static void send_ended(fw89_screen *s, int result) {
	struct send_file *f = fw89_screen_data(s);
	char text[500], line[80], name[256];
	unsigned n = f->list->n, sent = f->at;
	const char *why = result == -ENOTSUP ? "files.no_push"
	                  : result == -EPERM ? "files.declined"
	                                     : "files.send_failed";
	const char *hint = result == -ETIMEDOUT ? fw89_tr("settings.bt_check_range") : "";
	f->id = 0;
	if (sent < n)
		snprintf(name, sizeof(name), "%s", fop_list_name(f->list, sent));
	struct files_op o = {.from = f->from};
	fw89_screen_pop(s);
	if (result == 100) {
		fw89_toast_show(n > 1 ? fw89_trn("files.sent_files", (int)n, line, sizeof(line))
		                 : fw89_tr("files.sent"),
		        FW89_ICON_CHECK);
	} else if (!sent) {
		snprintf(text, sizeof(text), "%s%s%s", fw89_tr(why), *hint ? "\n" : "", hint);
		fw89_error_show(text);
	} else {
		of_n(text, sizeof(text), "files.part_sent", sent, n);
		snprintf(text + strlen(text), sizeof(text) - strlen(text), " %s\n%s%s%s",
		        fw89_tr("files.still_marked"), name, *hint ? "\n" : "", hint);
		files_warn(o.from, fw89_tr(why), text);
	}
}

static void send_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct send_file *f = fw89_screen_data(s);
	if (!f->id) {
		int rc = send_start(f, 0);
		if (rc > 0)
			f->id = (unsigned)rc;
		else if (rc != -EBUSY || (int32_t)(f->until - fw89_uptime_ms()) <= 0)
			send_ended(s, rc ? rc : -EIO);
		return;
	}
	int result = fw89_bluetooth_transfer(f->id, false);
	if (result >= 0 && result < 100) {
		if (result != f->progress) {
			f->progress = result;
			fw89_screen_rebuild(s);
		}
		return;
	}
	if (result == 100) {
		f->list->items[f->at++].err = 0;
		files_marks_done(folder_of(f->from), f->list);
		fw89_screen_rebuild(f->from);
	}
	if (result != 100 || f->at == f->list->n) {
		send_ended(s, result);
		return;
	}
	f->id = 0;
	f->progress = 0;
	f->until = fw89_uptime_ms() + LINK_MS;
	fw89_screen_rebuild(s);
}

static void send_build(fw89_screen *s) {
	struct send_file *f = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr(f->poll ? "files.sending" : "files.send_to"));
	if (f->poll > 0) {
		char percent[12], count[48];
		unsigned n = f->list->n, all = (f->at * 100 + (unsigned)f->progress) / n;
		snprintf(percent, sizeof(percent), "%u%%", all);
		fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
		fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP | FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY, FW89_COLOR_TEXT,
		        fop_list_name(f->list, f->at < n ? f->at : n - 1));
		if (n > 1)
			fw89_panel_add_text(s, root, 0, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY,
			        of_n(count, sizeof(count), "files.of", f->at + 1, n));
		fw89_panel_add_text(s, root, FW89_ELEMENT_SCROLLS, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY,
		        f->names[f->target][0] ? f->names[f->target] : f->peers[f->target]);
		fw89_panel_add_text(s, root, 0, FW89_TEXT_BODY, FW89_COLOR_ACCENT,
		        all ? percent : fw89_tr("files.sending"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.cancel"));
	} else {
		fw89_screen_set_list(s, f->count, FW89_ROW_DOUBLE, recipient, 0);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	}
}

static void send_confirm(fw89_screen *s, bool accept) {
	struct send_file *f = fw89_screen_data(s);
	if (!accept)
		return;
	int rc = send_start(f, f->session);
	if (rc < 0) {
		fw89_error_show(fw89_tr(rc == -EBUSY ? "files.bt_changed" : "files.send_failed"));
		return;
	}
	f->id = rc;
	f->poll = fw89_timer_start_repeating(fw89_screen_app(s), 250, send_poll, s);
	if (f->poll <= 0) {
		fw89_screen_pop(s);
		fw89_error_show(fw89_tr("files.send_failed"));
		return;
	}
	fw89_screen_rebuild(s);
}

static void send_activate(fw89_screen *s, unsigned row) {
	struct send_file *f = fw89_screen_data(s);
	if (f->poll > 0 || row >= f->count)
		return;
	struct fw89_bluetooth_details d;
	fw89_bluetooth_details(&d);
	f->target = row;
	f->session = d.session;
	if (!d.session) {
		send_confirm(s, true);
		return;
	}
	if (d.mode == FW89_BT_PUSH) {
		fw89_toast_show(fw89_tr("files.sending"), FW89_ICON_WARNING);
		return;
	}
	struct fw89_dialog warning = {
	        .icon = FW89_ICON_WARNING,
	        .title = fw89_tr("files.bt_switch"),
	        .subject = d.name[0] ? d.name : NULL,
	        .text = fw89_tr("files.bt_interrupt"),
	        .accept_label = fw89_tr("files.bt_send_now"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = send_confirm,
	};
	fw89_dialog_show(s, &warning);
}

static void send_destroy(fw89_screen *s) {
	struct send_file *f = fw89_screen_data(s);
	fw89_timer_stop(f->poll);
	if (f->id)
		fw89_bluetooth_transfer(f->id, true);
	fop_list_put(f->list);
	free(f);
}

static const struct fw89_screen_definition send_def = {
        .id = "bt-send", .build = send_build, .row_chosen = send_activate, .destroy = send_destroy};

static void send_files(fw89_screen *s, struct fop_list *list) {
	struct fw89_bluetooth_radio_status st;
	fw89_bluetooth_get_radio_status(&st);
	if (st.state != FW89_BT_READY) {
		fw89_error_show(fw89_tr(st.state == FW89_BT_OFF ? "files.enable_bt" : "files.bt_changed"));
		return;
	}
	struct send_file *f = calloc(1, sizeof(*f));
	if (f) {
		f->list = fop_list_hold(list);
		f->from = s;
		unsigned n = fw89_bluetooth_bonds((char *)f->peers, sizeof(f->peers));
		for (unsigned i = 0; i < n; i++) {
			unsigned reported;
			char *name = f->names[f->count];
			if (fw89_bluetooth_preferences(
			            f->peers[i], -1, NULL, NULL, &reported, name, sizeof(f->names[0])) < 0 ||
			        (reported & FW89_BT_NO_PUSH))
				continue;
			if (i != f->count)
				memcpy(f->peers[f->count], f->peers[i], 18);
			f->push[f->count++] = reported & FW89_BT_HAS_PUSH;
		}
		if (n && !f->count) {
			fop_list_put(f->list);
			free(f);
			fw89_error_show(fw89_tr("files.no_receivers"));
			return;
		}
		if (f->count && fw89_screen_push(fw89_screen_app(s), &send_def, f))
			return;
	}
	fw89_error_show(fw89_tr(f && !f->count ? "files.pair_bt" : "files.send_failed"));
	if (f)
		fop_list_put(f->list);
	free(f);
}

void files_send(fw89_screen *s, const char *path) {
	struct fop_list *list = fop_list_of(path, false);
	if (list)
		send_files(s, list);
	fop_list_put(list);
}

/* --- An archive of several entries ---------------------------------------------------------- */

static void open_archive_job(void *ctx) {
	struct files *f = ctx;
	char *arg = f->archive_arg;
	f->archive_arg = NULL;
	if (arg && fw89_app_start("archives", arg) < 0)
		fw89_error_show(fw89_tr("files.cant_create_zip"));
	free(arg);
}
/* Archive Manager receives an explicit destination and absolute sources.
 * The queue itself remains untouched, including pending moves. */
static bool archive_name(fw89_screen *s, const char *text, const char **why, void *context) {
	struct files *f = files_of(s);
	struct files_edit *ed = context;
	struct fop_list *l = ed->list;
	char dest[FOP_PATH_MAX];
	if (!*text || !strcmp(text, ".") || !strcmp(text, "..") || strchr(text, '/') ||
	        strchr(text, '\n') || fw89_file_name_utf16_units(text) > files_name_max(files_drive_of(ed->dir)) ||
	        fw89_path_join(ed->dir, text, dest, sizeof(dest))) {
		*why = fw89_tr("files.name_bad");
		return false;
	}
	struct stat st;
	int drive = files_drive_of(ed->dir);
	if (!files_drive_ready(drive)) {
		*why = files_error_text(dest, sizeof(dest), -ENODEV, drive);
		return false;
	}
	if (stat(ed->dir, &st)) {
		*why = fw89_tr("files.err_gone");
		return false;
	}
	if (!lstat(dest, &st)) {
		*why = fw89_tr("files.name_taken");
		return false;
	}
	size_t len = strlen(dest) + 16 + l->names_len + (size_t)l->n * strlen(l->dir);
	char *arg = malloc(len);
	if (!arg) {
		*why = fw89_tr("files.cant_create_zip");
		return false;
	}
	size_t n = snprintf(arg, len, "zip:%s\n@%d", dest, ed->level);
	for (unsigned i = 0; i < l->n; i++) {
		char src[FOP_PATH_MAX];
		fop_list_path(l, i, src);
		if (strchr(src, '\n') || fop_within(dest, src)) {
			free(arg);
			*why = fw89_tr("files.into_itself");
			return false;
		}
		for (unsigned j = 0; j < i; j++)
			if (fw89_name_equals(fop_list_name(l, i), fop_list_name(l, j))) {
				free(arg);
				*why = fw89_tr("files.err_twice");
				return false;
			}
		n += snprintf(arg + n, len - n, "\n%s", src);
	}
	free(f->archive_arg);
	f->archive_arg = arg;
	if (fw89_timer_start_once(f->app, 1, open_archive_job, f) < 0) {
		*why = fw89_tr("files.cant_create_zip");
		return false;
	}
	return true;
}
static void level_chosen(fw89_screen *s, int i) {
	struct files_folder *d = folder_of(s);
	struct files_edit *ed = d->edit;
	if (i < 0 || !ed || !ed->list)
		return;
	ed->level = i;
	const char *base = ed->list->n == 1 ? fop_list_name(ed->list, 0) : fw89_path_file_name(d->path);
	struct fw89_editor_definition def = {.text = base,
	        .extension = ".zip",
	        .title = fw89_tr("documents.zip"),
	        .max_characters = files_name_max(files_drive_of(d->path)),
	        .kind = FW89_EDITOR_FILE_NAME,
	        .done = archive_name};
	fw89_editor_push(fw89_screen_app(s), &def, ed);
}
static void zip_marked(fw89_screen *s, struct fop_list *l) {
	if (!l || !l->n) {
		fw89_error_show(fw89_tr("files.clip_empty"));
		return;
	}
	const char *levels[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
	struct files_edit *ed = files_edit_new(folder_of(s));
	if (!ed)
		return;
	ed->list = fop_list_hold(l);
	fw89_sheet(s, fw89_tr("files.zip_level"), levels, 10, 6, level_chosen);
}
void files_zip_clip(fw89_screen *s) {
	zip_marked(s, files_of(s)->clip);
}

/* A masked edit keeps every unrelated bit, including on a mixed selection. */
struct attribute_job {
	struct fop_list *list;
	unsigned set, clear;
	bool tree;
};
static int apply_to(fop *op, char *path, unsigned depth, const struct attribute_job *job) {
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	if (fop_stopped(op))
		return -ECANCELED;
	struct stat st;
	if (lstat(path, &st))
		return -errno;
	int err = 0;
	if (S_ISDIR(st.st_mode) && job->tree) {
		DIR *dp = opendir(path);
		if (!dp)
			return -errno;
		size_t len = strlen(path);
		struct dirent *de;
		while (!err && (errno = 0, de = readdir(dp))) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			if (snprintf(path + len, FOP_PATH_MAX - len, "/%s", de->d_name) >=
			        (int)(FOP_PATH_MAX - len))
				err = -ENAMETOOLONG;
			else
				err = apply_to(op, path, depth + 1, job);
			path[len] = 0;
		}
		if (!err && errno)
			err = -errno;
		closedir(dp);
	}
	if (err || fop_stopped(op))
		return err ? err : -ECANCELED;
	unsigned mask;
	int old = fw89_attributes(path, &mask);
	if (old < 0)
		return old;
	if (!mask && job->tree && S_ISDIR(st.st_mode))
		return 0;
	return fw89_attributes_change(path, job->set, job->clear);
}
static int attr_work(fop *op, void *ctx) {
	struct attribute_job *job = ctx;
	struct fop_list *l = job->list;
	char path[FOP_PATH_MAX];
	int first = 0;
	for (unsigned i = 0; i < l->n; i++) {
		fop_list_path(l, i, path);
		fop_at(op, fop_list_name(l, i), i + 1, l->n);
		int err = apply_to(op, path, 0, job);
		fop_item_done(op, i, err, err == -ECANCELED);
		if (err && !first)
			first = err;
		if (err == -ECANCELED)
			break;
	}
	return first;
}
static void attr_ended(fw89_screen *s, struct fop_list *l, const struct fop_progress *p) {
	files_marks_done(folder_of(s), l);
	files_refresh(files_of(s));
	if (p->err)
		files_error(s, "files.attributes", p->err, files_drive_of(l->dir));
	else
		fw89_toast_show(fw89_tr("files.attr_done"), FW89_ICON_CHECK);
}
static const struct files_job attr_job = {.run = attr_work,
        .release = free,
        .ended = attr_ended,
        .icon = FW89_ICON_INFO,
        .title = "files.attributes",
        .cant = "files.attributes"};
static void attr_confirm(fw89_screen *s, bool yes) {
	struct files *f = files_of(s);
	if (!yes || !f->dialog_list || files_busy(f))
		return;
	struct attribute_job *j = malloc(sizeof(*j));
	if (!j)
		return;
	*j = (struct attribute_job){f->dialog_list, f->set, f->clear, f->recursive};
	files_run(s, f->dialog_list, &attr_job, j);
}
static const unsigned bits[] = {
        FW89_ATTR_READONLY, FW89_ATTR_HIDDEN, FW89_ATTR_SYSTEM, FW89_ATTR_ARCHIVE};
static const char *const attrs[] = {
        "files.attr_ro", "files.attr_h", "files.attr_s", "files.attr_a"};
static void attr_choose(fw89_screen *s, int index) {
	struct files *f = files_of(s);
	bool one = f->dialog_list->n == 1, file = one && !f->has_dirs;
	if (index < 0)
		return;
	if ((unsigned)index < f->bit_count) {
		unsigned bit = bits[index];
		/* A single file is only ever switched; what a folder has needn't be what is in it. */
		if (f->set & bit) {
			f->set &= ~bit;
			if (!file)
				f->clear |= bit;
		} else if (f->clear & bit)
			f->clear &= ~bit;
		else if (file && f->attributes & bit)
			f->clear |= bit;
		else
			f->set |= bit;
	} else if ((unsigned)index == f->bit_count || index == (int)f->bit_count + 1) {
		if (!(f->set | f->clear))
			return;
		f->recursive = index == (int)f->bit_count + 1;
		char count[64];
		struct fw89_dialog dlg = {.icon = FW89_ICON_FILE,
		        .title = fw89_tr("files.attributes"),
		        .text = fw89_tr(f->recursive ? "files.attr_tree" : "files.apply_attr"),
		        .subject = f->dialog_list->n == 1
		                        ? fop_list_name(f->dialog_list, 0)
		                        : fw89_trn("files.items", f->dialog_list->n, count, sizeof(count)),
		        .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = attr_confirm};
		fw89_dialog_show(s, &dlg);
		return;
	}
	char buf[4][96];
	const char *items[6];
	unsigned n = f->bit_count;
	for (unsigned k = 0; k < n; k++) {
		bool on = ((f->attributes | f->set) & ~f->clear) & bits[k];
		bool as_is = one && !((f->set | f->clear) & bits[k]);
		snprintf(buf[k], sizeof(buf[k]), "%s  %s", fw89_tr(attrs[k]),
		        fw89_tr(file || as_is        ? (on ? "music.on" : "music.off")
		                : f->set & bits[k]   ? "files.attr_set"
		                : f->clear & bits[k] ? "files.attr_clear"
		                                     : "files.attr_keep"));
		items[k] = buf[k];
	}
	items[n++] = fw89_tr("files.apply_attr");
	if (f->has_dirs)
		items[n++] = fw89_tr("files.attr_tree");
	fw89_sheet(s, fw89_tr("files.attributes"), items, n, index == 99 ? 0 : index, attr_choose);
}
static void attributes(fw89_screen *s) {
	struct files *f = files_of(s);
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	if (!e || files_drive_readonly(files_drive_of(d->path)))
		return;
	char path[FOP_PATH_MAX];
	entry_path(path, sizeof(path), d, e->name);
	struct fop_list *l = d->marked ? files_marked_list(d) : fop_list_of(path, e->dir);
	if (!l)
		return;
	fop_list_path(l, 0, path);
	unsigned mask;
	int value = fw89_attributes(path, &mask);
	if (value < 0) {
		files_error(s, "files.attributes", value, files_drive_of(path));
		fop_list_put(l);
		return;
	}
	f->attributes = (unsigned)value;
	f->set = f->clear = 0;
	f->bit_count = mask & FW89_ATTR_HIDDEN ? 4 : 1;
	f->has_dirs = d->marked ? files_marked_dirs(d) : e->dir;
	ask_list(f, l);
	fop_list_put(l);
	attr_choose(s, 99);
}

/* --- The options sheet ---------------------------------------------------------------------- */

enum {
	OPT_OPEN,
	OPT_INSTALL,
	OPT_TEXT,
	OPT_HEX,
	OPT_COPY,
	OPT_MOVE,
	OPT_DELETE,
	OPT_UNINSTALL,
	OPT_RENAME,
	OPT_INFO,
	OPT_NEW,
	OPT_SEND,
	OPT_SELECT,
	OPT_ALL,
	OPT_NONE,
	OPT_TAG,
	OPT_ARCHIVE,
	OPT_ATTR,
	OPT_COUNT
};

/* A folder of /app whose entries can be uninstalled. */
static bool app_folder(const char *path) {
	return !strcmp(path, "/app/bin") || !strcmp(path, "/app/lib") ||
	       !strcmp(path, "/app/packages") || !strcmp(path, "/app/share");
}

/* The options for what is marked: only what makes sense for several. */
static unsigned marked_options(const struct files_folder *d, uint8_t ops[OPT_COUNT]) {
	bool readonly = files_drive_readonly(files_drive_of(d->path));
	unsigned n = 0;
	if (d->marked) {
		if (files_can_install(d, NULL))
			ops[n++] = OPT_INSTALL;
		ops[n++] = OPT_COPY;
		if (!readonly) {
			ops[n++] = OPT_MOVE;
			ops[n++] = OPT_DELETE;
		}
		if (fw89_bluetooth_is_supported() && !files_marked_dirs(d))
			ops[n++] = OPT_SEND;
		ops[n++] = OPT_INFO;
	}
	if (d->marked < d->n)
		ops[n++] = OPT_ALL;
	if (d->marked) {
		ops[n++] = OPT_NONE;
		if (!readonly)
			ops[n++] = OPT_ATTR;
	}
	return n;
}

/* The sheet's options for e: Open as text and as hex only for files; Install for packages and
   Java programs outside /app and the Java folders, Uninstall for what is in it. */
static unsigned option_list(
        const struct files_folder *d, const struct files_entry *e, uint8_t ops[OPT_COUNT]) {
	unsigned n = 0;
	int drive = files_drive_of(d->path);
	bool readonly = files_drive_readonly(drive);
	if (d->selecting)
		return marked_options(d, ops);
	for (unsigned i = 0; i < OPT_COUNT; i++) {
		if (i == OPT_ATTR && readonly)
			continue;
		if (i == OPT_ARCHIVE && (e->dir || strcasecmp(fw89_path_extension(e->name), "zip")))
			continue;
		if (i == OPT_TAG && (readonly || e->dir || strcasecmp(fw89_path_extension(e->name), "mp3")))
			continue;
		if (i == OPT_NONE)
			continue;
		if (i == OPT_SEND && (e->dir || !fw89_bluetooth_is_supported()))
			continue;
		if (i == OPT_INSTALL && !files_can_install(d, e) &&
		        (e->dir || drive == DRIVE_APPS || !files_is_package(e->name) ||
		                !fw89_store_available()))
			continue;
		if (i == OPT_UNINSTALL && !app_folder(d->path))
			continue;
		if (readonly && (i == OPT_MOVE || i == OPT_DELETE || i == OPT_RENAME || i == OPT_NEW))
			continue;
		if ((!e->dir && !e->package) || (i != OPT_TEXT && i != OPT_HEX))
			ops[n++] = (uint8_t)i;
	}
	return n;
}

static void show_marked_info(fw89_screen *from, const char *path, const struct fop_scan *scan);

static void marked_chosen(fw89_screen *s, uint8_t option) {
	struct files *f = files_of(s);
	if (option == OPT_ALL || option == OPT_NONE) {
		if (option == OPT_ALL)
			files_select(s, true);
		else
			files_select_none(s);
		return;
	}
	struct fop_list *list = files_marked_list(folder_of(s));
	if (!list || !list->n) {
		if (!list)
			fw89_error_show(files_error_text((char[96]){0}, 96, -ENOMEM, DRIVE_NONE));
		fop_list_put(list);
		return;
	}
	switch (option) {
		case OPT_COPY:
		case OPT_MOVE:
			files_push_picker(s, option == OPT_COPY ? FOP_COPY : FOP_MOVE, list);
			break;
		case OPT_DELETE:
			ask_list(f, list);
			scan_list(s, list, NULL, ask_delete_marked, FOP_DELETE);
			break;
		case OPT_INSTALL:
			files_install(s, list);
			break;
		case OPT_SEND:
			send_files(s, list);
			break;
		default:
			ask_list(f, list);
			scan_list(s, list, NULL, show_marked_info, FOP_SCAN);
			break;
	}
	fop_list_put(list);
}

static void option_chosen(fw89_screen *s, int index) {
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	char path[FOP_PATH_MAX];
	if (index < 0)
		return;
	if ((unsigned)index >= d->extra) {
		files_extra(s, index - (int)d->extra);
		return;
	}
	if (!d->n || !e) {
		edit(s, NULL);
		return;
	}
	entry_path(path, sizeof(path), d, e->name);
	uint8_t ops[OPT_COUNT];
	if ((unsigned)index >= option_list(d, e, ops))
		return;
	if (ops[index] == OPT_ATTR) {
		attributes(s);
		return;
	}
	if (d->selecting) {
		marked_chosen(s, ops[index]);
		return;
	}
	struct fop_list *list = NULL;
	switch (ops[index]) {
		case OPT_ARCHIVE:
			fw89_app_start("archives", path);
			break;
		case OPT_TAG:
			files_tags(s, path, false);
			break;
		case OPT_OPEN:
			files_open_entry(s, files_focus(s));
			break;
		case OPT_TEXT:
		case OPT_HEX: {
			/* Any file in the viewer (apps/viewer), as text or hex rows; Back returns here. */
			char arg[FOP_PATH_MAX + 8];
			snprintf(arg, sizeof(arg), "%s:%s", ops[index] == OPT_TEXT ? "text" : "hex", path);
			fw89_app_start("viewer", arg);
			break;
		}
		case OPT_COPY:
		case OPT_MOVE:
			list = fop_list_of(path, e->dir);
			if (list)
				files_push_picker(s, ops[index] == OPT_COPY ? FOP_COPY : FOP_MOVE, list);
			break;
		case OPT_DELETE:
			if (e->dir)
				scan_folder(s, path, ask_delete, FOP_DELETE);
			else
				ask_delete(s, path, NULL);
			break;
		case OPT_INSTALL:
			if (files_is_package(e->name)) {
				files_ask_install_package(s, path);
				break;
			}
			list = fop_list_of(path, false);
			files_install(s, list);
			break;
		case OPT_UNINSTALL:
			ask_uninstall(s, e, path);
			break;
		case OPT_RENAME:
			edit(s, e);
			break;
		case OPT_SEND:
			list = fop_list_of(path, false);
			if (list)
				send_files(s, list);
			break;
		case OPT_SELECT:
		case OPT_ALL:
			files_select(s, ops[index] == OPT_ALL);
			break;
		case OPT_INFO:
			files_push_info(s, path);
			break;
		default:
			edit(s, NULL);
			break;
	}
	fop_list_put(list);
}

void files_create_zip(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	if (!e || files_drive_readonly(files_drive_of(d->path)))
		return;
	char path[FOP_PATH_MAX];
	entry_path(path, sizeof(path), d, e->name);
	struct fop_list *list = d->marked ? files_marked_list(d) : fop_list_of(path, e->dir);
	if (list) {
		zip_marked(s, list);
		fop_list_put(list);
	}
}
static const char *const option_keys[OPT_COUNT] = {NULL, "files.install_package", "files.open_text",
        "files.open_hex", "files.copy", "files.move", "files.delete", "files.uninstall",
        "files.rename", "files.info", "files.new_folder", "files.send_bt", "ui.select",
        "files.select_all", "files.select_none", "files.edit_tags", "archives.name",
        "files.attributes"};

int files_option(fw89_screen *s, const char *key) {
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	uint8_t ops[OPT_COUNT];
	if (!strcmp(key, "documents.zip") && d->n && e) {
		files_create_zip(s);
		return 0;
	}
	unsigned n = d->n && e ? option_list(d, e, ops) : 0;
	d->extra = n;
	for (unsigned i = 0; i < n; i++)
		if (option_keys[ops[i]] && !strcmp(option_keys[ops[i]], key)) {
			option_chosen(s, (int)i);
			return 0;
		}
	return -ENOENT;
}

void files_options(fw89_screen *s) {
	const char *const *keys = option_keys;
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	const char *items[OPT_COUNT + 10];
	if (!d->n || !e) {
		d->extra = files_drive_ready(files_drive_of(d->path)) && !d->err &&
		           !files_drive_readonly(files_drive_of(d->path));
		if (d->extra)
			items[0] = "files.new_folder";
		unsigned count = d->extra + files_more(s, items + d->extra);
		files_menu(s, fw89_tr("ui.options"), items, count, option_chosen);
		return;
	}
	uint8_t ops[OPT_COUNT];
	unsigned n = option_list(d, e, ops);
	char path[FOP_PATH_MAX];
	entry_path(path, sizeof(path), d, e->name);
	const char *open =
	        !e->dir && fw89_file_get_kind(path) == FW89_FILE_AUDIO ? "files.play" : "files.open";
	for (unsigned i = 0; i < n; i++)
		items[i] = ops[i] == OPT_OPEN ? open : keys[ops[i]];
	d->extra = n;
	n += files_more(s, items + n);
	files_menu(s, fw89_tr("ui.options"), items, n, option_chosen);
}

/* --- Info ----------------------------------------------------------------------------------- */

#define INFO_ROWS 10

struct files_info {
	unsigned n;
	const char *label[INFO_ROWS]; /* string keys */
	char value[INFO_ROWS][FOP_PATH_MAX];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct files_info *in = fw89_screen_data(s);
	r->label = fw89_tr(in->label[i]);
	r->second_line = in->value[i];
	r->second_line_large = true;
	r->second_line_scrolls = true;
}

static void info_build(fw89_screen *s) {
	struct files_info *in = fw89_screen_data(s);
	files_front(s);
	fw89_screen_set_title(s, fw89_tr("files.info_title"));
	fw89_screen_set_list(s, in->n, FW89_ROW_DOUBLE, info_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_destroy(fw89_screen *s) {
	files_screen_gone(s);
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition info_def = {
        .id = "file-info", .build = info_build, .destroy = info_destroy};

/* 7654321 as "7,654,321" (the language's separator). */
static void grouped(char *buf, size_t len, uint64_t v) {
	char digits[24];
	const char *sep = fw89_tr("files.thousands");
	size_t n = (size_t)snprintf(digits, sizeof(digits), "%llu", (unsigned long long)v), o = 0;
	for (size_t i = 0; i < n && o + strlen(sep) + 2 < len; i++) {
		if (i && (n - i) % 3 == 0)
			o += (size_t)snprintf(buf + o, len - o, "%s", sep);
		buf[o++] = digits[i];
	}
	buf[o] = '\0';
}

static void add(struct files_info *in, const char *label, const char *value) {
	in->label[in->n] = label;
	snprintf(in->value[in->n], sizeof(in->value[0]), "%s", value);
	in->n++;
}

static void file_type(char *buf, size_t len, const char *path, bool dir) {
	char ext[16];
	const char *e = fw89_path_extension(path);
	size_t i = 0;
	if (dir) {
		snprintf(buf, len, "%s", fw89_tr("files.type_folder"));
		return;
	}
	for (; e[i] && i + 1 < sizeof(ext); i++)
		ext[i] = (char)(e[i] >= 'a' && e[i] <= 'z' ? e[i] - 32 : e[i]);
	ext[i] = '\0';
	if (fw89_file_get_kind(path) == FW89_FILE_AUDIO) {
		uint32_t id = fw89_media_find_song_by_path(path);
		struct fw89_media_song *song = malloc(sizeof(*song));
		if (id != FW89_MEDIA_NONE && song && fw89_media_get_song(id, song) == 0)
			snprintf(ext, sizeof(ext), "%s", fw89_media_format_name(song->format));
		free(song);
		files_subst(buf, len, "files.type_audio", "fmt", ext);
	} else if (ext[0]) {
		files_subst(buf, len, "files.type_file", "ext", ext);
	} else {
		snprintf(buf, len, "%s", fw89_tr("files.type_plain"));
	}
}

/* "4.2 MB (4,404,019 bytes)" */
static void size_text(char *buf, size_t len, uint64_t bytes) {
	char a[24], b[32], d[128];
	fw89_format_size(a, sizeof(a), bytes);
	grouped(b, sizeof(b), bytes);
	files_subst(d, sizeof(d), "files.size_bytes", "size", a);
	const char *at = strstr(d, "{bytes}");
	if (at)
		snprintf(buf, len, "%.*s%s%s", (int)(at - d), d, b, at + 7);
	else
		snprintf(buf, len, "%s", d);
}

static void show_marked_info(fw89_screen *from, const char *path, const struct fop_scan *scan) {
	struct files_info *in = calloc(1, sizeof(*in));
	const struct fop_list *list = files_of(from)->dialog_list;
	char c[160], parent[FOP_PATH_MAX];
	if (!in)
		return;
	add(in, "files.marked_label", fw89_trn("files.items", (int)list->n, c, sizeof(c)));
	add(in, "files.contains", fw89_trn("files.n_files", (int)scan->files, c, sizeof(c)));
	snprintf(c, sizeof(c), "%u", (unsigned)scan->dirs);
	add(in, "files.folders", c);
	size_text(c, sizeof(c), scan->bytes);
	add(in, "files.size", c);
	snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(path), path);
	files_display_path(c, sizeof(c), parent);
	add(in, "files.location", c);
	if (!fw89_screen_push(fw89_screen_app(from), &info_def, in))
		free(in);
}

static void show_info(fw89_screen *from, const char *path, const struct fop_scan *result) {
	struct files_info *in = calloc(1, sizeof(*in));
	struct stat st;
	char a[64], c[160];
	if (!in)
		return;
	if (stat(path, &st) != 0) {
		files_error(from, "files.info_title", -errno, err_drive(path, NULL));
		free(in);
		return;
	}
	bool dir = S_ISDIR(st.st_mode);
	struct fop_scan scan = {.bytes = (uint64_t)st.st_size, .files = 1};
	if (dir && !result) {
		free(in);
		scan_folder(from, path, show_info, FOP_SCAN);
		return;
	}
	if (dir)
		scan = *result;
	add(in, "files.name_label", fw89_path_file_name(path));
	if ((dir ? fw89_path_is_within(path, "/app/share") : files_is_package(path)) &&
	        !fw89_store_title(path, c, sizeof(c)))
		add(in, "files.package", c);
	file_type(c, sizeof(c), path, dir);
	add(in, "files.type", c);
	fw89_format_size(a, sizeof(a), scan.bytes);
	if (dir) {
		add(in, "files.size", a);
		add(in, "files.contains", fw89_trn("files.n_files", scan.files, c, sizeof(c)));
	} else {
		size_text(c, sizeof(c), scan.bytes);
		add(in, "files.size", c);
		uint32_t id = fw89_file_get_kind(path) == FW89_FILE_AUDIO ? fw89_media_find_song_by_path(path)
		                                                      : FW89_MEDIA_NONE;
		struct fw89_media_song *song = id != FW89_MEDIA_NONE ? malloc(sizeof(*song)) : NULL;
		if (song && fw89_media_get_song(id, song) == 0 && song->duration_ms) {
			uint32_t sec = song->duration_ms / 1000;
			snprintf(a, sizeof(a), "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
			add(in, "files.length", a);
		}
		free(song);
	}
	if (st.st_mtime > 0) {
		struct fw89_date_time t = {0};
		fw89_local_time_from_unix((uint32_t)st.st_mtime, &t);
		snprintf(a, sizeof(a), "%02d.%02d.%04d %02d:%02d", t.day, t.month, t.year, t.hour, t.minute);
		add(in, "files.modified", a);
	}
	char parent[FOP_PATH_MAX];
	snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(path), path);
	files_display_path(c, sizeof(c), parent);
	add(in, "files.location", c);
	add(in, "files.path", path);
	unsigned mask;
	int flags = fw89_attributes(path, &mask);
	if (flags >= 0 && mask) {
		char letters[5];
		unsigned k = 0;
		for (unsigned i = 0; i < 4; i++)
			if (mask & bits[i])
				letters[k++] = flags & bits[i] ? "RHSA"[i] : '-';
		letters[k] = 0;
		add(in, "files.attributes", letters);
	}
	if (!fw89_screen_push(fw89_screen_app(from), &info_def, in))
		free(in);
}

void files_push_info(fw89_screen *from, const char *path) {
	show_info(from, path, NULL);
}

void files_new_dir(fw89_screen *s) {
	edit_name(s, NULL, false);
}

/* A clipboard list stores full paths. A paste takes a snapshot, so cancelled
 * pickers and failed scans cannot consume queue entries. */
void files_clip_free(struct files *f) {
	fop_list_put(f->clip);
	fop_list_put(f->pending_list);
	f->clip = f->pending_list = NULL;
}
static void remove_item(struct fop_list *l, unsigned i) {
	if (i >= l->n)
		return;
	memmove(l->items + i, l->items + i + 1, (l->n - i - 1) * sizeof(*l->items));
	l->n--;
}
void files_clip_done(struct files *f, struct fop_list *l) {
	for (unsigned i = l->n; i > 0; i--)
		if (!l->items[i - 1].err && !l->items[i - 1].skipped)
			remove_item(f->clip, i - 1);
	if (!f->clip->n) {
		fop_list_put(f->clip);
		f->clip = NULL;
	}
}
static const char *source(struct fop_list *l, unsigned i) {
	return l->names + l->items[i].name;
}
static void change_confirm(fw89_screen *s, bool yes) {
	struct files *f = files_of(s);
	if (yes && f->clip && f->clip_index < f->clip->n)
		f->clip->items[f->clip_index].move = !f->clip->items[f->clip_index].move;
}
static void clip_action(fw89_screen *s, int i) {
	struct files *f = files_of(s);
	if (i < 0 || !f->clip || f->clip_index >= f->clip->n)
		return;
	const char *path = source(f->clip, f->clip_index);
	if (i == 0)
		remove_item(f->clip, f->clip_index);
	else if (i == 1) {
		if (files_drive_readonly(files_drive_of(path))) {
			fw89_error_show(fw89_tr("files.read_only"));
			return;
		}
		struct fw89_dialog dlg = {.icon = FW89_ICON_COPY,
		        .title = fw89_tr("files.change_intent"),
		        .subject = fw89_path_file_name(path),
		        .text = fw89_tr(
		                f->clip->items[f->clip_index].move ? "files.clip_copy" : "files.clip_move"),
		        .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = change_confirm};
		fw89_dialog_show(s, &dlg);
	} else if (i == 2) {
		char parent[FOP_PATH_MAX];
		snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(path), path);
		files_navigate(s, parent, fw89_path_file_name(path));
	}
}
enum {
	CLIP_PAGE = 21
};
static void clip_page(fw89_screen *s, unsigned base);
static void review_chosen(fw89_screen *s, int i) {
	struct files *f = files_of(s);
	if (i < 0 || !f->clip)
		return;
	if (i == 0) {
		files_clip_free(f);
		return;
	}
	unsigned base = f->clip_page;
	if (base && --i == 0) {
		clip_page(s, base - CLIP_PAGE);
		return;
	}
	if (i > CLIP_PAGE) {
		clip_page(s, base + CLIP_PAGE);
		return;
	}
	f->clip_index = base + i - 1;
	const char *items[] = {fw89_tr("files.remove_link"), fw89_tr("files.change_intent"),
	        fw89_tr("files.show_in_folder")};
	fw89_sheet(s, source(f->clip, f->clip_index), items, 3, 0, clip_action);
}
static void clip_page(fw89_screen *s, unsigned base) {
	struct files *f = files_of(s);
	struct fop_list *l = f->clip;
	if (!l || base >= l->n) {
		fw89_toast_show(fw89_tr("files.clip_empty"), FW89_ICON_INFO);
		return;
	}
	f->clip_page = base;
	const char *items[CLIP_PAGE + 3] = {fw89_tr("files.clear_clip")};
	int count = 1;
	if (base)
		items[count++] = fw89_tr("files.page_up");
	int first = count;
	unsigned n = l->n - base > CLIP_PAGE ? CLIP_PAGE : l->n - base;
	char (*text)[280] = calloc(n, sizeof(*text));
	if (!text) {
		fw89_error_show(fw89_tr("ui.no_memory"));
		return;
	}
	for (unsigned i = 0; i < n; i++) {
		snprintf(text[i], 280, "%s · %s",
		        fw89_tr(l->items[base + i].move ? "files.move" : "files.copy"),
		        fop_list_name(l, base + i));
		items[count++] = text[i];
	}
	if (base + n < l->n)
		items[count++] = fw89_tr("files.page_down");
	char title[80];
	snprintf(title, sizeof(title), "%s · %u", fw89_tr("files.clipboard"), l->n);
	fw89_sheet(s, title, items, count, first, review_chosen);
	free(text);
}
void files_clipboard(fw89_screen *s) {
	clip_page(s, 0);
}
static void transfer_yes(fw89_screen *s, bool yes) {
	struct files *f = files_of(s);
	struct fop_list *l = f->pending_list;
	f->pending_list = NULL;
	if (yes && l)
		files_pick_at(s, f->transfer_kind, l, l->direct ? f->other->path : folder_of(s)->path);
	fop_list_put(l);
}
static void transfer_ask(fw89_screen *s, struct fop_list *l, int kind, const char *path) {
	struct files *f = files_of(s);
	int drive = files_drive_of(path);
	if (!files_drive_ready(drive) || files_drive_readonly(drive)) {
		files_error(s, "files.paste", -EROFS, drive);
		return;
	}
	fop_list_put(f->pending_list);
	f->pending_list = fop_list_hold(l);
	f->transfer_kind = kind;
	char buf[64], at[FOP_PATH_MAX + 32];
	files_display_path(at, sizeof(at), path);
	struct fw89_dialog dlg = {.icon = kind == FOP_MOVE ? FW89_ICON_ARROW_RIGHT : FW89_ICON_COPY,
	        .title = fw89_tr(l->direct ? (kind == FOP_MOVE ? "files.move_panel"
	                                                                         : "files.copy_panel")
	                                                     : "files.paste"),
	        .subject = fw89_trn("files.items", l->n, buf, sizeof(buf)),
	        .text = at,
	        .accept_label = fw89_tr("ui.ok"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = transfer_yes};
	fw89_dialog_show(s, &dlg);
}
void files_transfer(fw89_screen *s, int kind, bool direct) {
	struct files *f = files_of(s);
	struct files_folder *d = folder_of(s);
	struct files_entry *e = focused(s);
	if (!e)
		return;
	char path[FOP_PATH_MAX];
	entry_path(path, sizeof(path), d, e->name);
	struct fop_list *l = d->marked ? files_marked_list(d) : fop_list_of(path, e->dir);
	if (!l)
		return;
	if (direct) {
		if (f->other && strcmp(f->other->path, d->path)) {
			l->direct = true;
			transfer_ask(s, l, kind, f->other->path);
		} else
			files_push_picker(s, kind, l);
		fop_list_put(l);
		return;
	}
	if (!f->clip)
		f->clip = fop_list_new("");
	struct fop_list *q = f->clip;
	if (!q) {
		fop_list_put(l);
		return;
	}
	q->clipboard = true;
	unsigned before = q->n;
	bool queued = false;
	int err = 0;
	for (unsigned i = 0; i < l->n && !err && !queued; i++) {
		fop_list_path(l, i, path);
		bool duplicate = false;
		/* The current selection consists of distinct siblings. Compare it
		   only with paths queued by earlier commands. */
		for (unsigned j = 0; j < before; j++) {
			const char *src = source(q, j);
			if (same_path(src, path)) {
				duplicate = true;
				if (q->items[j].move != (kind == FOP_MOVE)) {
					if (l->n == 1) {
						f->clip_index = j;
						clip_action(s, 1);
						fop_list_put(l);
						return;
					}
					queued = true;
				}
				break;
			}
			if (fop_within(src, path) || fop_within(path, src)) {
				queued = true;
				break;
			}
		}
		if (duplicate || queued)
			continue;
		struct stat st;
		if (lstat(path, &st)) {
			err = -errno;
			break;
		}
		err = fop_list_add(q, path, l->items[i].dir);
		if (!err) {
			struct fop_item *it = q->items + q->n - 1;
			it->move = kind == FOP_MOVE;
		}
	}
	fop_list_put(l);
	if (err || queued) {
		q->n = before;
		if (queued)
			fw89_error_show(fw89_tr("files.clip_has"));
		else
			files_error(s, "files.clipboard", err, files_drive_of(d->path));
		return;
	}
	char msg[96];
	snprintf(msg, sizeof(msg), "%s · %u", fw89_tr("files.clipboard"), q->n);
	fw89_toast_show(msg, FW89_ICON_CHECK);
}
void files_paste(fw89_screen *s) {
	struct fop_list *q = files_of(s)->clip;
	if (!q || !q->n) {
		files_clipboard(s);
		return;
	}
	struct files_folder *d = folder_of(s);
	struct fop_list *l = fop_list_new("");
	if (!l)
		return;
	l->clipboard = true;
	const char *why = NULL;
	int kind = FOP_MOVE, err = 0;
	for (unsigned i = 0; i < q->n && !err && !why; i++) {
		char dest[FOP_PATH_MAX];
		if (fw89_path_join(d->path, fop_list_name(q, i), dest, sizeof(dest))) {
			err = -ENAMETOOLONG;
			break;
		}
		if (fop_within(d->path, source(q, i))) {
			why = "files.into_itself";
			break;
		}
		for (unsigned j = 0; j < q->n; j++)
			if (fop_within(source(q, j), dest) && (i != j || q->items[i].move)) {
				why = i == j ? "files.already_here" : "files.name_taken";
				break;
			}
		if (why)
			break;
		err = fop_list_add(l, source(q, i), q->items[i].dir);
		if (err)
			break;
		uint32_t offset = l->items[i].name;
		l->items[i] = q->items[i];
		l->items[i].name = offset;
		l->items[i].stays =
		        l->items[i].move && files_drive_of(source(q, i)) == files_drive_of(d->path);
		if (!l->items[i].stays)
			kind = FOP_COPY;
	}
	if (why)
		fw89_error_show(fw89_tr(why));
	else if (err)
		files_error(s, "files.paste", err, files_drive_of(d->path));
	else
		transfer_ask(s, l, kind, d->path);
	fop_list_put(l);
}
