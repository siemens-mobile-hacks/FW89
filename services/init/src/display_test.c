/* SPDX-License-Identifier: MIT */
/*
 * fw89 display-test: draws colour bars, a 1-pixel grid and gradients in separate windows,
 * waits for Enter (at most 10 s) so a screenshot can be taken, clears the screen and redraws the
 * same picture with timed full-screen DMA updates, then switches the backlight off and on and
 * the panel to sleep and back, and draws the windows again after the wake-up. On the S75 the backlight is refused (-EPERM) unless the W2182 holds
 * the flash LED off (D46); the test goes on without it. test/emu/display_test.py compares both
 * pictures with test/emu/<board>/goldens/display-test.png.
 *
 * The bars use pure RGB primaries and their mixes, not doc/ui/tokens.json colours: they check
 * the panel's colour order, which a UI palette can't show as clearly.
 *
 * Serial lines:
 *   display-test: panel <name> <w>x<h> id 0x<id> <ok|mismatch|unread> detected <name|none>
 *   display-test: patterns drawn
 *   display-test: full-screen update avg <us> us min <us> max <us> runs <n>
 *   display-test: backlight off | backlight on level <n> | sleep in | sleep out
 *   display-test: redrawn after the wake-up
 *   display-test: backlight refused (no boost: the flash LED isn't held off)   (S75, D46)
 *   display-test: done
 *   display-test: FAIL <step> <errno>
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <obexd/obexd.h>
#include <platform/display.h>

#include "debug_cmd.h"

#define RUNS          10
#define WAIT_ENTER_MS 10000
#define GRID_STEP     8

static unsigned int w, h;

static uint16_t rgb(unsigned int r, unsigned int g, unsigned int b) {
	return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

/* The picture, top to bottom: bars, grid, gradients, a third of the height each. */
static uint16_t pattern(unsigned int x, unsigned int y) {
	static const uint8_t bars[8][3] = {
	        {255, 255, 255},
	        {255, 255, 0},
	        {0, 255, 255},
	        {0, 255, 0},
	        {255, 0, 255},
	        {255, 0, 0},
	        {0, 0, 255},
	        {0, 0, 0},
	};
	unsigned int b1 = h / 3, b2 = 2 * h / 3;

	if (y < b1) {
		const uint8_t *c = bars[x * 8 / w];
		return rgb(c[0], c[1], c[2]);
	}
	if (y < b2) {
		unsigned int gy = y - b1;
		bool line = x % GRID_STEP == 0 || gy % GRID_STEP == 0 || x == w - 1 || y == b2 - 1;
		return line ? rgb(255, 255, 255) : rgb(0, 0, 0);
	}
	unsigned int v = x * 255 / (w - 1);
	switch ((y - b2) * 4 / (h - b2)) {
		case 0:
			return rgb(v, 0, 0);
		case 1:
			return rgb(0, v, 0);
		case 2:
			return rgb(0, 0, v);
		default:
			return rgb(v, v, v);
	}
}

static int backlight_on(void) {
	int ret = display_backlight_set(DISPLAY_BACKLIGHT_DEFAULT);

	if (ret == -EPERM) {
		printf("display-test: backlight refused (no boost: the flash LED isn't held off)\n");
		return 0;
	}
	if (ret == 0)
		printf("display-test: backlight on level %u\n", display_backlight_get());
	return ret;
}

static int fail(const char *step, int err) {
	printf("display-test: FAIL %s %d\n", step, err < 0 ? -err : err);
	return -1;
}

static int draw(uint16_t *buf, unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	size_t i = 0;

	for (unsigned int y = y1; y <= y2; y++)
		for (unsigned int x = x1; x <= x2; x++)
			buf[i++] = pattern(x, y);
	return display_flush((int)x1, (int)y1, (int)x2, (int)y2, buf);
}

