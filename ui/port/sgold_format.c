/* SPDX-License-Identifier: MIT */
/* Installed images: Settings > Storage > Erase drives and Drive sizes, and the installed S66's setup at start.
 * Keep LVGL and all input on the UI thread during storage setup. */
#include <fw89/system/app.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>
#include <powerd/powerd.h>
#include <unistd.h>
#include <audiod/service.h>
#include <fw89/app.h>
#include <fw89/device.h>
#include <fw89/system/store.h>
#include <mediad/daemon.h>
#include <platform/input.h>
#include <platform/sgold_storage.h>
#include <platform/watchdog.h>

#include "erase_eta.h"
#include "sdk_port.h"
#include "sgold_format.h"
#include "ui/core.h"
#include "ui/port.h"
#include "ui/sounds.h"

static bool pending, setup;
/* Drive sizes: the files stay (fw89_storage_resize()). */
static bool keep;
static atomic_int result;
/* What the user chose (fw89_storage_reset(), fw89_storage_resize()). */
static uint32_t border;

bool ui_format_setup(void) {
#ifdef FW89_SGOLD_FULL
	enum fw89_storage_state state = fw89_storage_state();
	setup = state != FW89_STORAGE_STOCK && state != FW89_STORAGE_POOLED &&
	        state != FW89_STORAGE_RAM;
#else
	/* SGOLD2 formats an erased region without a question (ui_format_first()). */
	setup = false;
#endif
	pending = setup;
	return setup;
}

void ui_format_prompt(void) {
	pending = true;
	keep = false;
}

void ui_resize_prompt(void) {
	pending = true;
	keep = true;
}

bool ui_format_pending(void) {
	return pending;
}

static lv_obj_t *full_panel(void) {
	lv_obj_t *panel = ui_box(lv_layer_top());
	lv_obj_set_size(panel, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(panel, UI_C_BG, LV_OPA_COVER);
	return panel;
}

static lv_obj_t *show_body(
        lv_obj_t *panel, int fd, const char *body, const char *left, const char *right) {
	lv_obj_clean(panel);
	lv_obj_t *title =
	        ui_label(panel, UI_T_CAPTION_STRONG, UI_C_ACCENT_SECONDARY, ui_tr("settings.storage"));
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);
	lv_obj_t *label = ui_label(panel, UI_T_CAPTION, UI_C_TEXT, body);
	lv_obj_set_width(label, UI_SCREEN_W - (UI_SQUARE ? 4 : 10));
	ui_label_wrap(label, 0);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(label);
	if (UI_SQUARE) {
		lv_obj_update_layout(panel);
		if (lv_obj_get_height(label) > UI_SCREEN_H - 2 * (UI_TYPE_CAPTION_LINE + UI_SPACE_S)) {
			lv_obj_set_hidden(title, true);
			lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 1);
		}
	}
	if (left) {
		lv_obj_t *l = ui_label(panel, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_tr(left));
		lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 4, -4);
	}
	if (right) {
		lv_obj_t *r = ui_label(panel, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_tr(right));
		lv_obj_align(r, LV_ALIGN_BOTTOM_RIGHT, -4, -4);
	}
	lv_refr_now(NULL);
	/* Never treat a key queued before the warning was visible as consent. */
	struct input_event ev;
	while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
		;
	return label;
}

static lv_obj_t *show(
        lv_obj_t *panel, int fd, const char *text, const char *left, const char *right) {
	lv_obj_t *body = show_body(panel, fd, ui_tr(text), left, right);
	printf("ui: storage %s\n", text);
	fflush(stdout);
	return body;
}

/* The wait screen: the bar, "Erasing n of N blocks" and the time left. */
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
	lv_obj_set_width(label, UI_SCREEN_W - (UI_SQUARE ? 4 : 10));
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align_to(label, under, LV_ALIGN_OUT_BOTTOM_MID, 0, gap);
	return label;
}

