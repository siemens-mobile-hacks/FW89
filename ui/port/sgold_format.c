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

#include "erase_eta.h"
#include "sdk_port.h"
#include "sgold_format.h"
#include "ui/core.h"
#include "ui/port.h"

static bool pending, setup;
static atomic_int result;

static bool old_disk(void) {
#ifdef FW89_SGOLD_FULL
	return fw89_storage_old_disk();
#else
	return false;
#endif
}

bool ui_format_setup(void) {
#ifdef FW89_SGOLD_FULL
	enum fw89_storage_state state = fw89_storage_state();
	setup = state != FW89_STORAGE_STOCK && state != FW89_STORAGE_POOLED &&
	        state != FW89_STORAGE_RAM;
#else
	/* SGOLD2 formats an erased region itself and never asks at start (fw89_data.c). */
	setup = false;
#endif
	pending = setup;
	return setup;
}

void ui_format_notice(void) {
#ifdef FW89_SGOLD_FULL
	if (fw89_storage_old_disk())
		ui_toast_show(ui_tr("settings.drive_old"), FW89_ICON_WARNING);
#endif
}

void ui_format_prompt(void) {
	pending = true;
}

bool ui_format_pending(void) {
	return pending;
}

static lv_obj_t *show(
        lv_obj_t *panel, int fd, const char *text, const char *left, const char *right) {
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
	return body;
}

/* Erase drives' wait screen: the bar, "Erasing n of N blocks" and the time left. */
struct progress {
	lv_obj_t *fill, *count, *left;
	struct erase_eta eta;
	enum fw89_storage_phase phase;
	unsigned done, total;
	int32_t left_s;
	uint32_t at;
};

#define PROGRESS_MS 250u

static lv_obj_t *centered(lv_obj_t *panel, lv_obj_t *under, int32_t gap) {
	lv_obj_t *label = ui_label(panel, UI_T_CAPTION, UI_C_TEXT, "");
	lv_obj_set_width(label, UI_SCREEN_W - 10);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align_to(label, under, LV_ALIGN_OUT_BOTTOM_MID, 0, gap);
	return label;
}

static void progress_show(lv_obj_t *panel, int fd, struct progress *p) {
	lv_obj_t *body = show(panel, fd, "settings.drive_wait", NULL, NULL);
	lv_obj_align(body, LV_ALIGN_TOP_MID, 0, 26);
	lv_obj_t *track = ui_box(panel);
	lv_obj_set_size(track, UI_SCREEN_W - 20, UI_PROGRESS);
	lv_obj_set_style_radius(track, 2, 0);
	ui_set_bg(track, UI_C_LINE, LV_OPA_COVER);
	lv_obj_align(track, LV_ALIGN_CENTER, 0, 8);
	p->fill = ui_box(track);
	lv_obj_set_size(p->fill, 0, UI_PROGRESS);
	lv_obj_set_style_radius(p->fill, 2, 0);
	ui_set_bg(p->fill, UI_C_ACCENT, LV_OPA_COVER);
	p->count = centered(panel, track, 8);
	p->left = centered(panel, p->count, 2);
	p->eta = (struct erase_eta){0};
	p->phase = FW89_STORAGE_PHASE_IDLE;
	p->done = p->total = 0;
	p->left_s = -1;
	p->at = lv_tick_get() - PROGRESS_MS;
}

static void fill_i(char *buf, size_t len, const char *fmt, unsigned i) {
	const char *at = strstr(fmt, "{i}");
	if (!at) {
		snprintf(buf, len, "%s", fmt);
		return;
	}
	snprintf(buf, len, "%.*s%u%s", (int)(at - fmt), fmt, i, at + 3);
}

static void progress_update(struct progress *p) {
	uint32_t now = lv_tick_get();
	if (now - p->at < PROGRESS_MS)
		return;
	p->at = now;
	unsigned done, total;
	enum fw89_storage_phase phase;
	fw89_storage_progress(&done, &total, &phase);
	int32_t left_s =
	        phase == FW89_STORAGE_PHASE_ERASE ? erase_eta_left_s(&p->eta, done, total, now) : -1;
	/* Before this erase begins, the last one's phase is still there. */
	if ((p->phase == FW89_STORAGE_PHASE_IDLE && phase != FW89_STORAGE_PHASE_ERASE) ||
	        (phase == p->phase && done == p->done && total == p->total && left_s == p->left_s))
		return;
	p->phase = phase;
	p->done = done;
	p->total = total;
	p->left_s = left_s;
	char text[96], fmt[96];
	if (phase == FW89_STORAGE_PHASE_ERASE)
		fill_i(text, sizeof(text), ui_trn("settings.drive_erasing", total, fmt, sizeof(fmt)), done);
	else
		snprintf(text, sizeof(text), "%s",
		        ui_tr(phase == FW89_STORAGE_PHASE_FORMAT ? "settings.drive_formatting"
		                                                 : "settings.drive_checking"));
	lv_label_set_text(p->count, text);
	if (left_s < 0)
		text[0] = '\0';
	else if (left_s < 60)
		snprintf(text, sizeof(text), "%s", ui_tr("settings.drive_left_soon"));
	else
		ui_trn("settings.drive_left", (left_s + 59) / 60, text, sizeof(text));
	lv_label_set_text(p->left, text);
	int32_t width = (UI_SCREEN_W - 20) * (int32_t)(total ? (done > total ? total : done) : 0) /
	                (int32_t)(total ? total : 1);
	lv_obj_set_width(p->fill, width);
	lv_refr_now(NULL);
	static const char *const names[] = {"idle", "erase", "format", "check"};
	printf("ui: storage progress %s %u/%u left=%ld\n", names[phase], done, total, (long)left_s);
	fflush(stdout);
}

/* Lit at the normal level, no dim or off, while the drives are erased (powerd's inhibit); then
 * back to whatever the rest of the UI asked for. */
static void keep_on(struct bus *bus, bool on) {
	if (!bus)
		return;
	struct powerd_req req = {0};
	if (on)
		bus_send(bus, BUS_EP_POWERD, POWERD_REQ_ACTIVITY, &req, sizeof(req));
	req.value = on || ui_power.inhibit;
	bus_send(bus, BUS_EP_POWERD, POWERD_REQ_INHIBIT, &req, sizeof(req));
	printf("ui: storage screen %s\n", on ? "held" : "released");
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

static int format(int fd, int wdt, struct progress *p) {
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
		progress_update(p);
	}
	pthread_join(thread, NULL);
	p->at = lv_tick_get() - PROGRESS_MS;
	progress_update(p);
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
		                old_disk()                    ? "settings.drive_old_replace" :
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
			struct progress progress;
			progress_show(panel, fd, &progress);
			keep_on(bus, true);
			if (!setup)
				sdk_media_close_index();
			int ret = format(fd, wdt, &progress);
			keep_on(bus, false);
			printf("ui: storage format %d\n", ret);
			finished = true;
			show(panel, fd, !ret ? "settings.drive_done" :
			                ret == -EBUSY ? "settings.drive_busy" : "settings.drive_failed",
			        NULL, "settings.drive_off");
		}
	}
}
