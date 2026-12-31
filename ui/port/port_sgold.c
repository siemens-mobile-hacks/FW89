/* SPDX-License-Identifier: MIT */
/* S66 diagnostic. One UI thread, blocking DIF transfers, no service bus. */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <platform/display.h>
#include <platform/input.h>

#include "ui/core.h"
#include "ui/port.h"
#include "ui/ui.h"
#include "ui_assert.h"

/* The loop below looks every 50 ms: nothing to wake. */
void ui_port_wake(void) {
}

static uint16_t pixels[UI_MAX_W * UI_MAX_H];
static int error;

void ui_assert_failed(void) {
	abort();
}

size_t ui_heap_free(void) {
	return mallinfo().fordblks;
}

uint32_t ui_port_us(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint32_t)now.tv_sec * 1000000u + (uint32_t)(now.tv_nsec / 1000);
}

const uint16_t *ui_port_frame(uint32_t *frames) {
	*frames = 0;
	return NULL;
}

/* This image never switches off with an alarm. */
void ui_port_alarm(int64_t utc) {
	(void)utc;
}

int64_t ui_port_alarm_started(void) {
	return 0;
}

/* A RAM image without settings: nothing to take over. */
int ui_port_stock_zone(uint8_t *region, int8_t *quarters) {
	(void)region;
	(void)quarters;
	return -ENOSYS;
}

static uint32_t tick_ms(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint32_t)now.tv_sec * 1000u + now.tv_nsec / 1000000;
}

static void flush(lv_display_t *disp, const lv_area_t *a, uint8_t *px) {
	if (!error)
		error = display_flush(a->x1, a->y1, a->x2, a->y2, (const uint16_t *)px);
	lv_display_flush_ready(disp);
}

/* Sample after rendering and releasing transient menu objects. */
static void report_memory(unsigned keys) {
	long used = -1, size = -1;
	FILE *file = fopen("/proc/self/stack", "r");
	if (file) {
		char line[64];
		while (fgets(line, sizeof(line), file)) {
			sscanf(line, "StackSize: %ld", &size);
			sscanf(line, "StackUsed: %ld", &used);
		}
		fclose(file);
	}
	struct mallinfo mi = mallinfo();
	printf("shell: keys %u free %lu largest %lu stack %ld/%ld\n", keys,
	        (unsigned long)mi.fordblks, (unsigned long)mi.mxordblk, used, size);
	fflush(stdout);
}

int ui_start(void) {
	int fd = open("/dev/keys", O_RDONLY | O_NONBLOCK);
	if (fd < 0)
		return -errno;
	if (display_init() < 0)
		return -EIO;
#if UI_DENSITY_COMPACT
	struct display_info panel;
	display_get_info(&panel);
	ui_screen_width = panel.width;
	ui_screen_height = panel.height;
#endif
	lv_init();
	lv_tick_set_cb(tick_ms);
	lv_display_t *disp = lv_display_create(UI_SCREEN_W, UI_SCREEN_H);
	if (!disp)
		return -ENOMEM;
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush);
	ui_test.noanim = true;
	ui_test.trace = true;
	ui_core_init();
	lv_refr_now(disp);
	if (!error) {
		int light = display_backlight_set(DISPLAY_BACKLIGHT_LEVELS);
		if (light < 0)
			printf("shell: backlight failed %d, continuing without light\n", light);
	}
	unsigned keys = 0;
	bool report = true;
	while (!error) {
		struct input_event ev;
		while (read(fd, &ev, sizeof(ev)) == sizeof(ev)) {
			struct fw89_key key = {.type = ev.type, .role = ev.role,
			        .code = ev.key, .repeat_count = ev.value};
			ui_core_key(&key);
			if (key.type == FW89_KEY_RELEASE) {
				keys++;
				report = true;
			}
		}
		ui_core_tick();
		ui_core_trace();
		if (report) {
			report_memory(keys);
			report = false;
		}
		uint32_t delay = lv_timer_handler();
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, delay > 50 ? 50 : delay) < 0 && errno != EINTR)
			error = -errno;
	}
	close(fd);
	return error;
}