/* Each band in its own windows; the grid in two halves of odd width and height. */
static int draw_windows(uint16_t *buf) {
	unsigned int b1 = h / 3, b2 = 2 * h / 3, split = w / 2 - 1;
	int ret = 0;

	for (unsigned int i = 0; i < 8 && ret == 0; i++)
		ret = draw(buf, (i * w + 7) / 8, 0, ((i + 1) * w + 7) / 8 - 1, b1 - 1);
	if (ret == 0)
		ret = draw(buf, 0, b1, split - 1, b2 - 1);
	if (ret == 0)
		ret = draw(buf, split, b1, w - 1, b2 - 1);
	for (unsigned int r = 0; r < 4 && ret == 0; r++) {
		unsigned int gh = h - b2;
		ret = draw(buf, 0, b2 + (r * gh + 3) / 4, w - 1, b2 + ((r + 1) * gh + 3) / 4 - 1);
	}
	return ret;
}

static void wait_enter(void) {
	fflush(stdout);
	obexd_wait_line(WAIT_ENTER_MS);
}

static int timed_full(uint16_t *frame) {
	uint32_t min = UINT32_MAX, max = 0;
	uint64_t sum = 0;
	int ret;

	memset(frame, 0, (size_t)w * h * sizeof(*frame));
	if ((ret = display_flush(0, 0, (int)w - 1, (int)h - 1, frame)) < 0)
		return ret;
	for (unsigned int y = 0; y < h; y++)
		for (unsigned int x = 0; x < w; x++)
			frame[(size_t)y * w + x] = pattern(x, y);
	for (int i = 0; i < RUNS; i++) {
		if ((ret = display_flush(0, 0, (int)w - 1, (int)h - 1, frame)) < 0)
			return ret;
		uint32_t us = display_last_flush_us();
		sum += us;
		min = us < min ? us : min;
		max = us > max ? us : max;
	}
	printf("display-test: full-screen update avg %lu us min %lu max %lu runs %d\n",
	        (unsigned long)(sum / RUNS), (unsigned long)min, (unsigned long)max, RUNS);
	return 0;
}

int display_test(int argc, char *argv[]) {
	struct display_info info;
	uint16_t *frame;
	int ret;

	(void)argc;
	(void)argv;
	if ((ret = display_init()) < 0)
		return fail("init", ret);
	display_get_info(&info);
	w = info.width;
	h = info.height;
	printf("display-test: panel %s %ux%u id 0x%04lx %s detected %s\n", info.panel, w, h,
	        (unsigned long)info.panel_id,
	        !info.panel_id_read     ? "unread"
	        : info.panel_id_matches ? "ok"
	                                : "mismatch",
	        info.detected ? info.detected : "none");
	if ((ret = backlight_on()) < 0)
		return fail("backlight", ret);

	frame = malloc((size_t)w * h * sizeof(*frame));
	if (!frame)
		return fail("alloc", ENOMEM);
	if ((ret = draw_windows(frame)) < 0) {
		free(frame);
		return fail("windows", ret);
	}
	printf("display-test: patterns drawn\n");
	wait_enter();

	if ((ret = timed_full(frame)) < 0) {
		free(frame);
		return fail("full", ret);
	}

	if ((ret = display_backlight_set(0)) < 0) {
		free(frame);
		return fail("backlight-off", ret);
	}
	printf("display-test: backlight off\n");
	usleep(500000);
	if ((ret = backlight_on()) < 0) {
		free(frame);
		return fail("backlight-on", ret);
	}

#ifndef FW89_SGOLD_FULL /* its panels have no standby */
	if ((ret = display_sleep(true)) < 0) {
		free(frame);
		return fail("sleep-in", ret);
	}
	printf("display-test: sleep in\n");
	usleep(200000);
	if ((ret = display_sleep(false)) < 0) {
		free(frame);
		return fail("sleep-out", ret);
	}
	printf("display-test: sleep out\n");
#endif
	/* The panel's memory isn't relied on across deep standby: black, then the windows again. */
	memset(frame, 0, (size_t)w * h * sizeof(*frame));
	ret = display_flush(0, 0, (int)w - 1, (int)h - 1, frame);
	if (ret == 0)
		ret = draw_windows(frame);
	free(frame);
	if (ret < 0)
		return fail("redraw", ret);
	printf("display-test: redrawn after the wake-up\n");
	printf("display-test: done\n");
	return 0;
}
