/* SPDX-License-Identifier: MIT */
/* Installed images: Settings > Storage > Erase drives, and the installed S66's setup at start.
 * Keep LVGL and all input on the UI thread during storage setup. */
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <powerd/powerd.h>
#include <unistd.h>
#include <audiod/service.h>
#include <mediad/daemon.h>
#include <platform/input.h>
#include <platform/sgold_storage.h>
#include <platform/watchdog.h>

#include "sdk_port.h"
#include "sgold_format.h"
#include "ui/core.h"
#include "ui/port.h"

static bool pending, setup;
static atomic_int result;

bool ui_format_setup(void) {
#ifdef FW89_SGOLD_FULL
	enum fw89_storage_state state = fw89_storage_state();
	setup = state != FW89_STORAGE_STOCK && state != FW89_STORAGE_POOLED;
#else
	/* SGOLD2 formats an erased region itself and never asks at start (fw89_data.c). */
	setup = false;
#endif
	pending = setup;
	return setup;
}

void ui_format_prompt(void) {
	pending = true;
}

bool ui_format_pending(void) {
	return pending;
}

static void show(lv_obj_t *panel, int fd, const char *text, const char *left, const char *right) {
	lv_obj_clean(panel);
	lv_obj_t *title = ui_label(panel, UI_T_CAPTION_STRONG, UI_C_ACCENT, ui_tr("settings.storage"));
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);
	lv_obj_t *body = ui_label(panel, UI_T_CAPTION, UI_C_TEXT, ui_tr(text));
	lv_obj_set_width(body, UI_SCREEN_W - 10);
	ui_label_wrap(body, 0);
	lv_obj_set_style_text_align(body, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(body);
	if (left) {
		lv_obj_t *label = ui_label(panel, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_tr(left));
		lv_obj_align(label, LV_ALIGN_BOTTOM_LEFT, 4, -4);
	}
	if (right) {
		lv_obj_t *label = ui_label(panel, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_tr(right));
		lv_obj_align(label, LV_ALIGN_BOTTOM_RIGHT, -4, -4);
	}
	lv_refr_now(NULL);
	/* Never treat a key queued before the warning was visible as consent. */
	struct input_event ev;
	while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
		;
	printf("ui: storage %s\n", text);
	fflush(stdout);
}

static void *erase(void *arg) {
	(void)arg;
	if (!setup) {
		/* The scanner holds two persistent readers even while idle. */
		mediad_stop();
		audiod_stop();
	}
	sync();
	atomic_store(&result, fw89_storage_reset());
	return NULL;
}

static int format(int fd, int wdt) {
	/* Erasing every sector can take longer than the UI watchdog lease. */
	atomic_store(&result, INT_MAX);
	pthread_attr_t attr;
	pthread_t thread;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16384);
	int ret = pthread_create(&thread, &attr, erase, NULL);
	pthread_attr_destroy(&attr);
	if (ret)
		return -ret;
	while (atomic_load(&result) == INT_MAX) {
		watchdog_beat(wdt);
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		poll(&pfd, 1, 100);
		struct input_event ev;
		while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
			;
	}
	pthread_join(thread, NULL);
	return atomic_load(&result);
}

/* Ask the monitor for a fresh reading. Never race it for the ADC. */
static bool power_ready(struct bus *bus) {
	struct bus_msg reply;
	struct powerd_status status;
	if (!bus || bus_call(bus, BUS_EP_POWERD, POWERD_REQ_STATUS, NULL, 0, &reply, 2000) !=
	                    (int)sizeof(status) || reply.h.status != 0)
		return false;
	memcpy(&status, reply.data, sizeof(status));
	return status.battery.percent > 0;
}

void ui_format_run(int fd, int wdt, struct bus *bus) {
	lv_obj_t *panel = ui_box(lv_layer_top());
	lv_obj_set_size(panel, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(panel, UI_C_BG, LV_OPA_COVER);
	enum fw89_storage_state state = fw89_storage_state();
	bool finished = state == FW89_STORAGE_IO, confirm = false;
	const char *cancel = setup ? "settings.drive_off" : "ui.cancel";
	if (finished)
		show(panel, fd, "settings.drive_io", NULL, "settings.drive_off");
	else
		show(panel, fd, state == FW89_STORAGE_MISSING ? "settings.drive_missing" :
		                state == FW89_STORAGE_DAMAGED ? "settings.drive_damaged" :
		                                                 "settings.drive_replace",
		        setup ? "settings.drive_create" : "settings.drive_next", cancel);
	for (;;) {
		watchdog_beat(wdt);
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		poll(&pfd, 1, 100);
		struct input_event ev;
		if (read(fd, &ev, sizeof(ev)) != sizeof(ev) || ev.type != INPUT_PRESS)
			continue;
		bool back = ev.role == FW89_ROLE_SOFT_RIGHT || ev.role == FW89_ROLE_END;
		bool next = ev.role == FW89_ROLE_SOFT_LEFT || ev.role == FW89_ROLE_CENTER;
		if (finished || back) {
			if (finished && !next && !back)
				continue;
			if (finished || setup) {
				ui_port_switch_off();
				return;
			}
			lv_obj_delete(panel);
			pending = false;
			printf("ui: storage cancelled\n");
			fflush(stdout);
			return;
		}
		if (!confirm && next) {
			confirm = true;
			show(panel, fd, "settings.drive_confirm", NULL, cancel);
		} else if (confirm && ev.key == FW89_KC_HASH) {
			if (!power_ready(bus)) {
				finished = true;
				show(panel, fd, "settings.drive_battery", NULL, "settings.drive_off");
				continue;
			}
			show(panel, fd, "settings.drive_wait", NULL, NULL);
			if (!setup)
				sdk_media_close_index();
			int ret = format(fd, wdt);
			printf("ui: storage format %d\n", ret);
			finished = true;
			show(panel, fd, !ret ? "settings.drive_done" :
			                ret == -EBUSY ? "settings.drive_busy" : "settings.drive_failed",
			        NULL, "settings.drive_off");
		}
	}
}
