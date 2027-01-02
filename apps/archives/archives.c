/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fw89/system/app.h>
#include <fw89/fw89.h>
#include "archivejob.h"

#define SHOW_AFTER_MS 1000 /* the progress dialog, only for slow extractions */

static fw89_app *owner;

static const char *translation(const char *key) {
	return fw89_app_translate(owner, key);
}

static void show_options(fw89_screen *s, const char *title, const char *const *labels,
        unsigned count, int focus, void (*chosen)(fw89_screen *, int)) {
	struct fw89_menu_item items[10];
	if (count > sizeof(items) / sizeof(items[0]))
		return;
	for (unsigned i = 0; i < count; i++)
		items[i] = (struct fw89_menu_item){.id = (int)i, .label = labels[i]};
	fw89_options_menu_show(s, &(struct fw89_options_menu){.title = title, .items = items,
	        .item_count = count, .focused_id = focus, .chosen = chosen});
}

struct tree_entry {
	char name[256];
	unsigned id;
	bool dir, marked;
	int64_t bytes;
};
struct archives {
	struct tree_entry *rows;
	unsigned visible;
	char prefix[256], preview_file[512], preview_dir[512];
	bool browse, preview, descending, by_size;
	uint8_t marks[256];
	struct stat identity;
	fw89_screen *screen, *over;
	int timer;
	struct archive_job *job;
	bool busy;
	enum archive_action action;
	int err, index;
	char path[512], dest[512], at[512], panel[512];
	char *entries; /* what a new archive of several entries is made from (fw89_archive_create_zip) */
	char **dirs;
	unsigned ndirs;
	struct member *members;
	unsigned count, focus;
	uint64_t total;   /* the bytes an extraction writes; 0 unknown */
	uint32_t started; /* when it began */
	bool progress;    /* its dialog is up */
};

