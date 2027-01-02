/* SPDX-License-Identifier: MIT */
/*
 * Installing .jar files as Java programs (doc/java-games.md, "Installing a game"): what there is
 * and what is installed already is read behind a progress dialog, then come the choice of the
 * drive and the question, then jarinst.c's work and its result.
 */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "install.h"

static bool ends(const char *name, const char *ext) {
	return !strcasecmp(fw89_path_extension(name), ext);
}

bool files_can_install(const struct files_folder *d, const struct files_entry *e) {
	char path[FOP_PATH_MAX], jar[FOP_PATH_MAX];
	bool any = false;
	if (!files_own_app("j2me"))
		return false;
	for (unsigned i = 0; i < d->n; i++) {
		const struct files_entry *k = &d->e[i];
		if (e ? k != e : !k->marked)
			continue;
		if (k->dir || (!files_is_jar(k->name) && !ends(k->name, "jad")))
			return false;
		any |= files_is_jar(k->name);
	}
	if (snprintf(path, sizeof(path), "%s/%s", d->path, e ? e->name : "x.jar") >= (int)sizeof(path))
		return false;
	if (!any && e)
		any = jar_of_jad(path, jar, sizeof(jar));
	return any && !jar_in_folder(path, files_drive_root(files_drive_of(d->path)));
}

/* --- The result ------------------------------------------------------------------------------ */

static const char *reason(char *buf, size_t len, const struct jarinst_item *it, int drive) {
	switch (it->err) {
		case JARINST_DAMAGED:
			return fw89_tr("files.err_jar");
		case JARINST_NO_MIDLET:
			return fw89_tr("files.err_midlet");
		case JARINST_TWICE:
			return fw89_tr("files.err_same");
		case JARINST_STUCK:
			return files_subst(buf, len, "files.err_stuck", "name", it->name);
		default:
			return files_error_text(buf, len, it->err, drive);
	}
}

/* The drive an error is about: the card when it is gone, else where it was to go. */
static int blamed(const struct jarinst *j, const struct jarinst_item *it) {
	int from = files_drive_of(j->list->dir);
	const char *to = it->old ? it->old : j->root;
	if (from == DRIVE_CARD && !files_drive_ready(from))
		return from;
	return to ? files_drive_of(to) : from;
}

static void message(fw89_screen *s, const char *title, const char *text) {
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = title,
	        .text = text,
	        .dismiss_label = fw89_tr("ui.ok")};
	fw89_dialog_show(s, &d);
}

static void add(char *text, size_t len, const char *more) {
	size_t n = strlen(text);
	snprintf(text + n, len - n, "%s%s", n ? "\n" : "", more);
}

/* What didn't work, with the first reason of its own. */
static void failed(fw89_screen *s, const struct jarinst *j, bool stopped) {
	const struct jarinst_item *bad = NULL;
	char text[500] = "", line[300], why[160], n[12], all[12];
	for (unsigned i = 0; i < j->list->n; i++) {
		const struct jarinst_item *it = &j->items[i];
		if (!it->same && it->err && it->err != -ECANCELED &&
		        (!bad || it->err == -ENOSPC || it->err == -ENODEV))
			bad = it;
	}
	if (j->programs > 1) {
		snprintf(n, sizeof(n), "%u", j->installed);
		snprintf(all, sizeof(all), "%u", j->programs);
		files_subst(line, sizeof(line), "files.part_installed", "n", all);
		char *at = strstr(line, "{i}");
		if (at)
			snprintf(text, sizeof(text), "%.*s%s%s", (int)(at - line), line, n, at + 3);
		/* Of a selection, not of one entry whose folder has nothing marked. */
		if (j->list->n > 1 && files_drive_ready(files_drive_of(j->list->dir)))
			add(text, sizeof(text), fw89_tr("files.still_marked"));
	}
	if (bad) {
		const char *r = reason(why, sizeof(why), bad, blamed(j, bad));
		if (j->programs > 1 && bad->name && bad->err != JARINST_STUCK)
			snprintf(line, sizeof(line), "%s: %s", bad->name, r);
		else
			snprintf(line, sizeof(line), "%s", r);
		add(text, sizeof(text), line);
	}
	if (j->old_left[0])
		add(text, sizeof(text), files_subst(line, sizeof(line), "files.old_left", "name", j->old_left));
	message(s, fw89_tr(stopped          ? "files.stopped"
	                   : j->installed ? "files.part_title"
	                                  : "files.cant_install"), text);
}

