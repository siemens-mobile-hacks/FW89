/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fw89/timer.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "pdfjob.h"

#define STACK_SIZE 65536

/* Shared by the app and the thread; the last of the two to let go frees it. */
struct pdf_job {
	atomic_int refs;
	int notify;
	atomic_bool done, cancel;
	bool open;
	char path[512];
	unsigned page;
	struct fw89_picture_options box;
	struct pdf *pdf;
	char *text;
	struct bitmap *scan;
	int err;
};

static void put(struct pdf_job *j) {
	if (atomic_fetch_sub(&j->refs, 1) != 1)
		return;
	free(j->text);
	free(j->scan);
	pdf_close(j->pdf);
	free(j);
}

static bool cancelled(struct pdf_job *j) {
	return atomic_load(&j->cancel);
}

static bool keep_reading(unsigned permille, void *ctx) {
	(void)permille;
	return !cancelled(ctx);
}

static int run(int id, void *arg) {
	(void)id;
	struct pdf_job *j = arg;
	if (j->open) {
		j->pdf = pdf_open(j->path);
		j->err = j->pdf ? 0 : -errno;
	}
	if (j->pdf && !cancelled(j))
		j->text = pdf_read_page(j->pdf, j->page, &j->box, &j->scan);
	if (j->pdf && !j->scan && !cancelled(j)) {
		size_t len;
		const void *jpeg = pdf_scan(j->pdf, j->page, &len);
		struct fw89_picture *pic = NULL;
		if (jpeg && !cancelled(j) && !fw89_picture_open_from_memory(jpeg, len, &j->box, &pic)) {
			size_t bytes = pic->width * pic->height * 2;
			j->scan = malloc(sizeof(*j->scan) + bytes);
			if (j->scan) {
				j->scan->w = pic->width;
				j->scan->h = pic->height;
				memcpy(j->scan->px, pic->pixels, bytes);
			}
			fw89_picture_close(pic);
		}
	}
	return 0;
}
static void job_finished(int status, void *ctx) {
	struct pdf_job *j = ctx;
	if (status)
		j->err = status;
	atomic_store(&j->done, true);
	fw89_app_post(j->notify);
}
static void job_release(void *ctx) {
	put(ctx);
}

struct pdf_job *pdf_job_start(const char *path, struct pdf *pdf, unsigned page,
        const struct fw89_picture_options *box, int *err, fw89_app *app, int notify) {
	struct pdf_job *j = calloc(1, sizeof(*j));
	if (!j || strlen(path) >= sizeof(j->path)) {
		*err = j ? -ENAMETOOLONG : -ENOMEM;
		free(j);
		return NULL;
	}
	atomic_init(&j->refs, 2);
	atomic_init(&j->done, false);
	atomic_init(&j->cancel, false);
	j->open = !pdf;
	strcpy(j->path, path);
	j->page = page;
	j->box = *box;
	j->box.progress = keep_reading;
	j->box.context = j;
	j->pdf = pdf;
	j->notify = notify;
	const struct fw89_work_definition def = {
	        .run = run, .done = job_finished, .release = job_release, .stack_bytes = STACK_SIZE};
	int r = fw89_work_start(app, &def, j);

	if (r < 0) {
		*err = r;
		free(j);
		return NULL;
	}
	*err = 0;
	return j;
}

bool pdf_job_done(const struct pdf_job *j) {
	return atomic_load(&j->done);
}

int pdf_job_finish(struct pdf_job *j, struct pdf **pdf, char **text, struct bitmap **scan) {
	int err = j->err;
	*pdf = j->pdf;
	*text = j->text;
	*scan = j->scan;
	j->pdf = NULL;
	j->text = NULL;
	j->scan = NULL;
	put(j);
	return err;
}

void pdf_job_drop(struct pdf_job *j) {
	atomic_store(&j->cancel, true);
	put(j);
}