static void progress_show(lv_obj_t *panel, int fd, const char *text, struct progress *p) {
	lv_obj_t *body = show(panel, fd, text, NULL, NULL);
	lv_obj_align(body, LV_ALIGN_TOP_MID, 0, UI_SQUARE ? 18 : 26);
	lv_obj_t *track = ui_box(panel);
	lv_obj_set_size(track, UI_SCREEN_W - 20, UI_PROGRESS);
	lv_obj_set_style_radius(track, 2, 0);
	ui_set_bg(track, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	lv_obj_align(track, LV_ALIGN_CENTER, 0, 8);
	lv_obj_update_layout(panel);
	if (lv_obj_get_y(track) < lv_obj_get_y2(body) + 6)
		lv_obj_align_to(track, body, LV_ALIGN_OUT_BOTTOM_MID, 0, 6);
	p->fill = ui_box(track);
	lv_obj_set_size(p->fill, 0, UI_PROGRESS);
	lv_obj_set_style_radius(p->fill, 2, 0);
	ui_set_bg(p->fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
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
	bool blocks = phase == FW89_STORAGE_PHASE_ERASE || phase == FW89_STORAGE_PHASE_MOVE;
	int32_t left_s = blocks ? erase_eta_left_s(&p->eta, done, total, now) : -1;
	/* Before this erase begins, the last one's phase is still there. */
	if ((p->phase == FW89_STORAGE_PHASE_IDLE && !blocks) ||
	        (phase == p->phase && done == p->done && total == p->total && left_s == p->left_s))
		return;
	p->phase = phase;
	p->done = done;
	p->total = total;
	p->left_s = left_s;
	char text[96], fmt[96];
	if (blocks)
		fill_i(text, sizeof(text), ui_trn(phase == FW89_STORAGE_PHASE_MOVE ? "settings.resize_moving"
		                                                                  : "settings.drive_erasing",
		                                   total, fmt, sizeof(fmt)), done);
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
	static const char *const names[] = {"idle", "erase", "move", "format", "check"};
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
	atomic_store(&result, keep ? fw89_storage_resize(border) : fw89_storage_reset(border));
	return NULL;
}

static void *pack_files(void *arg) {
	(void)arg;
	atomic_store(&result, fw89_storage_pack(border));
	return NULL;
}

/* Runs job in a thread, beating the UI watchdog (an erase or a format of every block outlasts its
 * lease) and dropping keys meanwhile; p, if any, follows the progress. */
static int run_job(void *(*job)(void *), int fd, int wdt, struct progress *p) {
	atomic_store(&result, INT_MAX);
	pthread_attr_t attr;
	pthread_t thread;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16384);
	int ret = pthread_create(&thread, &attr, job, NULL);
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
		if (p)
			progress_update(p);
	}
	pthread_join(thread, NULL);
	if (p) {
		p->at = lv_tick_get() - PROGRESS_MS;
		progress_update(p);
	}
	return atomic_load(&result);
}

/* Whether FW89 can read this phone's battery at all. Without that the question asks for a full charge
 * and the answer is taken, as before an update (D147). */
static bool reads_battery(void) {
#ifdef FW89_SGOLD_FULL
	return powerd_reads_battery();
#else
	return true;
#endif
}

/* Ask the monitor for a fresh reading. Never race it for the ADC. */
static bool power_ready(struct bus *bus) {
	struct bus_msg reply;
	struct powerd_status status;
	if (!reads_battery())
		return true;
	if (!bus || bus_call(bus, BUS_EP_POWERD, POWERD_REQ_STATUS, NULL, 0, &reply, 2000) !=
	                    (int)sizeof(status) || reply.h.status != 0)
		return false;
	memcpy(&status, reply.data, sizeof(status));
	return status.battery.percent > 0;
}

/* Whether there is a key event in EV that answers a question. A press that lights a dark screen
 * isn't one: what it answers wasn't to be seen. */
static bool answer_key(int fd, int wdt, bool services, struct input_event *ev) {
	watchdog_beat(wdt);
	struct pollfd pfd = {.fd = fd, .events = POLLIN};
	poll(&pfd, 1, 100);
	ui_port_bus_in(services);
	if (services)
		ui_alarm_tick();
	if (read(fd, ev, sizeof(*ev)) != sizeof(*ev))
		return false;
	struct fw89_key k = {.type = ev->type, .role = ev->role, .code = ev->key, .repeat_count = ev->value};
	bool dark = ui_power.dark;
	return ui_power_key(&k) && !dark && ev->type == INPUT_PRESS;
}

/* Something came that the question must not hide: a call, an error or a system dialog, such as an
 * alarm's. */
static bool interrupted(enum ui_sysmodal before) {
	return ui_call_shown || ui_error_shown() || ui_sysmodal_get() != before;
}

/* FMT with WITH for its MARK ("{v}"). */
static void fill_text(char *buf, size_t len, const char *fmt, const char *mark, const char *with) {
	const char *at = strstr(fmt, mark);
	if (!at)
		snprintf(buf, len, "%s", fmt);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - fmt), fmt, with, at + strlen(mark));
}

