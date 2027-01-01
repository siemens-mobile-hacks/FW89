/* SPDX-License-Identifier: MIT */
/*
 * Disk usage (doc/ui/README.md, "Disk usage"): a drive is read on a thread, then its folders are
 * browsed largest first. An entry is deleted here, or shown in Files, which opens at it. The UI never
 * waits for the thread, which can be long in a read: one that isn't wanted any more ends by itself,
 * after the app if need be (sdk/src/threads.c keeps its code).
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <fw89/fw89.h>
#include <fw89/system/fop.h>

#include "tree.h"

#define SCAN_PRIORITY 60 /* below the UI, playback and mediad; above only a game */
#define RESCAN_MS     2000
#define RESCAN_TRIES  15
#define POLL_MS       200

enum {
	PHONE = FW89_DRIVE_PHONE,
	CACHE = FW89_DRIVE_CACHE,
	CONFIG = FW89_DRIVE_CONFIG,
	CARD = FW89_DRIVE_CARD,
	DRIVES = FW89_DRIVE_COUNT
};

/* Those without a root aren't shown: the space of Apps is Files' and Settings'. */
static const struct {
	const char *root, *name;
	uint16_t icon;
} drives[DRIVES] = {
        [PHONE] = {FW89_FOLDER_PHONE, "files.phone", FW89_ICON_DEVICE_MOBILE},
        [CACHE] = {FW89_FOLDER_CACHE, "files.cache", FW89_ICON_DEVICE_MOBILE},
        [CONFIG] = {FW89_FOLDER_CONFIG, "files.config", FW89_ICON_GEAR_SIX},
        [CARD] = {FW89_FOLDER_CARD, "files.card", FW89_ICON_SIM_CARD},
};

struct view {
	struct tree_node *at;
	struct tree_node **rows;
	unsigned count;
	fw89_screen *screen, *below;
};

/* Shared by the app and the thread; the last of the two to let go frees it. */
struct job {
	struct tree_scan scan;
	const char *root;
	/* Under scan.lock. */
	int refs;
	bool finished;
	int result;
	struct tree_node *found;
};

static struct {
	fw89_app *app;
	fw89_screen *root;
	fw89_screen *top; /* the last folder screen pushed, or root */
	int shown[DRIVES];
	unsigned nshown;
	bool card;
	int drive;
	struct tree_node *tree;

	int poll;
	fw89_screen *busy; /* showing the progress dialog */
	struct job *job;
	uint64_t used;

	struct tree_node *sent; /* shown in Files */
	char path[TREE_PATH_MAX];

	struct tree_node *target; /* asked about, then being deleted */
	fop *deleting;
	int delete_poll;
	bool stopped;
	unsigned rescan_tries;
} g;

static const struct fw89_screen_definition folder_def;

static bool card_in(void) {
	struct fw89_status st;
	fw89_status_get(&st);
	return st.card == FW89_CARD_MOUNTED;
}

static bool mounted(int drive) {
	struct stat st;
	if (drive == CARD)
		return card_in();
	return drive == PHONE || (stat(drives[drive].root, &st) == 0 && S_ISDIR(st.st_mode));
}

static void error(int err) {
	if (g.drive == CARD && (!card_in() || err == -ENODEV))
		fw89_error_show(fw89_tr("files.err_removed"));
	else if (err == -EIO)
		fw89_error_show(fw89_tr("files.err_io"));
	else if (err == -ENOMEM)
		fw89_error_show(fw89_tr("disk_usage.memory"));
	else
		fw89_error_show(fw89_tr("disk_usage.failed"));
}

static void poll_stop(void) {
	fw89_timer_stop(g.poll);
	g.poll = 0;
	if (g.busy)
		fw89_progress_dialog_close(g.busy);
	g.busy = NULL;
}

/* --- Reading a drive ------------------------------------------------------------------------ */

static void job_put(struct job *j) {
	pthread_mutex_lock(&j->scan.lock);
	bool last = --j->refs == 0;
	pthread_mutex_unlock(&j->scan.lock);
	if (!last)
		return;
	pthread_mutex_destroy(&j->scan.lock);
	tree_free(j->found);
	free(j);
}