static void run_chosen(fw89_screen *s, bool left) {
	if (left)
		fw89_app_start("j2me", files_of(s)->dialog_path);
}

static void installed(fw89_screen *s, struct fop_list *list, const struct fop_progress *p) {
	struct files *f = files_of(s);
	struct jarinst *j = f->jars;
	const struct jarinst_item *one = NULL;
	char text[200];
	for (unsigned i = 0; i < j->list->n; i++)
		if (j->items[i].at) {
			one = &j->items[i];
			jars_changed(one->at);
		}
	files_marks_done(fw89_screen_data(s), list);
	files_refresh(f);
	if (p->err == -ECANCELED && !j->installed) {
		fw89_toast_show(fw89_tr("files.stopped"), FW89_ICON_X);
	} else if (p->err || j->installed < j->programs || !one) {
		failed(s, j, p->err == -ECANCELED);
	} else if (j->programs > 1) {
		fw89_toast_show(fw89_trn("files.installed_n", (long)j->installed, text, sizeof(text)),
		        FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
	} else if (f->jars_run && !f->op.cancelled && !j->old_left[0]) {
		fw89_app_start("j2me", one->at);
	} else {
		snprintf(f->dialog_path, sizeof(f->dialog_path), "%s", one->at);
		files_subst(text, sizeof(text), j->old_left[0] ? "files.old_left" : "files.installed_text", "name",
		        j->old_left);
		struct fw89_dialog d = {.icon = FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_NORMAL,
		        .title = fw89_tr("files.installed_title"),
		        .subject = one->name,
		        .text = text,
		        .accept_label = fw89_tr("files.run"),
		        .dismiss_label = fw89_tr("ui.ok"),
		        .answered = run_chosen};
		fw89_dialog_show(s, &d);
	}
}

/* --- The questions --------------------------------------------------------------------------- */

/* The program that is replaced and runs now, or NULL. */
static const struct jarinst_item *running(const struct jarinst *j) {
	char path[FW89_JAVA_PATH_MAX + 1];
	for (unsigned i = 0; i < j->list->n; i++) {
		const struct jarinst_item *it = &j->items[i];
		if (it->old && !it->err && java_running(path, sizeof(path)) && !strcasecmp(path, it->old))
			return it;
	}
	return NULL;
}

static void chosen(fw89_screen *s, bool left) {
	static const struct files_job job = {.run = jarinst_run,
	        .release = jarinst_put,
	        .ended = installed,
	        .icon = FW89_ICON_CARDS,
	        .title = "files.installing",
	        .cant = "files.cant_install"};
	struct files *f = files_of(s);
	struct jarinst *j = f->jars;
	uint64_t avail, total, bsize;
	if (!left || !j || files_busy(f))
		return;
	for (unsigned i = 0; i < 2; i++) {
		if (!j->roots[i] || !files_space(files_drive_of(j->roots[i]), &avail, &total, &bsize))
			continue;
		uint64_t need = jarinst_need(j, j->roots[i], bsize);
		if (need > avail) {
			files_space_dialog(s, need, avail);
			return;
		}
	}
	if (running(j))
		java_close();
	files_run(s, j->list, &job, jarinst_hold(j));
}

static void ask(fw89_screen *s) {
	struct files *f = files_of(s);
	const struct jarinst *j = f->jars;
	const struct jarinst_item *one = NULL;
	char title[96], name[140] = "", meta[80], size[24], free_s[40], text[500] = "", line[200];
	uint64_t avail, total, bsize, bytes = 0;
	for (unsigned i = 0; i < j->list->n; i++) {
		const struct jarinst_item *it = &j->items[i];
		if (it->same || it->err)
			continue;
		one = it;
		bytes += it->jar_bytes + it->jad_bytes;
	}
	if (running(j))
		add(text, sizeof(text),
		        files_subst(line, sizeof(line), "files.install_running", "name", running(j)->name));
	if (j->programs > 1) {
		fw89_trn("files.install_n", (long)j->good, title, sizeof(title));
		if (j->replaces)
			add(text, sizeof(text), fw89_trn("files.replaces_n", (long)j->replaces, line, sizeof(line)));
		if (j->good < j->programs)
			add(text, sizeof(text),
			        fw89_trn("files.not_installed_n", (long)(j->programs - j->good), line, sizeof(line)));
	} else {
		snprintf(title, sizeof(title), "%s",
		        fw89_tr(one->old ? "files.replace_title" : "files.install_title"));
		snprintf(name, sizeof(name), "%s%s%s", one->name, one->version[0] ? " " : "", one->version);
		if (one->old && !strcmp(one->old_version, one->version))
			add(text, sizeof(text), fw89_tr("files.replaces_same"));
		else if (one->old)
			add(text, sizeof(text), files_subst(line, sizeof(line), "files.replaces", "version",
			                                one->old_version[0] ? one->old_version : "–"));
		else if (f->jars_run)
			add(text, sizeof(text), fw89_tr("files.install_text"));
	}
	if (!text[0])
		add(text, sizeof(text), fw89_tr(j->programs > 1 ? "files.install_places" : "files.install_place"));
	const char *root = j->good == 1 && one->old ? one->old : j->root;
	fw89_format_size(size, sizeof(size), bytes);
	snprintf(meta, sizeof(meta), "%s", size);
	if (files_space(files_drive_of(root), &avail, &total, &bsize)) {
		files_free_text(free_s, sizeof(free_s), avail);
		snprintf(meta, sizeof(meta), "%s%s%s", size,
		        fw89_theme_size(FW89_SIZE_SCREEN_W) < 200 ? "·" : " · ", free_s);
	}
	struct fw89_dialog d = {.icon = FW89_ICON_CARDS,
	        .tone = FW89_DIALOG_NORMAL,
	        .title = title,
	        .subject = name[0] ? name : NULL,
	        .subject_info = meta,
	        .text = text,
	        .accept_label = fw89_tr(one->old && j->programs == 1 ? "files.replace" : "files.install"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = chosen};
	fw89_dialog_show(s, &d);
}

static void place_chosen(fw89_screen *s, int index) {
	struct files *f = files_of(s);
	if (index < 0 || !f->jars || files_busy(f))
		return;
	f->jars->root = f->jars->roots[index];
	ask(s);
}

static void looked(fw89_screen *s, struct fop_list *list, const struct fop_progress *p) {
	struct files *f = files_of(s);
	struct jarinst *j = f->jars;
	(void)list;
	/* Cancel can come once all is read. */
	if (p->err == -ECANCELED || f->op.cancelled)
		return;
	if (p->err) {
		files_error(s, "files.cant_install", p->err, files_drive_of(j->list->dir));
	} else if (!j->good) {
		failed(s, j, false);
	} else if (j->roots[1] && j->replaces < j->good && !f->jars_run) {
		const char *const places[] = {files_drive_name(DRIVE_PHONE), files_drive_name(DRIVE_CARD)};
		fw89_sheet(s, fw89_tr("files.install_where"), places, 2, 0, place_chosen);
	} else {
		ask(s);
	}
}

static void look(fw89_screen *s, struct fop_list *list, bool run) {
	static const struct files_job job = {.run = jarinst_look,
	        .release = jarinst_put,
	        .ended = looked,
	        .icon = FW89_ICON_CARDS,
	        .title = "files.install",
	        .cant = "files.cant_install"};
	struct files *f = files_of(s);
	if (files_busy(f))
		return;
	jarinst_put(f->jars);
	f->jars = list ? jarinst_new(list) : NULL;
	f->jars_run = run;
	if (!f->jars) {
		files_error(s, "files.cant_install", -ENOMEM, DRIVE_NONE);
		return;
	}
	f->jars->root = f->jars->roots[0] = files_drive_root(DRIVE_PHONE);
	f->jars->roots[1] = files_drive_ready(DRIVE_CARD) ? files_drive_root(DRIVE_CARD) : NULL;
	files_run(s, list, &job, jarinst_hold(f->jars));
}

void files_install(fw89_screen *s, struct fop_list *list) {
	look(s, list, false);
}

void files_ask_install(fw89_screen *s, const char *path) {
	struct fop_list *list = fop_list_of(path, false);
	look(s, list, true);
	fop_list_put(list);
}
