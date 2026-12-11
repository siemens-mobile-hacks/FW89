/* SPDX-License-Identifier: MIT */
/*
 * javad's MIDlet frame buffer (java/java.h): the screen's size in RGB565, written by the VM's
 * thread (the flush native of a MIDlet) and read on the UI thread. A mutex keeps a frame
 * whole: a read never sees half of a write.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "platform/display.h"

#include "java/java.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint16_t *frame;
static int width, height;
static unsigned number;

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
		for (int y = 0; y < height; y++)
			memcpy(dst + (size_t)y * stride, frame + (size_t)y * width,
			        (size_t)width * sizeof(*dst));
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
	pthread_mutex_unlock(&lock);
}

unsigned java_frame_write(const int *rgb, int offset, int scanlength, int x, int y, int w, int h) {
	unsigned ret = 0;
	pthread_mutex_lock(&lock);
	if (allocate() == 0) {
		/* The region is clipped to the screen; pixels with alpha keep their colour (the
		   display has no alpha). */
		int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
		int x1 = x + w > width ? width : x + w, y1 = y + h > height ? height : y + h;
		for (int yy = y0; yy < y1; yy++) {
			const int *src = rgb + offset + (yy - y) * scanlength + x0 - x;
			uint16_t *dst = frame + (size_t)yy * width + x0;
			for (int xx = x0; xx < x1; xx++) {
				int p = *src++;
				*dst++ = (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 0x1f));
			}
		}
		ret = ++number;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