static void *scan_run(void *arg) {
	struct job *j = arg;
	struct tree_node *found;
	int err = tree_scan(&j->scan, j->root, &found);
	pthread_mutex_lock(&j->scan.lock);
	j->result = err;
	j->found = found;
	j->finished = true;
	fw89_app_post(j->scan.signal);
	pthread_mutex_unlock(&j->scan.lock);
	job_put(j);
	return NULL;
}

static void job_drop(void) {
	if (g.job) {
		tree_scan_cancel(&g.job->scan);
		job_put(g.job);
		g.job = NULL;
	}
}

static void scan_drop(void) {
	job_drop();
	poll_stop();
}

static void scan_cancelled(fw89_screen *s) {
	(void)s;
	scan_drop();
}

static void push_folder(struct tree_node *n) {
	struct view *v = calloc(1, sizeof(*v));
	if (!v) {
		error(-ENOMEM);
		return;
	}
	v->at = n;
	v->below = g.top;
	v->screen = fw89_screen_push(g.app, &folder_def, v);
	if (!v->screen) {
		free(v);
		error(-ENOMEM);
		return;
	}
	g.top = v->screen; /* not in build(): behind another app it isn't built yet */
}

static void scan_poll(void *ctx) {
	(void)ctx;
	struct job *j = g.job;
	char at[sizeof(j->scan.at)], counts[32], size[24];
	pthread_mutex_lock(&j->scan.lock);
	bool finished = j->finished;
	int result = j->result;
	uint32_t files = j->scan.files;
	uint64_t bytes = j->scan.bytes;
	memcpy(at, j->scan.at, sizeof(at));
	if (finished) {
		g.tree = j->found;
		j->found = NULL;
	}
	pthread_mutex_unlock(&j->scan.lock);
	if (!finished) {
		unsigned pct = g.used ? (unsigned)(bytes * 100 / g.used) : 0;
		fw89_format_size(size, sizeof(size), bytes);
		fw89_progress_update(g.busy, at, fw89_trn("files.n_files", files, counts, sizeof(counts)),
		        pct > 99 ? 99 : pct, size);
		return;
	}
	scan_drop();
	if (result)
		error(result);
	else
		push_folder(g.tree);
}

static int thread_start(struct job *j) {
	pthread_t thread;
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = SCAN_PRIORITY};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16 * 1024);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int err = pthread_create(&thread, &attr, scan_run, j);
	pthread_attr_destroy(&attr);
	return -err;
}

/* Lets go of a delete without waiting; its thread stops at the next entry. */
static void delete_drop(void) {
	if (!g.deleting)
		return;
	fop_drop(g.deleting);
	g.deleting = NULL;
	fw89_timer_stop(g.delete_poll);
	g.delete_poll = 0;
	fw89_progress_dialog_close(g.top);
}

/* Back to the drives; what was read is dropped. */
static void close_tree(void) {
	while (g.top != g.root)
		fw89_screen_pop(g.top);
	tree_free(g.tree);
	g.tree = g.sent = g.target = NULL;
}

static void scan(int drive) {
	uint64_t avail, total;
	if (g.busy)
		return;
	close_tree();
	g.drive = drive;
	g.used = fw89_fs_space(drives[drive].root, &avail, &total, NULL) ? total - avail : 0;
	struct job *j = calloc(1, sizeof(*j));
	if (!j) {
		error(-ENOMEM);
		return;
	}
	tree_scan_init(&j->scan);
	j->root = drives[drive].root;
	j->refs = 2;
	g.poll = fw89_app_listen(g.app, scan_poll, NULL);
	j->scan.signal = g.poll;
	j->scan.post = fw89_app_post;
	int err = g.poll > 0 ? thread_start(j) : -ENOMEM;
	if (err) {
		fw89_timer_stop(g.poll);
		g.poll = 0;
		j->refs = 1;
		job_put(j);
		error(err);
		return;
	}
	g.job = j;
	g.busy = g.root;
	fw89_progress_dialog_show(g.root, FW89_ICON_FOLDER_OPEN, fw89_tr("disk_usage.reading"), scan_cancelled);
	fw89_progress_update(g.root, fw89_tr(drives[drive].name), "…", 0, NULL);
}

