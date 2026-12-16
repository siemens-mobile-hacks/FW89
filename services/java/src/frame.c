/* SPDX-License-Identifier: MIT */
/*
 * javad's MIDlet frame buffer (java/java.h, D88): the screen's size in ARGB8888 words, written by
 * the VM's thread (the flush native of a MIDlet) and shown from where it is by the UI thread,
 * straight to the panel or drawn by LVGL; nothing copies or converts it on the way. A mutex keeps
 * the state whole, and the UI's hold keeps the pixels still while it reads them: a write waits
 * for the hold's end, so a refresh or a send to the panel never shows half of two frames. The
 * MIDlet's pixels go to a window of the screen (D74: a game centred at its own size), the whole
 * screen unless the MIDlet asks for less.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "platform/display.h"
#include "platform/gfxstats.h"

#include "java/java.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t unheld = PTHREAD_COND_INITIALIZER;
static uint32_t *frame;
static int width, height;
static unsigned number, shown;
static unsigned viewers;
static bool held, ended;
/* The window; win_w 0 is the whole screen. */
static int win_x, win_y, win_w, win_h;
/* What changed since the last java_frame_take(), in the frame's pixels: x0..x1-1, y0..y1-1. */
static int dirty_x0, dirty_y0, dirty_x1, dirty_y1;

static void mark(int x0, int y0, int x1, int y1) {
	if (x1 <= x0 || y1 <= y0)
		return;
	if (dirty_x1 <= dirty_x0) {
		dirty_x0 = x0, dirty_y0 = y0, dirty_x1 = x1, dirty_y1 = y1;
		return;
	}
	dirty_x0 = x0 < dirty_x0 ? x0 : dirty_x0;
	dirty_y0 = y0 < dirty_y0 ? y0 : dirty_y0;
	dirty_x1 = x1 > dirty_x1 ? x1 : dirty_x1;
	dirty_y1 = y1 > dirty_y1 ? y1 : dirty_y1;
}

static int dimensions(void) {
	if (width > 0)
		return 0;
	struct display_info info;
	display_get_info(&info);
	if (info.width == 0 || info.height == 0)
		return -EINVAL;
	width = info.width;
	height = info.height;
	return 0;
}

static size_t bytes(void) {
	return (size_t)width * (size_t)height * sizeof(*frame);
}

static int allocate(void) {
	int ret = dimensions();
	if (ret != 0)
		return ret;
	if (!frame) {
		frame = malloc(bytes());
		if (!frame)
			return -ENOMEM;
		memset(frame, 0, bytes());
		mark(0, 0, width, height);
	}
	return 0;
}

/* Under lock: until the UI's hold ends, for anything that changes the pixels. The time is the
   VM's (or javad's) wait for the UI. */
static void wait_unheld(void) {
	if (!held)
		return;
	uint32_t t0 = GFX_NOW();
	while (held)
		pthread_cond_wait(&unheld, &lock);
	GFX_ADD(GFX_JAVA_WAIT, t0, 0);
}

/* Under lock: the buffer goes once its run has ended and nothing shows it. */
static void drop_unused(void) {
	if (!ended || viewers || held || !frame)
		return;
	free(frame);
	frame = NULL;
	number = shown = 0;
}

