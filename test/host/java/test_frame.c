/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>

#include <java/java.h>
#include <platform/display.h>
#include "../lib/check.h"

static sem_t waiting;
static const int pixels[] = {0x12345678, -1, 0x00abcdef, 0x56789abc};

void display_get_info(struct display_info *info) {
	*info = (struct display_info){.width = 6, .height = 4};
}

/* Signal when the writer has actually hit a hold, independent of scheduling. */
int __real_pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *lock);
int __wrap_pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *lock) {
	sem_post(&waiting);
	return __real_pthread_cond_wait(cond, lock);
}

static void *write_pixel(void *arg) {
	unsigned *number = arg;
	*number = java_frame_write(pixels, 4, 2, 2, 1, 1, 1, 1);
	return NULL;
}

static void *write_row(void *arg) {
	int *row = arg;
	row[6] = (int)java_frame_write(row, 6, 0, 6, 0, 2, 6, 1);
	return NULL;
}

static void take(unsigned number, int x, int y, int w, int h) {
	int area[4];
	CHECK_INT(java_frame_take(area), number);
	CHECK_INT(area[0], x);
	CHECK_INT(area[1], y);
	CHECK_INT(area[2], w);
	CHECK_INT(area[3], h);
}

int main(void) {
	int w, h;
	java_frame_reset();
	CHECK_INT(java_frame_prepare(), 0);
	CHECK(!java_frame_open(&w, &h));
	CHECK_INT(java_frame_window(4, 2, 1, 1, 4, 2, false), 0);
	CHECK_INT(java_frame_write(pixels, 4, 0, 2, -1, 0, 2, 2), 1);
	const uint32_t *view = java_frame_open(&w, &h);
	CHECK(view);
	CHECK_INT(w, 6);
	CHECK_INT(h, 4);
	CHECK_INT(view[0], 0);
	CHECK_INT(view[7], UINT32_MAX);
	CHECK_INT(view[13], pixels[3]);
	take(1, 0, 0, 6, 4);
	CHECK_INT(java_frame_write(pixels, 4, 0, 2, -3, 0, 2, 2), 0);
	CHECK_INT(java_frame_write(pixels, 4, 0, 2, 5, 0, 2, 2), 0);
	take(1, 0, 0, 0, 0);

	pthread_t writer;
	unsigned number = 0;
	CHECK_INT(sem_init(&waiting, 0, 0), 0);
	java_frame_hold();
	CHECK_INT(pthread_create(&writer, NULL, write_pixel, &number), 0);
	CHECK_INT(sem_wait(&waiting), 0);
	CHECK_INT(view[14], 0);
	java_frame_release();
	CHECK_INT(pthread_join(writer, NULL), 0);
	CHECK_INT(sem_destroy(&waiting), 0);
	CHECK_INT(number, 2);
	CHECK_INT(view[14], pixels[2]);
	CHECK_INT(java_frame_write(pixels, 4, 0, 2, 3, 0, 2, 2), 3);
	CHECK_INT(view[10], pixels[0]);
	CHECK_INT(view[11], 0);
	take(3, 2, 1, 3, 2);

	java_frame_ended();
	CHECK_INT(view[10], pixels[0]);
	java_frame_reset();
	CHECK_INT(view[10], 0);
	CHECK_INT(java_frame_size(&w, &h), -ENOENT);
	CHECK_INT(java_frame_write(pixels, 4, 0, 2, 0, 0, 2, 2), 1);
	CHECK_INT(view[0], pixels[0]);
	/* Full-width writes coalesce across rows. A short reverse-stride
	 * write must leave the surrounding pixels unchanged. */
	int page[24];
	for (int i = 0; i < 24; i++)
		page[i] = i + 1;
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, 0, 6, 4), 2);
	take(2, 0, 0, 6, 4);
	for (int i = 0; i < 24; i++)
		CHECK_INT(view[i], page[i]);
	CHECK_INT(java_frame_write(page, 24, 13, -6, 1, 1, 4, 2), 3);
	take(3, 1, 1, 4, 2);
	for (int i = 0; i < 24; i++) {
		int x = i % 6, y = i / 6;
		int from = x >= 1 && x < 5 && y >= 1 && y < 3 ? (3 - y) * 6 + x : i;
		CHECK_INT(view[i], page[from]);
	}
	int snapshot[24] = {0};
	CHECK(!java_frame_game(page, snapshot, 24, 24, 5, 0, 0, 6, 4));
	CHECK(java_frame_game(page, snapshot, 24, 24, 6, 0, 0, 6, 4));
	take(4, 0, 0, 6, 4);
	for (int i = 0; i < 24; i++) {
		CHECK_INT(snapshot[i], page[i]);
		CHECK_INT(view[i], page[i]);
	}
	page[0] = 99;
	CHECK_INT(view[0], 1);
	CHECK_INT(snapshot[0], 1);
	CHECK_INT(java_frame_window(4, 2, 1, 1, 4, 2, false), 0);
	CHECK(!java_frame_game(page, snapshot, 24, 24, 6, 0, 0, 6, 4));
	CHECK_INT(snapshot[0], 1);
	CHECK_INT(view[0], 0);
	/* The first centred flush must repaint the old borders. Subsequent
	   writes accumulate only their changed rectangle until the UI takes it. */
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, 0, 4, 2), 5);
	take(5, 0, 0, 6, 4);
	CHECK_INT(java_frame_write(page, 24, 0, 6, 1, 0, 1, 1), 6);
	CHECK_INT(java_frame_write(page, 24, 1, 6, 2, 0, 1, 1), 7);
	take(7, 2, 1, 2, 1);
	CHECK_INT(java_frame_window(6, 4, 0, 0, 6, 4, false), 0);
	CHECK_INT(java_frame_write(page, 24, 2, 6, 0, 1, 1, 1), 8);
	take(8, 0, 0, 6, 4);

	/* A narrower GameCanvas uses its own stride, the screen keeps the
	   panel stride and only the UI copy gets the window offset. */
	CHECK_INT(java_frame_window(4, 2, 1, 1, 4, 2, false), 0);
	CHECK(!java_frame_game(page, snapshot, 7, 24, 4, 0, 0, 4, 2));
	CHECK(!java_frame_game(page, snapshot, 8, 23, 4, 0, 0, 4, 2));
	CHECK(!java_frame_game(page, snapshot, 8, 24, 4, -1, 0, 3, 2));
	CHECK(!java_frame_game(page, snapshot, 8, 24, 4, 2, 0, 3, 2));
	CHECK_INT(snapshot[0], 1);
	CHECK(java_frame_game(page, snapshot, 8, 24, 4, 0, 0, 4, 2));
	take(9, 0, 0, 6, 4);
	CHECK_INT(view[7], 99);
	CHECK_INT(view[12], 0);
	CHECK_INT(view[13], 5);
	CHECK_INT(snapshot[6], 5);
	page[5] = 100;
	page[7] = 101;
	CHECK(java_frame_game(page, snapshot, 8, 24, 4, 1, 1, 2, 1));
	take(10, 2, 2, 2, 1);
	CHECK_INT(view[14], 100);
	CHECK_INT(snapshot[7], 100);
	CHECK_INT(view[16], 8);
	CHECK_INT(snapshot[9], 8);

	/* The last three rows form two eight-pixel blocks plus a tail.
	   The two snapshots have different contents in the untouched row. */
	CHECK_INT(java_frame_window(6, 4, 0, 0, 6, 4, false), 0);
	CHECK(java_frame_game(page, snapshot, 24, 24, 6, 0, 1, 6, 3));
	take(11, 0, 0, 6, 4);
	for (int i = 6; i < 24; i++) {
		CHECK_INT(snapshot[i], page[i]);
		CHECK_INT(view[i], page[i]);
	}
	CHECK_INT(snapshot[0], 99);
	CHECK_INT(view[0], 0);

	/* Scaled windows (doc/java.md "Scaling"). 3x2 shown as 6x4: every pixel twice across and
	   down; a later write of one pixel makes the destination pixels around it again. */
	int src[24];
	for (int i = 0; i < 24; i++)
		src[i] = 0x100 * (i + 1);
	CHECK_INT(java_frame_window(3, 2, 0, 0, 7, 4, false), -EINVAL);
	CHECK_INT(java_frame_window(3, 2, 0, 0, 6, 4, false), 0);
	CHECK_INT(java_frame_write(src, 24, 0, 6, 0, 0, 3, 2), 12);
	take(12, 0, 0, 6, 4);
	for (int i = 0; i < 24; i++)
		CHECK_INT(view[i], src[(i / 6 / 2) * 6 + (i % 6) / 2]);
	src[7] = 0x123456;
	CHECK_INT(java_frame_write(src, 24, 7, 6, 1, 1, 1, 1), 13);
	take(13, 1, 1, 4, 3);
	CHECK_INT(view[2 * 6 + 2], 0x123456);
	CHECK_INT(view[3 * 6 + 3], 0x123456);
	CHECK_INT(view[3 * 6 + 4], src[8]);
	/* The whole window must be in the array: its top left is before the region's. */
	CHECK_INT(java_frame_write(src, 7, 7, 6, 1, 1, 1, 1), 0);
	CHECK_INT(java_frame_write(src, 24, 0, 6, 1, 1, 1, 1), 0);
	/* 2x1 shown as 3x1, smooth: the middle pixel lies half over each. */
	int pair[2] = {0, 0x00ff00ff};
	CHECK_INT(java_frame_window(2, 1, 0, 0, 3, 1, true), 0);
	CHECK_INT(java_frame_write(pair, 2, 0, 2, 0, 0, 2, 1), 14);
	CHECK_INT(view[0], 0);
	CHECK_INT(view[1], 0x007f007f);
	CHECK_INT(view[2], 0x00ff00ff);
	CHECK_INT(view[3], 0);
	CHECK_INT(view[6], 0);
	/* Not smooth: the middle pixel's centre, 1.5 / 3 * 2 = 1, is in the second. */
	CHECK_INT(java_frame_window(2, 1, 0, 0, 3, 1, false), 0);
	CHECK_INT(java_frame_write(pair, 2, 0, 2, 0, 0, 2, 1), 15);
	CHECK_INT(view[0], 0);
	CHECK_INT(view[1], 0x00ff00ff);
	CHECK_INT(view[2], 0x00ff00ff);
	/* A game canvas into a scaled window: the snapshot keeps the game's size. */
	CHECK_INT(java_frame_window(3, 2, 0, 0, 6, 4, false), 0);
	int game[6] = {1, 2, 3, 4, 5, 6};
	CHECK(java_frame_game(game, snapshot, 6, 24, 3, 0, 0, 3, 2));
	CHECK_INT(snapshot[0], 1);
	CHECK_INT(snapshot[6 + 2], 6);
	CHECK_INT(view[0], 1);
	CHECK_INT(view[5], 3);
	CHECK_INT(view[3 * 6 + 5], 6);
	java_frame_ended();
	CHECK_INT(java_frame_size(&w, &h), 0);
	java_frame_close();
	CHECK_INT(java_frame_size(&w, &h), -ENOENT);
	/* A repeated full-width flush can finish during a hold. Keep earlier damage,
	   including on the first frame. The clipped write starts one row into page. */
	java_frame_reset();
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, 0, 6, 4), 1);
	view = java_frame_open(&w, &h);
	CHECK(view);
	java_frame_hold();
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, 0, 6, 4), 2);
	take(2, 0, 0, 6, 4);
	CHECK_INT(java_frame_write(page, 24, 6, 6, 0, 1, 6, 1), 3);
	take(3, 0, 0, 0, 0);
	java_frame_release();
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, -1, 6, 3), 4);
	java_frame_hold();
	CHECK_INT(java_frame_write(page, 24, 0, 6, 0, -1, 6, 3), 5);
	take(5, 0, 0, 6, 2);

	/* Only the last pixel's alpha differs, in the tail after the four-word loop. */
	int row[7];
	for (int i = 0; i < 6; i++)
		row[i] = page[12 + i];
	row[5] ^= 0x01000000;
	CHECK_INT(sem_init(&waiting, 0, 0), 0);
	CHECK_INT(pthread_create(&writer, NULL, write_row, row), 0);
	CHECK_INT(sem_wait(&waiting), 0);
	CHECK_INT(view[17], page[17]);
	java_frame_release();
	CHECK_INT(pthread_join(writer, NULL), 0);
	CHECK_INT(sem_destroy(&waiting), 0);
	CHECK_INT(row[6], 6);
	CHECK_INT(view[17], row[5]);
	take(6, 0, 2, 6, 1);
	java_frame_ended();
	java_frame_close();
	return check_result("java frame");
}