/* --- Folders -------------------------------------------------------------------------------- */

static void share(char *buf, size_t len, uint64_t size, uint64_t all, struct fw89_row *r) {
	char text[24];
	unsigned mille = all ? (unsigned)(size * 1000 / all) : 0;
	fw89_format_size(text, sizeof(text), size);
	if (size && mille < 10)
		snprintf(buf, len, "%s · <1 %%", text);
	else
		snprintf(buf, len, "%s · %u %%", text, mille / 10);
	r->second_line = buf;
	r->usage_per_mille = (int16_t)mille;
}

static void folder_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char sub[48], label[48];
	struct view *v = fw89_screen_data(s);
	if (i < v->count) {
		struct tree_node *n = v->rows[i];
		r->icon = n->dir ? FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL : FW89_ICON_FILE;
		r->label_scrolls = true;
		r->accent_icon = n->dir;
		r->label = n->name;
		share(sub, sizeof(sub), n->size, v->at->size, r);
	} else if (i == v->count && v->at->rest_files) {
		r->icon = FW89_ICON_FILE;
		r->label = fw89_trn("disk_usage.small", v->at->rest_files, label, sizeof(label));
		share(sub, sizeof(sub), v->at->rest_bytes, v->at->size, r);
	} else {
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("disk_usage.partial");
		r->second_line = fw89_tr("disk_usage.partial_hint");
	}
}

static void folder_build(fw89_screen *s) {
	struct view *v = fw89_screen_data(s);
	if (!v->rows)
		v->rows = tree_sorted(v->at, &v->count);
	if (v->at->parent)
		fw89_title_data(s, v->at->name);
	else
		fw89_screen_set_title(s, fw89_tr(drives[g.drive].name));
	unsigned rows = v->count + (v->at->rest_files > 0) + v->at->partial;
	if (rows)
		fw89_screen_set_list(s, rows, FW89_ROW_DOUBLE, folder_row, fw89_list_focused_row(s));
	else
		fw89_screen_set_empty_message(s, FW89_ICON_FOLDER_OPEN, fw89_tr("disk_usage.empty"), NULL);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), v->count ? FW89_ICON_CHECK : FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static struct tree_node *focused(fw89_screen *s) {
	struct view *v = fw89_screen_data(s);
	unsigned i = fw89_list_focused_row(s);
	return i < v->count ? v->rows[i] : NULL;
}

/* n is gone from the drive: out of the totals and the folders open. */
static void forget(struct tree_node *n) {
	tree_remove(n);
	for (fw89_screen *s = g.top; s != g.root;) {
		struct view *v = fw89_screen_data(s);
		free(v->rows);
		v->rows = tree_sorted(v->at, &v->count);
		s = v->below;
	}
	fw89_screen_rebuild(g.top);
}

static void rescan(void *ctx) {
	(void)ctx;
	/* mediad refuses while a scan runs. */
	if (fw89_media_rescan() == -EBUSY && ++g.rescan_tries < RESCAN_TRIES)
		fw89_timer_start_once(g.app, RESCAN_MS, rescan, NULL);
}

