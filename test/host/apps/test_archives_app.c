/* SPDX-License-Identifier: MIT */
/* Archive Manager with a second archive opened while the picker or a job is active. */
#include <fw89/system/app.h>
#include <fw89/system/archive.h>
#include <fw89/system/bus.h>
#include <fw89/system/picture.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in_edit.h"
#include "../../../sdk/src/archive_api.h"

#include <dirent.h>
#include <pthread.h>

/* A thread that can't start, once no_thread is set. */
static bool no_thread;
static int start_thread(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
	return no_thread ? EAGAIN : pthread_create(t, a, fn, arg);
}
/* The card's folder, which an extraction to the card keeps open (the host has no /card). */
static DIR *card_open;
static DIR *open_card(const char *path) {
	CHECK(!strcmp(path, "/card"));
	return card_open = opendir("/");
}
static int close_card(DIR *d) {
	card_open = NULL;
	return closedir(d);
}
#define pthread_create start_thread
#include "worker_stub.h"
#define opendir        open_card
#define closedir       close_card
#include "../../../apps/archives/archivejob.c"
#undef closedir
#undef opendir
#undef pthread_create
static bool panel_opened;
static DIR *picker_open(const char *path) {
	if (!strcmp(path, "/card/Photos")) {
		panel_opened = true;
		return opendir(".");
	}
	return opendir(path);
}
#define opendir picker_open
#include "../../../apps/archives/archives.c"
#undef opendir

static bool card_kept; /* during the last extraction */
static atomic_bool slow_reads, slow_ends, slow_cancelled;
int fw89_archive_read(const char *path, const char *dest, int index,
        int (*visitor)(void *ctx, const char *name, int64_t size), bool (*cancel)(void *ctx),
        void *ctx) {
	(void)index;
	if (strstr(path, "slow")) {
		if (dest) {
			visitor(ctx, "dir/a", 0);
			visitor(ctx, "dir/a", 1);
		}
		/* An entry that unpacks for long: it hears nothing of a cancel. */
		atomic_store(&slow_reads, true);
		while (!atomic_load(&slow_ends))
			usleep(1000);
		atomic_store(&slow_cancelled, cancel(ctx));
	}
	if (dest)
		card_kept = card_open;
	if (strstr(path, "invalid"))
		return -EINVAL;
	if (dest && strstr(path, "hurt")) {
		visitor(ctx, "dir/first", 0);
		visitor(ctx, "dir/first", -4);
		if (strstr(path, "twice"))
			visitor(ctx, "other", -4);
		return -EBADMSG;
	}
	if (strstr(path, "many"))
		return -EFBIG;
	return dest ? -EIO : visitor(ctx, "a", 1);
}
static char zipped[128];
int fw89_archive_zip(const char *path, bool (*cancel)(void *ctx), void *ctx) {
	snprintf(zipped, sizeof(zipped), "%s", path);
	if (strstr(path, "full"))
		return -ENOSPC;
	while (strstr(path, "slow") && !cancel(ctx))
		usleep(1000);
	return 0;
}

/* What Archive Manager draws with, beyond the shared stand-ins. */
int fw89_format_file_size(uint64_t bytes, char *buf, size_t len) {
	snprintf(buf, len, "%u", (unsigned)bytes);
	return 0;
}

const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	snprintf(buf, len, "%ld %s", n, key);
	return buf;
}

const char *fw89_app_translate(fw89_app *app, const char *key) {
	(void)app;
	return fw89_tr(key);
}

void fw89_options_menu_show(fw89_screen *s, const struct fw89_options_menu *m) {
	const char *items[10];
	for (unsigned i = 0; i < m->item_count; i++)
		items[i] = m->items[i].label;
	fw89_sheet(s, m->title, items, m->item_count, (unsigned)m->focused_id, m->chosen);
}
int fw89_name_compare(const char *a, const char *b) {
	return strcmp(a, b);
}
enum fw89_card_state fw89_card_get_state(void) {
	return FW89_CARD_MOUNTED;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_path_line(fw89_screen *s, const char *path) {
	(void)s;
	(void)path;
}
uint32_t fw89_uptime_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)((uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000);
}
static bool progress;
static unsigned progress_percent;
static char progress_item[64];
static void (*progress_cancel)(fw89_screen *s);
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	progress = true;
	progress_cancel = cancelled;
}
void fw89_progress_dialog_update(fw89_screen *s, const struct fw89_progress *update) {
	(void)s;
	CHECK(progress);
	progress_percent = update->percent;
	snprintf(progress_item, sizeof(progress_item), "%s", update->item);
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	CHECK(progress);
	progress = false;
}

static struct archives *d;

static void finish(void) {
	while (d->busy)
		poll_job(d);
}