static bool selected(const struct archives *d, unsigned i) {
	return (d->marks[i / 8] >> (i % 8)) & 1;
}
static int tree_order(const void *a, const void *b) {
	const struct tree_entry *x = a, *y = b;
	if (x->dir != y->dir)
		return x->dir ? -1 : 1;
	int result = fw89_name_compare(x->name, y->name);
	return result ? result : strcmp(x->name, y->name);
}
static bool branch(struct archives *d, const struct tree_entry *entry, unsigned i) {
	if (!entry->dir)
		return i == entry->id;
	const char *name = d->members[i].name;
	size_t n = strlen(d->prefix), k = strlen(entry->name);
	return !strncmp(name, d->prefix, n) && !strncmp(name + n, entry->name, k) &&
	       (name[n + k] == '/' || !name[n + k]);
}
static int size_order(const void *a, const void *b) {
	const struct tree_entry *x = a, *y = b;
	if (x->dir != y->dir || x->bytes == y->bytes)
		return tree_order(a, b);
	return x->bytes < y->bytes ? -1 : 1;
}
static int descending_name(const void *a, const void *b) {
	const struct tree_entry *x = a, *y = b;
	return x->dir != y->dir ? tree_order(a, b) : tree_order(b, a);
}
static int descending_size(const void *a, const void *b) {
	const struct tree_entry *x = a, *y = b;
	return x->dir != y->dir ? tree_order(a, b) : size_order(b, a);
}
static void tree(struct archives *d) {
	free(d->rows);
	d->rows = NULL;
	d->visible = 0;
	if (!d->browse || !d->count)
		return;
	d->rows = calloc(d->count, sizeof(*d->rows));
	if (!d->rows) {
		d->err = -ENOMEM;
		return;
	}
	size_t n = strlen(d->prefix);
	for (unsigned i = 0; i < d->count; i++) {
		const char *name = d->members[i].name;
		if (strncmp(name, d->prefix, n) || !name[n])
			continue;
		name += n;
		size_t len = strcspn(name, "/");
		bool dir = name[len] || d->members[i].size == -2;
		if (!len || len >= sizeof(d->rows->name)) {
			d->err = -ENAMETOOLONG;
			return;
		}
		struct tree_entry *r = d->rows + d->visible++;
		r->id = i;
		r->dir = dir;
		r->marked = selected(d, i);
		r->bytes = d->members[i].size == -2 ? 0 : d->members[i].size;
		memcpy(r->name, name, len);
	}
	/* Fold implicit and explicit parent directories after a single sort.
	   Do not linearly scan the entire visible list for every ZIP member. */
	qsort(d->rows, d->visible, sizeof(*d->rows), tree_order);
	unsigned out = 0;
	for (unsigned i = 0; i < d->visible; i++) {
		struct tree_entry *r = d->rows + i;
		if (out && r->dir && d->rows[out - 1].dir && !strcmp(d->rows[out - 1].name, r->name)) {
			struct tree_entry *prev = d->rows + out - 1;
			prev->marked |= r->marked;
			prev->bytes = prev->bytes < 0 || r->bytes < 0 || prev->bytes > INT64_MAX - r->bytes
			                      ? -1
			                      : prev->bytes + r->bytes;
		} else {
			if (out != i)
				d->rows[out] = *r;
			out++;
		}
	}
	d->visible = out;
	if (d->by_size || d->descending)
		qsort(d->rows, out, sizeof(*d->rows),
		        d->by_size ? (d->descending ? descending_size : size_order) : descending_name);
}
static void tree_focus(struct archives *d, unsigned i) {
	tree(d);
	d->focus = i < d->visible ? i : 0;
	fw89_screen_rebuild(d->screen);
	if (d->visible)
		fw89_list_set_focused_row(d->screen, d->focus);
}
/* The folder's parent, with the folder focused. */
static void tree_up(struct archives *d) {
	char left[sizeof(d->rows->name)];
	d->prefix[strlen(d->prefix) - 1] = 0;
	char *p = strrchr(d->prefix, '/');
	snprintf(left, sizeof(left), "%s", p ? p + 1 : d->prefix);
	if (p)
		p[1] = 0;
	else
		d->prefix[0] = 0;
	tree(d);
	unsigned at = 0;
	while (at < d->visible && strcmp(d->rows[at].name, left))
		at++;
	tree_focus(d, at);
}
static void mark_row(struct archives *d, unsigned row, bool invert) {
	if (row >= d->visible)
		return;
	struct tree_entry *r = d->rows + row;
	for (unsigned i = 0; i < d->count; i++)
		if (branch(d, r, i)) {
			if (invert)
				d->marks[i / 8] ^= 1u << (i % 8);
			else if (r->marked)
				d->marks[i / 8] &= ~(1u << (i % 8));
			else
				d->marks[i / 8] |= 1u << (i % 8);
		}
}
static bool marked(struct archives *d) {
	for (unsigned i = 0; i < sizeof(d->marks); i++)
		if (d->marks[i])
			return true;
	return false;
}
static void clean_preview(struct archives *d) {
	if (!d->preview_file[0])
		return;
	if (!unlink(d->preview_file) || errno == ENOENT) {
		char *slash;
		while ((slash = strrchr(d->preview_file, '/')) &&
		        slash > d->preview_file + strlen(d->preview_dir)) {
			*slash = 0;
			if (rmdir(d->preview_file))
				break;
		}
		rmdir(d->preview_dir);
	}
	d->preview_file[0] = 0;
}

static void start(struct archives *d, enum archive_action action);

