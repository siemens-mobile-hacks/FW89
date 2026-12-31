/* SPDX-License-Identifier: MIT */
/* A Java program's information screen and Uninstall. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <fw89/fs.h>

#include "apps.h"
#include "icon.h"
#include "work.h"

/* The string at key with its {name} filled in. */
static const char *with_name(char *buf, size_t len, const char *key, const char *name) {
	const char *t = fw89_tr(key), *at = strstr(t, "{name}");
	if (!at)
		return t;
	snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, name, at + 6);
	return buf;
}

/* The jar's folder as the user knows it. */
static void folder_of(const struct java_jar *j, char *buf, size_t len) {
	char folder[FW89_JAVA_PATH_MAX + 1];
	snprintf(folder, sizeof(folder), "%s", j->path);
	*strrchr(folder, '/') = 0;
	fw89_folder_display(buf, len, folder);
}

/* --- Uninstall ------------------------------------------------------------------------------ */

struct removal {
	struct java_jar jar;
	fw89_screen *screen;
	gone_fn on_gone;
	bool keep_data, gone;
	int err;
};

static struct removal asked; /* what the confirmation is about */
static struct work *removing;
static fw89_screen *removing_on;
static atomic_bool cancelled; /* before anything was deleted: the program stays */

static void remove_run(void *arg, const atomic_bool *dropped) {
	struct removal *r = arg;
	r->err = java_end(r->jar.path);
	if (atomic_load(&cancelled) || atomic_load(dropped))
		r->err = 0;
	else if (!r->err)
		r->err = java_delete(&r->jar, r->keep_data, &r->gone);
}

static const char *error_key(const char *path, int err) {
	switch (err) {
		case -ENODEV:
			return "files.err_removed";
		case -EROFS:
			return fw89_path_is_within(path, FW89_FOLDER_CARD) ? "files.err_readonly" : "files.read_only";
		case -EIO:
			return "files.err_io";
		default:
			return "files.cant_delete";
	}
}

static void remove_done(void *arg) {
	struct removal *r = arg;
	char text[160];
	removing = NULL;
	removing_on = NULL;
	fw89_progress_dialog_close(r->screen);
	if (r->gone) {
		jars_gone(r->jar.path);
		if (!r->err)
			fw89_toast_show(with_name(text, sizeof(text), "store.uninstalled", r->jar.title),
			        FW89_ICON_TRASH);
		r->on_gone(r->screen);
	}
	if (r->err == -ETIMEDOUT && !r->gone)
		fw89_error_show(with_name(text, sizeof(text), "apps.java_stuck", r->jar.title));
	else if (r->err)
		fw89_error_show(fw89_tr(error_key(r->jar.path, r->err)));
}

static const struct work_def removal = {.run = remove_run, .done = remove_done, .release = free};

static void cancel(fw89_screen *s) {
	(void)s;
	atomic_store(&cancelled, true);
}

static bool runs(const struct java_jar *jar) {
	char path[FW89_JAVA_PATH_MAX + 1];
	return java_running(path, sizeof(path)) && !strcasecmp(path, jar->path);
}

static void confirmed(fw89_screen *s, bool left) {
	if (!left)
		return;
	struct removal *r = malloc(sizeof(*r));
	if (r) {
		*r = asked;
		r->screen = s;
		fw89_progress_dialog_show(s, FW89_ICON_TRASH, fw89_tr("files.deleting"), cancel);
		fw89_progress_update(s, r->jar.title, NULL, 0, NULL);
		atomic_store(&cancelled, false);
		if (runs(&r->jar))
			java_close();
		removing = work_start(fw89_screen_app(s), &removal, r);
		removing_on = s;
		if (removing)
			return;
		fw89_progress_dialog_close(s);
		free(r);
	}
	fw89_error_show(fw89_tr("files.cant_delete"));
}

bool java_removing(void) {
	return removing != NULL;
}

void java_stop(void) {
	work_drop(removing);
	removing = NULL;
	removing_on = NULL;
}