static void test_tree(void) {
	struct member members[] = {{"a/child", 25}, {"b", 2}, {"a/", -2}, {"a/next", 11}, {"A2/c", 4}};
	struct archives browser = {.members = members, .count = 5, .browse = true};
	tree(&browser);
	CHECK(browser.visible == 3 && browser.rows[1].dir && !strcmp(browser.rows[1].name, "a"));
	CHECK(browser.rows[1].bytes == 36);
	mark_row(&browser, 1, false);
	CHECK(selected(&browser, 0) && !selected(&browser, 1) && selected(&browser, 2) &&
	        selected(&browser, 3) && !selected(&browser, 4));
	strcpy(browser.prefix, "a/");
	browser.by_size = true;
	tree(&browser);
	CHECK(browser.visible == 2 && browser.rows[0].marked && browser.rows[0].bytes == 11);
	free(browser.rows);
	CHECK(!strcmp(failure(&(struct archives){.err = -EBADMSG}), "documents.damaged"));
}
int main(void) {
	test_tree();
	const struct fw89_app_definition *app = &fw89_app_archives;
	CHECK(app->hidden_in_menu && !strcmp(app->id, "archives"));
	CHECK(app->create(&the_app) == 0);
	d = the_app.data;
	fw89_screen *first = the_app.top;
	/* Back from a folder: it is in focus. */
	struct member members[] = {{"a/child", 25}, {"b", 2}, {"A2/c", 4}};
	struct archives browser = {
	        .members = members, .count = 3, .browse = true, .prefix = "a/", .screen = first};
	tree_up(&browser);
	CHECK(!*browser.prefix && browser.focus == 1 && !strcmp(browser.rows[1].name, "a"));
	free(browser.rows);
	/* A ZIP opened in Files suggests the other panel, without starting a write. */
	app->open(&the_app, "browse:/data/b.zip\n/card/Photos");
	finish();
	CHECK(d->browse && !strcmp(d->path, "/data/b.zip") && !strcmp(d->panel, "/card/Photos"));
	ask(first, -1);
	CHECK(the_app.top != first && !d->busy && panel_opened && !strcmp(d->at, "/card/Photos"));
	app->open(&the_app, "browse:/data/b.zip\n/data/../config");
	finish();
	CHECK(!d->panel[0] && !destination("/data/fw89var/apps/foo") && !destination("/card//x") &&
	        !destination("/data/fw89var") && !destination("/config") && destination("/data") &&
	        destination("/data/Apps") && destination("/data/Settings/old"));

	app->open(&the_app, "zip:/data/a.pdf");
	finish();
	CHECK(d->action == ARCHIVE_LIST && !strcmp(d->path, "/data/a.pdf.zip"));
	CHECK(d->count == 1);

	/* Several entries go into the archive on the first line. */
	app->open(&the_app, "zip:/data/Many.zip\n@9\n/data/Many/a\n/card/b");
	finish();
	CHECK(!strcmp(zipped, "/data/Many.zip\n@9\n/data/Many/a\n/card/b"));
	CHECK(d->action == ARCHIVE_LIST && !strcmp(d->path, "/data/Many.zip") && d->count == 1);

	/* Why there is no archive, of the drive it was to be on. */
	strcpy(d->at, "/data");
	app->open(&the_app, "zip:/card/full.zip\n@9\n/data/a");
	finish();
	CHECK(!strcmp(empty_line, "documents.pack_failed") && !strcmp(empty_hint, "files.err_card_full"));

	app->open(&the_app, "/data/b.zip");
	finish();
	CHECK(d->count == 1 && !d->entries);

	/* A file too large for the preview isn't called damaged. */
	app->open(&the_app, "browse:/data/b.zip");
	finish();
	d->members[0].size = 5 << 20;
	archive_command(first, 9);
	CHECK(!strcmp(last_error, "documents.preview_large") && !d->busy);
	app->open(&the_app, "/data/b.zip");
	finish();

	/* An archive's folder picker, also after it was drawn again (back from the home screen). */
	activate(first, 0);
	CHECK(the_app.top != first);
	pick_build(the_app.top);
	app->open(&the_app, "/data/c.tar");
	CHECK(the_app.top == first && !d->dirs);
	finish();

	/* A failed extraction's question, answered after another document came. */
	app->open(&the_app, "/data/b.zip");
	finish();
	start(d, ARCHIVE_EXTRACT);
	finish();
	app->open(&the_app, "/data/c.tar");
	finish();
	retry(first, true);
	CHECK(the_app.top == first);

	/* More entries than it lists is no damaged file. */
	app->open(&the_app, "/data/many.zip");
	finish();
	CHECK(d->err == -EFBIG && !strcmp(empty_line, "documents.too_many"));
	app->open(&the_app, "/data/invalid.zip");
	finish();
	CHECK(!strcmp(empty_line, "documents.error") && !strcmp(empty_hint, "documents.damaged"));

	/* What is damaged of it: how many, and the first. */
	app->open(&the_app, "/data/hurt.zip");
	finish();
	d->index = -1;
	strcpy(d->at, "/data");
	start(d, ARCHIVE_EXTRACT);
	finish();
	CHECK(!strcmp(dialog_text, "1 documents.damaged_files\ndir/first"));
	app->open(&the_app, "/data/hurt twice.zip");
	finish();
	d->index = -1;
	start(d, ARCHIVE_EXTRACT);
	finish();
	CHECK(!strcmp(dialog_text, "2 documents.damaged_files\ndocuments.first_damageddir/first"));

	/* Nor does an extraction that can't start hide the list. */
	app->open(&the_app, "/data/b.zip");
	finish();
	no_thread = true;
	start(d, ARCHIVE_EXTRACT);
	CHECK(!d->busy && !d->err && d->count == 1);
	no_thread = false;

	/* A PC can't take the card between two entries of an extraction to it. */
	for (int card = 0; card < 2; card++) {
		int err;
		struct archive_result out;
		struct archive_job *j = archive_job_start(
		        ARCHIVE_EXTRACT, "/data/a.zip", card ? "/card" : "/data", -1, &err, NULL, 0);
		CHECK(j);
		while (!archive_job_done(j))
			usleep(1000);
		archive_job_finish(j, &out);
		CHECK(out.err == -EIO && card_kept == card && !card_open);
	}

	/* An extraction shows how far it is, and Cancel goes back to the list at once,
	   as Back does before the dialog is up. */
	alarm(20);
	for (int dialog = 0; dialog < 2; dialog++) {
		strcpy(d->path, "/data/slow.zip");
		d->index = -1;
		start(d, ARCHIVE_EXTRACT);
		CHECK(d->busy && !progress && d->total == 1);
		while (!atomic_load(&slow_reads))
			usleep(1000);
		poll_job(d);
		CHECK(!progress); /* not before it proves slow */
		if (dialog) {
			d->started -= SHOW_AFTER_MS;
			poll_job(d);
			CHECK(progress && progress_percent == 100 && !strcmp(progress_item, "a"));
			progress_cancel(first);
		} else
			CHECK(key(first,
			        &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT}));
		CHECK(!d->busy && !d->err && d->count == 1);
		atomic_store(&slow_ends, true);
		while (!atomic_load(&slow_cancelled))
			usleep(1000);
		atomic_store(&slow_reads, false);
		atomic_store(&slow_ends, false);
		atomic_store(&slow_cancelled, false);
	}

	/* Another document doesn't end an extraction: it is shown, and can be cancelled there. */
	strcpy(d->path, "/data/slow.zip");
	start(d, ARCHIVE_EXTRACT);
	last_toast[0] = 0;
	app->open(&the_app, "/data/b.zip");
	CHECK(d->busy && !strcmp(d->path, "/data/slow.zip") && !strcmp(last_toast, "documents.working"));
	CHECK(key(first, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT}));
	CHECK(!d->busy && !strcmp(last_toast, "files.stopped"));
	atomic_store(&slow_ends, true);
	while (!atomic_load(&slow_cancelled))
		usleep(1000);
	atomic_store(&slow_reads, false);
	atomic_store(&slow_ends, false);
	atomic_store(&slow_cancelled, false);

	/* An archive still being read is let go at once, for another document and at the close. */
	app->open(&the_app, "/data/slow.tar.gz");
	while (!atomic_load(&slow_reads))
		usleep(1000);
	app->open(&the_app, "/data/b.zip");
	finish();
	CHECK(d->count == 1);
	atomic_store(&slow_reads, false);
	app->open(&the_app, "/data/slow.tar.gz");
	while (!atomic_load(&slow_reads))
		usleep(1000);
	/* Nor a new archive, whose cancelling closes the app: there is nothing else to show. */
	app->open(&the_app, "zip:/data/slow.zip\n@9\n/data/a");
	app->open(&the_app, "/data/b.zip");
	CHECK(d->busy && d->action == ARCHIVE_PACK && !strcmp(last_toast, "documents.working"));
	CHECK(key(first, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT}));
	CHECK(!the_app.top && !d->busy);
	app->destroy(&the_app);
	atomic_store(&slow_ends, true);
	usleep(200 * 1000);
	CHECK(atomic_load(&slow_cancelled));
	return failures != 0;
}

void fw89_list_set_focused_row(fw89_screen *s, unsigned i) {
	(void)s;
	(void)i;
}
enum fw89_file_kind fw89_file_get_kind(const char *name) {
	(void)name;
	return FW89_FILE_OTHER;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}