static void retry(fw89_screen *s, bool left);
static const char *failure(struct archives *d) {
	const char *to = d->action == ARCHIVE_PACK ? d->path : d->at;
	switch (d->err) {
		case -EACCES:
		case -EROFS:
			return translation("documents.readonly");
		case -ENOSPC:
			return translation(fw89_path_is_within(to, FW89_FOLDER_CARD) ? "files.err_card_full"
			                                                             : "files.err_phone_full");
		case -ENAMETOOLONG:
			return translation("documents.long");
		case -EEXIST:
			return translation("files.name_taken");
		case -EINVAL:
			return translation(d->action == ARCHIVE_PACK ? "documents.error" : "documents.damaged");
		case -EBADMSG:
			return translation("documents.damaged");
		case -ENOTSUP:
			return translation("documents.password");
		case -EFBIG:
			return translation(
			        d->action == ARCHIVE_PACK ? "documents.pack_large" : "documents.too_large");
		case -E2BIG:
			return translation("documents.too_many");
		case -ELOOP:
			return translation("files.err_deep");
		case -ENOENT:
			return translation("files.err_gone");
		case -ENODEV:
			return translation("files.err_removed");
		case -ENOMEM:
			return translation("ui.no_memory");
		default:
			return translation("files.err_io");
	}
}
static void hide_progress(struct archives *d) {
	if (d->progress)
		fw89_progress_dialog_close(d->screen);
	d->progress = false;
}
/* The job's thread removes what it wrote. The progress dialog is closed already. */
static void cancelled(fw89_screen *s) {
	struct archives *d = fw89_screen_data(s);
	d->progress = false;
	if (!d->busy || d->action == ARCHIVE_LIST)
		return;
	archive_job_drop(d->job);
	d->job = NULL;
	d->busy = false;
	fw89_toast_show(translation("files.stopped"), FW89_ICON_X);
	if (d->action == ARCHIVE_PACK)
		fw89_screen_pop(s);
	else
		fw89_screen_rebuild(s);
}
static void show_progress(struct archives *d) {
	if (!d->progress) {
		if (fw89_uptime_ms() - d->started < SHOW_AFTER_MS)
			return;
		d->progress = true;
		fw89_progress_dialog_show(
		        d->screen, FW89_ICON_FOLDER_OPEN, translation("documents.extracting"), cancelled);
	}
	char item[256], done[24], total[24], bytes[56];
	uint64_t n;
	archive_job_progress(d->job, item, sizeof(item), &n);
	fw89_format_file_size(n, done, sizeof(done));
	fw89_format_file_size(d->total, total, sizeof(total));
	snprintf(bytes, sizeof(bytes), d->total ? "%s / %s" : "%s", done, total);
	fw89_progress_dialog_update(d->screen, &(struct fw89_progress){
	        .item = *item ? item : "…", .bytes = bytes,
	        .percent = d->total ? (unsigned)(n < d->total ? n * 100 / d->total : 100) : 0});
}
/* As the list gives them: an entry with a directory's name takes what is in it along. */
static uint64_t bytes_of(const struct archives *d) {
	uint64_t sum = 0;
	const struct member *of = d->index < 0 ? NULL : &d->members[d->index];
	size_t n = of ? strlen(of->name) : 0;
	n -= n && of->name[n - 1] == '/';
	for (unsigned i = 0; i < d->count; i++) {
		const struct member *m = &d->members[i];
		if (d->index == -2 && !selected(d, i))
			continue;
		if (of && m != of && (of->size != -2 || strncmp(m->name, of->name, n) || m->name[n] != '/'))
			continue;
		if (m->size == -1)
			return 0;
		sum += m->size > 0 ? (uint64_t)m->size : 0;
	}
	return sum;
}
static void poll_job(void *ctx) {
	struct archives *d = ctx;
	if (!d->busy)
		return;
	if (!archive_job_done(d->job)) {
		if (d->action == ARCHIVE_EXTRACT)
			show_progress(d);
		return;
	}
	struct archive_result r;
	archive_job_finish(d->job, &r);
	d->job = NULL;
	d->err = r.err;
	strcpy(d->dest, r.dest);
	if (d->action == ARCHIVE_LIST) {
		d->members = r.members;
		d->count = r.count;
		tree(d);
	}
	d->busy = false;
	if (d->action == ARCHIVE_PACK && !d->err) {
		if (!d->entries)
			strcat(d->path, ".zip");
		start(d, ARCHIVE_LIST);
		return;
	}
	if (d->action == ARCHIVE_EXTRACT) {
		hide_progress(d);
		bool preview = d->preview;
		d->preview = false;
		if (!d->err && preview) {
			strcpy(d->preview_dir, d->dest);
			if (!fw89_path_join(d->dest, d->members[d->index].name, d->preview_file, sizeof(d->preview_file))) {
				fw89_screen_rebuild(d->screen);
				if (fw89_file_get_kind(d->preview_file) == FW89_FILE_PICTURE)
					fw89_app_start("pictures", d->preview_file);
				else {
					char arg[520];
					snprintf(arg, sizeof(arg), "text:%s", d->preview_file);
					fw89_app_start("viewer", arg);
				}
				return;
			}
		}
		bool failed = d->err != 0;
		const char *reason = failed ? failure(d) : NULL;
		char text[400];
		if (d->err == -EBADMSG && r.damaged) {
			char count[96];
			snprintf(text, sizeof(text), "%s\n%s%s",
			        fw89_trn("documents.damaged_files", (int)r.damaged, count, sizeof(count)),
			        r.damaged > 1 ? translation("documents.first_damaged") : "", r.first_damaged);
			reason = text;
		}
		d->err = 0;
		fw89_screen_rebuild(d->screen);
		fw89_dialog_show(d->screen,
		        &(struct fw89_dialog){
		                .title = translation(failed ? "documents.failed" : "documents.saved"),
		                .subject = fw89_path_file_name(d->dest),
		                .text = reason,
		                .accept_label = failed ? translation("documents.destination") : NULL,
		                .answered = failed ? retry : NULL,
		                .icon = failed ? FW89_ICON_WARNING : FW89_ICON_FOLDER_SIMPLE,
		                .dismiss_label = translation("ui.close")});
	} else
		fw89_screen_rebuild(d->screen);
}
static void start(struct archives *d, enum archive_action action) {
	d->action = action;

	const char *path = action == ARCHIVE_PACK && d->entries ? d->entries : d->path;
	if (action == ARCHIVE_LIST && d->browse)
		stat(path, &d->identity);
	if (action == ARCHIVE_EXTRACT && d->browse) {
		struct stat st;
		if (stat(path, &st) || st.st_size != d->identity.st_size ||
		        st.st_mtime != d->identity.st_mtime || st.st_ino != d->identity.st_ino) {
			fw89_error_show(translation("files.tag_changed"));
			d->preview = false;
			return;
		}
	}
	d->job = action == ARCHIVE_EXTRACT && d->index == -2
	                 ? archive_selected(path, d->at, d->marks, &d->err, owner, d->timer)
	                 : archive_job_start(action, path, d->at, d->index, &d->err, owner, d->timer);
	d->busy = d->job != NULL;
	if (!d->busy && action == ARCHIVE_EXTRACT) {
		/* The document is open and stays so. */
		d->err = 0;
		fw89_error_show(translation("tools.failed"));
	}
	fw89_screen_rebuild(d->screen);
	if (d->busy && action == ARCHIVE_EXTRACT) {
		d->total = bytes_of(d);
		d->started = fw89_uptime_ms();
	}
}
static void clear(struct archives *d) {
	clean_preview(d);
	free(d->rows);
	d->rows = NULL;
	d->visible = 0;
	d->prefix[0] = d->panel[0] = 0;
	d->browse = d->preview = false;
	memset(d->marks, 0, sizeof(d->marks));
	if (d->job) {
		archive_job_drop(d->job);
		d->job = NULL;
	}
	hide_progress(d);
	d->busy = false;
	archive_members_free(d->members, d->count);
	free(d->entries);
	d->entries = NULL;
	d->members = NULL;
	d->count = d->focus = 0;
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct archives *d = fw89_screen_data(s);
	struct tree_entry *e = d->browse ? d->rows + i : NULL;
	struct member *m = d->members + (e ? e->id : i);
	static char size[48];
	r->label = e ? e->name : m->name;
	r->label_scrolls = true;
	r->icon = m->size == -2 ? FW89_ICON_FOLDER_SIMPLE : FW89_ICON_FILE;
	if (e && e->marked)
		r->icon = FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL;
	else if (e && e->dir)
		r->icon = FW89_ICON_FOLDER_SIMPLE;
	if ((!e || !e->dir) && m->size >= 0) {
		fw89_format_file_size((uint64_t)m->size, size, sizeof(size));
		r->second_line = size;
	}
}
static void build(fw89_screen *s) {
	struct archives *d = fw89_screen_data(s);
	const char *back = translation("ui.back");
	fw89_screen_set_title(s, fw89_path_file_name(d->path));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE,
	        d->busy && d->action != ARCHIVE_LIST ? translation("ui.cancel") : back);
	if (d->busy) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE,
		        translation(d->action == ARCHIVE_PACK      ? "documents.packing"
		                : d->action == ARCHIVE_EXTRACT ? "documents.extracting"
		                                               : "documents.loading"),
		        NULL);
	} else if (d->err) {
		const char *title = "documents.error", *why = NULL;
		if (d->action == ARCHIVE_PACK)
			title = d->err == -EEXIST ? "documents.exists" : "documents.pack_failed";
		else if (d->err == -ENOTSUP)
			title = "documents.password";
		else if (d->action == ARCHIVE_LIST && d->err == -EFBIG)
			title = "documents.too_many";
		if (!strcmp(title, "documents.pack_failed") || !strcmp(title, "documents.error"))
			why = failure(d);
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, translation(title), why);
	} else if (d->browse) {
		if (d->visible)
			fw89_screen_set_list(s, d->visible, FW89_ROW_DOUBLE, row, d->focus);
		else
			fw89_screen_set_empty_message(s, FW89_ICON_FOLDER_SIMPLE, translation("files.folder_empty"), NULL);
		if (d->prefix[0])
			fw89_list_set_path_line(s, d->prefix);
		if (d->count)
			fw89_screen_set_softkeys(s, translation("ui.options"), FW89_ICON_CHECK, back);
	} else if (d->count) {
		fw89_screen_set_list(s, d->count, FW89_ROW_DOUBLE, row, d->focus);
		fw89_screen_set_softkeys(s, translation("documents.all"), FW89_ICON_CHECK, back);
	} else
		fw89_screen_set_empty_message(s, FW89_ICON_FILE, translation("viewer.empty"), NULL);
}
static void free_dirs(struct archives *d) {
	while (d->ndirs)
		free(d->dirs[--d->ndirs]);
	free(d->dirs);
	d->dirs = NULL;
}
static int by_name(const void *a, const void *b) {
	return fw89_name_compare(*(char *const *)a, *(char *const *)b);
}
static const char *destination_name(bool card) {
	return translation(card ? "files.card" : "files.phone");
}

