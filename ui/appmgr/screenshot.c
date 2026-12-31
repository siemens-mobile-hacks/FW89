/* SPDX-License-Identifier: MIT */
/* Adapted from 7cmOS os/linux/screenshot.c. Only keep the captured frame
 * while choosing or saving. The worker compresses it one row at a time. */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fw89/fs.h>
#include <mediad/picture.h>
#include "ui/core.h"
#include "ui/port.h"
#include "screenshot.h"

#define BYTES ((size_t)UI_SCREEN_W * UI_SCREEN_H * 2)
struct shot {
	char folder[256], stamp[32];
	bool fallback; /* the chosen folder is missing: the default instead */
	uint16_t pixels[UI_MAX_H * UI_MAX_W];
};
static struct shot *pending;
static atomic_int result;
enum {
	IDLE,
	FULL,
	WRITING,
	SAVED,
	SAVED_DEFAULT,
	FAILED
};

void screenshot_discard(void) {
	free(pending);
	pending = NULL;
}

void screenshot_prepare(lv_obj_t *screen) {
	screenshot_discard();
	if (!screen || atomic_load(&result) == WRITING)
		return;
	pending = malloc(sizeof(*pending));
	if (!pending)
		return;
	uint32_t frames;
	const uint16_t *frame = ui_port_frame(&frames);
	if (frame)
		memcpy(pending->pixels, frame, BYTES);
	else {
		lv_draw_buf_t db;
		if (lv_draw_buf_init(&db, UI_SCREEN_W, UI_SCREEN_H, LV_COLOR_FORMAT_RGB565, UI_SCREEN_W * 2,
		            pending->pixels, BYTES) != LV_RESULT_OK ||
		        lv_snapshot_take_to_draw_buf(screen, LV_COLOR_FORMAT_RGB565, &db) != LV_RESULT_OK) {
			screenshot_discard();
			return;
		}
	}
	int h, m, wd, day, month, year;
	ui_now(&h, &m, &wd, &day, &month, &year);
	snprintf(pending->stamp, sizeof(pending->stamp), "%04u%02u%02u-%02u%02u",
	        (unsigned)year % 10000, (unsigned)(month + 1) % 100, (unsigned)day % 100, (unsigned)h % 100,
	        (unsigned)m % 100);
}

/* 0 or a negative errno. */
static int save(const struct shot *s) {
	if (mkdir(s->folder, 0777) && errno != EEXIST)
		return -errno;
	char tmp[320], path[320];
	for (unsigned i = 0; i < 1000; i++) {
		snprintf(path, sizeof(path), "%s/Shot-%s-%03u.png", s->folder, s->stamp, i);
		if (!access(path, F_OK))
			continue;
		if (errno != ENOENT)
			return -errno;
		snprintf(tmp, sizeof(tmp), "%s/.Shot-%s-%03u.part", s->folder, s->stamp, i);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd < 0) {
			if (errno == EEXIST)
				continue;
			return -errno;
		}
		errno = 0;
		bool ok = !pic_write_png(fd, s->pixels, UI_SCREEN_W, UI_SCREEN_H) && !fsync(fd);
		int err = ok ? 0 : errno ? -errno : -EIO;
		if (close(fd) && !err)
			err = -errno;
		if (!err && rename(tmp, path))
			err = -errno;
		if (err) {
			unlink(tmp);
			return err;
		}
		printf("ui: screenshot %s\n", path);
		return 0;
	}
	return -EEXIST;
}

static void *writer(void *arg) {
	struct shot *s = arg;
	int err = save(s);
	bool fallback = s->fallback;
	free(arg);
	atomic_store(&result, err == -ENOSPC ? FULL : err ? FAILED : fallback ? SAVED_DEFAULT : SAVED);
	return NULL;
}

void screenshot_save(void) {
	if (pending && atomic_load(&result) == IDLE) {
		struct shot *s = pending;
		pending = NULL;
		/* Settings → Storage → Screenshot location, or Screenshots on the card or the phone. */
		s->fallback = fw89_screenshot_get_folder(s->folder, sizeof(s->folder)) < 0;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, 16384);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		pthread_t t;
		atomic_store(&result, WRITING);
		int err = pthread_create(&t, &attr, writer, s);
		pthread_attr_destroy(&attr);
		if (!err)
			return;
		free(s);
		atomic_store(&result, IDLE);
	}
	ui_error_show(ui_tr("shot.failed"));
}

bool screenshot_tick(void) {
	int r = atomic_load(&result);
	if (r == WRITING)
		return true;
	if (r != IDLE) {
		atomic_store(&result, IDLE);
		if (r == FAILED)
			ui_error_show(ui_tr("shot.failed"));
		else if (r == FULL)
			ui_error_show(ui_tr("shot.full"));
		else
			ui_toast_show(ui_tr(r == SAVED ? "shot.saved" : "shot.saved_default"), FW89_ICON_CHECK);
	}
	return false;
}
