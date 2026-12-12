/* SPDX-License-Identifier: MIT */
/*
 * javad's MIDlet frame buffer (java/java.h): the screen's size in RGB565, written by the VM's
 * thread (the flush native of a MIDlet) and read on the UI thread. A mutex keeps a frame
 * whole: a read never sees half of a write. The MIDlet's pixels go to a window of the screen
 * (D74: a game centred at its own size), the whole screen unless the MIDlet asks for less.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "platform/display.h"
#include "platform/gfxstats.h"

#include "java/java.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint16_t *frame;
static int width, height;
static unsigned number;
/* The window; win_w 0 is the whole screen. */
static int win_x, win_y, win_w, win_h;
/* What changed since the last read, in the frame's pixels: x0..x1-1, y0..y1-1. */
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

static int allocate(void) {
	int ret = dimensions();
	if (ret != 0)
		return ret;
	if (!frame) {
		frame = malloc((size_t)width * height * sizeof(*frame));
		if (!frame)
			return -ENOMEM;
		memset(frame, 0, (size_t)width * height * sizeof(*frame));
		mark(0, 0, width, height);
	}
	return 0;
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

int java_frame_read(uint16_t *dst, int stride) {
	int ret;
	pthread_mutex_lock(&lock);
	ret = dimensions();
	if (ret == 0 && (!frame || number == 0))
		ret = -ENOENT;
	if (ret == 0) {
		uint32_t t0 = GFX_NOW();
		for (int y = 0; y < height; y++)
			memcpy(dst + (size_t)y * stride, frame + (size_t)y * width,
			        (size_t)width * sizeof(*dst));
		GFX_ADD(GFX_JAVA_COPY, t0, (uint32_t)(width * height));
		dirty_x1 = dirty_x0;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

int java_frame_read_area(uint16_t *dst, int stride, int area[4]) {
	int ret;
	pthread_mutex_lock(&lock);
	ret = dimensions();
	if (ret == 0 && (!frame || number == 0))
		ret = -ENOENT;
	area[0] = area[1] = area[2] = area[3] = 0;
	if (ret == 0 && dirty_x1 > dirty_x0) {
		uint32_t t0 = GFX_NOW();
		int w = dirty_x1 - dirty_x0;
		for (int y = dirty_y0; y < dirty_y1; y++)
			memcpy(dst + (size_t)y * stride + dirty_x0, frame + (size_t)y * width + dirty_x0,
			        (size_t)w * sizeof(*dst));
		GFX_ADD(GFX_JAVA_COPY, t0, (uint32_t)(w * (dirty_y1 - dirty_y0)));
		area[0] = dirty_x0;
		area[1] = dirty_y0;
		area[2] = w;
		area[3] = dirty_y1 - dirty_y0;
		dirty_x1 = dirty_x0;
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
	free(frame);
	frame = NULL;
	number = 0;
	win_x = win_y = win_w = win_h = 0;
	pthread_mutex_unlock(&lock);
}

int java_frame_window(int x, int y, int w, int h) {
	pthread_mutex_lock(&lock);
	int ret = allocate();
	if (ret == 0 && (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > width || y + h > height))
		ret = -EINVAL;
	if (ret == 0) {
		if (x == 0 && y == 0 && w == width && h == height)
			w = h = 0;
		if (x != win_x || y != win_y || w != win_w || h != win_h) {
			/* What is outside the new window is black; inside, the next write draws. */
			for (int yy = 0; w && yy < height; yy++) {
				uint16_t *row = frame + (size_t)yy * width;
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

unsigned java_frame_write(const int *rgb, int offset, int scanlength, int x, int y, int w, int h) {
	unsigned ret = 0;
	pthread_mutex_lock(&lock);
	if (allocate() == 0) {
		/* The region is clipped to the window; pixels with alpha keep their colour (the
		   display has no alpha). */
		int ww = win_w ? win_w : width, wh = win_w ? win_h : height;
		int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
		int x1 = x + w > ww ? ww : x + w, y1 = y + h > wh ? wh : y + h;
		uint32_t t0 = GFX_NOW();
		for (int yy = y0; yy < y1; yy++) {
			const int *src = rgb + offset + (yy - y) * scanlength + x0 - x;
			uint16_t *dst = frame + (size_t)(yy + win_y) * width + x0 + win_x;
			for (int xx = x0; xx < x1; xx++) {
				int p = *src++;
				*dst++ = (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 0x1f));
			}
		}
		if (x1 > x0 && y1 > y0) {
			GFX_ADD(GFX_JAVA_CONV, t0, (uint32_t)((x1 - x0) * (y1 - y0)));
			mark(x0 + win_x, y0 + win_y, x1 + win_x, y1 + win_y);
		}
		ret = ++number;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