static void pick_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct archives *d = fw89_screen_data(s);
	if (!*d->at) {
		r->label = destination_name(i != 0);
		r->icon = i ? FW89_ICON_SIM_CARD : FW89_ICON_DEVICE_MOBILE;
	} else if (!i) {
		r->label = translation("files.up");
		r->icon = FW89_ICON_ARROW_UP;
	} else {
		r->label = d->dirs[i - 1];
		r->label_scrolls = true;
		r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
	}
}
static void pick_build(fw89_screen *s) {
	struct archives *d = fw89_screen_data(s);
	free_dirs(d);
	fw89_screen_set_title(s, translation("documents.destination"));
	DIR *dir = *d->at ? opendir(d->at) : NULL;
	if (!dir) {
		*d->at = 0;
		fw89_screen_set_list(s, fw89_card_get_state() == FW89_CARD_MOUNTED ? 2 : 1, FW89_ROW_SINGLE, pick_row, 0);
		fw89_list_set_path_line(s, translation("files.choose_drive"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_FOLDER_OPEN, translation("ui.cancel"));
		return;
	}
	struct dirent *e;
	char path[sizeof(d->at) + 32];
	while ((e = readdir(dir))) {
		struct stat st;
		const char *n = e->d_name;
		if (!strcmp(n, ".") || !strcmp(n, "..") ||
		        fw89_path_join(d->at, n, path, sizeof(d->at)) ||
		        fw89_path_is_within(path, FW89_FOLDER_SYSTEM) || lstat(path, &st) ||
		        !S_ISDIR(st.st_mode))
			continue;
		if (d->ndirs % 16 == 0) {
			void *m = realloc(d->dirs, (d->ndirs + 16) * sizeof(*d->dirs));
			if (!m)
				break;
			d->dirs = m;
		}
		if (!(d->dirs[d->ndirs] = strdup(n)))
			break;
		d->ndirs++;
	}
	closedir(dir);
	if (d->ndirs > 1)
		qsort(d->dirs, d->ndirs, sizeof(*d->dirs), by_name);
	bool card = fw89_path_is_within(d->at, FW89_FOLDER_CARD);
	snprintf(path, sizeof(path), "%s%s", destination_name(card),
	        d->at + strlen(card ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE));
	fw89_screen_set_list(s, d->ndirs + 1, FW89_ROW_SINGLE, pick_row, 0);
	fw89_list_set_path_line(s, path);
	fw89_screen_set_softkeys(s, translation("documents.unpack"), FW89_ICON_FOLDER_OPEN, translation("ui.cancel"));
}
static void pick_open(fw89_screen *s, unsigned i) {
	struct archives *d = fw89_screen_data(s);
	if (!*d->at)
		strcpy(d->at, i ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE);
	else if (!i) {
		char *slash = strrchr(d->at, '/');
		*slash = 0;
	} else if (i <= d->ndirs) {
		char next[sizeof(d->at)];
		if (fw89_path_join(d->at, d->dirs[i - 1], next, sizeof(next)))
			return;
		strcpy(d->at, next);
	}
	fw89_screen_rebuild(s);
}
static bool pick_key(fw89_screen *s, const struct fw89_key *k) {
	struct archives *d = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT && *d->at) {
		fw89_screen_pop(s);
		start(d, ARCHIVE_EXTRACT);
	} else if (k->role == FW89_KEY_ROLE_LEFT && *d->at)
		pick_open(s, 0);
	else if (k->role == FW89_KEY_ROLE_RIGHT)
		pick_open(s, fw89_list_focused_row(s));
	else
		return false;
	return true;
}
static void pick_destroy(fw89_screen *s) {
	struct archives *d = fw89_screen_data(s);
	free_dirs(d);
	d->over = NULL;
}
static const struct fw89_screen_definition picker = {.id = "extract-to",
        .build = pick_build,
        .row_chosen = pick_open,
        .key = pick_key,
        .destroy = pick_destroy};
