/* SPDX-License-Identifier: MIT */
/*
 * Documents' screens (apps/documents/documents.c) with a second document opened from Files while
 * a screen about the first one is up: none of them stays over it. The archives and PDFs are
 * stand-ins.
 */
#include "sdk_stand_in_edit.h"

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
#define opendir        open_card
#define closedir       close_card
#include "../../../apps/documents/archivejob.c"
#undef closedir
#undef opendir
#undef pthread_create
#include "../../../apps/documents/documents.c"

struct pdf {
	int dummy;
};
static struct pdf doc;
static int open_error;

struct pdf_job *pdf_job_start(const char *path, struct pdf *pdf, unsigned page,
        const struct fw89_picture_opts *box, int *err) {
	(void)path;
	(void)pdf;
	(void)page;
	(void)box;
	*err = no_thread ? -EAGAIN : 0;
	return no_thread ? NULL : (struct pdf_job *)&doc;
}
bool pdf_job_done(const struct pdf_job *j) {
	(void)j;
	return true;
}
int pdf_job_finish(struct pdf_job *j, struct pdf **pdf, char **text, struct bitmap **scan) {
	(void)j;
	*text = NULL;
	*scan = NULL;
	*pdf = open_error ? NULL : &doc;
	return open_error;
}
void pdf_job_drop(struct pdf_job *j) {
	(void)j;
}
unsigned pdf_pages(const struct pdf *pdf) {
	return pdf ? 5 : 0;
}
void pdf_close(struct pdf *pdf) {
	(void)pdf;
}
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
	if (strstr(path, "many"))
		return -EFBIG;
	return dest ? -EIO : visitor(ctx, "a", 1);
}
int fw89_archive_zip(const char *path, bool (*cancel)(void *ctx), void *ctx) {
	(void)path;
	(void)cancel;
	(void)ctx;
	return 0;
}

/* What Documents draws with, beyond the shared stand-ins. */
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}
int fw89_collate(const char *a, const char *b) {
	return strcmp(a, b);
}
void fw89_status_get(struct fw89_status *out) {
	*out = (struct fw89_status){.card = 1};
}
void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}
int fw89_ui_size(int size) {
	(void)size;
	return 100;
}
void fw89_title_pill(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_path(fw89_screen *s, const char *path) {
	(void)s;
	(void)path;
}
void fw89_textview(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
fw89_el fw89_panel(fw89_screen *s, int gap) {
	(void)s;
	(void)gap;
	return (fw89_el){0};
}
fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_el fw89_el_image(fw89_screen *s, fw89_el parent, unsigned flags, const uint16_t *px, int w,
        int h, int stride) {
	(void)s;
	(void)flags;
	(void)px;
	(void)w;
	(void)h;
	(void)stride;
	return parent;
}

uint32_t fw89_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)((uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000);
}
static bool progress;
static unsigned progress_percent;
static char progress_item[64];
static void (*progress_cancel)(fw89_screen *s);
void fw89_progress_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	progress = true;
	progress_cancel = cancelled;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s;
	(void)counts;
	(void)bytes;
	CHECK(progress);
	progress_percent = percent;
	snprintf(progress_item, sizeof(progress_item), "%s", item);
}
void fw89_progress_close(fw89_screen *s) {
	(void)s;
	CHECK(progress);
	progress = false;
}

static struct documents *d;

static void finish(void) {
	while (d->busy)
		poll_job(d);
}

int main(void) {
	const struct fw89_app_def *app = &fw89_app_documents;
	CHECK(app->create(&the_app) == 0);
	d = the_app.data;
	fw89_screen *first = the_app.top;

	/* The page number of a PDF is asked for. */
	app->open(&the_app, "/data/a.pdf");
	finish();
	page_choice(first, 0);
	CHECK(the_app.top != first);
	app->open(&the_app, "/data/b.zip");
	CHECK(the_app.top == first);
	finish();
	CHECK(d->count == 1);

	/* An archive's folder picker, also after it was drawn again (back from the home screen). */
	activate(first, 0);
	CHECK(the_app.top != first);
	pick_build(the_app.top);
	app->open(&the_app, "/data/c.pdf");
	CHECK(the_app.top == first && !d->dirs);
	finish();

	/* The Pages sheet of a PDF, chosen from after another that can't be opened. */
	open_error = -EINVAL;
	app->open(&the_app, "/data/broken.pdf");
	finish();
	page_choice(first, 2);
	CHECK(!d->busy && d->page == 0);
	page_choice(first, 0);
	CHECK(the_app.top == first);

	/* A failed extraction's question, answered after another document came. */
	open_error = 0;
	app->open(&the_app, "/data/b.zip");
	finish();
	start(d, EXTRACT);
	finish();
	app->open(&the_app, "/data/c.pdf");
	finish();
	retry(first, true);
	CHECK(the_app.top == first);

	/* A page job that can't start: the page shown and the keys stay. */
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_ROLE_RIGHT};
	no_thread = true;
	CHECK(key(first, &right) && !d->busy && !d->err && d->pdf && d->page == 0);
	no_thread = false;
	CHECK(key(first, &right) && d->page == 1);
	finish();

	/* More entries than it lists is no damaged file. */
	app->open(&the_app, "/data/many.zip");
	finish();
	CHECK(d->err == -EFBIG && !strcmp(empty_line, "documents.too_many"));

	/* Nor does an extraction that can't start hide the list. */
	app->open(&the_app, "/data/b.zip");
	finish();
	no_thread = true;
	start(d, EXTRACT);
	CHECK(!d->busy && !d->err && d->count == 1);
	no_thread = false;

	/* A PC can't take the card between two entries of an extraction to it. */
	for (int card = 0; card < 2; card++) {
		int err;
		struct archive_result out;
		struct archive_job *j = archive_job_start(
		        ARCHIVE_EXTRACT, "/data/a.zip", card ? "/card" : "/data", -1, &err);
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
		start(d, EXTRACT);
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
			        &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_ROLE_SOFT_RIGHT}));
		CHECK(!d->busy && !d->err && d->count == 1);
		atomic_store(&slow_ends, true);
		while (!atomic_load(&slow_cancelled))
			usleep(1000);
		atomic_store(&slow_reads, false);
		atomic_store(&slow_ends, false);
		atomic_store(&slow_cancelled, false);
	}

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
	fw89_screen_pop(first);
	app->destroy(&the_app);
	atomic_store(&slow_ends, true);
	usleep(200 * 1000);
	CHECK(atomic_load(&slow_cancelled));
	return failures != 0;
}
