/* SPDX-License-Identifier: MIT */
/*
 * javad's MIDlet frame buffer (java/java.h, D88): the screen's size in ARGB8888 words, written by
 * the VM's thread (the flush native of a MIDlet) and shown from where it is by the UI thread,
 * straight to the panel or drawn by LVGL; nothing copies or converts it on the way. A mutex keeps
 * the state whole, and the UI's hold keeps the pixels still while it reads them: a write waits
 * for the hold's end, so a refresh or a send to the panel never shows half of two frames. The
 * MIDlet's pixels go to a window of the screen (D74: a game centred at its own size), the whole
 * screen unless the MIDlet asks for less. A window may be shown larger than the MIDlet draws it
 * (a game for a smaller phone filling the screen): each write is scaled on its way in, so the
 * frame always holds the screen's pixels and the display path stays the same.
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
static volatile bool announced; /* set by the VM's thread, cleared by the UI's */
/* The window: the MIDlet's win_w x win_h pixels shown at dst_x, dst_y, dst_w x dst_h of the
   screen; win_w 0 is the whole screen, unscaled. */
static int win_w, win_h, dst_x, dst_y, dst_w, dst_h;
/* A scaled window (dst_w > win_w or dst_h > win_h): per column and row of the destination, the
   MIDlet's pixel it takes << 2. Smooth (an area filter: whole factors copy pixels, others blend
   only where a destination pixel straddles two; quarters need no multiplication): the pixel it
   starts in | the part of the destination pixel that lies over the next one, in quarters;
   else the nearest pixel, repeated. Two rows scaled across,
   with the source row each holds (-1: none). All of it is one block made with the frame. */
static uint16_t *map_x, *map_y;
static bool smooth;
static uint32_t *rows[2];
static int row_of[2];
static void *scale_mem;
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