static void delete_poll(void *ctx) {
	(void)ctx;
	struct fop_progress p;
	char counts[32], size[24];
	fop_get(g.deleting, &p);
	if (!p.finished) {
		if (!g.stopped) {
			unsigned pct = p.files && p.index ? (unsigned)((uint64_t)(p.index - 1) * 100 / p.files) : 0;
			fw89_format_size(size, sizeof(size), p.done);
			fw89_progress_update(g.top, p.item[0] ? p.item : "…",
			        fw89_trn("files.n_files", p.files, counts, sizeof(counts)), pct > 99 ? 99 : pct,
			        size);
		}
		return;
	}
	struct tree_node *n = g.target;
	bool dir = n->dir;
	g.target = NULL;
	int err = fop_finish(g.deleting);
	g.deleting = NULL;
	fw89_timer_stop(g.delete_poll);
	g.delete_poll = 0;
	fw89_progress_dialog_close(g.top);
	g.rescan_tries = 0;
	rescan(NULL);
	if (!err || (err == -ENOENT && mounted(g.drive))) {
		forget(n);
		fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
		return;
	}
	/* How much of a folder is left isn't known without reading it. */
	if (dir)
		scan(g.drive);
	if (err == -ECANCELED)
		fw89_toast_show(fw89_tr("files.stopped"), FW89_ICON_X);
	else if (err == -EROFS && g.drive == CARD)
		fw89_error_show(fw89_tr("files.err_readonly"));
	else if (err == -EIO || err == -ENODEV || err == -ENOENT)
		error(err);
	else
		fw89_error_show(fw89_tr("files.cant_delete"));
}

static void delete_cancelled(fw89_screen *s) {
	if (!g.deleting)
		return;
	fop_cancel(g.deleting);
	g.stopped = true;
	fw89_progress_dialog_show(s, FW89_ICON_X, fw89_tr("files.stopped"), delete_cancelled);
}

static void delete_confirmed(fw89_screen *s, bool left) {
	struct tree_node *n = g.target;
	if (!left || !n || g.busy || g.deleting || !tree_path(n, g.path, sizeof(g.path)))
		return;
	struct fop_scan all = {.files = n->dir ? n->files : 1, .bytes = n->size};
	int err = -ENOMEM;
	g.delete_poll = fw89_app_listen(g.app, delete_poll, NULL);
	if (g.delete_poll > 0)
		g.deleting = fop_start(FOP_DELETE, g.path, NULL, &all, SCAN_PRIORITY, &err);
	if (!g.deleting) {
		fw89_timer_stop(g.delete_poll);
		g.delete_poll = 0;
		error(err);
		return;
	}
	fop_watch(g.deleting, fw89_app_post, g.delete_poll);
	g.stopped = false;
	fw89_progress_dialog_show(s, FW89_ICON_TRASH, fw89_tr("files.deleting"), delete_cancelled);
	fw89_progress_update(s, n->name, "…", 0, NULL);
}

static void ask_delete(fw89_screen *s, struct tree_node *n) {
	char meta[64], size[24], count[32];
	fw89_format_size(size, sizeof(size), n->size);
	if (n->dir)
		snprintf(meta, sizeof(meta), "%s · %s",
		        fw89_trn("files.n_files", n->files, count, sizeof(count)), size);
	else
		snprintf(meta, sizeof(meta), "%s", size);
	struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr(n->dir ? "files.delete_folder" : "files.delete_file"),
	        .subject = n->name,
	        .subject_info = meta,
	        .text = fw89_tr("files.cant_undo"),
	        .accept_label = fw89_tr("files.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_confirmed};
	g.target = n;
	fw89_dialog_show(s, &d);
}

static void option(fw89_screen *s, int i) {
	struct tree_node *n = focused(s);
	if (i < 0 || g.busy || g.deleting)
		return;
	if (i == 2) {
		if (n)
			ask_delete(s, n);
		return;
	}
	if (i == 0) {
		scan(g.drive);
		return;
	}
	if (!n)
		n = ((struct view *)fw89_screen_data(s))->at;
	if (!tree_path(n, g.path, sizeof(g.path)))
		return;
	g.sent = n;
	if (fw89_app_start("files", g.path))
		error(-EIO);
}

static bool folder_key(fw89_screen *s, const struct fw89_key *k) {
	if (g.deleting) /* its progress is open */
		return true;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	const char *items[] = {fw89_tr("disk_usage.again"), fw89_tr("disk_usage.files"),
	        fw89_tr("files.delete")};
	fw89_sheet(s, fw89_tr("ui.options"), items, focused(s) ? 3 : 2, 1, option);
	return true;
}

static void folder_activate(fw89_screen *s, unsigned row) {
	struct view *v = fw89_screen_data(s);
	if (row < v->count && v->rows[row]->dir)
		push_folder(v->rows[row]);
}

static void folder_destroy(fw89_screen *s) {
	struct view *v = fw89_screen_data(s);
	g.top = v->below;
	free(v->rows);
	free(v);
}

static const struct fw89_screen_definition folder_def = {.id = "folder",
        .build = folder_build,
        .key = folder_key,
        .row_chosen = folder_activate,
        .destroy = folder_destroy};

/* --- Drives --------------------------------------------------------------------------------- */

static void drives_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[64];
	char used[24], all[24];
	uint64_t avail, total;
	int d = g.shown[i];
	r->icon = drives[d].icon;
	r->label = fw89_tr(drives[d].name);
	if (!mounted(d)) {
		r->second_line = fw89_tr("files.not_inserted");
		r->dimmed = true;
	} else if (fw89_fs_space(drives[d].root, &avail, &total, NULL) && total) {
		fw89_format_size(used, sizeof(used), total - avail);
		fw89_format_size(all, sizeof(all), total);
		snprintf(sub, sizeof(sub), "%s / %s", used, all);
		r->second_line = sub;
		r->usage_per_mille = (int16_t)((total - avail) * 1000 / total);
	}
}