int java_frame_size(int *w, int *h) {
	int ret;
	pthread_mutex_lock(&lock);
	ret = dimensions();
	if (ret == 0 && (!frame || number == 0))
		ret = -ENOENT;
	if (ret == 0) {
		*w = width;
		*h = height;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

const uint32_t *java_frame_open(int *w, int *h) {
	const uint32_t *px = NULL;
	pthread_mutex_lock(&lock);
	if (dimensions() == 0 && frame && number) {
		px = frame;
		*w = width;
		*h = height;
		viewers++;
	}
	pthread_mutex_unlock(&lock);
	return px;
}

void java_frame_close(void) {
	pthread_mutex_lock(&lock);
	if (viewers)
		viewers--;
	drop_unused();
	pthread_mutex_unlock(&lock);
}

void java_frame_hold(void) {
	pthread_mutex_lock(&lock);
	held = true;
	pthread_mutex_unlock(&lock);
}

void java_frame_release(void) {
	pthread_mutex_lock(&lock);
	held = false;
	pthread_cond_broadcast(&unheld);
	drop_unused();
	pthread_mutex_unlock(&lock);
}

int java_frame_take(int area[4]) {
	int ret;
	pthread_mutex_lock(&lock);
	ret = dimensions();
	if (ret == 0 && (!frame || number == 0))
		ret = -ENOENT;
	area[0] = area[1] = area[2] = area[3] = 0;
	if (ret == 0) {
		if (number != shown && dirty_x1 > dirty_x0) {
			area[0] = dirty_x0;
			area[1] = dirty_y0;
			area[2] = dirty_x1 - dirty_x0;
			area[3] = dirty_y1 - dirty_y0;
		}
		dirty_x1 = dirty_x0;
		shown = number;
		ret = (int)number;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

int java_frame_prepare(void) {
	pthread_mutex_lock(&lock);
	int ret = allocate();
	pthread_mutex_unlock(&lock);
	return ret;
}

void java_frame_reset(void) {
	pthread_mutex_lock(&lock);
	wait_unheld();
	if (viewers && frame) {
		/* The screen of the run before still shows it until the next run's screen comes:
		   the same buffer serves the next run, black. */
		memset(frame, 0, bytes());
	} else {
		free(frame);
		frame = NULL;
	}
	number = shown = 0;
	ended = false;
	dirty_x1 = dirty_x0;
	win_x = win_y = win_w = win_h = 0;
	pthread_mutex_unlock(&lock);
}

void java_frame_ended(void) {
	pthread_mutex_lock(&lock);
	ended = true;
	drop_unused();
	pthread_mutex_unlock(&lock);
}

int java_frame_window(int x, int y, int w, int h) {
	pthread_mutex_lock(&lock);
	int ret = allocate();
	if (ret == 0 && (x < 0 || y < 0 || w <= 0 || h <= 0 || x > width - w || y > height - h))
		ret = -EINVAL;
	if (ret == 0) {
		if (x == 0 && y == 0 && w == width && h == height)
			w = h = 0;
		if (x != win_x || y != win_y || w != win_w || h != win_h) {
			wait_unheld();
			/* What is outside the new window is black; inside, the next write draws. */
			for (int yy = 0; w && yy < height; yy++) {
				uint32_t *row = frame + (size_t)yy * width;
				if (yy < y || yy >= y + h) {
					memset(row, 0, (size_t)width * sizeof(*row));
				} else {
					memset(row, 0, (size_t)x * sizeof(*row));
					memset(row + x + w, 0, (size_t)(width - x - w) * sizeof(*row));
				}
			}
			mark(0, 0, width, height);
			win_x = w ? x : 0;
			win_y = w ? y : 0;
			win_w = w;
			win_h = h;
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

/* Both buffers are arrays of 32-bit pixels. A constant-size copy with the
 * word alignment explicit gives ARM926 block transfers even when a game's
 * centred window starts four bytes off an eight-byte boundary. */
static inline void copy_pixels(uint32_t *dst, const int *src, int n) {
	while (n >= 8) {
		memcpy(__builtin_assume_aligned(dst, 4), __builtin_assume_aligned(src, 4),
		        8 * sizeof(*dst));
		src += 8;
		dst += 8;
		n -= 8;
	}
	while (n-- > 0)
		*dst++ = (uint32_t)*src++;
}

/* Inlining this loop into the rectangle checks split the ARM block transfers. */
static __attribute__((noinline)) void game_pixels(const int *src, int *screen, uint32_t *dst, int n) {
	/* One aligned ARM block load feeds both stores. A larger block spills to the stack. */
	typedef uint32_t pixels4 __attribute__((vector_size(16), aligned(4)));
	int i = 0;
	for (; i <= n - 4; i += 4) {
		pixels4 block;
		__builtin_memcpy(&block, __builtin_assume_aligned(src + i, 4), sizeof(block));
		__builtin_memcpy(__builtin_assume_aligned(screen + i, 4), &block, sizeof(block));
		__builtin_memcpy(__builtin_assume_aligned(dst + i, 4), &block, sizeof(block));
	}
	for (; i < n; i++)
		dst[i] = (uint32_t)(screen[i] = src[i]);
}

bool java_frame_game(const int *src, int *screen, int count, int capacity, int stride,
        int x, int y, int w, int h) {
	bool ok = false;
	pthread_mutex_lock(&lock);
	int ww = win_w ? win_w : width, wh = win_w ? win_h : height;
	if (frame && w > 0 && h > 0 && x >= 0 && y >= 0 && x <= ww - w && y <= wh - h &&
	        stride >= x + w && (int64_t)stride * (y + h) <= count && width * height <= capacity) {
		wait_unheld();
		uint32_t t0 = GFX_NOW();
		uint32_t *dst = frame + (win_y + y) * width + win_x + x;
		screen += y * width + x;
		src += y * stride + x;
		if (w == width && w == stride) {
			game_pixels(src, screen, dst, w * h);
		} else {
			for (int i = 0; i < h; i++)
				game_pixels(src + i * stride, screen + i * width, dst + i * width, w);
		}
		GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)(w * h));
		mark(win_x + x, win_y + y, win_x + x + w, win_y + y + h);
		number++;
		ok = true;
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

unsigned java_frame_write(const int *rgb, int offset, int scanlength, int x, int y, int w, int h) {
	unsigned ret = 0;
	pthread_mutex_lock(&lock);
	if (allocate() == 0) {
		/* The region is clipped to the window; the words go as they are, alpha included (the
		   display path doesn't use it). */
		int ww = win_w ? win_w : width, wh = win_w ? win_h : height;
		int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
		if (w <= 0 || h <= 0 || x >= ww || y >= wh || x <= -w || y <= -h) {
			pthread_mutex_unlock(&lock);
			return 0;
		}
		int x1 = x > ww - w ? ww : x + w, y1 = y > wh - h ? wh : y + h;
		wait_unheld();
		uint32_t t0 = GFX_NOW();
		uint32_t *dst = frame + (size_t)(y0 + win_y) * width + x0 + win_x;
		const int *src = rgb + offset + (y0 - y) * scanlength + x0 - x;
		int n = x1 - x0;
		if (n == width && n == scanlength) {
			copy_pixels(dst, src, n * (y1 - y0));
		} else {
			for (int row = 0; row < y1 - y0; row++)
				copy_pixels(dst + row * width, src + row * scanlength, n);
		}
		GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)((x1 - x0) * (y1 - y0)));
		mark(x0 + win_x, y0 + win_y, x1 + win_x, y1 + win_y);
		ret = ++number;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