static bool scaled(void) {
	return win_w && (dst_w != win_w || dst_h != win_h);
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

static void free_frame(void) {
	free(frame);
	frame = NULL;
	free(scale_mem);
	scale_mem = NULL;
}

/* The scaling tables and rows, made with the first scaled window. */
static int scale_allocate(void) {
	if (scale_mem)
		return 0;
	size_t n = (size_t)width + (size_t)height;
	scale_mem = malloc(2 * (size_t)width * sizeof(uint32_t) + n * sizeof(uint16_t));
	if (!scale_mem)
		return -ENOMEM;
	rows[0] = scale_mem;
	rows[1] = rows[0] + width;
	map_x = (uint16_t *)(rows[1] + width);
	map_y = map_x + width;
	return 0;
}

/* One axis: s source pixels over d >= s destination pixels. Destination pixel i covers
   [i * s / d, (i + 1) * s / d) of the source: the part over the next source pixel, rounded to
   quarters, makes it that pixel (4), a blend (1-3) or the first (0). */
static void scale_axis(uint16_t *map, int s, int d) {
	for (int i = 0; i < d; i++) {
		if (!smooth) {
			map[i] = (uint16_t)(((2u * (uint32_t)i + 1u) * (uint32_t)s / (2u * (uint32_t)d)) << 2);
			continue;
		}
		uint32_t a = (uint32_t)i * (uint32_t)s, b = a + (uint32_t)s;
		uint32_t k = a / (uint32_t)d, edge = (k + 1) * (uint32_t)d;
		uint32_t q = b > edge ? ((b - edge) * 8 + (uint32_t)s) / (2 * (uint32_t)s) : 0;
		if (q == 4) {
			k++;
			q = 0;
		}
		map[i] = (uint16_t)(k << 2 | q);
	}
}

/* The mean of a and b, every byte, rounded down. */
static inline uint32_t avg(uint32_t a, uint32_t b) {
	return (a & b) + (((a ^ b) >> 1) & 0x7f7f7f7f);
}

/* a and b weighted (4 - q) : q, q 1 to 3. */
static inline uint32_t blend(uint32_t a, uint32_t b, unsigned q) {
	uint32_t m = avg(a, b);
	return q == 2 ? m : q == 1 ? avg(a, m) : avg(m, b);
}

/* Four pixels to p with one store-multiple on ARM: single stores to the frame each take a bus
   cycle of their own (the D-cache allocates no line for a store), a burst takes a line's. */
static inline void store4(uint32_t *p, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
#if defined(__arm__)
	register uint32_t r4 __asm__("r4") = a;
	register uint32_t r5 __asm__("r5") = b;
	register uint32_t r6 __asm__("r6") = c;
	register uint32_t r7 __asm__("r7") = d;
	__asm__ volatile("stmia %0, {%1, %2, %3, %4}"
	                 :
	                 : "r"(p), "r"(r4), "r"(r5), "r"(r6), "r"(r7)
	                 : "memory");
#else
	p[0] = a;
	p[1] = b;
	p[2] = c;
	p[3] = d;
#endif
}

/* One destination pixel across from in, a row of the MIDlet's pixels. */
static inline uint32_t across(const uint32_t *in, unsigned m) {
	const uint32_t *p = in + (m >> 2);
	return m & 3 ? blend(p[0], p[1], m & 3) : p[0];
}

/* Two rows blended down, (4 - Q) : Q, into out: Q a constant in each loop, n pixels. */
#define BLEND_DOWN(Q, out, a, b, n)                                                          \
	do {                                                                                     \
		int i_ = 0;                                                                          \
		for (; i_ + 4 <= (n); i_ += 4)                                                       \
			store4((out) + i_, blend((a)[i_], (b)[i_], Q), blend((a)[i_ + 1], (b)[i_ + 1], Q), \
			        blend((a)[i_ + 2], (b)[i_ + 2], Q), blend((a)[i_ + 3], (b)[i_ + 3], Q));   \
		for (; i_ < (n); i_++)                                                               \
			(out)[i_] = blend((a)[i_], (b)[i_], Q);                                          \
	} while (0)

/* Source row sy scaled across destination columns c0..c1-1, in one of the two rows. */
static const uint32_t *scaled_row(const int *src, int stride, int sy, int c0, int c1) {
	int slot = row_of[0] == sy ? 0 : row_of[1] == sy ? 1 : -1;
	if (slot >= 0)
		return rows[slot];
	slot = row_of[0] == sy - 1 ? 1 : 0;
	row_of[slot] = sy;
	const uint32_t *in = (const uint32_t *)src + (size_t)sy * (size_t)stride;
	uint32_t *out = rows[slot];
	int c = c0;
	for (; c + 4 <= c1; c += 4)
		store4(out + c, across(in, map_x[c]), across(in, map_x[c + 1]), across(in, map_x[c + 2]),
		        across(in, map_x[c + 3]));
	for (; c < c1; c++)
		out[c] = across(in, map_x[c]);
	return out;
}

/* The window's pixels x0..x1-1, y0..y1-1 changed in src (the window's top left, stride ints
   a row): the destination pixels over them are made again from src, which holds the whole
   window. Returns the destination area in dst[4] (x0, y0, x1, y1). */
static void put_scaled(const int *src, int stride, int x0, int y0, int x1, int y1, int dst[4]) {
	int c0 = (int)((int64_t)x0 * dst_w / win_w) - 1, c1 = (int)(((int64_t)x1 * dst_w + win_w - 1) / win_w) + 1;
	int r0 = (int)((int64_t)y0 * dst_h / win_h) - 1, r1 = (int)(((int64_t)y1 * dst_h + win_h - 1) / win_h) + 1;
	c0 = c0 < 0 ? 0 : c0;
	r0 = r0 < 0 ? 0 : r0;
	c1 = c1 > dst_w ? dst_w : c1;
	r1 = r1 > dst_h ? dst_h : r1;
	row_of[0] = row_of[1] = -1;
	for (int r = r0; !smooth && r < r1; r++) {
		/* Nearest: the row repeats the one above when it takes the same of the MIDlet's. */
		uint32_t *out = frame + (size_t)(dst_y + r) * (size_t)width + dst_x;
		if (r > r0 && map_y[r] == map_y[r - 1]) {
			memcpy(out + c0, out - width + c0, (size_t)(c1 - c0) * sizeof(*out));
			continue;
		}
		const uint32_t *in = (const uint32_t *)src + (size_t)(map_y[r] >> 2) * (size_t)stride;
		int c = c0;
		for (; c + 4 <= c1; c += 4)
			store4(out + c, in[map_x[c] >> 2], in[map_x[c + 1] >> 2], in[map_x[c + 2] >> 2],
			        in[map_x[c + 3] >> 2]);
		for (; c < c1; c++)
			out[c] = in[map_x[c] >> 2];
	}
	for (int r = r0; smooth && r < r1; r++) {
		uint32_t *out = frame + (size_t)(dst_y + r) * (size_t)width + dst_x;
		int sy = map_y[r] >> 2;
		unsigned q = map_y[r] & 3;
		const uint32_t *a = scaled_row(src, stride, sy, c0, c1);
		if (!q) {
			memcpy(out + c0, a + c0, (size_t)(c1 - c0) * sizeof(*out));
			continue;
		}
		const uint32_t *b = scaled_row(src, stride, sy + 1, c0, c1);
		if (q == 1)
			BLEND_DOWN(1, out + c0, a + c0, b + c0, c1 - c0);
		else if (q == 2)
			BLEND_DOWN(2, out + c0, a + c0, b + c0, c1 - c0);
		else
			BLEND_DOWN(3, out + c0, a + c0, b + c0, c1 - c0);
	}
	dst[0] = dst_x + c0;
	dst[1] = dst_y + r0;
	dst[2] = dst_x + c1;
	dst[3] = dst_y + r1;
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
	free_frame();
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

bool java_frame_due(void) {
	if (announced)
		return false;
	announced = true;
	return true;
}

void java_frame_announced(void) {
	announced = false;
}

void java_frame_reset(void) {
	announced = false;
	pthread_mutex_lock(&lock);
	wait_unheld();
	if (viewers && frame) {
		/* The screen of the run before still shows it until the next run's screen comes:
		   the same buffer serves the next run, black. */
		memset(frame, 0, bytes());
	} else {
		free_frame();
	}
	number = shown = 0;
	ended = false;
	dirty_x1 = dirty_x0;
	win_w = win_h = dst_x = dst_y = dst_w = dst_h = 0;
	smooth = false;
	pthread_mutex_unlock(&lock);
}

void java_frame_ended(void) {
	pthread_mutex_lock(&lock);
	ended = true;
	drop_unused();
	pthread_mutex_unlock(&lock);
}

int java_frame_window(int w, int h, int x, int y, int dw, int dh, bool blend_pixels) {
	pthread_mutex_lock(&lock);
	int ret = allocate();
	if (ret == 0 && (x < 0 || y < 0 || w <= 0 || h <= 0 || dw < w || dh < h || x > width - dw ||
	                 y > height - dh || dw > 0xffff || dh > 0xffff))
		ret = -EINVAL;
	if (ret == 0 && (dw != w || dh != h))
		ret = scale_allocate();
	if (ret == 0) {
		if (x == 0 && y == 0 && w == width && h == height)
			w = h = dw = dh = 0;
		if (w != win_w || h != win_h || x != dst_x || y != dst_y || dw != dst_w || dh != dst_h ||
		        blend_pixels != smooth) {
			wait_unheld();
			/* What is outside the new window is black; inside, the next write draws. */
			for (int yy = 0; w && yy < height; yy++) {
				uint32_t *row = frame + (size_t)yy * width;
				if (yy < y || yy >= y + dh) {
					memset(row, 0, (size_t)width * sizeof(*row));
				} else {
					memset(row, 0, (size_t)x * sizeof(*row));
					memset(row + x + dw, 0, (size_t)(width - x - dw) * sizeof(*row));
				}
			}
			mark(0, 0, width, height);
			win_w = w;
			win_h = h;
			dst_x = w ? x : 0;
			dst_y = w ? y : 0;
			dst_w = dw;
			dst_h = dh;
			smooth = blend_pixels;
			if (scaled()) {
				scale_axis(map_x, w, dw);
				scale_axis(map_y, h, dh);
			}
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

/* Keep each destination sequential. Two short block-copy loops beat
 * interleaved stores to the Java screen and UI frame on the EL71.
 * Both copies finish inside the same synchronous native flush. */
static __attribute__((noinline)) void game_pixels(const int *src, int *screen, uint32_t *dst, int n) {
	copy_pixels((uint32_t *)screen, src, n);
	copy_pixels(dst, src, n);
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
		if (scaled()) {
			int area[4];
			for (int i = 0; i < h; i++)
				copy_pixels((uint32_t *)screen + (y + i) * width + x, src + (y + i) * stride + x, w);
			put_scaled(screen, width, x, y, x + w, y + h, area);
			GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)((area[2] - area[0]) * (area[3] - area[1])));
			mark(area[0], area[1], area[2], area[3]);
		} else {
			uint32_t *dst = frame + (dst_y + y) * width + dst_x + x;
			screen += y * width + x;
			src += y * stride + x;
			if (w == width && w == stride) {
				game_pixels(src, screen, dst, w * h);
			} else {
				for (int i = 0; i < h; i++)
					game_pixels(src + i * stride, screen + i * width, dst + i * width, w);
			}
			GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)(w * h));
			mark(dst_x + x, dst_y + y, dst_x + x + w, dst_y + y + h);
		}
		number++;
		ok = true;
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

/* When a panel transfer already holds the pixels still, a game repainting the
   identical frame can finish without waiting for the transfer or writing anything. */
static bool same_pixels(const uint32_t *dst, const int *src, int n) {
	while (n >= 4) {
		if (((dst[0] ^ (uint32_t)src[0]) | (dst[1] ^ (uint32_t)src[1]) |
		        (dst[2] ^ (uint32_t)src[2]) | (dst[3] ^ (uint32_t)src[3])) != 0)
			return false;
		src += 4;
		dst += 4;
		n -= 4;
	}
	while (n-- > 0)
		if (*dst++ != (uint32_t)*src++)
			return false;
	return true;
}

unsigned java_frame_write(const int *rgb, int count, int offset, int scanlength, int x, int y,
        int w, int h) {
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
		/* A scaled window reads around the region, so all of the window must be in rgb:
		   offset is the region's (x, y), so the window's top left is before it. */
		int64_t origin = (int64_t)offset - (int64_t)y * scanlength - x;
		if (scaled() && (origin < 0 || scanlength < win_w ||
		                 origin + (int64_t)(win_h - 1) * scanlength + win_w > count)) {
			pthread_mutex_unlock(&lock);
			return 0;
		}
		/* Spend only an existing wait on comparisons, at most one compact screen.
		   Count the time as part of the write, even if we end up waiting too. */
		uint32_t compare = 0;
		if (held && number && !win_w && x1 - x0 == width && scanlength == width &&
		        width * (y1 - y0) <= 132 * 176) {
			compare = GFX_NOW();
			if (same_pixels(frame + y0 * width, rgb + (origin + y0 * width),
			        width * (y1 - y0))) {
				GFX_ADD(GFX_JAVA_WRITE, compare, 0);
				ret = ++number;
				pthread_mutex_unlock(&lock);
				return ret;
			}
			compare = GFX_NOW() - compare;
		}
		wait_unheld();
		uint32_t t0 = GFX_NOW() - compare;
		if (scaled()) {
			int area[4];
			put_scaled(rgb + origin, scanlength, x0, y0, x1, y1, area);
			GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)((area[2] - area[0]) * (area[3] - area[1])));
			mark(area[0], area[1], area[2], area[3]);
			ret = ++number;
			pthread_mutex_unlock(&lock);
			return ret;
		}
		uint32_t *dst = frame + (size_t)(y0 + dst_y) * width + x0 + dst_x;
		const int *src = rgb + offset + (y0 - y) * scanlength + x0 - x;
		int n = x1 - x0;
		if (n == width && n == scanlength) {
			copy_pixels(dst, src, n * (y1 - y0));
		} else {
			for (int row = 0; row < y1 - y0; row++)
				copy_pixels(dst + row * width, src + row * scanlength, n);
		}
		GFX_ADD(GFX_JAVA_WRITE, t0, (uint32_t)((x1 - x0) * (y1 - y0)));
		mark(x0 + dst_x, y0 + dst_y, x1 + dst_x, y1 + dst_y);
		ret = ++number;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