void java_uninstall(fw89_screen *s, const struct java_jar *jar, gone_fn gone) {
	char folder[FW89_JAVA_PATH_MAX + 1], text[400];
	if (removing)
		return;
	asked = (struct removal){.jar = *jar, .on_gone = gone, .keep_data = java_shares_data(jar)};
	folder_of(jar, folder, sizeof(folder));
	bool closes = runs(jar) && !asked.keep_data; /* both don't fit the S75's screen */
	snprintf(text, sizeof(text), "%s%s%s", closes ? fw89_tr("apps.java_running") : "",
	        closes ? " " : "",
	        fw89_tr(asked.keep_data ? "apps.java_remove_shared" : "apps.java_remove"));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("files.uninstall_title"),
	        .subject = jar->title,
	        .subject_info = folder,
	        .text = text,
	        .accept_label = fw89_tr("apps.uninstall"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = confirmed};
	fw89_dialog_show(s, &dlg);
}

/* --- Information ---------------------------------------------------------------------------- */

/* What the thread reads. */
struct facts {
	struct java_jar jar;
	struct jar_info info;
	uint64_t size, saved;
	fw89_screen *screen;
};

struct program {
	struct java_jar jar;
	struct jar_info info;
	uint64_t size, saved;
	bool known;
	struct work *work;
	struct detail rows;
};

static uint64_t file_size(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 ? (uint64_t)st.st_size : 0;
}

static void facts_run(void *arg, const atomic_bool *dropped) {
	struct facts *f = arg;
	char jad[FW89_JAVA_PATH_MAX + 1];
	(void)dropped;
	jar_jad(f->jar.path, jad, sizeof(jad));
	jar_info(f->jar.path, jad, &f->info);
	f->size = file_size(f->jar.path) + file_size(jad);
	f->saved = java_data_size(f->jar.path);
}

static void facts_done(void *arg) {
	struct facts *f = arg;
	struct program *p = fw89_screen_data(f->screen);
	p->info = f->info;
	p->size = f->size;
	p->saved = f->saved;
	p->known = true;
	p->work = NULL;
	fw89_screen_rebuild(f->screen);
}

static const struct work_def facts = {.run = facts_run, .done = facts_done, .release = free};

static void info_build(fw89_screen *s) {
	struct program *p = fw89_screen_data(s);
	struct detail *d = &p->rows;
	const char *file = strrchr(p->jar.path, '/') + 1;
	const char *none = p->known ? "–" : "…";
	char buf[FW89_JAVA_PATH_MAX + 1];
	d->n = 0;
	detail_add(d, "files.name_label", p->info.name[0] ? p->info.name : p->jar.title);
	detail_add(d, "apps.vendor", p->info.vendor[0] ? p->info.vendor : none);
	detail_add(d, "apps.version", p->info.version[0] ? p->info.version : none);
	const char *kind = fw89_tr(p->jar.kind == JAR_CLDC ? "j2me.cldc" : "j2me.midlet");
	snprintf(buf, sizeof(buf), "%s%s%s", kind, p->jar.main[0] ? " " : "", p->jar.main);
	detail_add(d, "apps.kind", buf);
	if (p->known)
		fw89_format_size(buf, sizeof(buf), p->size);
	detail_add(d, "files.size", p->known ? buf : none);
	if (p->known)
		fw89_format_size(buf, sizeof(buf), p->saved);
	detail_add(d, "apps.saved_data", p->known ? buf : none);
	folder_of(&p->jar, buf, sizeof(buf));
	detail_add(d, "files.location", buf);
	detail_add(d, "apps.file", file);
	fw89_title_data(s, p->jar.title);
	detail_list(s, d);
	fw89_screen_set_softkeys(s, fw89_tr("apps.uninstall"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool info_key(fw89_screen *s, const struct fw89_key *k) {
	struct program *p = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	java_uninstall(s, &p->jar, fw89_screen_pop);
	return true;
}

static void info_destroy(fw89_screen *s) {
	struct program *p = fw89_screen_data(s);
	work_drop(p->work);
	if (removing_on == s)
		java_stop();
	free(p);
}

static const struct fw89_screen_definition info_def = {
        .id = "program", .build = info_build, .key = info_key, .destroy = info_destroy};

void java_show(fw89_app *app, const struct java_jar *jar) {
	struct program *p = calloc(1, sizeof(*p));
	struct facts *f = calloc(1, sizeof(*f));
	if (p)
		p->jar = *jar;
	fw89_screen *s = p && f ? fw89_screen_push(app, &info_def, p) : NULL;
	if (!s) {
		free(p);
		free(f);
		return;
	}
	f->jar = *jar;
	f->screen = s;
	p->work = work_start(app, &facts, f);
	if (!p->work)
		free(f);
}
