/* SPDX-License-Identifier: MIT */
/* Adapted from 7cmOS os/linux/screenshot.c. FW89's RGB565 frame is already
 * a BMP payload after reversing its rows. Only keep it while choosing or saving. */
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
#include "ui/core.h"
#include "ui/port.h"
#include "screenshot.h"

enum {
	BYTES = UI_SCREEN_W * UI_SCREEN_H * 2
};
_Static_assert(UI_SCREEN_W % 2 == 0, "BMP scanlines must be word aligned");

struct shot {
	char folder[40], stamp[32];
	uint16_t pixels[UI_SCREEN_H * UI_SCREEN_W];
};
static struct shot *pending;
static atomic_int result;
enum {
	IDLE,
	WRITING,
	SAVED,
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

static void put32(uint8_t *p, uint32_t n) {
	for (int i = 0; i < 4; i++, n >>= 8)
		p[i] = n;
}

static bool write_all(int fd, const void *src, size_t n) {
	const uint8_t *p = src;
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return false;
		n -= (size_t)k;
		p += k;
	}
	return true;
}

static bool save(const struct shot *s) {
	if (mkdir(s->folder, 0777) && errno != EEXIST)
		return false;
	uint8_t header[66] = {'B', 'M', [10] = 66, [14] = 40, [26] = 1, [28] = 16, [30] = 3};
	put32(header + 2, BYTES + sizeof(header));
	put32(header + 18, UI_SCREEN_W);
	put32(header + 22, UI_SCREEN_H);
	put32(header + 34, BYTES);
	put32(header + 54, 0xf800);
	put32(header + 58, 0x07e0);
	put32(header + 62, 0x001f);
	char tmp[96], path[96];
	for (unsigned i = 0; i < 1000; i++) {
		snprintf(path, sizeof(path), "%s/Shot-%s-%03u.bmp", s->folder, s->stamp, i);
		if (!access(path, F_OK))
			continue;
		if (errno != ENOENT)
			return false;
		snprintf(tmp, sizeof(tmp), "%s/.Shot-%s-%03u.part", s->folder, s->stamp, i);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd < 0) {
			if (errno == EEXIST)
				continue;
			return false;
		}
		bool ok = write_all(fd, header, sizeof(header)) && write_all(fd, s->pixels, BYTES) &&
		          !fsync(fd);
		if (close(fd) || !ok || rename(tmp, path)) {
			unlink(tmp);
			return false;
		}
		printf("ui: screenshot %s\n", path);
		return true;
	}
	return false;
}

static void *writer(void *arg) {
	struct shot *s = arg;
	uint16_t row[UI_SCREEN_W];
	for (int y = 0; y < UI_SCREEN_H / 2; y++) {
		uint16_t *a = s->pixels + y * UI_SCREEN_W;
		uint16_t *b = s->pixels + (UI_SCREEN_H - 1 - y) * UI_SCREEN_W;
		memcpy(row, a, sizeof(row));
		memcpy(a, b, sizeof(row));
		memcpy(b, row, sizeof(row));
	}
	bool ok = save(s);
	free(arg);
	atomic_store(&result, ok ? SAVED : FAILED);
	return NULL;
}

void screenshot_save(void) {
	if (pending && atomic_load(&result) == IDLE) {
		struct shot *s = pending;
		pending = NULL;
		struct fw89_status st;
		fw89_status_get(&st);
		strcpy(s->folder, st.card == FW89_CARD_MOUNTED ? FW89_DIR_CARD "/Screenshots"
		                                               : FW89_DIR_DATA "/Screenshots");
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
	ui_toast_show(ui_tr("shot.failed"), FW89_ICON_WARNING);
}

bool screenshot_tick(void) {
	int r = atomic_load(&result);
	if (r == WRITING)
		return true;
	if (r != IDLE) {
		atomic_store(&result, IDLE);
		ui_toast_show(ui_tr(r == SAVED ? "shot.saved" : "shot.failed"),
		        r == SAVED ? FW89_ICON_CHECK : FW89_ICON_WARNING);
	}
	return false;
}