static void retry(fw89_screen *s, bool left) {
	struct archives *d = fw89_screen_data(s);
	if (left && d->action == ARCHIVE_EXTRACT) { /* not when another document has come since */
		*d->at = 0;
		d->over = fw89_screen_push(fw89_screen_app(s), &picker, d);
	}
}
/* Accept the same destinations as the picker. An app argument may also come from
 * a caller other than Files, so check every component before offering the path. */
static bool destination(const char *path) {
	if (!fw89_path_is_within(path, FW89_FOLDER_CARD) &&
	        (!fw89_path_is_within(path, FW89_FOLDER_PHONE) ||
	                fw89_path_is_within(path, FW89_FOLDER_SYSTEM)))
		return false;
	for (const char *p = path; p; p = strchr(p, '/')) {
		p++;
		size_t n = strcspn(p, "/");
		if (!n || (n == 1 && *p == '.') || (n == 2 && !strncmp(p, "..", 2)))
			return false;
	}
	return true;
}
static void ask(fw89_screen *s, int index) {
	struct archives *d = fw89_screen_data(s);
	d->preview = false;
	d->focus = fw89_list_focused_row(s);
	d->index = index;
	if (*d->panel)
		strcpy(d->at, d->panel);
	else {
		strcpy(d->at, d->path);
		*strrchr(d->at, '/') = 0;
		if (!destination(d->at))
			*d->at = 0;
	}
	d->over = fw89_screen_push(fw89_screen_app(s), &picker, d);
}
static void activate(fw89_screen *s, unsigned i) {
	struct archives *d = fw89_screen_data(s);
	if (d->busy)
		return;
	if (d->browse && i < d->visible) {
		struct tree_entry *r = d->rows + i;
		if (r->dir) {
			if (strlen(d->prefix) + strlen(r->name) + 2 > sizeof(d->prefix))
				return;
			strcat(d->prefix, r->name);
			strcat(d->prefix, "/");
			tree_focus(d, 0);
		} else
			ask(s, (int)r->id);
	} else if (!d->browse && i < d->count)
		ask(s, (int)i);
}
static void choose_order(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct archives *d = fw89_screen_data(s);
	unsigned at = fw89_list_focused_row(s);
	if (at >= d->visible)
		return;
	char name[256];
	strcpy(name, d->rows[at].name);
	if (i == 2)
		d->descending = !d->descending;
	else
		d->by_size = i == 1;
	tree(d);
	d->focus = 0;
	for (unsigned k = 0; k < d->visible; k++)
		if (!strcmp(name, d->rows[k].name)) {
			d->focus = k;
			break;
		}
	fw89_screen_rebuild(s);
	if (d->visible)
		fw89_list_set_focused_row(s, d->focus);
}
static void archive_command(fw89_screen *s, int i) {
	struct archives *d = fw89_screen_data(s);
	unsigned at = fw89_list_focused_row(s);
	if (i < 0 || d->busy)
		return;
	if (i == 0) {
		ask(s, -1);
		return;
	}
	if (i == 1) {
		ask(s, -2);
		return;
	}
	if (i == 2) {
		d->prefix[0] = 0;
		tree_focus(d, 0);
		return;
	}
	if (at >= d->visible)
		return;
	if (i == 3)
		activate(s, at);
	if (i == 4) {
		mark_row(d, at, false);
		d->rows[at].marked = !d->rows[at].marked;
		d->focus = at + 1 < d->visible ? at + 1 : at;
		fw89_screen_rebuild(s);
		fw89_list_set_focused_row(s, d->focus);
	}
	if (i == 5) {
		size_t n = strlen(d->prefix);
		for (unsigned k = 0; k < d->count; k++)
			if (!strncmp(d->prefix, d->members[k].name, n) && d->members[k].name[n])
				d->marks[k / 8] ^= 1u << (k % 8);
		tree_focus(d, at);
	}
	if (i == 6) {
		memset(d->marks, 0, sizeof(d->marks));
		tree_focus(d, at);
	}
	if (i == 7) {
		struct tree_entry *entry = d->rows + at;
		char size[48] = "", path[512];
		snprintf(path, sizeof(path), "%s%s", d->prefix, entry->name);
		if (entry->bytes >= 0)
			fw89_format_file_size(entry->bytes, size, sizeof(size));
		struct fw89_dialog dialog = {.icon = FW89_ICON_INFO,
		        .title = translation("files.info"),
		        .subject = entry->name,
		        .subject_info = size,
		        .text = path,
		        .dismiss_label = translation("ui.ok")};
		fw89_dialog_show(s, &dialog);
	}
	if (i == 8) {
		const char *items[] = {translation("files.name_label"), translation("files.size"),
		        translation(d->descending ? "files.ascending" : "files.descending")};
		show_options(s, translation("files.sort_zip"), items, 3, d->by_size, choose_order);
	}
	if (i == 9 && !d->rows[at].dir) {
		clean_preview(d);
		d->index = d->rows[at].id;
		int64_t size = d->members[d->index].size;
		if (size < 0 || size > 4 * 1024 * 1024) {
			fw89_error_show(translation("documents.preview_large"));
			return;
		}
		d->preview = true;
		strcpy(d->at, FW89_FOLDER_SYSTEM);
		start(d, ARCHIVE_EXTRACT);
	}
}
/* The options without "Unzip marked" while nothing is marked. */
static void option_chosen(fw89_screen *s, int i) {
	archive_command(s, i > 0 && !marked(fw89_screen_data(s)) ? i + 1 : i);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct archives *d = fw89_screen_data(s);
	if (d->busy && d->action != ARCHIVE_LIST && k->type == FW89_KEY_PRESS &&
	        k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		cancelled(s); /* as in the dialog, before it shows */
		return true;
	}
	if (d->busy || d->err || k->type != FW89_KEY_PRESS)
		return false;
	if (d->browse) {
		if (k->role == FW89_KEY_ROLE_SOFT_RIGHT && d->prefix[0]) {
			tree_up(d);
			return true;
		}
		if (k->code == FW89_KEY_CODE_0 || k->code == FW89_KEY_CODE_STAR) {
			archive_command(s, k->code == FW89_KEY_CODE_0 ? 4 : 5);
			return true;
		}
		if (k->role == FW89_KEY_ROLE_SOFT_LEFT && d->count) {
			char open[80], mark[80], invert[80];
			snprintf(open, sizeof(open), "%s\tOK", translation("files.open"));
			snprintf(mark, sizeof(mark), "%s\t0", translation("files.mark_next"));
			snprintf(invert, sizeof(invert), "%s\t*", translation("files.invert"));
			const char *items[] = {translation("documents.all"), translation("files.extract_marks"),
			        translation("documents.root"), open, mark, invert, translation("files.select_none"), translation("files.info"),
			        translation("files.sort_zip"), translation("files.preview")};
			unsigned at = fw89_list_focused_row(s);
			unsigned n = at >= d->visible ? 3 : d->rows[at].dir ? 9 : 10;
			bool marks = marked(d);
			if (!marks)
				memmove(items + 1, items + 2, (--n - 1) * sizeof(*items));
			show_options(s, translation("ui.options"), items, n, marks, option_chosen);
			return true;
		}
		return false;
	}
	if (d->count && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		ask(s, -1);
		return true;
	}
	return false;
}
static const struct fw89_screen_definition screen = {
        .id = "archives", .build = build, .row_chosen = activate, .key = key};