static void drives_build(fw89_screen *s) {
	g.nshown = 0;
	for (int d = 0; d < DRIVES; d++)
		if (d == CARD ? fw89_device_has_card_slot() : drives[d].root && mounted(d))
			g.shown[g.nshown++] = d;
	fw89_screen_set_title(s, fw89_tr("disk_usage.name"));
	fw89_screen_set_list(s, g.nshown, FW89_ROW_DOUBLE, drives_row, fw89_list_focused_row(s));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void drives_activate(fw89_screen *s, unsigned row) {
	(void)s;
	if (row >= g.nshown)
		return;
	if (mounted(g.shown[row]))
		scan(g.shown[row]);
	else
		fw89_toast_show(fw89_tr("files.insert_card"), FW89_ICON_SIM_CARD);
}

static const struct fw89_screen_definition drives_def = {
        .id = "drives", .build = drives_build, .row_chosen = drives_activate};

/* --- The app -------------------------------------------------------------------------------- */

static void card_changed(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	bool in = ev->data.card.state == FW89_CARD_MOUNTED;
	if (in == g.card)
		return;
	g.card = in;
	if (g.drive == CARD && (g.job || g.tree)) {
		scan_drop();
		delete_drop();
		close_tree();
		fw89_error_show(fw89_tr("files.err_removed"));
	}
	fw89_screen_rebuild(g.root);
}

static int create(fw89_app *app) {
	memset(&g, 0, sizeof(g));
	g.app = app;
	g.card = card_in();
	g.root = g.top = fw89_screen_push(app, &drives_def, NULL);
	if (!g.root)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_CARD, card_changed, NULL);
	return 0;
}

static void destroy(fw89_app *app) {
	(void)app;
	job_drop(); /* the screens and the timers are gone already */
	if (g.deleting) {
		fop_drop(g.deleting);
		g.deleting = NULL;
	}
	tree_free(g.tree);
	g.tree = NULL;
}

/* Back from Files: what was deleted there goes from the totals too. */
static void resume(fw89_app *app) {
	(void)app;
	struct stat st;
	struct tree_node *n = g.sent;
	g.sent = NULL;
	if (!n || !n->parent || lstat(g.path, &st) == 0 || errno != ENOENT)
		return;
	if (g.top != g.root && ((struct view *)fw89_screen_data(g.top))->at == n)
		fw89_screen_pop(g.top);
	forget(n);
}

const struct fw89_app_definition fw89_app_disk_usage = {.id = "disk_usage",
        .name = "disk_usage.name",
        .icon = FW89_ICON_FOLDER_OPEN,
        .create = create,
        .resume = resume,
        .destroy = destroy};