/* The choice of the sizes (D154): what applications and the drive get, and a bar of both. */
static void split_show(lv_obj_t *panel, int fd, const struct fw89_storage_split *s,
        const char *text, const char *cancel) {
	char body[2 * UI_STR_LONGEST + 64], v[2][24], line[2][64];
	fw89_format_size(v[0], sizeof(v[0]), s->apps);
	fw89_format_size(v[1], sizeof(v[1]), s->disk);
	fill_text(line[0], sizeof(line[0]), ui_tr("settings.drive_apps"), "{v}", v[0]);
	fill_text(line[1], sizeof(line[1]), ui_tr("settings.drive_files"), "{v}", v[1]);
	snprintf(body, sizeof(body), "%s\n%s\n%s\n%s", ui_tr(text), line[0], line[1],
	        s->current ? ui_tr("settings.drive_now") : "");
	lv_obj_t *label = show_body(panel, fd, body, "settings.drive_next", cancel);
	lv_obj_align(label, LV_ALIGN_TOP_MID, 0, UI_SQUARE ? 18 : 24);
	lv_obj_t *track = ui_box(panel);
	lv_obj_set_size(track, UI_SCREEN_W - 20, UI_PROGRESS);
	ui_set_bg(track, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	lv_obj_align(track, LV_ALIGN_BOTTOM_MID, 0, UI_SQUARE ? -21 : -28);
	lv_obj_t *fill = ui_box(track);
	lv_obj_set_size(fill, (int32_t)((uint64_t)(UI_SCREEN_W - 20) * s->apps / (s->apps + s->disk)),
	        UI_PROGRESS);
	ui_set_bg(fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
	lv_refr_now(NULL);
	printf("ui: storage %s apps=%lu disk=%lu%s\n", text, (unsigned long)(s->apps >> 10),
	        (unsigned long)(s->disk >> 10), s->current ? " current" : "");
	fflush(stdout);
}

/* Closes the installed apps and packs them below the new border, on the store's own thread, which
 * needs this one for the closing (fw89_store_job_get()). 0, -ENOSPC when they don't fit, or
 * another negative errno; nothing is erased then. */
static int evacuate(int fd, int wdt) {
	int ret = sdk_store_evacuate(border);
	if (ret)
		return ret > 0 ? 0 : ret;
	char name[48], why[160];
	unsigned percent;
	const char *step;
	while (fw89_store_job_get(name, sizeof(name), &percent, &step) == 1) {
		watchdog_beat(wdt);
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		poll(&pfd, 1, 100);
		struct input_event ev;
		while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
			;
	}
	if (fw89_store_job_end(&ret, why, sizeof(why)))
		ret = -EIO;
	if (ret)
		syslog(LOG_WARNING, "ui: apps area: %d %s\n", ret, why);
	return ret;
}

/* Makes what the border leaves less room for fit it, with everything still in use: the installed
 * apps or, with KEEP, the files. 0, -ENOSPC or another negative errno; nothing is lost then. */
static int make_room(lv_obj_t *panel, int fd, int wdt, struct bus *bus, uint32_t now) {
	if (!border)
		return 0;
	if (!keep || border < now) {
		show(panel, fd, "settings.drive_moving", NULL, NULL);
		return evacuate(fd, wdt);
	}
	show(panel, fd, "settings.resize_room", NULL, NULL);
	keep_on(bus, true);
	int ret = run_job(pack_files, fd, wdt, NULL);
	keep_on(bus, false);
	return ret;
}

void ui_format_run(int fd, int wdt, struct bus *bus) {
	enum ui_sysmodal modal = ui_sysmodal_get();
	lv_obj_t *panel = full_panel();
	enum fw89_storage_state state = fw89_storage_state();
	bool finished = state == FW89_STORAGE_IO, choose = false, confirm = false;
	struct fw89_storage_split split[FW89_STORAGE_SPLITS];
	unsigned nsplits = finished ? 0 : fw89_storage_splits(split, FW89_STORAGE_SPLITS), at = 0;
	uint32_t now = 0;
	for (unsigned i = 0; i < nsplits; i++) {
		if (split[i].preset)
			at = i;
		if (split[i].current)
			now = split[i].border;
	}
	bool no_resize = keep && !finished && (!now || nsplits < 2);
	border = 0;
	const char *cancel = setup ? "settings.drive_off" : "ui.cancel";
	if (finished)
		show(panel, fd, "settings.drive_io", NULL, "settings.drive_off");
	else if (no_resize)
		show(panel, fd, "settings.resize_none", NULL, "ui.ok");
	else if (keep) {
		choose = true;
		split_show(panel, fd, &split[at], "settings.drive_sizes", cancel);
	} else
		show(panel, fd, state == FW89_STORAGE_MISSING ? "settings.drive_missing" :
		                state == FW89_STORAGE_DAMAGED ? "settings.drive_damaged" :
		                                                 "settings.drive_replace",
		        setup ? "settings.drive_create" : "settings.drive_next", cancel);
	for (;;) {
		/* After the erase the drives are gone, and the setup has no other services. */
		bool services = !setup && !finished;
		struct input_event ev;
		bool key = answer_key(fd, wdt, services, &ev), call = services && interrupted(modal);
		if (!key && !call)
			continue;
		bool back = call || ev.role == FW89_KEY_ROLE_SOFT_RIGHT || ev.role == FW89_KEY_ROLE_END;
		bool next = ev.role == FW89_KEY_ROLE_SOFT_LEFT || ev.role == FW89_KEY_ROLE_CENTER;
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
		if (no_resize || (keep && choose && next && split[at].current))
			continue;
		if (choose && (ev.role == FW89_KEY_ROLE_UP || ev.role == FW89_KEY_ROLE_RIGHT ||
		                      ev.role == FW89_KEY_ROLE_DOWN || ev.role == FW89_KEY_ROLE_LEFT)) {
			bool more = ev.role == FW89_KEY_ROLE_UP || ev.role == FW89_KEY_ROLE_RIGHT;
			if (more ? at + 1 < nsplits : at > 0) {
				at += more ? 1 : -1;
				split_show(panel, fd, &split[at], "settings.drive_sizes", cancel);
			}
		} else if (!confirm && !choose && next && nsplits > 1) {
			choose = true;
			split_show(panel, fd, &split[at], "settings.drive_sizes", cancel);
		} else if (!confirm && next) {
			border = choose ? split[at].border : 0;
			choose = false;
			confirm = true;
			if (reads_battery())
				show(panel, fd, keep ? "settings.resize_confirm" : "settings.drive_confirm", NULL, cancel);
			else
				show(panel, fd, keep ? "settings.resize_confirm_charge" : "settings.drive_confirm_charge",
				        NULL, cancel);
		} else if (confirm && ev.key == FW89_KEY_CODE_HASH) {
			if (!power_ready(bus)) {
				finished = true;
				show(panel, fd, "settings.drive_battery", NULL, "settings.drive_off");
				continue;
			}
			int packed = make_room(panel, fd, wdt, bus, now);
			if (packed == -ENOSPC) {
				confirm = false;
				choose = true;
				split_show(panel, fd, &split[at], keep && border > now ? "settings.resize_files_big"
				                                                       : "settings.drive_apps_big", cancel);
				continue;
			}
			if (packed) {
				finished = true;
				printf("ui: storage format %d\n", packed);
				show(panel, fd, "settings.drive_busy", NULL, "settings.drive_off");
				continue;
			}
			struct progress progress;
			progress_show(panel, fd, keep ? "settings.resize_wait" : "settings.drive_wait", &progress);
			keep_on(bus, true);
			if (!setup)
				sdk_media_close_index();
			int ret = run_job(erase, fd, wdt, &progress);
			keep_on(bus, false);
			printf("ui: storage format %d\n", ret);
			finished = true;
			bool untouched = ret == -EBUSY || (keep && (ret == -ENOSPC || ret == -EINVAL));
			show(panel, fd, untouched ? "settings.drive_busy" :
			                ret == -EACCES ? "settings.drive_protected" :
			                !ret ? (keep ? "settings.resize_done" : "settings.drive_done") :
			                keep ? "settings.resize_failed" : "settings.drive_failed",
			        NULL, "settings.drive_off");
		}
	}
}

/* --- D125: drives whose last format was cut ------------------------------------------------ */

/* The boot's look happened; Settings asks again. */
static bool cut_looked, cut_requested;

void ui_cut_prompt(void) {
	cut_requested = true;
}

bool ui_cut_due(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	/* After the UI is up: past the boot screen and the PIN, over at most a battery warning. */
	if (setup || (m != UI_SYS_NONE && m != UI_SYS_LOW_BATTERY) || ui_call_shown || ui_error_shown())
		return false;
	if (cut_requested)
		return true;
	if (cut_looked || ui_power.starting)
		return false;
	const char *points[FW89_STORAGE_CUT_MAX];
	cut_looked = true;
	return fw89_storage_failed() || fw89_storage_readonly() || fw89_storage_cut(points, FW89_STORAGE_CUT_MAX) > 0;
}

static void cut_show(lv_obj_t *panel, int fd, const char *text, const char *point,
        const char *left, const char *right) {
	char body[UI_STR_LONGEST + 32];
	fill_text(body, sizeof(body), ui_tr(text), "{d}", point);
	show_body(panel, fd, body, left, right);
	printf("ui: storage %s %s\n", text, point);
	fflush(stdout);
}

/* The answer: 1 the left softkey or the centre, -1 the right softkey or END, 0 when a call or a
 * system dialog came instead. */
static int cut_key(int fd, int wdt, enum ui_sysmodal modal) {
	for (;;) {
		struct input_event ev;
		bool key = answer_key(fd, wdt, true, &ev);
		if (interrupted(modal))
			return 0;
		if (key && (ev.role == FW89_KEY_ROLE_SOFT_LEFT || ev.role == FW89_KEY_ROLE_CENTER))
			return 1;
		if (key && (ev.role == FW89_KEY_ROLE_SOFT_RIGHT || ev.role == FW89_KEY_ROLE_END))
			return -1;
	}
}

static const char *cut_point;

static void *cut_format(void *arg) {
	(void)arg;
	sync();
	atomic_store(&result, fw89_storage_format_cut(cut_point));
	return NULL;
}

static int format_drive(lv_obj_t *panel, int fd, int wdt, struct bus *bus, const char *point) {
	struct progress progress;
	progress_show(panel, fd, "settings.drive_prepare", &progress);
	ui_port_lit(); /* nothing else has lit the first start's screen yet */
	keep_on(bus, true);
	cut_point = point;
	int ret = run_job(cut_format, fd, wdt, &progress);
	keep_on(bus, false);
	printf("ui: storage cut format %s %d\n", point, ret);
	fflush(stdout);
	return ret;
}

void ui_format_first(int fd, struct bus *bus) {
	const char *point;
	if (!fw89_storage_first() || !fw89_storage_cut(&point, 1))
		return;
	sdk_port_init(bus);
	lv_obj_t *panel = full_panel();
	/* One that fails is asked about once the UI is up, as after a cut. */
	format_drive(panel, fd, -1, bus, point);
	lv_obj_delete(panel);
}

void ui_cut_run(int fd, int wdt, struct bus *bus) {
	const char *points[FW89_STORAGE_CUT_MAX];
	unsigned n = fw89_storage_cut(points, FW89_STORAGE_CUT_MAX);
	enum ui_sysmodal modal = ui_sysmodal_get();
	bool from_settings = cut_requested;
	const char *failed = from_settings              ? NULL
	                     : fw89_storage_failed()    ? "settings.drive_unopened"
	                     : !fw89_storage_readonly() ? NULL
	                     : fw89_device_has_card_slot()     ? "settings.drive_readonly"
	                                                : "settings.drive_readonly_phone";
	cut_requested = false;
	if (!n && !failed)
		return;
	lv_obj_t *panel = full_panel();
	if (failed) {
		cut_show(panel, fd, failed, "/data", NULL, "ui.ok");
		if (!cut_key(fd, wdt, modal)) {
			cut_looked = false;
			n = 0;
		}
	}
	for (unsigned i = 0; i < n; i++) {
		cut_show(panel, fd, "settings.cut_found", points[i], "settings.cut_format",
		        "settings.cut_later");
		int key = cut_key(fd, wdt, modal);
		if (!key) {
			/* Asked again when that is over. */
			cut_requested = from_settings;
			cut_looked = false;
			printf("ui: storage question put off\n");
			fflush(stdout);
			break;
		}
		if (key < 0) {
			syslog(LOG_INFO, "ui: %s: the user chose not to format it now, read-only\n",
			        points[i]);
			continue;
		}
		syslog(LOG_INFO, "ui: %s: the user chose to format it\n", points[i]);
		int ret = format_drive(panel, fd, wdt, bus, points[i]);
		cut_show(panel, fd, ret ? "settings.cut_failed" : "settings.cut_done", points[i], NULL,
		        "ui.ok");
		cut_key(fd, wdt, modal);
	}
	lv_obj_delete(panel);
	/* Settings > Storage's row goes with the last drive formatted. */
	if (from_settings && ui_front())
		fw89_screen_rebuild(ui_front());
	lv_obj_invalidate(lv_screen_active());
}