static int create(fw89_app *app) {
	owner = app;
	struct archives *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	fw89_app_set_data(app, d);
	d->timer = fw89_app_listen(app, poll_job, d);
	d->screen = fw89_screen_push(app, &screen, d);
	return d->timer < 0 ? d->timer : d->screen ? 0 : -ENOMEM;
}
static void open_archive(fw89_app *app, const char *path) {
	struct archives *d = fw89_app_data(app);
	bool browse = path && !strncmp(path, "browse:", 7);
	if (browse)
		path += 7;
	bool pack = !browse && path && !strncmp(path, "zip:", 4);
	if (pack)
		path += 4;
	size_t len = path ? strcspn(path, "\n") : 0;
	bool several = pack && path[len];
	if (!len || path[0] != '/' || len >= sizeof(d->path) - (pack ? 4 : 0) ||
	        (path[len] && !pack && !browse))
		return;
	if (d->busy && d->action != ARCHIVE_LIST && !d->preview) {
		fw89_toast_show(translation("documents.working"), FW89_ICON_INFO | FW89_ICON_FILL);
		return;
	}
	if (d->over) /* it is about the document before */
		fw89_screen_pop(d->over);
	clear(d);
	d->browse = browse;
	if (browse && path[len]) {
		const char *panel = path + len + 1;
		if (!strchr(panel, '\n') && strlen(panel) < sizeof(d->panel) && destination(panel))
			strcpy(d->panel, panel);
	}
	snprintf(d->path, sizeof(d->path), "%.*s", (int)len, path);
	if (several && !(d->entries = strdup(path))) {
		d->action = ARCHIVE_PACK;
		d->err = -ENOMEM;
		fw89_screen_rebuild(d->screen);
		return;
	}
	start(d, pack ? ARCHIVE_PACK : ARCHIVE_LIST);
}
static void resume(fw89_app *app) {
	struct archives *d = fw89_app_data(app);
	if (d)
		clean_preview(d);
}
static void destroy(fw89_app *app) {
	owner = NULL;
	struct archives *d = fw89_app_data(app);
	if (d) {
		clear(d);
		free(d);
	}
}
static int command(fw89_app *app, int argc, char *argv[]) {
	struct archives *d = fw89_app_data(app);
	if (argc != 1 || strcmp(argv[0], "state"))
		return -1;
	if (d->busy)
		printf("archives: busy\n");
	else
		printf("archives: entries %u error %d\n", d->count, d->err);
	return 0;
}

const struct fw89_app_definition fw89_app_archives = {.id = "archives",
        .name = "archives.name",
        .icon = FW89_ICON_FILE_ZIP,
        .hidden_in_menu = true,
        .create = create,
        .open = open_archive,
        .resume = resume,
        .console_command = command,
        .destroy = destroy};
