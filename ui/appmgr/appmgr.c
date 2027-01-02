/* SPDX-License-Identifier: MIT */
/*
 * The app manager (doc/ui/README.md, "Running apps and the switcher", "Keys"; D20): running apps
 * and their screen stacks, the home (idle) screen, the main menu, the app switcher, END short and
 * long, the keypad lock, volume keys and the system dialogs.
 */
#include <fw89/system/fs.h>
#include <fw89/system/card.h>
#include <fw89/system/clock.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/ui.h>
#include <fw89/system/network.h>
#include <fw89/clock.h>
#include <fw89/system/app.h>
#include <fw89/launchable.h>
#include <errno.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/audio.h>
#include <fw89/bluetooth.h>
#include <fw89/alarm.h>
#include <fw89/fs.h>
#include <fw89/system/fs.h>
#include <fw89/sound.h>
#include <fw89/timer.h>
#include "../sdk/reminder.h"
#include "../sdk/work.h"
#include <fw89/bus.h>
#include <fw89/device.h>
#include <fw89/media.h>
#include <fw89/settings.h>
#include <fw89/system/program.h>
#include <fw89/system/sim_menu.h>
#include <fw89/system/camera.h>
#include <fw89/system/screenrec.h>
#include <fw89/system/idle.h>
#include <fw89/system/store.h>
#include <fw89/system/usb.h>
#include <fw89/system/release.h>
#include <fw89/timer.h>
#include <fw89/system/target.h>
#include <fw89/system/theme.h>
#include <platform/display.h>
#include <platform/lagtrace.h>
#include <powerd/powerd.h>
#include <safefile/unfinished.h>

#ifdef FW89_CJK_PACKAGE
#include "ui/cjk_font.h"
#include "ui/emoji_font.h"
#endif
#include "ui/core.h"
#include "ui/keys.h"
#include "ui/missed.h"
#include "ui/sounds.h"
#include "ui/build.h"
#include "ui/t9.h"
#include "ui/port.h"
#include "screenshot.h"
#include "module.h"
#include "sdk_port.h"
#include "switcher.h"
#include "idle.h"
#include "update_retry.h"
#include <platform/board.h>
#include <platform/paths.h>

#define APP_MAX (UI_APPS_BUILTIN + UI_APPS_FILES)
#define CARD_MAX (APP_MAX + 4) /* idle, menu, dialler, call */

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define S66_RAM_UI 1
#else
#define S66_RAM_UI 0
#endif

#ifdef FW89_RAMBOOT
#define RAM_IMAGE 1
#else
#define RAM_IMAGE 0
#endif

static struct fw89_app apps[APP_MAX];
static unsigned napps, nbuiltin;
/* The apps the main menu lists (indexes into apps), without the menu_hidden ones. */
static unsigned menu_apps[APP_MAX], nmenu;
static int moving = -1; /* the main menu's place whose tile follows the cursor (Options, Move) */
static bool other_open;
static fw89_screen *home_s, *menu_s, *sw_s;
static fw89_app *launcher;
static bool launcher_checked; /* no launcher is waiting to be started */
static bool launcher_armed;   /* its first minute */
static bool launcher_tried;   /* in vain, or it closed in that minute: not again before another screen was up */
static char launcher_name[48];
static uint32_t launcher_started;
static int home_write(const char *selected, const struct fw89_store_item *trial);

static bool is_home(const fw89_screen *s) {
	return s && (s == home_s || (launcher && s->app == launcher && !s->below));
}

static struct fw89_app *fg; /* the app in front, or NULL for the system screens */
static bool menu_open, sw_open;
static fw89_app *menu_return;
static unsigned sw_focus;
static bool sw_stale; /* an app closed while the switcher shows it */
static uint32_t use_seq;
static struct fw89_app *music_from; /* the app Music came in front of; NULL: a system screen */
static fw89_screen *built;       /* the screen that exists as objects */
static struct fw89_app *opening; /* fw89_app_start's caller while the started app pushes */
static bool launch_page; /* ui_app_launch's PAGE, for the fw89_app_start it makes */
static bool page_next;   /* the next screen pushed is that page */
static struct held {
	bool down; /* its press came here: without it the hold and the release mean nothing */
	bool long_seen;
	bool direct; /* the press went through at once: so do the repeats and the release */
	bool alarm;  /* an alarm rang when it was pressed */
} held_role[FW89_KEY_ROLE_COUNT], held_hash, held_star;
static int last_min = -1;
/* System screens have no app stack. Their cards own only a snapshot and use order. */
static const struct fw89_app_definition idle_def = {
        .id = "idle", .name = "ui.idle_card", .icon = FW89_ICON_CLOCK};
static const struct fw89_app_definition menu_card_def = {
        .id = "mainmenu", .name = "mainmenu.name", .icon = FW89_ICON_SQUARES_FOUR};
static const struct fw89_app_definition dial_card_def = {
        .id = "dial", .name = "ui.dialler", .icon = FW89_ICON_KEYBOARD};
static const struct fw89_app_definition call_card_def = {
        .id = "call", .name = "ui.call", .icon = FW89_ICON_DEVICE_MOBILE};
static struct fw89_app idle_card = {.def = &idle_def, .running = true};
static struct fw89_app menu_card = {.def = &menu_card_def, .pinned = true};
static struct fw89_app call_card = {.def = &call_card_def, .pinned = true};
static struct fw89_app dial_card = {.def = &dial_card_def, .pinned = true};

static void show_front(void);
static void sw_forget(const struct fw89_app *a);

static struct fw89_app *system_card(fw89_screen *s) {
	if (s == menu_s)
		return &menu_card;
	if (is_home(s))
		return &idle_card;
	if (s == ui_call_screen())
		return &call_card;
	if (s == ui_dial_screen())
		return fg && ui_ussd_over(fg) ? fg : &dial_card;
	return NULL;
}

static unsigned running(struct fw89_app **out) {
	unsigned n = 0;
	for (unsigned i = 0; i < napps; i++)
		if (apps[i].running && (&apps[i] != launcher || (launcher->top && launcher->top->below)))
			out[n++] = &apps[i];
	idle_card.top = home_s;
	out[n++] = &idle_card;
	if (menu_open) {
		menu_card.top = menu_s;
		out[n++] = &menu_card;
	}
	if (ui_call_shown || ui_call.st.state == FW89_CALL_ACTIVE) {
		call_card.top = ui_call_screen();
		out[n++] = &call_card;
	}
	if (ui_dial_shown) {
		dial_card.top = ui_dial_screen();
		out[n++] = &dial_card;
	}
	for (unsigned i = 1; i < n; i++)
		for (unsigned j = i; j > 0 && out[j]->used > out[j - 1]->used; j--) {
			struct fw89_app *t = out[j];
			out[j] = out[j - 1];
			out[j - 1] = t;
		}
	return n;
}

/* Move green to the high half so the RGB565 channels have room for
 * a cell of 32 pixels without carrying into each other. */
static inline uint32_t spread565(uint16_t px) {
	return (px | ((uint32_t)px << 16)) & 0x07e0f81fu;
}

/* Use the last frame when available. Render dialogs and progress with their owner. */
static void snapshot(struct fw89_app *a, fw89_screen *s) {
	if (!s->obj)
		return;
	uint32_t frames;
	const uint16_t *frame = ui_port_frame(&frames);
	const uint8_t *src = (const uint8_t *)frame;
	uint32_t stride = UI_SCREEN_W * 2;
	int32_t sw = UI_SCREEN_W, sh = UI_SCREEN_H;
	void *px = NULL;
	if (!frame || frames == s->built_frames || s->ovobj) {
		if (s->ovobj && s->ov != UI_OV_PROGRESS && s->ov != UI_OV_DIALOG)
			lv_obj_set_hidden(s->ovobj, true);
		/* Rendered into memory of the system heap: a whole screen would crowd LVGL's own. */
		lv_draw_buf_t snap, *db = &snap;
		size_t size = (size_t)UI_SCREEN_W * UI_SCREEN_H * 2;
		px = malloc(size);
		bool ok = px &&
		          lv_draw_buf_init(db, UI_SCREEN_W, UI_SCREEN_H, LV_COLOR_FORMAT_RGB565,
		                  UI_SCREEN_W * 2, px, (uint32_t)size) == LV_RESULT_OK &&
		          lv_snapshot_take_to_draw_buf(s->obj, LV_COLOR_FORMAT_RGB565, db) == LV_RESULT_OK;
		if (s->ovobj && s->ov != UI_OV_PROGRESS && s->ov != UI_OV_DIALOG)
			lv_obj_set_hidden(s->ovobj, false);
		if (!ok) {
			free(px);
			return;
		}
		src = db->data;
		stride = db->header.stride;
		sw = (int32_t)db->header.w;
		sh = (int32_t)db->header.h;
	}
	int32_t tw = sw_thumb_w(), th = sw_thumb_h();
	if (!a->thumb)
		a->thumb = malloc((size_t)(tw * th) * sizeof(*a->thumb));
	if (a->thumb) {
		/* Cells of at most 4 x 4 pixels, averaged without the ARM926's software division. */
		static int16_t xs[UI_MAX_W + 1];
		static uint32_t inverse[17]; /* 65536 / n, rounded up */
		for (uint32_t n = 1; n < sizeof(inverse) / sizeof(inverse[0]); n++)
			inverse[n] = 65536 / n + 1;
		for (int32_t x = 0; x <= tw; x++)
			xs[x] = (int16_t)(x * sw / tw);
		for (int32_t y = 0; y < th; y++) {
			int32_t y0 = y * sh / th, y1 = (y + 1) * sh / th;
			uint16_t *out = a->thumb + y * tw;
			for (int32_t x = 0; x < tw; x++) {
				uint32_t sum = 0, n = (uint32_t)((y1 - y0) * (xs[x + 1] - xs[x]));
				for (int32_t yy = y0; yy < y1; yy++) {
					const uint16_t *row = (const uint16_t *)(src + yy * stride);
					for (int32_t xx = xs[x]; xx < xs[x + 1]; xx++)
						sum += spread565(row[xx]);
				}
				uint32_t r = (sum >> 11) & 0x3ff, g = sum >> 21, b = sum & 0x7ff;
				out[x] = (uint16_t)(((r + n / 2) * inverse[n] >> 16) << 11 |
				                    ((g + n / 2) * inverse[n] >> 16) << 5 |
				                    (b + n / 2) * inverse[n] >> 16);
			}
		}
		memset(&a->thumb_dsc, 0, sizeof(a->thumb_dsc));
		a->thumb_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
		a->thumb_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
		a->thumb_dsc.header.w = (uint32_t)tw;
		a->thumb_dsc.header.h = (uint32_t)th;
		a->thumb_dsc.header.stride = (uint32_t)tw * 2;
		a->thumb_dsc.data_size = (uint32_t)(tw * th) * 2;
		a->thumb_dsc.data = (const uint8_t *)a->thumb;
	}
	free(px);
}

static void free_screens(struct fw89_app *a) {
	while (a->top) {
		fw89_screen *s = a->top;
		a->top = s->below;
		if (built == s)
			built = NULL;
		ui_screen_free(s);
	}
}

bool ui_work_accepts(const fw89_app *app) {
	return app->running && !app->closing;
}

static void close_app(struct fw89_app *a) {
	if (!a->running || a->closing)
		return;
	a->closing = true;
	if (sw_open)
		sw_forget(a);
	if (a == launcher) {
		if (launcher_armed)
			home_write(launcher_name, NULL);
		launcher_tried = launcher_armed;
		launcher_armed = launcher_checked = false;
		launcher = NULL;
	}
	if (ui_ussd_over(a))
		ui_ussd_close();
	ui_work_cancel_app(a);
	/* Closed in the switcher while it was in front: it hasn't been told that it leaves. */
	if (fg == a && a->top && a->def->pause)
		a->def->pause(a);
	ui_idle_closed(a);
	ui_sdk_app_closed(a);
	if (menu_return == a)
		menu_return = NULL;
	free_screens(a);
	if (a->def->destroy)
		a->def->destroy(a);
	ui_translations_clear(a);
	ui_launchable_close_app(a);
	a->closing = a->running = a->keep = a->pinned = false;
	a->label[0] = 0;
	a->data = NULL;
	a->ret = NULL;
	if (music_from == a)
		music_from = NULL;
	free(a->thumb);
	a->thumb = NULL;
	if (fg == a)
		fg = NULL;
	/* An app from a file may be closing from its own callback: its code goes at the next tick. */
	if (a->module)
		a->unload = true;
	for (unsigned i = 0; i < napps; i++) {
		if (apps[i].ret == a)
			apps[i].ret = NULL;
		for (fw89_screen *s = apps[i].top; s; s = s->below)
			if (s->ret == a)
				s->ret = NULL;
	}
}

/* Its snapshot is taken when the next front screen replaces its screen (show_front). */
static void leave_fg(void) {
	if (!fg)
		return;
	struct fw89_app *a = fg;
	fg = NULL;
	fw89_ringtone_stop_preview(); /* one on trial in it */
	if (a->def->pause)
		a->def->pause(a);
}

void ui_app_pause_front(void) {
	if (fg && fg->top && fg->def->pause)
		fg->def->pause(fg);
}

static int load_package(struct fw89_app *a);

/* A launchable action with no screen or running instance. */
static const struct fw89_app_definition flashlight = {
        .id = "flashlight", .name = "ui.flashlight", .icon = FW89_ICON_LIGHTNING};
static int torch_switch(void);
/* The Phone menu (END on the idle screen), for a key or a softkey. */
static const struct fw89_app_definition phone_menu = {.id = "phonemenu",
        .name = "ui.power_menu",
        .icon = FW89_ICON_POWER,
        .hidden_in_menu = true};
static void power_menu(fw89_screen *s);
static void go_idle(void);

static int open_app(struct fw89_app *a, struct fw89_app *ret) {
	if (a->closing || (!a->running && ui_work_pending(a)))
		return -EBUSY;
	if (a->def == &flashlight)
		return torch_switch();
	if (a->def == &phone_menu) {
		go_idle();
		power_menu(home_s);
		return 0;
	}
	if (UI_SHELL_ONLY && !a->def->create) {
		ui_toast_show(ui_tr("ui.unavailable"), FW89_ICON_INFO);
		return -ENOSYS;
	}
	if (a->def->create == ui_package_create) {
		int err = load_package(a);
		if (err < 0)
			return err;
	}
	if (fg == a)
		return 0;
	struct fw89_app *was = fg;
	leave_fg();
	a->used = ++use_seq;
	if (a->running) {
		a->ret = ret;
		fg = a;
		if (a->def->resume)
			a->def->resume(a);
		show_front();
		return 0;
	}
	a->running = true;
	a->ret = ret;
	fg = a;
	int err = a->def->create(a);
	if (err < 0 || !a->top) {
		close_app(a);
		err = err < 0 ? err : -EINVAL;
		/* An app that starts another one says what went wrong itself. */
		if (err == -ENOMEM && !opening)
			ui_toast_show(ui_tr("ui.no_memory"), FW89_ICON_WARNING);
		if (!fg && was && was->running && was->top)
			open_app(was, was->ret);
	}
	show_front();
	return err < 0 ? err : 0;
}

/* A is about to come in front. For Music, music_key() goes back to what is there now. */
static void came_over(const struct fw89_app *a) {
	if (fg != a && !strcmp(a->def->id, "music"))
		music_from = fg;
}

/* The user brings an app to the front (menu, idle softkeys, switcher): backing out of it no
   longer returns to the app that once started one of its screens (doc/ui/README.md, "Running
   apps": only "Back from Now playing returns to Files" right after Files started it). */
static int user_open(struct fw89_app *a) {
	came_over(a);
	for (fw89_screen *s = a->top; s; s = s->below) {
		s->ret = NULL;
		s->page = false;
	}
	return open_app(a, NULL);
}

/* An app from a file whose slot goes with its module (unload_closed). */
static bool going(const struct fw89_app *a) {
	return a->unload && !a->running && !a->stub;
}

const struct fw89_app_definition *ui_image_app_at(unsigned index) {
	return index < nbuiltin ? apps[index].def : NULL;
}

const struct fw89_app_definition *ui_image_app(const char *id) {
	for (unsigned i = 0; i < nbuiltin; i++)
		if (!strcmp(apps[i].def->id, id))
			return apps[i].def;
	return NULL;
}

static struct fw89_app *app_by_id(const char *id) {
	struct fw89_app *old = NULL;
	for (unsigned i = 0; i < napps; i++)
		if (apps[i].def && !strcmp(apps[i].def->id, id)) {
			if (!going(&apps[i]))
				return &apps[i];
			old = &apps[i];
		}
	return old;
}

/* --- Apps from files (fw89/program.h) ------------------------------------------------------- */

/* Only between callbacks: an app may close itself and start another from one of its own. */
static void unload_closed(void) {
	for (unsigned i = 0; i < napps; i++) {
		struct fw89_app *a = &apps[i];
		if (!a->unload || a->running || ui_work_pending(a))
			continue;
		uintptr_t start, end;
		module_code(a->module, &start, &end);
		ui_sdk_forget_code(start, end);
		module_unload(a->module);
		if (a->stub) {
			a->def = a->stub;
			a->stub = NULL;
			a->module = NULL;
			a->unload = false;
		} else {
			memset(a, 0, sizeof(*a));
		}
	}
	while (napps > nbuiltin && !apps[napps - 1].def)
		napps--;
}

/* --- Packaged apps (D131) ------------------------------------------------------------------- */

static uint32_t g_load_ms; /* the last load_package's time, for the start-time benchmark */

/* Text KEY about A, by its name. */
static void app_text(char *text, size_t len, const struct fw89_app *a, const char *key) {
	const char *t = ui_tr(key), *at = strstr(t, "{name}");
	snprintf(text, len, "%.*s%s%s", at ? (int)(at - t) : 0, t, at ? ui_tr(a->def->name) : "",
	        at ? at + 6 : t);
}

static void app_error(const struct fw89_app *a, const char *key) {
	char text[256];
	app_text(text, sizeof(text), a, key);
	ui_error_show(text);
}

static void market_open(void) {
	fw89_app_start("market", NULL);
}

/* ui_notice_keep() knows the notice by it. */
static void missing_read(void) {
}

/* Not installed (D131: no package copies on the card): says so, and offers the Store where it can
   install. */
static int package_missing(struct fw89_app *a) {
	if (RAM_IMAGE || !fw89_store_available() || !app_by_id("market")) {
		app_error(a, RAM_IMAGE ? "ui.not_in_ram" : "ui.no_store");
		return -ENOENT;
	}
	char text[256];
	app_text(text, sizeof(text), a, "ui.in_store");
	ui_notice_keep(NULL, text, ui_tr("market.name"), market_open, missing_read);
	return -ENOENT;
}

/* Puts the package's program /app/bin/<id>.elf in the place of A's stub until it closes
   (unload_closed). */
static int load_package(struct fw89_app *a) {
	char path[48], why[FW89_STORE_TEXT_SIZE];
	struct stat st;
	int err;
	snprintf(path, sizeof(path), "/app/bin/%s.elf", a->def->id);
	int found = stat(path, &st) < 0 ? -errno : 0;
	if (found) {
		if (found == -EBUSY) {
			ui_error_show(ui_tr("store.busy"));
			return -EBUSY;
		}
		return package_missing(a);
	}
	uint32_t t0 = ui_ms();
	struct module *m = module_load(path, FW89_MODULE_UI, why, sizeof(why), &err);
	if (!m) {
		if (err == -ENOMEM)
			app_error(a, "store.no_memory");
		else
			ui_error_show(why);
		return err;
	}
	const struct fw89_app_definition *def = (const struct fw89_app_definition *)module_entry(m);
	if (!def->id || strcmp(def->id, a->def->id) || !def->create) {
		snprintf(why, sizeof(why), "%s: %s", a->def->id, ui_tr("program.not_app"));
		ui_error_show(why);
		module_unload(m);
		return -ENOEXEC;
	}
	a->stub = a->def;
	a->def = def;
	a->module = m;
	g_load_ms = ui_ms() - t0;
	printf("ui: %s loaded in %lu ms\n", def->id, (unsigned long)g_load_ms);
	return 0;
}

int fw89_app_start_from_file(const char *path, const char *arg, char *why, size_t len) {
	int err;
	if (len)
		why[0] = '\0';
	/* A packaged app's own file: its stub's slot. */
	if (!strncmp(path, "/app/bin/", 9)) {
		char id[48];
		snprintf(id, sizeof(id), "%s", path + 9);
		char *dot = strrchr(id, '.');
		if (dot && !strcmp(dot, ".elf"))
			*dot = 0;
		struct fw89_app *a = app_by_id(id);
		if (a && (a->stub || a->def->create == ui_package_create)) {
			err = fw89_app_start(a->def->id, arg);
			if (err < 0 && err != -EINPROGRESS)
				snprintf(why, len, "%s: %s", a->def->id, ui_tr("program.cant_start"));
			return err == -EINPROGRESS ? 0 : err;
		}
		/* The image has it built in (a RAM boot): the file's takes its place until it closes. */
		if (a && a - apps < (ptrdiff_t)nbuiltin) {
			if (a->running) {
				snprintf(why, len, "%s: %s", ui_tr(a->def->name), ui_tr("ui.still_open"));
				return -EBUSY;
			}
			err = load_package(a);
			if (!err)
				err = fw89_app_start(a->def->id, arg);
			if (err < 0)
				snprintf(why, len, "%s: %s", a->def->id, ui_tr("program.cant_start"));
			return err;
		}
		/* An installed app left running in the background comes to the front; one that has just
		   closed starts again from the module it still has. */
		for (unsigned i = 0; i < napps; i++) {
			a = &apps[i];
			if (a->module && !strcmp(module_name(a->module), id)) {
				err = fw89_app_start(a->def->id, arg);
				if (err < 0)
					snprintf(why, len, "%s: %s", a->def->id, ui_tr("program.cant_start"));
				return err;
			}
		}
	}
	struct module *m = module_load(path, FW89_MODULE_UI, why, len, &err);
	if (!m)
		return err;
	const struct fw89_app_definition *def = (const struct fw89_app_definition *)module_entry(m);
	struct fw89_app *a = NULL, *same = def->id ? app_by_id(def->id) : NULL;
	if (!def->id || !def->create || (!strncmp(path, "/app/bin/", 9) && strcmp(module_name(m), def->id))) {
		snprintf(why, len, "%s: %s", module_name(m), ui_tr("program.not_app"));
		err = -ENOEXEC;
	} else if (same && same->running) {
		snprintf(why, len, "%s: %s", ui_tr(same->def->name), ui_tr("ui.still_open"));
		err = -EBUSY;
	} else if (same && !going(same)) {
		/* The phone's own app of that name is closed: the file takes its place until it closes.
		   One that closed in this very callback still has its module. */
		err = same->module ? -EAGAIN : 0;
		if (err)
			snprintf(why, len, "%s: %s", def->id, ui_tr("terminal.busy"));
		else
			a = same;
	} else {
		for (unsigned i = nbuiltin; i < APP_MAX && !a; i++)
			if (!apps[i].def)
				a = &apps[i];
		err = a ? 0 : -EAGAIN;
		if (!a)
			snprintf(why, len, "%s: %s", def->id, ui_tr("terminal.busy"));
	}
	if (err) {
		module_unload(m);
		return err;
	}
	const struct fw89_app_definition *stub = a->def;
	memset(a, 0, sizeof(*a));
	a->stub = stub;
	a->def = def;
	a->module = m;
	if ((unsigned)(a - apps) >= napps)
		napps = (unsigned)(a - apps) + 1;
	err = fw89_app_start(def->id, arg);
	if (err < 0) {
		snprintf(why, len, "%s: %s", def->id, ui_tr("program.cant_start"));
		if (!a->running)
			a->unload = true;
	}
	return err;
}

/* With its question: the next time it would be about other apps. */
static void sw_close(void) {
	sw_open = false;
	if (sw_s && sw_s->ov != UI_OV_NONE)
		ui_screen_overlay_close(sw_s);
}

static void go_idle(void) {
	if (sw_open && ui_call.st.state == FW89_CALL_ACTIVE)
		ui_call_shown = false;
	fw89_theme_cancel(); /* END is a "no" to the colours on trial, too */
	fw89_screen *f = ui_front();
	if (f->ov != UI_OV_NONE && !f->ov_stays) {
		struct fw89_key end = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_END};
		ui_overlay_key(f, &end);
	}
	/* Settings stays open behind the idle screen, but a choice of the network ends as with Cancel,
	   or its time limit would take the phone off its network later. What only covers it, as a call,
	   and another app in front don't come here. */
	if (fg && fg->top && !strcmp(fg->top->def->id, "network-search"))
		fw89_screen_pop(fg->top);
	/* Leaving a preview must release its module. Selection will start the
	   installed launcher afresh with its own recovery marker. */
	if (fg && fg != launcher && fg->module) {
		int index = fw89_store_find(fg->def->id);
		struct fw89_store_item item;
		if (index >= 0 && !fw89_store_item(index, &item) && item.launcher &&
		        !strcmp(item.name, fg->def->id))
			close_app(fg);
	}
	leave_fg();
	menu_return = NULL;
	menu_open = false;
	sw_close();
	if (launcher && launcher->top) {
		fw89_screen *root = launcher->top;
		while (root->below)
			root = root->below;
		fw89_screen_pop_to(root);
	}
	ui_call_close_dialler();
	show_front();
}

/* --- Front screen --------------------------------------------------------------------------- */

fw89_screen *ui_front(void) {
	if (sw_open)
		return sw_s;
	/* A call is in front of any app; the dialler only comes from the idle screen. */
	if (ui_call_shown)
		return ui_call_screen();
	if (ui_call_dial_in_front())
		return ui_dial_screen();
#ifdef FW89_UI_BLUETOOTH
	if (ui_bt_screen())
		return ui_bt_screen();
#endif
	if (launcher && fg == launcher && (ui_status.locked || ui_dial_shown))
		return ui_dial_shown ? ui_dial_screen() : home_s;
	if (fg && fg->top)
		return ui_ussd_over(fg) ? ui_ussd_screen() : fg->top;
	if (ui_dial_shown)
		return ui_dial_screen();
	return menu_open ? menu_s : home_s;
}

void ui_show_front(void) {
	/* Calls take keypad priority, so their controls must be visible too. */
	if (ui_call_shown)
		sw_close();
	show_front();
}

static bool new_front;
/* The switcher covers an app without pausing it. Remember the physical
 * presses sent to this screen so controls cannot stay down behind it. */
static uint8_t pressed_role[FW89_KEY_CODE_HASH + 1];
static unsigned presses;

bool ui_core_new_front(void) {
	bool was = new_front;
	new_front = false;
	return was;
}

/* The Phone menu (the idle screen's only sheet) opens on its first row every time: it doesn't stay
   open, with its cursor, under what covers the idle screen or while the display is off. */
void ui_power_menu_close(void) {
	if (home_s && home_s->ov == UI_OV_SHEET) /* none while the storage is set up at the start */
		ui_screen_overlay_close(home_s);
}

static void show_front(void) {
	ui_call_return();
	fw89_screen *f = ui_front();
	ui_sdk_timer_front(f->app);
	ui_layer_call();
	if (!UI_SHELL_ONLY && built == sw_s && f != sw_s)
		screenshot_discard();
	if (built == f && f->obj) {
		if (f == sw_s && sw_stale)
			fw89_screen_rebuild(f);
		return;
	}
	memset(pressed_role, 0, sizeof(pressed_role));
	if (built == home_s)
		ui_power_menu_close();
	if (built) {
		struct fw89_app *card = system_card(built);
		if (card)
			snapshot(card, built);
		else if (!ui_status.locked && built->app && built == built->app->top)
			snapshot(built->app, built);
		ui_screen_unbuild(built);
	}
	struct fw89_app *card = system_card(f);
	if (card)
		card->used = ++use_seq;
	built = f;
	new_front = true;
	ui_screen_build(f);
	ui_port_frame(&f->built_frames);
	ui_changed();
}

void ui_front_path(char *buf, size_t len) {
	static const char *const ov[] = {"", "+sheet", "+dialog", "+progress", "+symbols"};
	fw89_screen *f = ui_front();
	if (f->app)
		snprintf(buf, len, "%s/%s%s", f->app->def->id, f->def->id, ov[f->ov]);
	else
		snprintf(buf, len, "%s%s", f->def->id, ov[f->ov]);
	ui_layer_path(buf, len);
}

void ui_rebuild_all(void) {
	if (built)
		ui_screen_unbuild(built);
	built = NULL;
	ui_layer_rebuild();
	show_front();
}

void ui_status_changed(void) {
	ui_pin_required(ui_status.registration == FW89_REG_PIN_REQUIRED);
	if ((built == home_s || built == menu_s) && built->obj && built->ov == UI_OV_NONE) {
		ui_screen_unbuild(built);
		ui_screen_build(built);
	} else if (built) {
		ui_screen_refresh_softkeys(built);
		if (built->status)
			ui_statusbar_update(built->status);
	}
	ui_layer_status();
	ui_changed();
}

void ui_idle_redraw(void) {
	if (home_s && built == home_s && built->obj && built->ov == UI_OV_NONE)
		ui_status_changed();
}

void ui_status_bar_changed(void) {
	if (built == home_s && home_s && ui_idle_network()) {
		ui_idle_redraw();
		return;
	}
	if (built && built->status)
		ui_statusbar_update(built->status);
	ui_layer_status();
	ui_changed();
}

void ui_screen_drop(fw89_screen *s) {
	if (built == s)
		built = NULL;
	ui_screen_free(s);
}

fw89_app *ui_ussd_place(void) {
	sw_close();
	return fg && fg->top ? fg : NULL;
}

void fw89_main_menu_open(void) {
	if (menu_open && !fg)
		return;
	menu_return = fg;
	leave_fg();
	sw_close();
	other_open = false;
	moving = -1;
	menu_open = true;
	show_front();
}

void ui_back(fw89_screen *s) {
	if (ui_ussd_editor_back(s))
		;
	else if (s == sw_s)
		sw_close();
	else if (s == menu_s) {
		menu_open = false;
		if (menu_return && menu_return->running) {
			fg = menu_return;
			menu_return = NULL;
			if (fg->def->resume)
				fg->def->resume(fg);
		}
	}
	else if (s == ui_dial_screen())
		ui_call_close_dialler();
	else if (s->app)
		fw89_screen_pop(s);
	show_front();
}

/* --- SDK: apps and screens ------------------------------------------------------------------ */

void *fw89_app_data(fw89_app *app) {
	return app->data;
}

void fw89_app_set_data(fw89_app *app, void *data) {
	app->data = data;
}

void fw89_app_set_switcher_name(fw89_app *app, const char *label) {
	size_t n = label ? strlen(label) : 0;
	if (n > FW89_APP_SWITCHER_NAME_MAX) {
		n = FW89_APP_SWITCHER_NAME_MAX;
		while (n > 0 && ((unsigned char)label[n] & 0xC0) == 0x80)
			n--;
	}
	memcpy(app->label, label ? label : "", n);
	app->label[n] = 0;
}

const struct fw89_app_definition *fw89_app_get_definition(fw89_app *app) {
	return app->def;
}

void fw89_app_set_keep_running(fw89_app *app, bool keep) {
	app->keep = keep;
}

void fw89_app_close(fw89_app *app) {
	close_app(app);
	show_front();
}

void sdk_ui_close_module(const char *name) {
	for (unsigned i = 0; i < napps; i++) {
		struct fw89_app *a = &apps[i];
		if (a->running && a->module && !strcmp(module_name(a->module), name)) {
			printf("ui: closing %s for the store\n", a->def->id);
			close_app(a);
			show_front();
		}
	}
}

static fw89_screen *prepare_screen(
        fw89_app *app, const struct fw89_screen_definition *def, void *ctx, struct ui_editor *ed) {
	if (!app || !def)
		return NULL;
	fw89_screen *s = lv_malloc_zeroed(sizeof(*s));
	if (!s)
		return NULL;
	s->def = def;
	s->ctx = ctx;
	s->app = app;
	s->editor = ed;
	s->sk_icon = FW89_ICON_NONE;
	s->ret = opening && opening != app ? opening : NULL;
	s->page = page_next;
	page_next = false;
	return s;
}

static fw89_screen *attach_screen(fw89_screen *s) {
	fw89_app *app = s->app;
	s->below = app->top;
	app->top = s;
	if (fg == app)
		show_front();
	return s;
}

fw89_screen *ui_screen_push_with(fw89_app *app, const struct fw89_screen_definition *def,
        void *ctx, struct ui_editor *ed) {
	fw89_screen *s = prepare_screen(app, def, ctx, ed);
	return s ? attach_screen(s) : NULL;
}

fw89_screen *fw89_screen_push(fw89_app *app, const struct fw89_screen_definition *def, void *ctx) {
	return ui_screen_push_with(app, def, ctx, NULL);
}

/* The screens above BOTTOM, or all. */
static void drop_screens(struct fw89_app *a, fw89_screen *from, const fw89_screen *bottom) {
	while (from && from != bottom) {
		fw89_screen *s = from;
		from = s->below;
		if (a->top == s)
			a->top = from;
		if (built == s)
			built = NULL;
		ui_screen_free(s);
	}
}

fw89_screen *fw89_screen_replace_root(fw89_app *app, const struct fw89_screen_definition *def, void *ctx) {
	fw89_screen *s = prepare_screen(app, def, ctx, NULL);
	if (!s)
		return NULL;
	const fw89_screen *root = app->top;
	while (root && root->below)
		root = root->below;
	if (root) {
		if (!s->ret)
			s->ret = root->ret;
		s->page |= root->page;
	}
	drop_screens(app, app->top, NULL);
	return attach_screen(s);
}

/* Compare the handle before dereferencing it. A screen may already have been popped. */
static fw89_app *owner_of(const fw89_screen *screen) {
	for (unsigned i = 0; i < napps; i++)
		for (fw89_screen *s = apps[i].top; s; s = s->below)
			if (s == screen)
				return &apps[i];
	return NULL;
}

int fw89_screen_pop_to(fw89_screen *screen) {
	fw89_app *app = owner_of(screen);
	if (!app)
		return -EINVAL;
	if (app->top != screen) {
		drop_screens(app, app->top, screen);
		if (fg == app)
			show_front();
	}
	return 0;
}

fw89_screen *fw89_screen_replace_above(
        fw89_screen *below, const struct fw89_screen_definition *def, void *ctx) {
	fw89_app *app = owner_of(below);
	fw89_screen *s = prepare_screen(app, def, ctx, NULL);
	if (!s)
		return NULL;
	for (fw89_screen *was = app->top; was != below; was = was->below) {
		if (was->below == below) {
			if (!s->ret)
				s->ret = was->ret;
			s->page |= was->page;
		}
	}
	drop_screens(app, app->top, below);
	return attach_screen(s);
}

void fw89_screen_pop(fw89_screen *s) {
	struct fw89_app *a = s->app;
	if (!a && ui_ussd_editor_back(s))
		show_front();
	if (!a || a->top != s || is_home(s))
		return;
	bool was_fg = fg == a;
	/* Back to the app that started this screen (fw89_app_start), if it still runs. */
	struct fw89_app *back = s->ret && s->ret->running ? s->ret : NULL;
	if (!s->below && a->keep) {
		/* Its first screen stays: the app goes on in the background. It returns to its caller
		   once, or two such apps that started each other would never let Back out. */
		s->ret = NULL;
		leave_fg();
	} else {
		bool page = s->page;
		a->top = s->below;
		if (built == s)
			built = NULL;
		ui_screen_free(s);
		if (!a->top || page) {
			if (!back && a->ret && a->ret->running)
				back = a->ret;
			close_app(a);
		}
	}
	if (was_fg && back && back != fg)
		open_app(back, NULL);
	show_front();
}

int fw89_app_start(const char *id, const char *arg) {
	if (!id || !*id)
		return -EINVAL;
#ifdef FW89_ERASE_DRIVES
	/* System-owned prompt. It must never remain in the app switcher. */
	if (fg && !strcmp(fg->def->id, "settings") && !strcmp(id, "storage-setup")) {
		ui_format_prompt();
		return 0;
	}
	if (fg && !strcmp(fg->def->id, "settings") && !strcmp(id, "storage-sizes")) {
		ui_resize_prompt();
		return 0;
	}
	if (fg && !strcmp(fg->def->id, "settings") && !strcmp(id, "storage-format")) {
		ui_cut_prompt();
		return 0;
	}
#endif
	struct fw89_app *a = app_by_id(id);
	if (!a) {
		if (strlen(id) >= 48 || strchr(id, '/') || !strcmp(id, ".") || !strcmp(id, ".."))
			return -ENOENT;
		if (fw89_store_running())
			return -EBUSY;
		int index = fw89_store_find(id);
		struct fw89_store_item item;
		if (index < 0 || fw89_store_item(index, &item) || strcmp(item.name, id) ||
		        item.kind != FW89_MODULE_UI || item.state != FW89_STORE_READY || item.launcher)
			return -ENOENT;
		char path[64], why[128];
		snprintf(path, sizeof(path), "/app/bin/%s", id);
		return fw89_app_start_from_file(path, arg, why, sizeof(why));
	}
	struct fw89_app *outer = opening;
	bool page = launch_page;
	launch_page = false;
	opening = fg;
	menu_return = NULL;
	menu_open = false;
	sw_close();
	came_over(a);
	int err = open_app(a, NULL);
	bool open = !err && arg && a->def->open;
	if (open) {
		page_next = page;
		a->def->open(a, arg);
		page_next = false;
	}
	/* A running app may show it on a screen that it already has. A pinned one comes again by itself. */
	if (!err && (open || a->pinned) && a->running && a->top && opening != a)
		a->top->ret = opening;
	opening = outer;
	show_front();
	return err;
}

int ui_app_launch(const char *id, const char *arg, bool page) {
	struct fw89_app *a = app_by_id(id);
	bool menu = menu_open;
	if (!a)
		return -ENOENT;
	if (page && a->top) {
		const fw89_screen *first = a->top;
		while (first->below)
			first = first->below;
		drop_screens(a, a->top, first);
	}
	if (!arg && !fg) {
		sw_close();
		return user_open(a);
	}
	launch_page = page;
	int err = fw89_app_start(id, arg);
	launch_page = false;
	if (a->def != &phone_menu) /* which is on the idle screen: the menu is closed */
		menu_open = menu;
	show_front();
	return err;
}

int ui_file_launch(const char *path, char *why, size_t len) {
	bool menu = menu_open;
	int err = fw89_app_start_from_file(path, NULL, why, len);
	menu_open = menu;
	show_front();
	return err;
}

unsigned fw89_app_count(void) {
	unsigned n = 0;
	for (unsigned i = 0; i < napps; i++)
		n += apps[i].def != NULL;
	return n;
}

const struct fw89_app_definition *fw89_app_find(const char *id) {
	if (id)
		for (unsigned i = 0; i < fw89_app_count(); i++) {
			const struct fw89_app_definition *def = fw89_app_at(i);
			if (def && !strcmp(def->id, id))
				return def;
		}
	return NULL;
}

const struct fw89_app_definition *fw89_app_at(unsigned index) {
	for (unsigned i = 0; i < napps; i++)
		if (apps[i].def && index-- == 0)
			return apps[i].def;
	return NULL;
}

bool fw89_app_is_running(const char *id) {
	struct fw89_app *a = app_by_id(id);
	return a && a->running;
}

fw89_app *ui_app_running(const char *id) {
	struct fw89_app *a = app_by_id(id);
	return a && a->running ? a : NULL;
}

void fw89_screen_rebuild(fw89_screen *s) {
	if (built != s || !s->obj)
		return;
	ui_screen_unbuild(s);
	ui_screen_build(s);
	ui_changed();
	if (LAG_MARKED(LAG_UPDATE))
		LAG_COUNT_REBUILD();
}

void *fw89_screen_data(fw89_screen *s) {
	return s->ctx;
}

fw89_app *fw89_screen_app(fw89_screen *s) {
	return s->app;
}

/* --- Home ----------------------------------------------------------------------------------- */

/* The now-playing widget (doc/ui/README.md, idle): cover, title, artist, elapsed time, progress,
   play/pause and next. Its time, bar and button follow audiod's events in place. */
static struct {
	lv_obj_t *pos, *fill, *btn;
	uint32_t duration_ms;
	uint16_t cover[UI_COVER_WIDGET * UI_COVER_WIDGET];
	lv_image_dsc_t dsc;
} home_w;

static void mmss(char *buf, size_t len, uint32_t ms) {
	uint32_t s = ms / 1000;
	snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static const char *pinned_note(char *out, size_t cap) {
	if (ui_status.locked)
		return ui_tr("extras.hidden");
	char path[128], name[24];
	unsigned char id;
	const char *none = ui_tr("extras.nopin");
	if (fw89_app_path_to_read_of("notes", "pin", path, sizeof(path)))
		return none;
	int fd = fw89_file_open_read(path);
	if (fd < 0)
		return none;
	bool ok = read(fd, &id, 1) == 1;
	close(fd);
	if (!ok || id >= 128)
		return none;
	snprintf(name, sizeof(name), "%u.txt", id);
	if (fw89_app_path_to_read_of("notes", name, path, sizeof(path)))
		return none;
	fd = fw89_file_open_read(path);
	if (fd < 0)
		return none;
	ssize_t got = read(fd, out, cap - 1);
	close(fd);
	size_t n = got < 0 ? 0 : (size_t)got;
	if (n == cap - 1) {
		while (n && ((unsigned char)out[n - 1] & 192) == 128)
			n--;
		if (n && (unsigned char)out[n - 1] >= 192)
			n--;
	}
	out[n] = 0;
	out[strcspn(out, "\r\n")] = 0;
	return *out ? out : none;
}

static void home_clock(lv_obj_t *c, bool compact_clock) {
	int h, m, wd, md, mo, y;
	char buf[48];
	ui_now(&h, &m, &wd, &md, &mo, &y);
	lv_obj_t *clk = ui_row(c, UI_SPACE_S);
	lv_obj_set_style_flex_cross_place(clk, LV_FLEX_ALIGN_END, 0);
	if (ui_status.h24)
		snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
	else
		snprintf(buf, sizeof(buf), "%d:%02d", h % 12 ? h % 12 : 12, m);
	ui_label(clk, compact_clock ? UI_T_HEADLINE : UI_T_DISPLAY, UI_C_TEXT, buf);
	if (!ui_status.h24) {
		lv_obj_t *ap = ui_label(clk, UI_T_TITLE, UI_C_TEXT, h < 12 ? "AM" : "PM");
		lv_obj_set_height(ap, LV_SIZE_CONTENT);
		lv_obj_set_style_pad_bottom(
		        ap, compact_clock ? 0 : (UI_TYPE_DISPLAY_LINE - UI_TYPE_TITLE_LINE) / 4, 0);
	}
	ui_date_short(buf, sizeof(buf), wd, md, mo);
	ui_label(c, UI_T_TITLE, UI_C_TEXT, buf);
}

static void home_line(lv_obj_t *box, int style, int color, const char *text) {
	lv_obj_t *l = ui_label(box, style, color, text);
	lv_obj_set_width(l, LV_PCT(100));
	ui_label_data(l, false);
}

/* The song of the widget: its cover and up to three lines. */
static void home_song(
        lv_obj_t *wg, uint32_t cover, const char *title, const char *artist, const char *device) {
	lv_obj_t *r = ui_row(wg, UI_SPACE_M);
	lv_obj_set_width(r, LV_PCT(100));
	int edge = cover ? fw89_media_get_cover(cover, FW89_SIZE_COVER_WIDGET, home_w.cover,
	                           sizeof(home_w.cover) / sizeof(home_w.cover[0]))
	                 : 0;
	if (edge > 0) {
		home_w.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
		home_w.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
		home_w.dsc.header.w = (uint32_t)edge;
		home_w.dsc.header.h = (uint32_t)edge;
		home_w.dsc.header.stride = (uint32_t)edge * 2;
		home_w.dsc.data_size = (uint32_t)(edge * edge * 2);
		home_w.dsc.data = (const uint8_t *)home_w.cover;
		lv_obj_t *img = lv_image_create(r);
		lv_image_set_src(img, &home_w.dsc);
		lv_obj_set_style_radius(img, UI_RADIUS_S, 0);
	} else {
		lv_obj_t *b = ui_box(r);
		lv_obj_set_size(b, UI_COVER_WIDGET, UI_COVER_WIDGET);
		ui_set_bg(b, UI_C_MEDIA_ALBUM_PLACEHOLDER, LV_OPA_COVER);
		lv_obj_set_style_radius(b, UI_RADIUS_S, 0);
		lv_obj_center(ui_icon(b, FW89_ICON_MUSIC_NOTES | FW89_ICON_FILL, UI_IS_LIST, UI_C_TEXT3));
	}
	lv_obj_t *tx = ui_col(r, 0);
	lv_obj_set_flex_grow(tx, 1);
	lv_obj_set_style_flex_cross_place(tx, LV_FLEX_ALIGN_START, 0);
	home_line(tx, UI_T_BODY_STRONG, UI_C_TEXT, title);
	home_line(tx, UI_T_CAPTION, UI_C_TEXT2, artist);
	if (device)
		home_line(tx, UI_T_CAPTION, UI_C_TEXT2, device);
}

static void home_times(lv_obj_t *wg, bool playing, uint32_t at, uint32_t duration,
        const struct fw89_bluetooth_source *sender) {
	char buf[16];
	lv_obj_t *ctl = ui_row(wg, UI_SPACE_M);
	lv_obj_set_width(ctl, LV_PCT(100));
	bool timed = !sender || sender->position_known || duration;
	home_w.duration_ms = duration;
	mmss(buf, sizeof(buf), at);
	if (!timed)
		buf[0] = 0;
	home_w.pos = ui_label(ctl, UI_T_CAPTION, UI_C_TEXT2, buf);
	lv_obj_t *track = ui_box(ctl);
	lv_obj_set_height(track, UI_PROGRESS);
	lv_obj_set_flex_grow(track, 1);
	lv_obj_set_style_radius(track, 2, 0);
	ui_set_bg(track, UI_C_MEDIA_PROGRESS_TRACK, timed ? LV_OPA_COVER : LV_OPA_TRANSP);
	home_w.fill = ui_box(track);
	lv_obj_set_size(home_w.fill, LV_PCT(duration ? (int32_t)((uint64_t)at * 100 / duration) : 0),
	        UI_PROGRESS);
	lv_obj_set_style_radius(home_w.fill, 2, 0);
	ui_set_bg(home_w.fill, UI_C_MEDIA_PROGRESS_FILL, LV_OPA_COVER);
	home_w.btn = ui_icon(ctl, (playing ? FW89_ICON_PAUSE : FW89_ICON_PLAY) | FW89_ICON_FILL,
	        UI_IS_INLINE, UI_C_TEXT);
	if (!sender || sender->can_control)
		ui_icon(ctl, FW89_ICON_SKIP_FORWARD | FW89_ICON_FILL, UI_IS_INLINE, UI_C_TEXT);
}

static void home_widget(lv_obj_t *c, const struct fw89_idle_entry *entry, bool dense) {
	enum fw89_idle_widget choice = ui_idle_kind(entry->key);
	if (choice == FW89_IDLE_NONE)
		return;
	if (choice == FW89_IDLE_CLOCK) {
		home_clock(c, false);
		return;
	}

	const struct fw89_media_now_playing *now = ui_media_now();
	const struct fw89_playback *pl = ui_play_now();
	struct fw89_media_song *song = NULL;

	lv_obj_t *wg = ui_col(c, dense ? UI_SPACE_XS : UI_SPACE_M);
	lv_obj_set_width(wg, LV_PCT(100));
	lv_obj_set_flex_align(wg, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	ui_set_bg(wg, UI_C_SURFACE, 224);
	lv_obj_set_style_radius(wg, UI_RADIUS_L, 0);
	lv_obj_set_style_pad_all(wg, dense ? UI_SPACE_XS : UI_SPACE_M, 0);
	struct fw89_bluetooth_source *sender = NULL;
	if (choice == FW89_IDLE_PLAYER && ui_sender_state() >= 0 &&
	        (sender = lv_malloc(sizeof(*sender))) != NULL && fw89_bluetooth_source_get(sender) == 0) {
		bool named = sender->title[0];
		const char *state = ui_tr(sender->playing ? "ui.playing" : "ui.paused");
		home_song(wg, 0, named ? sender->title : sender->device_name,
		        sender->artist[0] ? sender->artist
		        : named           ? sender->device_name
		                          : state,
		        named && sender->artist[0] && !dense ? sender->device_name : NULL);
		home_times(wg, sender->playing, sender->position_ms, sender->duration_ms, sender);
	} else if (choice == FW89_IDLE_PLAYER && now->song_id != FW89_MEDIA_NONE &&
	           (song = lv_malloc(sizeof(*song))) != NULL && fw89_media_get_song(now->song_id, song) == 0) {
		uint8_t state = ui_song_state();
		bool open = state != FW89_PLAYBACK_STOPPED;
		home_song(wg, song->cover_id, song->title,
		        song->artist[0] ? song->artist : ui_tr("ui.unknown_artist"), NULL);
		home_times(wg, state == FW89_PLAYBACK_PLAYING, open ? pl->position_ms : now->position_ms,
		        open && pl->duration_ms ? pl->duration_ms : song->duration_ms, NULL);
	} else if (choice == FW89_IDLE_COUNT) {
		const char *first = ui_idle_text(entry->key, false);
		const char *second = ui_idle_text(entry->key, true);
		home_line(wg, UI_T_BODY_STRONG, UI_C_TEXT,
		        first ? first : fw89_idle_title(fw89_idle_find(entry->key)));
		home_line(wg, UI_T_CAPTION, UI_C_TEXT2, second ? second : ui_tr("extras.no_widget"));
	} else if (choice != FW89_IDLE_PLAYER) {
		lv_obj_t *title = ui_label(
		        wg, UI_T_BODY_STRONG, UI_C_TEXT, fw89_idle_title(fw89_idle_find(entry->key)));
		lv_obj_set_width(title, LV_PCT(100));
		if (choice == FW89_IDLE_PINNED || choice == FW89_IDLE_MISSED) {
			char str[128];
			snprintf(str, sizeof(str), "%u", ui_missed_count());
			const char *value = choice == FW89_IDLE_PINNED ? pinned_note(str, sizeof(str)) : str;
			lv_obj_t *label = ui_label(wg, UI_T_CAPTION, UI_C_TEXT2, value);
			lv_obj_set_width(label, LV_PCT(100));
			ui_label_data(label, false);
		} else {
			int64_t now = ui_alarm_now() / 60;
			struct fw89_next_alarm alarm;
			int64_t at = choice == FW89_IDLE_ALARM ? (fw89_alarm_get_next(&alarm) ? -1 : (int64_t)alarm.unix_time / 60)
			                                       : ui_reminder_next(now);
			char when[80];
			if (at >= 0)
				fw89_format_message_time(at * 60, when, sizeof(when));
			ui_label(wg, UI_T_CAPTION, UI_C_TEXT2, at < 0 ? ui_tr("extras.empty") : when);
		}
	} else {
		lv_obj_set_style_pad_row(wg, 0, 0);
		ui_label(wg, UI_T_BODY_STRONG, UI_C_TEXT, ui_tr("ui.nothing_playing"));
		if (!fw89_media_view_count(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE))
			ui_label(wg, UI_T_CAPTION, UI_C_TEXT2, ui_tr("ui.no_music"));
	}
	lv_free(song);
	lv_free(sender);
}

void ui_home_playback(void) {
	if (built != home_s || !home_s->obj || !home_w.pos)
		return;
	const struct fw89_playback *pl = ui_play_now();
	uint8_t state = ui_song_state();
	bool open = state != FW89_PLAYBACK_STOPPED;
	char buf[16];
	uint32_t at = open ? pl->position_ms : ui_media_now()->position_ms;
	uint32_t d = open && pl->duration_ms ? pl->duration_ms : home_w.duration_ms;
	struct fw89_bluetooth_source sender;
	bool timed = true;
	if (ui_sender_state() >= 0 && fw89_bluetooth_source_get(&sender) == 0) {
		timed = sender.position_known || sender.duration_ms;
		at = sender.position_ms;
		d = sender.duration_ms;
		state = sender.playing ? FW89_PLAYBACK_PLAYING : FW89_PLAYBACK_PAUSED;
	}
	mmss(buf, sizeof(buf), at);
	if (timed)
		ui_label_update(home_w.pos, buf);
	lv_obj_set_width(home_w.fill, LV_PCT(d ? (int32_t)((uint64_t)at * 100 / d) : 0));
	ui_icon_set(home_w.btn,
	        (state == FW89_PLAYBACK_PLAYING ? FW89_ICON_PAUSE : FW89_ICON_PLAY) | FW89_ICON_FILL);
	ui_changed();
}

static const char *home_storage(char *buf, size_t len) {
	uint64_t bytes, total;
	if (fw89_device_has_card_slot()) {
		if (!ui_card_free(&bytes)) {
			const char *missing = fw89_card_missing(false, NULL);
			return missing ? missing : ui_tr("ui.card_in");
		}
	} else if (!fw89_fs_space(FW89_FOLDER_PHONE, &bytes, &total, NULL))
		return ui_tr("extras.no_widget");
	ui_free_text(buf, len, bytes);
	return buf;
}

static const char *home_network(lv_obj_t *row) {
	bool off = !ui_status.gsm || ui_status.registration == FW89_REG_RADIO_OFF ||
	           ui_status.registration == FW89_REG_OFF;
	bool registered = !off && (ui_status.registration == FW89_REG_REGISTERED ||
	                                  ui_status.registration == FW89_REG_ROAMING);
	int h = ui_icon_px(UI_IS_INLINE);
	lv_obj_t *bars = ui_row(row, 1);
	lv_obj_set_size(bars, 4 * ((h - 3) / 4) + 3, h);
	lv_obj_set_flex_align(bars, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
	for (int i = 0; i < 4; i++) {
		lv_obj_t *b = ui_box(bars);
		lv_obj_set_size(b, (h - 3) / 4, h * (i + 1) / 4);
		ui_set_bg(b, registered && i < ui_status.signal ? UI_C_TEXT : UI_C_TEXT3, LV_OPA_COVER);
	}
	if (off) {
		lv_obj_t *slash = ui_label(bars, UI_T_BODY_STRONG, UI_C_TEXT, "/");
		lv_obj_set_ignore_layout(slash, true);
		lv_obj_center(slash);
		return ui_tr("extras.widget_off");
	}
	if (registered && (ui_status.network[0] || ui_status.operator[0]))
		return ui_status.network[0] ? ui_status.network : ui_status.operator;
	return ui_tr("extras.widget_search");
}

static void home_small(lv_obj_t *box, const struct fw89_idle_entry *entry) {
	const char *key = entry->key;
	const struct fw89_idle_info *info = fw89_idle_find(key);
	if (!info)
		return;
	lv_obj_t *r = ui_row(box, UI_SPACE_S);
	lv_obj_set_width(r, LV_PCT(100));
	char buf[144];
	const char *text = NULL;
	bool storage = !strcmp(key, "@:free");
	if (!strcmp(key, "@:network"))
		text = home_network(r);
	else {
		if (info->icon != FW89_ICON_NONE)
			ui_icon(r, info->icon | (storage && ui_status.card ? FW89_ICON_FILL : 0), UI_IS_INLINE,
			        UI_C_TEXT2);
		if (storage)
			text = home_storage(buf, sizeof(buf));
		else if (!strcmp(key, "@:date")) {
			int h, m, wd, d, mo, y;
			ui_now(&h, &m, &wd, &d, &mo, &y);
			ui_date_short(buf, sizeof(buf), wd, d, mo);
			text = buf;
		} else if (!strcmp(key, "@:profile"))
			text = fw89_sound_profile_name(fw89_sound_profile_current());
		else if (!strcmp(key, "@:bt")) {
			struct fw89_bluetooth_status state;
			struct fw89_bluetooth_connection bt;
			fw89_bluetooth_get_status(&state);
			fw89_bluetooth_get_connection(&bt);
			if (bt.state == FW89_BLUETOOTH_CONNECTED) {
				snprintf(buf, sizeof(buf), "%s", bt.name[0] ? bt.name : bt.address);
				text = buf;
			} else
				text = ui_tr(state.state == FW89_BLUETOOTH_OFF ? "music.off" : "music.on");
		} else
			switch (ui_idle_kind(key)) {
				case FW89_IDLE_ALARM:
				case FW89_IDLE_REMINDER: {
					struct fw89_next_alarm alarm;
					int64_t at =
					        ui_idle_kind(key) == FW89_IDLE_ALARM
					                ? (fw89_alarm_get_next(&alarm) ? -1
					                                               : (int64_t)alarm.unix_time / 60)
					                : ui_reminder_next(ui_alarm_now() / 60);
					if (at >= 0)
						fw89_format_message_time(at * 60, buf, sizeof(buf));
					text = at < 0 ? ui_tr("extras.empty") : buf;
					break;
				}
				case FW89_IDLE_PINNED:
					text = pinned_note(buf, sizeof(buf));
					break;
				case FW89_IDLE_MISSED:
					snprintf(buf, sizeof(buf), "%s: %u", fw89_idle_title(info), ui_missed_count());
					text = buf;
					break;
				case FW89_IDLE_PLAYER: {
					const struct fw89_media_now_playing *now = ui_media_now();
					struct fw89_media_song *song = lv_malloc(sizeof(*song));
					text = ui_tr("ui.nothing_playing");
					if (ui_sender_state() >= 0) {
						struct fw89_bluetooth_source *sender = lv_malloc(sizeof(*sender));
						if (sender && !fw89_bluetooth_source_get(sender)) {
							ui_idle_line(buf, sizeof(buf),
							        sender->title[0] ? sender->title : sender->device_name);
							text = buf;
						}
						lv_free(sender);
					} else if (song && now->song_id != FW89_MEDIA_NONE &&
					           !fw89_media_get_song(now->song_id, song)) {
						ui_idle_line(buf, sizeof(buf), song->title);
						text = buf;
					}
					lv_free(song);
					break;
				}
				default:
					text = ui_idle_text(key, false);
					break;
			}
	}
	lv_obj_t *l = ui_label(r, storage ? UI_T_CAPTION : UI_T_BODY, storage ? UI_C_TEXT2 : UI_C_TEXT,
	        text ? text : fw89_idle_title(info));
	lv_obj_set_flex_grow(l, 1);
	ui_label_data(l, false);
}

static void home_body(fw89_screen *s, lv_obj_t *body) {
	(void)s;
	char buf[48];
	lv_obj_t *c = ui_col(body, 0);
	lv_obj_set_size(c, UI_SCREEN_W, LV_PCT(100));
	lv_obj_set_style_pad_top(c, UI_SQUARE ? 0 : UI_SPACE_S, 0);
	lv_obj_set_style_pad_bottom(c, UI_SQUARE ? 1 : UI_SPACE_M, 0);
	lv_obj_set_style_pad_hor(c, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(c, LV_FLEX_ALIGN_START, 0);

	if (UI_SHELL_ONLY || S66_RAM_UI) {
		struct platform_board_device device;
		platform_board_device(&device);
		snprintf(buf, sizeof(buf), "Siemens %s", device.model);
		ui_label(c, UI_T_TITLE, UI_C_TEXT, buf);
		ui_label(c, UI_T_TITLE, UI_C_TEXT, "FW89");
		ui_label(c, UI_T_CAPTION, UI_C_TEXT2, ui_build_commit);
		if (S66_RAM_UI) {
			char amount[40];
			ui_free_text(amount, sizeof(amount), ui_heap_free());
			snprintf(buf, sizeof(buf), "RAM: %s", amount);
			ui_label(c, UI_T_CAPTION, UI_C_TEXT2, buf);
		}
		return;
	}
	/* The SIM's provider, below the network's name in the status bar. */
	bool provider = ui_status.provider[0] && (ui_status.registration == FW89_REG_REGISTERED ||
	                                                 ui_status.registration == FW89_REG_ROAMING);
	struct fw89_idle_layout layout;
	fw89_idle_read(&layout);
	unsigned capacity = fw89_idle_capacity();
	const struct fw89_idle_entry *rows = layout.row;
	/* Let the spare row stretch in the original layout, keeping the player anchored. */
	bool stretch = capacity == 6 && rows[0].size == 2 && rows[4].size == 2 && !rows[3].key[0] &&
	               rows[2].size == 1 && (!rows[2].key[0] || !strcmp(rows[2].key, "@:free"));
	if (provider) {
		lv_obj_t *p = ui_label(c, UI_T_CAPTION, UI_C_TEXT2, ui_status.provider);
		lv_obj_set_width(p, LV_PCT(100));
		ui_label_data(p, false);
	}
	home_w.pos = home_w.fill = home_w.btn = NULL;
	if (capacity == 4 && rows[0].size == 2 && rows[2].size == 2 && !provider) {
		home_widget(c, &rows[0], true);
		lv_obj_t *gap = ui_box(c);
		lv_obj_set_width(gap, 0);
		lv_obj_set_flex_grow(gap, 1);
		home_widget(c, &rows[2], true);
	} else if (stretch) {
		home_widget(c, &rows[0], false);
		if (*rows[2].key) {
			lv_obj_t *card = ui_col(c, 0);
			lv_obj_set_width(card, LV_PCT(100));
			lv_obj_set_style_margin_top(card, UI_SPACE_XS, 0);
			home_small(card, &rows[2]);
		}
		lv_obj_t *gap = ui_box(c);
		lv_obj_set_width(gap, 0);
		lv_obj_set_flex_grow(gap, 1);
		home_widget(c, &rows[4], false);
	} else {
		lv_obj_set_style_pad_top(c, 0, 0);
		lv_obj_set_style_pad_bottom(c, 0, 0);
		for (unsigned i = 0; i < capacity; i += rows[i].size) {
			const struct fw89_idle_entry *entry = &rows[i];
			lv_obj_t *cell = ui_col(c, 0);
			lv_obj_set_size(cell, LV_PCT(100), 0);
			lv_obj_set_flex_grow(cell, entry->size);
			lv_obj_set_flex_align(
			        cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
			if (entry->size == 2) {
				if (ui_idle_kind(entry->key) == FW89_IDLE_CLOCK)
					lv_obj_set_style_pad_row(cell, -UI_SPACE_S, 0);
				home_widget(cell, entry, true);
			} else if (entry->key[0])
				home_small(cell, entry);
		}
	}
	ui_wallpaper_outline(c);
}

static void home_build(fw89_screen *s) {
	s->wall = true;
	s->body = UI_BODY_CUSTOM;
	if (UI_SHELL_ONLY) {
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_SQUARES_FOUR, NULL);
		return;
	}
	char left[FW89_TARGET_NAME_MAX], right[FW89_TARGET_NAME_MAX];
	fw89_place_label(FW89_PLACE_SOFT_LEFT, left, sizeof(left));
	fw89_place_label(FW89_PLACE_SOFT_RIGHT, right, sizeof(right));
	fw89_screen_set_softkeys(s, left, FW89_ICON_SQUARES_FOUR, right);
}

static int start_background(struct fw89_app *a) {
	if (a->running)
		return 0;
	int err = a->def->create == ui_package_create ? load_package(a) : 0;
	if (err < 0)
		return err;
	a->running = true;
	a->used = ++use_seq;
	err = a->def->create(a);
	if (err >= 0 && a->top)
		return 0;
	close_app(a);
	return err < 0 ? err : -EINVAL;
}

/* Starts Music in the background when playback starts outside it (doc/ui/README.md, "Running
   apps"), so that it shows in the switcher. */
static void music_background(void) {
	(void)ui_app_background("music");
}

int ui_app_background(const char *id) {
	struct fw89_app *a = app_by_id(id);
	int err = a ? start_background(a) : -ENOENT;
	/* What is in front stays the switcher's first card. */
	struct fw89_app *card = system_card(ui_front());
	(card ? card : fg ? fg : &idle_card)->used = ++use_seq;
	return err;
}

static void media_skip(bool next) {
	if (ui_sender_state() >= 0 && !fw89_sender_key(next ? FW89_SENDER_NEXT : FW89_SENDER_PREV))
		return;
	if ((next ? fw89_media_skip_to_next_song() : fw89_media_skip_to_previous_song()) == -EAGAIN)
		ui_toast_show(ui_tr("ui.sound_busy"), FW89_ICON_MUSIC_NOTES);
}

/* Play or pause; toast: outside the Music app a toast confirms it. */
static void media_toggle(bool toast) {
	int sender = ui_sender_state();
	bool was = sender >= 0 ? sender : ui_status.playing > 0;
	bool sent = sender >= 0 && !fw89_sender_key(was ? FW89_SENDER_PAUSE : FW89_SENDER_PLAY);
	int err = sent ? 0 : fw89_media_toggle_playback();
	if (err < 0) {
		if (toast || err == -EBUSY || err == -EAGAIN)
			ui_toast_show(ui_tr(err == -EBUSY    ? "music.scanning"
			                    : err == -EAGAIN ? "ui.sound_busy"
			                                     : "ui.no_music"),
			        FW89_ICON_MUSIC_NOTES);
		return;
	}
	if (!was && !sent)
		music_background();
	if (toast)
		ui_toast_show(ui_tr(was ? "ui.paused" : "ui.playing"),
		        (was ? FW89_ICON_PAUSE : FW89_ICON_PLAY) | FW89_ICON_FILL);
}

/* The Phone menu (doc/ui/README.md, "power-menu"): Switch off, Restart, GSM off or on, the
 * sound profile. */
static bool gsm_is_off(void) {
	return ui_status.registration == FW89_REG_RADIO_OFF;
}

/* The status follows at once, as services/telephony publishes it after the request. */
static void gsm_switch(void) {
	bool on = gsm_is_off();
	int err = fw89_network_set_radio_enabled(on);
	if (ui_test.trace)
		printf("ui: gsm %s %d\n", on ? "on" : "off", err);
	if (err != 0) {
		ui_error_show(ui_tr(on ? "ui.gsm_failed" : "ui.gsm_off_failed"));
		return;
	}
	ui_status.registration = on ? FW89_REG_SEARCHING : FW89_REG_RADIO_OFF;
	ui_status.signal = 0;
	ui_status.operator[0] = ui_status.network[0] = ui_status.provider[0] = '\0';
	ui_status_changed();
	ui_sdk_status_events();
	ui_toast_show(ui_tr(on ? "ui.gsm_on_done" : "ui.gsm_off_done"), FW89_ICON_AIRPLANE);
}

static void profile_chosen(fw89_screen *s, int index) {
	(void)s;
	if (index < 0)
		return;
	if (fw89_sound_profile_activate(index, 0) < 0)
		ui_error_show(ui_tr("sound.save_failed"));
	else
		ui_toast_show(fw89_sound_profile_name(index), FW89_ICON_BELL);
}

static void profile_menu(fw89_screen *s) {
	const char *items[FW89_SOUND_PROFILE_COUNT];
	char names[FW89_SOUND_PROFILE_COUNT][48];
	for (int i = 0; i < FW89_SOUND_PROFILE_COUNT; i++) {
		ui_profile_label(i, names[i], sizeof(names[i]));
		items[i] = names[i];
	}
	fw89_sheet(s, ui_tr("sound.profile"), items, FW89_SOUND_PROFILE_COUNT, (unsigned)fw89_sound_profile_current(),
	        profile_chosen);
}

enum {
	POWER_OFF,
	POWER_RESTART,
	POWER_GSM,
	POWER_PROFILE,
	POWER_TORCH,
	POWER_RESTORE,
	POWER_ROWS
};

static bool power_has(int row) {
	return (row == POWER_RESTORE && launcher_name[0]) || row == POWER_OFF || (row == POWER_RESTART && UI_HAS_RESTART) ||
	       (row == POWER_GSM && UI_HAS_GSM) || (row == POWER_PROFILE && !S66_RAM_UI) ||
	       (row == POWER_TORCH && display_torch_available());
}

static int torch_switch(void) {
	bool enable = !display_torch_on();
	if (enable && !ui_status.charging && ui_status.battery <= 10) {
		ui_error_show(ui_tr("ui.torch_low"));
		return -EPERM;
	}
	int ret = display_torch_set(enable);
	if (ui_test.trace)
		printf("ui: torch %s %d\n", enable ? "on" : "off", ret);
	if (ret)
		ui_error_show(ui_tr("ui.torch_failed"));
	else
		ui_toast_show(
		        ui_tr(enable ? "ui.torch_lit" : "ui.torch_dark"), FW89_ICON_LIGHTNING);
	return ret;
}

static bool at_work(const struct fw89_app *a) {
	return a->running && unfinished_any() && (!strcmp(a->def->id, "files") || ui_work_pending(a));
}

void ui_apps_stop_work(void) {
	bool closed = false;
	sdk_store_going_off();
	for (unsigned i = 0; i < napps; i++)
		if (at_work(&apps[i])) {
			close_app(&apps[i]);
			closed = true;
		}
	if (closed)
		show_front();
}

static void off_answered(fw89_screen *s, bool yes) {
	(void)s;
	if (yes)
		ui_switch_off();
}

static void restart_answered(fw89_screen *s, bool yes) {
	(void)s;
	if (yes)
		ui_restart();
}

/* The user's own switch-off: not while packages are written, and only after a question when it would
   cancel what an app shows the progress of or asks about. */
static void ask_off(fw89_screen *s, bool restart) {
	char name[48];
	unsigned pct;
	const char *step;
	if (fw89_store_job_get(name, sizeof(name), &pct, &step) == 1) {
		ui_notice_show(ui_tr("ui.off_store_title"), ui_tr("ui.off_store"));
		return;
	}
	for (unsigned i = 0; i < napps; i++) {
		const fw89_screen *t = apps[i].top;
		if (!at_work(&apps[i]) || !t || t->ov == UI_OV_NONE)
			continue;
		fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_POWER,
		        .title = ui_tr(restart ? "ui.restart_ask" : "ui.switch_off_ask"),
		        .subject = ui_tr(apps[i].def->name),
		        .subject_info = t->ov == UI_OV_PROGRESS ? t->progress.title : NULL,
		        .text = ui_tr("ui.off_cancels"),
		        .accept_label = ui_tr(restart ? "ui.restart" : "ui.switch_off"),
		        .dismiss_label = ui_tr("ui.cancel"),
		        .answered = restart ? restart_answered : off_answered});
		return;
	}
	restart ? ui_restart() : ui_switch_off();
}

static void power_chosen(fw89_screen *s, int index) {
	for (int row = 0; index >= 0 && row < POWER_ROWS; row++) {
		if (!power_has(row) || index--)
			continue;
		if (row == POWER_OFF || row == POWER_RESTART)
			ask_off(s, row == POWER_RESTART);
		else if (row == POWER_GSM)
			gsm_switch();
		else if (row == POWER_TORCH)
			torch_switch();
		else if (row == POWER_RESTORE) {
			if (fw89_launcher_select(""))
				ui_error_show(ui_tr("tools.failed"));
		}
		else
			profile_menu(s);
	}
}

static void power_menu(fw89_screen *s) {
	char profile[64];
	snprintf(profile, sizeof(profile), "%s: %s", ui_tr("sound.profile"),
	        fw89_sound_profile_name(fw89_sound_profile_current()));
	/* Between the icon and the key: the profile's name alone where the whole label is too wide. */
	int32_t room = UI_MAX_W - 2 * UI_PAD - ui_icon_px(UI_IS_LIST) - 2 * UI_SPACE_M -
	               (UI_TYPE_CAPTION_SIZE * 3 + 1) / 2;
	lv_point_t size;
	lv_text_get_size(&size, profile, ui_font(UI_T_BODY), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	if (size.x > room)
		snprintf(profile, sizeof(profile), "%s", fw89_sound_profile_name(fw89_sound_profile_current()));
	bool gsm = !gsm_is_off();
	uint16_t quiet = ui_profile_icon();
	const struct {
		const char *label;
		struct ui_sheet_mark mark;
	} all[POWER_ROWS] = {
	        [POWER_OFF] = {ui_tr("ui.switch_off"), {FW89_ICON_POWER, false, false}},
	        [POWER_RESTART] = {ui_tr("ui.restart"), {FW89_ICON_ARROWS_CLOCKWISE, false, false}},
	        [POWER_GSM] = {"GSM",
	                {gsm ? FW89_ICON_CELL_TOWER : FW89_ICON_AIRPLANE, true, gsm}},
	        [POWER_PROFILE] = {profile, {quiet != FW89_ICON_NONE ? quiet : FW89_ICON_BELL, false, false}},
	        /* The state beside it leaves the whole word no room on the narrow phones. */
	        [POWER_TORCH] = {ui_tr(UI_SCREEN_W < 240 ? "ui.light" : "ui.flashlight"),
	                {FW89_ICON_FLASHLIGHT, true, display_torch_on()}},
	        [POWER_RESTORE] = {ui_tr("ui.restore_home"), {FW89_ICON_SQUARES_FOUR, false, false}}};
	char labels[POWER_ROWS][96];
	const char *items[POWER_ROWS];
	struct ui_sheet_mark marks[POWER_ROWS];
	unsigned n = 0;
	for (int row = 0; row < POWER_ROWS; row++) {
		if (!power_has(row))
			continue;
		snprintf(labels[n], sizeof(labels[n]), "%s\t%u", all[row].label, n + 1);
		items[n] = labels[n];
		marks[n++] = all[row].mark;
	}
	ui_sheet_marked(s, ui_tr("ui.power_menu"), items, marks, n, 0, power_chosen);
}

/* The screen after the keypad locks, unless a key is pressed first. */
#define LOCK_SCREEN_OFF_MS 3000

static void lock_keypad(void) {
	ui_status.locked = true;
	if (launcher && fg == launcher)
		show_front();
	ui_power_screen_off(LOCK_SCREEN_OFF_MS);
	ui_toast_show(ui_tr("ui.keypad_locked"), FW89_ICON_LOCK_SIMPLE);
	ui_status_changed();
}

static void run_action(enum ui_act act, const struct fw89_target *t);

bool ui_idle_action(const char *id) {
	const char *sign = fw89_target_is(id, FW89_TARGET_DIAL);
	enum ui_act act = ui_keys_act_of(id);
	if (sign) {
		ui_call_open_dialler(sign);
	} else if (!strcmp(id, FW89_TARGET_MENU)) {
		other_open = false;
		moving = -1;
		menu_open = true;
		show_front();
	} else if (!strcmp(id, FW89_TARGET_ACTION "call-list") && UI_HAS_GSM) {
		ui_call_open_list();
	} else if (act == UI_ACT_NOW_PLAYING) {
		fw89_app_start("music", "now-playing");
	} else if (act != UI_ACT_COUNT) {
		run_action(act, NULL);
	} else {
		return false;
	}
	return true;
}

/* The place of a key of the idle screen, or -1. */
static int idle_place(const struct fw89_key *k) {
	int digit = fw89_menu_key_index(k);
	if (digit >= 0)
		return FW89_PLACE_DIGITS + digit;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			return FW89_PLACE_SOFT_LEFT;
		case FW89_KEY_ROLE_SOFT_RIGHT:
			return FW89_PLACE_SOFT_RIGHT;
		case FW89_KEY_ROLE_CENTER:
			return FW89_PLACE_CENTER;
		case FW89_KEY_ROLE_UP:
			return FW89_PLACE_UP;
		case FW89_KEY_ROLE_DOWN:
			return FW89_PLACE_DOWN;
		case FW89_KEY_ROLE_LEFT:
			return FW89_PLACE_LEFT;
		case FW89_KEY_ROLE_RIGHT:
			return FW89_PLACE_RIGHT;
		case FW89_KEY_ROLE_SEND:
			return FW89_PLACE_SEND;
		default:
			return -1;
	}
}

/* A digit or * that doesn't open the dialler waits for its release: held, it still does what the
   dialler makes of a held first sign. */
static int waiting = -1;
static unsigned waiting_press;

static bool idle_held(const struct fw89_key *k) {
	int d = fw89_key_digit(k);
	if (d > 0 && !UI_HAS_GSM)
		return false;
	if (d > 0)
		ui_call_speed_dial((unsigned)d);
	else if (d == 0)
		ui_call_open_dialler("+");
	else
		ui_ringtones_toggle();
	return true;
}

static bool home_key(fw89_screen *s, const struct fw89_key *k) {
	static struct fw89_target t;
	(void)s;
	if (k->code == FW89_KEY_CODE_HASH && k->type == FW89_KEY_LONG_PRESS) {
		lock_keypad();
		return true;
	}
	if (UI_SHELL_ONLY && k->role != FW89_KEY_ROLE_CENTER)
		return false;
	if (S66_RAM_UI && k->role != FW89_KEY_ROLE_CENTER && k->role != FW89_KEY_ROLE_SOFT_LEFT &&
	        k->role != FW89_KEY_ROLE_SOFT_RIGHT)
		return false;
	int place = idle_place(k);
	if (place < 0)
		return false;
	bool waited = place == waiting && waiting_press == presses;
	if (k->type == FW89_KEY_LONG_PRESS && waited && idle_held(k)) {
		waiting = -1;
		return true;
	}
	bool press = k->type == FW89_KEY_PRESS;
	if (!press && !(k->type == FW89_KEY_RELEASE && waited) &&
	        !(k->type == FW89_KEY_REPEAT && place < FW89_PLACE_DIGITS))
		return false;
	bool any = fw89_menu_get((unsigned)place, &t);
	if (k->type == FW89_KEY_REPEAT) {
		if (!any || !ui_act_volume(ui_keys_act_of(t.id)))
			return false;
	} else if (press && place >= FW89_PLACE_DIGITS && k->code != FW89_KEY_CODE_HASH &&
	           !(any && fw89_target_is(t.id, FW89_TARGET_DIAL))) {
		waiting = place;
		waiting_press = presses;
		return true;
	}
	waiting = -1;
	if (any)
		fw89_target_open(&t);
	return true;
}

static const struct fw89_screen_definition home_def = {.id = "home", .build = home_build, .key = home_key};

/* --- Main menu ------------------------------------------------------------------------------ */

/* The main menu's first row while the SIM asks for its PIN (doc/ui/README.md, "SIM PIN"). */
static bool pin_row(void) {
	return ui_status.registration == FW89_REG_PIN_REQUIRED;
}

static void menu_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (pin_row()) {
		if (i == 0) {
			r->icon = FW89_ICON_SIM_CARD;
			r->label = ui_tr(ui_pin_blocked() ? "ui.puk_title" : "ui.pin_title");
			r->second_line = NULL;
			return;
		}
		i--;
	}
	struct fw89_app *a = &apps[menu_apps[i]];
	r->icon = a->def->icon;
	r->app_id = a->def->id;
	r->label = fw89_app_menu_name(a->def);
	if (ui_app_missing(a->def))
		r->dimmed = true;
	if (UI_SHELL_ONLY)
		r->second_line = a->def->create ? ui_build_commit : ui_tr("ui.unavailable");
}

bool ui_static_launcher(const fw89_screen *s) {
	return (S66_RAM_UI || UI_SHELL_ONLY) && s == menu_s;
}

enum { OTHER = FW89_MENU_OTHER, PLACES = FW89_MENU_PLACES };
static unsigned selected = 4;
/* The grid's tiles on screen, for a cursor move in place; grid_parent is the body they were made
   in, so a stale set (the screen unbuilt since) is never touched. */
static lv_obj_t *tiles[PLACES], *grid_parent;
static bool dimmed[PLACES];
static bool grid_small;

/* The compact grid uses the last three stored places for its bottom row. */
static bool grid_hidden(unsigned place) {
	return grid_small && place >= 6 && place < 9;
}

static unsigned grid_place(unsigned index) {
	return grid_hidden(index) ? index + 3 : index;
}

static bool grid_has_app(const char *id) {
	struct fw89_target t;
	for (unsigned i = 0; i < FW89_MENU_PLACES; i++) {
		if (grid_hidden(i))
			continue;
		const char *app = fw89_menu_get(i, &t) ? fw89_target_is(t.id, FW89_TARGET_APP) : NULL;
		if (app && !strcmp(app, id))
			return true;
	}
	return false;
}

/* What tile i shows: while one is moved, it and the tile under the cursor have changed places. */
static bool tile_target(unsigned i, struct fw89_target *t) {
	if (moving >= 0)
		i = i == selected ? (unsigned)moving : i == (unsigned)moving ? selected : i;
	return fw89_menu_get(i, t);
}

/* The grid's pictures from an icon pack: sizes 7cmOS's packs have. */
#define UI_ICON_MENU_ART (UI_DENSITY_COMPACT ? 24 : 40)

/* The app whose picture tile i has, or NULL. Until the next call. */
static const char *tile_app(unsigned i) {
	static struct fw89_target t;
	struct fw89_target_look look;
	if (i == OTHER)
		return UI_ICON_MENU_OTHER;
	if (!tile_target(i, &t))
		return NULL;
	fw89_target_look(&t, &look);
	return look.app;
}

static void tile_focus(unsigned i, bool focus) {
	lv_obj_t *tile = tiles[i];
	/* A scheme's selection may have the colour of the tiles. */
	bool same = ui_color_argb(UI_C_MENU_SELECTION_BACKGROUND) == ui_color_argb(UI_C_ACCENT_SOFT);
	ui_set_bg(tile,
	        focus  ? UI_C_MENU_SELECTION_BACKGROUND
	        : same ? UI_C_SURFACE
	               : UI_C_ACCENT_SOFT,
	        LV_OPA_COVER);
	ui_menu_border(tile, focus);
	if (lv_obj_get_child_count(tile))
		ui_set_text_color(lv_obj_get_child(tile, 0),
		        focus ? UI_C_MENU_SELECTION_ICON : UI_C_MENU_ICON,
		        dimmed[i] ? LV_OPA_40 : LV_OPA_COVER);
}

static void grid_body(fw89_screen *s, lv_obj_t *body) {
	ui_set_area(body, UI_C_MENU_BACKGROUND);
	int rows = grid_small ? 3 : 4;
	int w = UI_SCREEN_W / 3, h = ui_body_height(s) / rows;
	bool tight = h < UI_ICON_MENU_ART + 4;
	for (unsigned pos = 0; pos < (unsigned)rows * 3; pos++) {
		unsigned i = grid_place(pos);
		struct fw89_target t;
		struct fw89_target_look look = {.icon = FW89_ICON_ASTERISK, .app = UI_ICON_MENU_OTHER};
		bool any = i == OTHER;
		if (!any && (any = tile_target(i, &t)))
			fw89_target_look(&t, &look);
		lv_obj_t *tile = ui_box(body);
		lv_obj_set_size(tile, w - 4, h - 4);
		lv_obj_set_pos(tile, (i % 3) * w + 2, (pos / 3) * h + 2);
		lv_obj_set_style_radius(tile, 5, 0);
		if (any) {
			lv_obj_t *icon = ui_app_icon(
			        tile, look.app, tight ? UI_ICON_LIST : UI_ICON_MENU_ART, UI_C_MENU_ICON);
			if (!icon)
				icon = (look.app ? ui_icon_own : ui_icon)(tile, look.icon | FW89_ICON_FILL,
				        tight ? UI_IS_LIST : UI_IS_MENU, UI_C_MENU_ICON);
			lv_obj_center(icon);
		}
		tiles[i] = tile;
		dimmed[i] = any && look.missing;
		tile_focus(i, selected == i);
	}
	grid_parent = body;
}

static void grid_title(fw89_screen *s) {
	struct fw89_target t;
	struct fw89_target_look look;
	char text[FW89_TARGET_NAME_MAX + 48];
	if (selected == OTHER || !tile_target(selected, &t)) {
		fw89_screen_set_title(s, ui_tr(selected == OTHER ? "ui.menu_other" : "mainmenu.empty"));
		return;
	}
	fw89_target_look(&t, &look);
	if (moving < 0)
		strcpy(text, look.name);
	else
		snprintf(text, sizeof(text), "%s: %s", ui_tr("mainmenu.moving"), look.name);
	if (look.data && s->building)
		fw89_title_data(s, text);
	else
		fw89_screen_set_title(s, text);
}

/* --- Changing the main menu --- */

static void menu_saved(fw89_screen *s, int err) {
	if (err)
		ui_error_show(ui_tr(err == -ENOSPC ? "files.err_phone_full" : "mainmenu.failed"));
	fw89_screen_rebuild(s);
}

static void menu_change(void) {
	char arg[] = "change:00";
	snprintf(arg, sizeof(arg), "change:%u", selected);
	ui_app_launch("shortcuts", arg, true);
}

bool fw89_menu_folder_ask(fw89_screen *s, unsigned place, bool replace,
        void (*answered)(fw89_screen *s, bool yes)) {
	struct fw89_target t;
	if (!fw89_menu_get(place, &t) || !fw89_target_is(t.id, "folder:"))
		return false;
	fw89_dialog_show(s, &(struct fw89_dialog){.icon = FW89_ICON_FOLDER_SIMPLE,
	        .title = ui_tr(replace ? "mainmenu.replace_folder" : "mainmenu.remove_folder"),
	        .subject = t.name,
	        .text = ui_tr("mainmenu.folder_text"),
	        .accept_label = ui_tr(replace ? "mainmenu.change" : "mainmenu.remove"),
	        .dismiss_label = ui_tr("ui.cancel"),
	        .answered = answered});
	return true;
}

void fw89_menu_left(const struct fw89_target *was) {
	const char *id = fw89_target_is(was->id, FW89_TARGET_APP);
	if (id && ui_image_app(id) && !grid_has_app(id))
		ui_toast_show(ui_tr("mainmenu.in_other"), FW89_ICON_ASTERISK);
}

static void menu_remove(fw89_screen *s, bool yes) {
	struct fw89_target t;
	if (!yes)
		return;
	bool any = fw89_menu_get(selected, &t);
	int err = fw89_menu_set(selected, NULL);
	menu_saved(s, err);
	if (!err && any)
		fw89_menu_left(&t);
}

static void menu_replace(fw89_screen *s, bool yes) {
	(void)s;
	if (yes)
		menu_change();
}

static void menu_reset(fw89_screen *s, bool yes) {
	if (yes)
		menu_saved(s, fw89_menu_reset());
}

enum {
	GRID_CHANGE,
	GRID_MOVE,
	GRID_REMOVE,
	GRID_RESET,
	GRID_SEARCH,
	GRID_FOLDER,
	GRID_RENAME,
	GRID_OPTIONS
};
static uint8_t grid_options[GRID_OPTIONS];

static void grid_option(fw89_screen *s, int index) {
	if (index < 0)
		return;
	switch (grid_options[index]) {
		case GRID_SEARCH:
			ui_app_launch("shortcuts", "search", true);
			break;
		case GRID_FOLDER: {
			char arg[24];
			snprintf(arg, sizeof(arg), "newfolder:%u", selected);
			ui_app_launch("shortcuts", arg, true);
			break;
		}
		case GRID_RENAME: {
			struct fw89_target t;
			char arg[sizeof(t.id) + 8];
			if (fw89_menu_get(selected, &t)) {
				snprintf(arg, sizeof(arg), "rename:%s", t.id);
				ui_app_launch("shortcuts", arg, true);
			}
			break;
		}
		case GRID_CHANGE:
			if (!fw89_menu_folder_ask(s, selected, true, menu_replace))
				menu_change();
			break;
		case GRID_MOVE:
			moving = (int)selected;
			fw89_screen_rebuild(s);
			break;
		case GRID_REMOVE:
			if (!fw89_menu_folder_ask(s, selected, false, menu_remove))
				menu_remove(s, true);
			break;
		default: {
			struct fw89_dialog d = {.icon = FW89_ICON_SQUARES_FOUR,
			        .title = ui_tr("mainmenu.reset_ask"),
			        .text = ui_tr("mainmenu.reset_text"),
			        .accept_label = ui_tr("mainmenu.reset_ok"),
			        .dismiss_label = ui_tr("ui.cancel"),
			        .answered = menu_reset};
			fw89_dialog_show(s, &d);
		}
	}
}

static void grid_sheet(fw89_screen *s) {
	const char *items[GRID_OPTIONS];
	struct fw89_target t;
	unsigned n = 0;
	bool any = fw89_menu_get(selected, &t);
	if (selected != OTHER) {
		items[n] = ui_tr(any ? "mainmenu.change" : "mainmenu.assign");
		grid_options[n++] = GRID_CHANGE;
	}
	if (any) {
		items[n] = ui_tr("mainmenu.move");
		grid_options[n++] = GRID_MOVE;
		items[n] = ui_tr("mainmenu.remove");
		grid_options[n++] = GRID_REMOVE;
	}
	items[n] = ui_tr("mainmenu.reset");
	grid_options[n++] = GRID_RESET;
	items[n] = ui_tr("extras.search");
	grid_options[n++] = GRID_SEARCH;
	if (any && fw89_target_is(t.id, "folder:")) {
		items[n] = ui_tr("extras.rename");
		grid_options[n++] = GRID_RENAME;
	} else if (selected != OTHER) {
		items[n] = ui_tr("extras.folder");
		grid_options[n++] = GRID_FOLDER;
	}
	fw89_sheet(s, ui_tr("ui.options"), items, n, 0, grid_option);
}

static bool can_change(void) {
	return ui_image_app("shortcuts") != NULL;
}

/* --- Other --- */

static bool sim_menu_there; /* as Other opened */

bool ui_sim_menu_any(void) {
	struct fw89_sim_menu *m = NULL;
	int count = fw89_sim_menu_open(&m);
	if (m)
		fw89_sim_menu_close(m);
	return count > 0;
}

/* About first, then by name. */
static bool other_before(const struct fw89_app_definition *a, const struct fw89_app_definition *b) {
	if (!strcmp(a->id, "about") || !strcmp(b->id, "about"))
		return !strcmp(a->id, "about");
	const char *na = fw89_app_menu_name(a), *nb = fw89_app_menu_name(b);
	int d = UI_SHELL_ONLY ? strcmp(na, nb) : fw89_name_compare(na, nb);
	return d ? d < 0 : strcmp(a->id, b->id) < 0;
}

/* Everything of the image that the menu doesn't show, whatever the user made of it. An app in the
   image's table is here by itself; one that is only sometimes there is left out as the SIM menu. */
static void collect_other(void) {
	nmenu = 0;
	for (unsigned i = 0; i < nbuiltin; i++) {
		const struct fw89_app_definition *def = apps[i].def;
		if ((def->hidden_in_menu && strcmp(def->id, "about")) || grid_has_app(def->id) ||
		        (!strcmp(def->id, "simmenu") && !sim_menu_there))
			continue;
		unsigned at = nmenu++;
		for (; at && other_before(def, apps[menu_apps[at - 1]].def); at--)
			menu_apps[at] = menu_apps[at - 1];
		menu_apps[at] = i;
	}
}

/* The list again, for the language and the menu as they are now, with the focus on its app. */
static void refresh_other(fw89_screen *s) {
	static bool pin;
	unsigned row = s->list.focus - (pin ? 1u : 0u); /* the PIN row: past the end */
	const char *was = row < nmenu ? apps[menu_apps[row]].def->id : NULL;
	bool top = pin && !s->list.focus;
	collect_other();
	pin = pin_row();
	if (top)
		s->list.focus = 0;
	for (unsigned i = 0; was && i < nmenu; i++)
		if (!strcmp(apps[menu_apps[i]].def->id, was))
			s->list.focus = i + (pin ? 1u : 0u);
}

static void menu_activate(fw89_screen *s, unsigned row);

static bool menu_key(fw89_screen *s, const struct fw89_key *k) {
	bool press = k->type == FW89_KEY_PRESS;
	if (!press && k->type != FW89_KEY_REPEAT)
		return false;
	int index = fw89_menu_key_index(k);
	if (other_open) {
		if (index >= 0) {
			if (press && (unsigned)index < nmenu + (pin_row() ? 1u : 0u)) {
				fw89_list_set_focused_row(s, (unsigned)index);
				menu_activate(s, (unsigned)index);
			}
			return true;
		}
		if (press && k->role == FW89_KEY_ROLE_SOFT_LEFT && can_change()) {
			ui_app_launch("shortcuts", "search", true);
			return true;
		}
		if (!press || k->role != FW89_KEY_ROLE_SOFT_RIGHT)
			return false;
		other_open = false;
		fw89_screen_rebuild(s);
		return true;
	}
	if (press && k->role == FW89_KEY_ROLE_SOFT_RIGHT && moving >= 0) {
		selected = (unsigned)moving;
		moving = -1;
		fw89_screen_rebuild(s);
		return true;
	}
	if (press && k->role == FW89_KEY_ROLE_SOFT_LEFT && moving < 0 && can_change()) {
		grid_sheet(s);
		return true;
	}
	unsigned i = selected;
	if (index >= 0)
		i = grid_place((unsigned)index);
	else if (k->role != FW89_KEY_ROLE_CENTER) {
		int step;
		switch (k->role) {
			case FW89_KEY_ROLE_UP: step = 9; break;
			case FW89_KEY_ROLE_DOWN: step = 3; break;
			case FW89_KEY_ROLE_LEFT: step = 11; break;
			case FW89_KEY_ROLE_RIGHT: step = 1; break;
			default: return false;
		}
		do {
			i = (i + step) % PLACES;
		} while (grid_hidden(i) || (moving >= 0 && i == OTHER));
		unsigned was = selected;
		selected = i;
		/* Two tiles and the title change, not the screen: a rebuild redraws every pixel. */
		if (moving < 0 && s->bodyobj && s->bodyobj == grid_parent) {
			tile_focus(was, false);
			tile_focus(i, true);
			if (lv_obj_get_child_count(tiles[was]))
				ui_app_icon_stop(lv_obj_get_child(tiles[was], 0));
			if (lv_obj_get_child_count(tiles[i]))
				ui_app_icon_play(lv_obj_get_child(tiles[i], 0), tile_app(i));
			grid_title(s);
			ui_changed();
		} else {
			fw89_screen_rebuild(s);
		}
		return true;
	}
	if (!press)
		return true;
	if (moving >= 0) {
		if (i == OTHER)
			return true;
		int from = moving;
		moving = -1;
		selected = i;
		menu_saved(s, i == (unsigned)from ? 0 : fw89_menu_swap((unsigned)from, i));
		return true;
	}
	struct fw89_target t;
	if (i == OTHER) {
		selected = i;
		other_open = true;
		sim_menu_there = ui_sim_menu_any();
		s->list.focus = s->list.scroll = 0;
		fw89_screen_rebuild(s);
	} else if (fw89_menu_get(i, &t)) {
		selected = i;
		fw89_target_open(&t);
	} else if (i == selected && k->role == FW89_KEY_ROLE_CENTER && can_change()) {
		menu_change();
	} else {
		/* An empty place's key only goes to it. */
		selected = i;
		fw89_screen_rebuild(s);
	}
	return true;
}

static void menu_build(fw89_screen *s) {
	int32_t small = UI_SQUARE;
	fw89_system_setting_get(FW89_SYSTEM_SETTING_MENU_THREE_ROWS, &small);
	grid_small = small;
	selected = grid_place(selected);
	if (!other_open) {
		grid_title(s);
		s->body = UI_BODY_CUSTOM;
		s->custom = grid_body;
		fw89_screen_set_softkeys(s, moving < 0 && can_change() ? ui_tr("ui.options") : NULL, FW89_ICON_CHECK,
		        ui_tr(moving < 0 ? "ui.back" : "ui.cancel"));
		return;
	}
	refresh_other(s);
	fw89_screen_set_title(s, ui_tr("ui.menu_other"));
	if (!nmenu && !pin_row()) {
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, ui_tr("ui.no_apps_installed"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, ui_tr("ui.back"));
		return;
	}
	fw89_screen_set_list(s, nmenu + (pin_row() ? 1u : 0u), UI_SHELL_ONLY ? FW89_ROW_MENU : FW89_ROW_SINGLE,
	        menu_row, 0);
	fw89_screen_set_softkeys(
	        s, can_change() ? ui_tr("extras.search") : NULL, FW89_ICON_CHECK, ui_tr("ui.back"));
}

static void menu_activate(fw89_screen *s, unsigned row) {
	(void)s;
	if (pin_row()) {
		if (row == 0) {
			ui_sysmodal_show(UI_SYS_PIN, 0);
			return;
		}
		row--;
	}
	if (row < nmenu)
		user_open(&apps[menu_apps[row]]);
}

static const struct fw89_screen_definition menu_def = {
        .id = "menu", .build = menu_build, .key = menu_key, .row_chosen = menu_activate};

/* --- App switcher --------------------------------------------------------------------------- */

static bool recording; /* the screen: since its first picture */

static void sw_body(fw89_screen *s, lv_obj_t *body) {
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	if (sw_focus >= n)
		sw_focus = n - 1;
	sw_stale = false;
	sw_view_build(s, body, &(struct sw_view){run, n, sw_focus, &idle_card, recording});
}

/* A is about to close: the focus stays on its card, and a question was about the apps before. */
static void sw_forget(const struct fw89_app *a) {
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	for (unsigned i = 0; i < n && i < sw_focus; i++)
		if (run[i] == a) {
			sw_focus--;
			break;
		}
	if (sw_s->ov != UI_OV_NONE)
		ui_screen_overlay_close(sw_s);
	sw_stale = true;
}

static void sw_build(fw89_screen *s) {
	fw89_screen_set_title(s, ui_tr("ui.running_apps"));
	s->body = UI_BODY_CUSTOM;
	fw89_screen_set_softkeys(s, ui_tr("ui.idle"), FW89_ICON_CHECK, ui_tr("ui.back"));
}

static void sw_redraw(void) {
	fw89_screen_rebuild(sw_s);
}

/* What takes the keys from the screen in front must not leave its keys held down. */
static void release_pressed(void) {
	for (unsigned code = 0; code < sizeof(pressed_role); code++) {
		if (!pressed_role[code])
			continue;
		struct fw89_key up = {.type = FW89_KEY_RELEASE, .code = code, .role = pressed_role[code] - 1};
		pressed_role[code] = 0;
		ui_screen_key(ui_front(), &up);
	}
}

static bool zero_down, zero_long, screenrec_command;

bool fw89_screenrec_shortcut(void) {
	return screenrec_command;
}

#ifndef FW89_SGOLD_SHELL
static struct fw89_key last_key;
static uint32_t key_at;
static bool collecting;
int fw89_screenrec_poll(
        bool paused, unsigned indicator, bool keys, struct fw89_screenrec_stats *stats) {
	fw89_screen *s = ui_front();
	bool blocked = ui_status.locked || ui_dial_shown || ui_sysmodal_get() == UI_SYS_PIN ||
	               ui_editor_secret(s);
	if (ui_sysmodal_get() == UI_SYS_SHUTDOWN || ui_call_live() || ui_ring_on())
		return -EINTR;
	if (!recording) {
		recording = true;
		ui_toast_dismiss();
	}
	paused |= blocked;
	collecting = keys && !paused;
	if (!collecting || sw_open)
		last_key.type = 0;
	uint32_t count;
	/* The switcher isn't in the clip, nor is the time in it. */
	bool held = paused || sw_open;
	const uint16_t *px = held ? NULL : ui_port_frame(&count);
	int err = fw89_screenrec_update(
	        px, held, stats, last_key.type && ui_ms() - key_at < 550 ? &last_key : NULL);
	if (!ui_port_record(true, indicator, paused, stats->ms / 1000))
		return -ENOMEM;
	return err;
}
void fw89_screenrec_hide(void) {
	collecting = recording = false;
	last_key.type = 0;
	ui_port_record(false, 0, false, 0);
}
#endif
static void sw_open_now(void) {
	zero_down = false;
	release_pressed();
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	fw89_screen *f = ui_front();
	if (!UI_SHELL_ONLY)
		screenshot_prepare(f->obj);
	if (f->ov == UI_OV_SHEET || f->ov == UI_OV_SYMBOLS) {
		struct fw89_key end = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_END};
		ui_overlay_key(f, &end);
	}
	/* On the card before the one in front, as XTask: the key, then Centre or the key again,
	   swaps two apps (doc/ui/README.md, "Running apps and the switcher"). */
	sw_focus = n > 1 ? 1 : 0;
	sw_open = true;
	show_front();
}

/* The app in focus comes to the front. */
static void sw_choose(void) {
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	if (sw_s->ov != UI_OV_NONE)
		return;
	if (sw_focus >= n) {
		sw_redraw();
		return;
	}
	if (run[sw_focus] == &idle_card) {
		go_idle();
		return;
	}
	sw_close();
	if (run[sw_focus] == &call_card) {
		ui_call_shown = true;
		show_front();
		return;
	}
	if (ui_call.st.state == FW89_CALL_ACTIVE)
		ui_call_shown = false;
	if (run[sw_focus] == &menu_card || run[sw_focus] == &dial_card) {
		leave_fg();
		if (run[sw_focus] == &menu_card)
			ui_call_close_dialler();
	} else if (fg != run[sw_focus]) {
		if (fg)
			menu_open = false;
		user_open(run[sw_focus]);
	}
	show_front();
}

static void sw_close_others(fw89_screen *s, bool yes) {
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	(void)s;
	if (!yes || sw_focus >= n)
		return;
	const struct sw_view v = {run, n, sw_focus, &idle_card, recording};
	const struct fw89_app *kept = run[sw_focus];
	for (unsigned i = 0; i < n; i++)
		if (run[i] != kept && sw_closable(&v, i))
			close_app(run[i]);
	n = running(run);
	sw_focus = 0;
	for (unsigned i = 0; i < n; i++)
		if (run[i] == kept)
			sw_focus = i;
	sw_redraw();
}

static void sw_key(const struct fw89_key *k) {
	struct fw89_app *run[CARD_MAX];
	unsigned n = running(run);
	const struct sw_view v = {run, n, sw_focus, &idle_card, recording};
	bool press = k->type == FW89_KEY_PRESS;
	if (sw_s->ov != UI_OV_NONE) {
		ui_screen_key(sw_s, k);
		return;
	}
	if (!UI_SHELL_ONLY && k->code == FW89_KEY_CODE_0) {
		/* Keep all repeats and the release away from the foreground app. */
		if (press) {
			zero_down = true;
			zero_long = false;
		} else if (k->type == FW89_KEY_LONG_PRESS)
			zero_long = true;
		if (!zero_down || k->type != FW89_KEY_RELEASE)
			return;
		zero_down = false;
		bool pause = zero_long;
		sw_close();
		show_front();
		if (pause && !fw89_app_is_running("screenrec"))
			return;
		if (ui_app_background("screenrec")) {
			ui_error_show(ui_tr("ui.unavailable"));
			return;
		}
		struct fw89_app *a = ui_app_running("screenrec");
		if (a && a->def->open) {
			screenrec_command = true;
			a->def->open(a, pause ? "pause" : "toggle");
			screenrec_command = false;
		}
		return;
	}
	if (k->type == FW89_KEY_LONG_PRESS && k->code == FW89_KEY_CODE_HASH) {
		sw_ask_others(sw_s, &v, sw_close_others);
		return;
	}
	if (!press && k->type != FW89_KEY_REPEAT)
		return;
	if (!UI_SHELL_ONLY && press && k->code == FW89_KEY_CODE_STAR) {
		screenshot_save();
		sw_close();
		show_front();
		return;
	}
	if (press && k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		sw_close();
		show_front();
		return;
	}
	if (press && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		go_idle();
		return;
	}
	if (sw_focus >= n) {
		sw_redraw();
		return;
	}
	if (press && k->code == FW89_KEY_CODE_HASH) {
		if (sw_closable(&v, sw_focus)) {
			close_app(run[sw_focus]);
			sw_redraw();
		}
		return;
	}
	int d = fw89_key_digit(k);
	if (press && d >= 1) {
		if ((unsigned)d <= n) {
			sw_focus = (unsigned)d - 1;
			sw_choose();
		}
		return;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_UP:
			sw_focus = (sw_focus + n - 1) % n;
			sw_redraw();
			break;
		case FW89_KEY_ROLE_RIGHT:
		case FW89_KEY_ROLE_DOWN:
			sw_focus = (sw_focus + 1) % n;
			sw_redraw();
			break;
		case FW89_KEY_ROLE_CENTER:
			if (press)
				sw_choose();
			break;
		default:
			break;
	}
}

void ui_app_pin(fw89_app *app, bool on) {
	app->pinned = app->keep = on;
}

void ui_app_end(fw89_app *app) {
	ui_app_pin(app, false);
	if (app->top && !app->top->below)
		fw89_screen_pop(app->top);
	else
		fw89_app_close(app);
	if (sw_open)
		sw_redraw();
}

static const struct fw89_screen_definition sw_def = {.id = "switcher", .build = sw_build};

/* --- Keys ----------------------------------------------------------------------------------- */

void ui_charger_changed(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	if (m == UI_SYS_BOOT || m == UI_SYS_SHUTDOWN || m == UI_SYS_CHARGING ||
	        m == UI_SYS_CHARGE_DIAG)
		return;
	if (ui_status.charging && (m == UI_SYS_LOW_BATTERY || m == UI_SYS_BATTERY_EMPTY))
		ui_sysmodal_close();
	ui_toast_show(ui_tr(ui_status.charging ? "ui.charging" : "ui.charger_unplugged"),
	        ui_status.charging ? FW89_ICON_LIGHTNING : FW89_ICON_PLUG);
}

/* powerd stopped charging for a fault (doc/powerd.md, "Charging supervision"): unplug. */
void ui_charge_fault(void) {
	if (ui_test.trace)
		printf("ui: charge fault %u\n", ui_power.charge_reason);
	enum ui_sysmodal m = ui_sysmodal_get();
	if (m == UI_SYS_BOOT || m == UI_SYS_SHUTDOWN || m == UI_SYS_CHARGING ||
	        m == UI_SYS_CHARGE_DIAG)
		return;
	ui_error_show(ui_tr("ui.charge_fault"));
}

static bool sys_on(int id) {
	int32_t value;
	return fw89_system_setting_get(id, &value) == 0 && value;
}

static bool lock_due; /* the automatic lock's time came, and no key since */

static enum ui_slider slider_at;

/* The slider covers #. The SK65 reports its keyboard's position too, whose # stays in reach. */
static bool slider_closed(void) {
	return slider_at == UI_SLIDER_CLOSED && ui_has_slider();
}

static void lock_hint(void) {
	ui_lock_card_show(slider_closed() ? UI_LOCK_CARD_CLOSED : UI_LOCK_CARD_HOLD);
}

static void unlock(bool toast) {
	ui_status.locked = false;
	ui_lock_card_close();
	if (launcher && fg == launcher)
		show_front();
	if (toast)
		ui_toast_show(ui_tr("ui.unlocked"), FW89_ICON_LOCK_SIMPLE_OPEN);
	ui_status_changed();
}

/* What FW89_SYSTEM_SETTING_SLIDER_LOCK calls the idle screen: nothing the user opened is in front or over it.
   What comes by itself doesn't count: a call, an alarm, a battery warning, the SIM's PIN, an error.
 */
static bool nothing_open(void) {
#ifdef FW89_UI_BLUETOOTH
	if (ui_bt_screen())
		return false;
#endif
	return !sw_open && !menu_open && (!fg || is_home(fg->top)) && !ui_dial_shown && ui_front()->ov == UI_OV_NONE;
}

/* Closing locks as the setting says, and goes to the idle screen: apps, their dialogs, playback and
   a call go on, unlike with END, which cancels what is open. Not locking, it changes nothing but
   the keypad's light. Opening always unlocks, half-way doesn't (the stock's: doc/hw/keypad.md facts
   21, 22). A ringing alarm isn't touched. */
void ui_appmgr_slider(enum ui_slider at, bool start) {
	/* The SK65's keyboard has only its two ends. */
	if (at == UI_SLIDER_BETWEEN && !ui_has_slider())
		at = UI_SLIDER_OPEN;
	if (at == slider_at)
		return;
	slider_at = at;
	bool closed = at == UI_SLIDER_CLOSED, was_locked = ui_status.locked;
	ui_power_slider(closed);
	if (start)
		return;
	lock_due = false;
	if (ui_test.trace)
		printf("ui: slider %s\n", closed ? "closed" : at == UI_SLIDER_OPEN ? "open" : "between");
	if (ui_power.charge_mode || ui_power.alarm_mode || ui_sysmodal_get() == UI_SYS_SHUTDOWN)
		return;
	if (at != UI_SLIDER_BETWEEN && sys_on(FW89_SYSTEM_SETTING_SLIDER_SOUNDS) && !ui_call_live() &&
	        !ui_ring_on() && ui_sysmodal_get() != UI_SYS_ALARM)
		sdk_audio_slider(closed);
	if (at == UI_SLIDER_OPEN) {
		if (was_locked)
			unlock(false);
		return;
	}
	/* The card names the way to unlock that works from here on. */
	if (ui_lock_card())
		lock_hint();
	if (!closed)
		return;
	/* The SK65 has no such setting. */
	int32_t setting = FW89_SLIDER_LOCK_ALWAYS;
	fw89_system_setting_get(FW89_SYSTEM_SETTING_SLIDER_LOCK, &setting);
	if (setting == FW89_SLIDER_LOCK_NEVER)
		return;
	if (!was_locked) {
		if (!ui_lock_on_close(setting, nothing_open()))
			return;
		ui_status.locked = true;
		leave_fg();
		menu_return = NULL;
		menu_open = false;
		sw_close();
		ui_call_close_dialler();
		show_front();
		ui_toast_show(ui_tr("ui.keypad_locked"), FW89_ICON_LOCK_SIMPLE);
		ui_status_changed();
	}
	if (!ui_call_live())
		ui_power_screen_off(was_locked ? 0 : LOCK_SCREEN_OFF_MS);
}

/* Only on the idle screen, under an error or a notice too. Elsewhere it waits: a call or an alarm may
   end, or an app close, without a key. */
static void autolock_tick(void) {
	fw89_screen *f = ui_front();
	if (!lock_due || (!ui_status.locked && (ui_sysmodal_get() != UI_SYS_NONE || !is_home(f) ||
	                                               f->ov != UI_OV_NONE)))
		return;
	lock_due = false;
	if (ui_status.locked)
		return;
	ui_status.locked = true;
	if (launcher && fg == launcher)
		show_front();
	ui_power_screen_off(LOCK_SCREEN_OFF_MS);
	if (ui_test.trace)
		printf("ui: autolock\n");
	ui_status_changed();
}

void ui_autolock(void) {
	lock_due = true;
	autolock_tick();
}

void ui_power_alert(int alert, int value) {
	enum ui_sysmodal m = ui_sysmodal_get();
	if (m == UI_SYS_BOOT && !ui_status.charging) {
		if (ui_power.pending_alert != POWERD_ALERT_EMPTY) {
			ui_power.pending_alert = alert;
			ui_power.pending_value = value;
		}
		return;
	}
	if (m == UI_SYS_BOOT || m == UI_SYS_SHUTDOWN || m == UI_SYS_CHARGING ||
	        m == UI_SYS_CHARGE_DIAG || ui_status.charging)
		return;
	if (alert == POWERD_ALERT_EMPTY)
		ui_sysmodal_show(UI_SYS_BATTERY_EMPTY, value);
	else if (alert == POWERD_ALERT_LOW && m != UI_SYS_BATTERY_EMPTY && !ui_power.alarm_mode)
		ui_sysmodal_show(UI_SYS_LOW_BATTERY, value);
	else
		return;
	if (ui_call_shown)
		ui_toast_show(ui_tr(alert == POWERD_ALERT_EMPTY ? "ui.battery_empty" : "ui.battery_low"),
		        FW89_ICON_BATTERY_WARNING);
}

void ui_power_empty_cleared(void) {
	if (ui_power.pending_alert == POWERD_ALERT_EMPTY)
		ui_power.pending_alert = 0;
	if (ui_sysmodal_get() == UI_SYS_BATTERY_EMPTY) {
		if (ui_test.trace)
			printf("ui: battery-empty cancelled\n");
		ui_sysmodal_close();
	}
}

void ui_power_switched_on(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	ui_power.charge_mode = ui_power.alarm_mode = false;
	if (m == UI_SYS_CHARGING || m == UI_SYS_ALARM_ASK)
		ui_sysmodal_show(UI_SYS_BOOT, 0);
}

static bool sysmodal_key(const struct fw89_key *k) {
	if (ui_sysmodal_get() == UI_SYS_PIN)
		return ui_pin_key(k);
	if (ui_sysmodal_get() == UI_SYS_CHARGE_DIAG &&
	        (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) &&
	        (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		ui_charge_diag_scroll(k->role == FW89_KEY_ROLE_UP ? -2 : 2);
		return true;
	}
	if (k->type != FW89_KEY_PRESS)
		return true;
	switch (ui_sysmodal_get()) {
		case UI_SYS_LOW_BATTERY:
			if (k->role == FW89_KEY_ROLE_SOFT_LEFT || k->role == FW89_KEY_ROLE_CENTER ||
			        k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)
				ui_sysmodal_close();
			break;
		case UI_SYS_BOOT:
			if (ui_test.hold)
				ui_boot_done();
			break;
		case UI_SYS_CHARGING:
			if (k->role == FW89_KEY_ROLE_CENTER)
				ui_charge_diag_open();
			break;
		case UI_SYS_CHARGE_DIAG:
			if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_CENTER ||
			        k->role == FW89_KEY_ROLE_END)
				ui_charge_diag_close();
			break;
		default:
			break;
	}
	return true;
}

/* The music key shows Now playing, or the player of the phone that plays here, over whatever is in
   front. In Music, on any of its screens, it goes back to that, as it was. */
static void music_key(void) {
	struct fw89_app *m = app_by_id("music");
	fw89_screen *f = ui_front();
	if (!m)
		return;
	if (!sw_open && fg == m && f->app == m) {
		if (f->ov != UI_OV_NONE) {
			const struct fw89_key end = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_END};
			ui_overlay_key(f, &end);
		}
		struct fw89_app *from = music_from;
		leave_fg();
		if (from && from->running && from->top)
			open_app(from, from->ret);
	} else {
		sw_close();
		if (!user_open(m) && m->def->open)
			m->def->open(m, "now-playing");
	}
	show_front();
}

/* A store job's progress (apps updated, installed or removed) is in front. */
static bool store_progress_shown(void) {
	char name[48];
	unsigned pct;
	const char *step;
	return ui_front()->ov == UI_OV_PROGRESS &&
	       fw89_store_job_get(name, sizeof(name), &pct, &step) == 1;
}

static bool alarm_shown(void) {
	return ui_sysmodal_get() == UI_SYS_ALARM || ui_sysmodal_get() == UI_SYS_ALARM_ASK;
}

/* Answered or ended with the keypad locked too. */
static bool call_in_front(void) {
	return ui_call_takes_keys() && ui_sysmodal_under_call();
}

static enum ui_lock_act lock_act(const struct fw89_key *k) {
	struct ui_lock_at at = {
	        .closed = slider_closed(),
	        .asking = ui_lock_card() == UI_LOCK_CARD_ASK,
	        .alarm = alarm_shown(),
	        .call_screen = call_in_front(),
	        .call = ui_call_live() || ui_ring_on(),
	};
	return ui_status.locked ? ui_lock_key(&at, k) : UI_LOCK_PASS;
}

bool ui_appmgr_lock_passes(const struct fw89_key *k) {
	return lock_act(k) == UI_LOCK_PASS;
}

static uint8_t unlocked_by; /* the softkey that unlocked, still down: it does nothing else */

/* Every key of the phone comes through here before it may do anything: false if the lock took it.
 */
static bool lock_key(const struct fw89_key *k) {
	enum ui_lock_act act = lock_act(k);
	if (act == UI_LOCK_PASS)
		return true;
	if (ui_test.trace && k->type == FW89_KEY_PRESS && act != UI_LOCK_OPEN)
		printf("ui: locked, key %u blocked\n", k->code);
	switch (act) {
		case UI_LOCK_HINT:
			lock_hint();
			break;
		case UI_LOCK_HOLD:
			ui_lock_card_show(UI_LOCK_CARD_HOLDING);
			break;
		case UI_LOCK_ASK:
			ui_lock_card_show(UI_LOCK_CARD_ASK);
			break;
		case UI_LOCK_STAY:
			ui_lock_card_close();
			break;
		case UI_LOCK_OPEN:
			unlocked_by = k->code == FW89_KEY_CODE_HASH ? 0 : k->code;
			unlock(true);
			break;
		default:
			break;
	}
	return false;
}

/* --- What a key is set to (ui/keys.h; doc/ui/README.md, "Keys") */

/* Nothing covers the idle screen. */
static bool idle_bare(void) {
	fw89_screen *s = ui_front();
	return is_home(s) && s->ov == UI_OV_NONE;
}

/* "Back" of the screen in front, whatever that means there. */
static void go_back(void) {
	const struct fw89_key back = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_END};
	if (sw_open)
		sw_close();
	else
		ui_screen_key(ui_front(), &back);
	show_front();
}

/* Closes the app in front and shows the one used before it, or the idle screen. */
static void stop_front(void) {
	struct fw89_app *was = fg, *next = NULL;
	if (sw_open || !was || was->pinned || is_home(was->top) || store_progress_shown())
		return;
	for (unsigned i = 0; i < napps; i++)
		if (apps[i].running && &apps[i] != was && (!next || apps[i].used > next->used))
			next = &apps[i];
	release_pressed();
	close_app(was);
	launcher_tried = false;
	menu_open = false;
	if (next)
		user_open(next);
	show_front();
}

static void volume(int step) {
	if (ui_call_live())
		ui_call_volume(step);
	else {
		ui_hud_show(sdk_audio_volume_step(step), FW89_VOLUME_MAX);
		ui_setting_event(FW89_SYSTEM_SETTING_VOLUME);
	}
}

static void play_pause(void) {
	const struct fw89_key k = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_PLAY_PAUSE};
	struct fw89_app *v = app_by_id("video"), *m = app_by_id("music");
	if (ui_call_live())
		return;
	/* A video in front is what plays, not the queue. */
	if (v && fg == v && !sw_open && v->def->key && v->def->key(v, &k))
		return;
	media_toggle(!(m && fg == m && !sw_open));
}

static void run_action(enum ui_act act, const struct fw89_target *t) {
	const struct fw89_key shot = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_CAMERA};
	struct fw89_app *camera;
	switch (act) {
		case UI_ACT_SWITCHER:
			if (sw_open)
				sw_choose();
			else
				sw_open_now();
			break;
		case UI_ACT_IDLE_MENU:
			if (idle_bare()) {
				go_idle();
				power_menu(home_s);
				break;
			}
			go_idle();
			break;
		case UI_ACT_IDLE:
			go_idle();
			break;
		case UI_ACT_BACK:
			go_back();
			break;
		case UI_ACT_STOP:
			stop_front();
			break;
		case UI_ACT_SCREEN_OFF:
			ui_power_screen_off(0);
			break;
		case UI_ACT_BACK_OFF:
			if (idle_bare())
				ui_power_screen_off(0);
			else
				go_back();
			break;
		case UI_ACT_LOCK:
			go_idle();
			lock_keypad();
			break;
		case UI_ACT_NOW_PLAYING:
			music_key();
			break;
		case UI_ACT_PLAY_PAUSE:
			if (!UI_SHELL_ONLY)
				play_pause();
			break;
		case UI_ACT_NEXT:
			if (!UI_SHELL_ONLY)
				media_skip(true);
			break;
		case UI_ACT_PREV:
			if (!UI_SHELL_ONLY)
				media_skip(false);
			break;
		case UI_ACT_VOLUME_UP:
			volume(1);
			break;
		case UI_ACT_VOLUME_DOWN:
			volume(-1);
			break;
		case UI_ACT_CAMERA:
			camera = app_by_id("camera");
			if (camera && fg == camera && !sw_open) {
				ui_screen_key(ui_front(), &shot);
			} else if (camera) {
				sw_close();
				user_open(camera);
			}
			show_front();
			break;
		case UI_ACT_APP:
		case UI_ACT_PAGE:
		case UI_ACT_CALL:
			sw_close();
			fw89_target_open(t);
			show_front();
			break;
		default:
			break;
	}
}

/* END, but for its rejecting and hanging up, which is the call screen's (dispatch). */
static void end_press(const struct fw89_key *k) {
	static struct fw89_target t;
	enum ui_sysmodal m = ui_sysmodal_get();
	enum ui_act act = ui_keys_act(FW89_KEY_ROLE_END, false, &t);
	bool idle = act == UI_ACT_IDLE || act == UI_ACT_IDLE_MENU;
	if (m == UI_SYS_CHARGE_DIAG) {
		ui_charge_diag_close();
	} else if (m == UI_SYS_CHARGING || m == UI_SYS_BATTERY_EMPTY || m == UI_SYS_BOOT ||
	           m == UI_SYS_SHUTDOWN) {
		sysmodal_key(k);
	} else if (ui_error_shown() || m != UI_SYS_NONE) {
		if (ui_error_shown())
			ui_error_close();
		else
			ui_sysmodal_close();
		if (idle)
			go_idle();
	} else if (sw_open) {
		go_idle();
	} else if (idle_bare() && ui_call_connected()) {
		ui_call_key(k); /* as on its screen */
	} else {
		run_action(act, &t);
	}
}

/* On the idle screen a held END always switches off, and in charge-only mode it switches on. The
   locked keypad doesn't let it come here. */
static void end_held(const struct fw89_key *k) {
	static struct fw89_target t;
	enum ui_sysmodal m = ui_sysmodal_get();
	struct fw89_key back = *k;
	back.type = FW89_KEY_PRESS;
	if (m == UI_SYS_CHARGING) {
		/* powerd lets the rest of the start go on. */
		ui_power_switch_on();
		ui_power_switched_on();
	} else if (m == UI_SYS_CHARGE_DIAG) {
		ui_charge_diag_close();
	} else if (m == UI_SYS_BATTERY_EMPTY || m == UI_SYS_BOOT || m == UI_SYS_SHUTDOWN) {
		return;
	} else if (ui_error_shown()) {
		ui_error_close();
	} else if (ui_call_shown && !sw_open) {
		go_idle(); /* behind the call */
	} else if (m != UI_SYS_NONE) {
		sysmodal_key(&back);
	} else if (sw_open && sw_s->ov != UI_OV_NONE) {
		ui_screen_overlay_close(sw_s);
	} else if (sw_open) {
		sw_close();
		show_front();
	} else if (idle_bare()) {
		ask_off(ui_front(), false);
	} else {
		run_action(ui_keys_act(FW89_KEY_ROLE_END, true, &t), &t);
	}
}

static bool softkey(int role) {
	return role == FW89_KEY_ROLE_SOFT_LEFT || role == FW89_KEY_ROLE_SOFT_RIGHT;
}

static bool volume_key(int role) {
	return role == FW89_KEY_ROLE_VOLUME_UP || role == FW89_KEY_ROLE_VOLUME_DOWN;
}

/* held: k is a hold that the key is set to do something with (ui_appmgr_key). */
static void dispatch(const struct fw89_key *k, bool held) {
	static struct fw89_target t;
	/* # locked: its press went to lock_key() as it went down. */
	if (ui_status.locked && k->code == FW89_KEY_CODE_HASH && k->type == FW89_KEY_PRESS &&
	        !ui_appmgr_lock_passes(k)) {
		if (ui_lock_card() == UI_LOCK_CARD_HOLDING)
			lock_hint(); /* let go too early: the bar is empty again */
		return;
	}
	if (!lock_key(k))
		return;
	bool set = ui_keys_has(k->role) && k->role != FW89_KEY_ROLE_END;
	enum ui_act act = set ? ui_keys_act(k->role, held, &t) : UI_ACT_NOTHING;
	if (UI_SHELL_ONLY && ui_act_media(act))
		return;
	if (!UI_SHELL_ONLY && alarm_shown()) {
		release_pressed();
		ui_alarm_key(k);
		return;
	}
	/* The volume keys are a call's, whatever they are set to. */
	if (volume_key(k->role) && (ui_ring_on() || ui_call_live())) {
		if (k->type == FW89_KEY_PRESS && ui_ring_on())
			ui_ring_silence();
		else if ((k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) && ui_call_live())
			volume(k->role == FW89_KEY_ROLE_VOLUME_UP ? 1 : -1);
		return;
	}
	/* A screen that has tried a ringtone sets how loud it rings. */
	if (volume_key(k->role) && ui_ring_tried() && ui_screen_key(ui_front(), k)) {
		show_front();
		return;
	}
	if (k->role == FW89_KEY_ROLE_END && k->type == FW89_KEY_LONG_PRESS) {
		end_held(k);
		return;
	}
	if (ui_error_shown() && k->role != FW89_KEY_ROLE_END && !ui_act_media(act) &&
	        (!ui_status.locked || ui_call_takes_keys())) {
		release_pressed();
		ui_error_key(k);
		return;
	}
	if (!sw_open && ui_call_takes_keys() && ui_sysmodal_under_call()) {
		if (act == UI_ACT_SWITCHER && ui_call.st.state == FW89_CALL_ACTIVE &&
		        !ui_call.st.cause && !ui_status.locked && ui_sysmodal_get() == UI_SYS_NONE) {
			if (k->type == FW89_KEY_PRESS)
				sw_open_now();
			return;
		}
		/* Answered or ended with the keypad locked or a dialog up too. */
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT)
			ui_call_key(k);
		return;
	}
	bool press = k->type == FW89_KEY_PRESS;
	if (ui_act_media(act)) {
		if (press || held || (k->type == FW89_KEY_REPEAT && ui_act_volume(act)))
			run_action(act, &t);
		return;
	}
#ifdef FW89_UI_BLUETOOTH
	if (ui_sysmodal_get() == UI_SYS_NONE && !ui_error_shown() && ui_bt_screen() &&
	        ui_front() == ui_bt_screen()) {
		ui_screen_key(ui_front(), k);
		return;
	}
#endif
	if (k->role == FW89_KEY_ROLE_END) {
		end_press(k);
		return;
	}
	if (ui_sysmodal_get() != UI_SYS_NONE) {
		sysmodal_key(k);
		return;
	}
	if (held || (set && !softkey(k->role))) {
		if (press || held)
			run_action(act, &t);
		return;
	}
	if (sw_open) {
		sw_key(k);
		return;
	}
	if (press && k->code < sizeof(pressed_role))
		pressed_role[k->code] = k->role + 1;
	fw89_screen *front = ui_front();
	/* A key still held when its press has opened another screen does nothing there. */
	if (press)
		front->press = presses;
	else if (k->type == FW89_KEY_REPEAT && front->press != presses)
		return;
	bool custom = front != home_s && is_home(front);
	if (custom && k->code == FW89_KEY_CODE_HASH && k->type == FW89_KEY_LONG_PRESS)
		lock_keypad();
	else if (!ui_screen_key(front, k) && custom && ui_front() == front)
		home_key(home_s, k);
	show_front();
}

/* Not the keypad's: the lock doesn't stop it. */
void ui_appmgr_headset_button(bool hold) {
	struct fw89_app *video = app_by_id("video");

	if (ui_test.trace)
		printf("ui: headset button %s\n", hold ? "hold" : "short");
	if (UI_SHELL_ONLY || alarm_shown() || ui_power.alarm_mode)
		return;
	if (ui_call_live()) {
		struct fw89_key k = {.type = FW89_KEY_PRESS,
		        .role = ui_call_ringing() ? FW89_KEY_ROLE_SEND : FW89_KEY_ROLE_END};
		ui_call_key(&k);
	} else if (!hold) {
		play_pause();
	} else if (!video || fg != video || sw_open) {
		media_skip(true);
	}
}

/* The keys with hold actions, whose short presses are deferred: * only in a terminal, those of
   Settings, Keys only when a hold is set (at_once). */
static struct held *held_key(const struct fw89_key *k) {
	return ui_keys_has(k->role)      ? &held_role[k->role]
	       : k->code == FW89_KEY_CODE_HASH ? &held_hash
	       : k->code == FW89_KEY_CODE_STAR ? &held_star
	                                 : NULL;
}

static bool terminal_front(void) {
	return built && built->body == UI_BODY_TERMINAL;
}

unsigned ui_appmgr_presses(void) {
	return presses;
}

void ui_appmgr_keys_lost(void) {
	presses++;
	zero_down = false;
	held_hash.down = held_star.down = false;
	for (int role = 0; role < FW89_KEY_ROLE_COUNT; role++)
		held_role[role].down = false;
}

/* Whether the press acts at once, and not only when the key is let go before a hold.
   A full-screen body (a MIDlet) gets every step of its keys as it happens; holding # only means
   something where the keypad is locked or a system screen is in front. */
static bool at_once(const struct held *h, const struct fw89_key *k) {
	bool system = ui_status.locked || ui_sysmodal_get() != UI_SYS_NONE;
	if (k->role == FW89_KEY_ROLE_END)
		return false;
	if (h == &held_role[k->role]) {
		if (ui_status.locked)
			return true;
		/* What a system screen, an error or a call has on its softkeys has no hold. */
		if (softkey(k->role) && (system || ui_error_shown() || ui_call_takes_keys()))
			return true;
		if (volume_key(k->role) && (ui_ring_on() || ui_call_live()))
			return true;
		return ui_keys_act(k->role, true, NULL) == UI_ACT_NOTHING;
	}
	return (ui_front()->full && !system && !sw_open) || (h == &held_star && !terminal_front());
}

void ui_appmgr_key(const struct fw89_key *raw) {
	unload_closed(); /* the keys of one loop round come without a tick between them */
	struct fw89_key k = *raw;
#ifndef FW89_SGOLD_SHELL
	if (collecting && !sw_open && !ui_status.locked && ui_sysmodal_get() == UI_SYS_NONE &&
	        !ui_dial_shown && !ui_editor_secret(ui_front()) &&
	        raw->role != FW89_KEY_ROLE_APP_SWITCHER &&
	        (raw->type == FW89_KEY_PRESS || raw->type == FW89_KEY_LONG_PRESS)) {
		last_key = *raw;
		key_at = ui_ms();
	}
#endif
	struct held *h = held_key(raw);
	bool held = false;
	if (unlocked_by && raw->code == unlocked_by) {
		if (raw->type == FW89_KEY_PRESS || raw->type == FW89_KEY_RELEASE)
			unlocked_by = 0;
		if (raw->type != FW89_KEY_PRESS)
			return;
	}
	if (raw->type == FW89_KEY_PRESS) {
		presses++;
		lock_due = false;
		ui_layer_close_transient();
		ui_ring_key();
	}
	if (h && raw->type == FW89_KEY_PRESS) {
		h->down = true;
		h->direct = at_once(h, raw);
	} else if (h) {
		/* The terminal came or went under a held *: what is in front now had no press of it. */
		bool ours = h->down && !(h == &held_star && h->direct == terminal_front());
		if (raw->type == FW89_KEY_RELEASE)
			h->down = false;
		if (!ours) {
			if (raw->type == FW89_KEY_RELEASE && raw->code < sizeof(pressed_role))
				pressed_role[raw->code] = 0;
			return;
		}
	}
	if (h && h->direct)
		h = NULL;
	if (h) {
		held = h != &held_hash && h != &held_star;
		switch (raw->type) {
			case FW89_KEY_PRESS:
				h->long_seen = false;
				h->alarm = ui_sysmodal_get() == UI_SYS_ALARM;
				if (h == &held_hash)
					lock_key(raw);
				return;
			case FW89_KEY_LONG_PRESS:
				h->long_seen = true;
				break;
			case FW89_KEY_REPEAT:
				/* A held volume action goes on. */
				if (!held || !h->long_seen || !ui_act_volume(ui_keys_act(raw->role, true, NULL)))
					return;
				k.type = FW89_KEY_LONG_PRESS;
				break;
			case FW89_KEY_RELEASE:
				if (h->long_seen)
					return;
				if (raw->role != FW89_KEY_ROLE_END && !h->alarm && ui_sysmodal_get() == UI_SYS_ALARM) {
					release_pressed(); /* begun before it rang: not the user's snooze */
					return;
				}
				k.type = FW89_KEY_PRESS;
				held = false;
				break;
			default:
				return;
		}
	}
	dispatch(&k, held);
	/* A deferred short press is dispatched on its physical release, which a MIDlet waits for. */
	if (h && k.type == FW89_KEY_PRESS && softkey(k.role)) {
		k.type = FW89_KEY_RELEASE;
		dispatch(&k, false);
	}
	if (raw->type == FW89_KEY_RELEASE && raw->code < sizeof(pressed_role))
		pressed_role[raw->code] = 0;
}

/* --- Ticks, alerts, setup ------------------------------------------------------------------- */

/* --- Start-time benchmark (D131) ------------------------------------------------------------ */

/* "fw89 app-start-bench [ROUNDS]", or /card/fw89/app-start-bench.txt at start-up (ROUNDS in it;
   renamed to .done): every packaged app and three built-in ones started ROUNDS times, the first
   round cold (their first start since boot), each from the request to its first drawn frame and
   to the UI taking keys again, then the relink a firmware update brings. Results on the console
   and in FW89_CARD_LOGS/app-start.txt. */
#define BENCH_TRIGGER "/card/fw89/app-start-bench.txt"
#define BENCH_LOG     FW89_CARD_LOGS "/app-start.txt"
static const char *const bench_builtin[] = {"files", "settings", "apps"};

static struct {
	bool on;
	unsigned rounds, round, index, phase;
	struct fw89_app *a;
	uint32_t t0, created, framed;
	int err;
	FILE *log;
	uint32_t sum[APP_MAX][4]; /* hot rounds: load, create, frame, keys (us) */
} bench;

static void bench_say(const char *fmt, ...) {
	char line[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printf("app-start: %s\n", line);
	if (bench.log) {
		fprintf(bench.log, "%s\n", line);
		fflush(bench.log);
	}
}

/* The apps in order: the packaged ones (stubs in the table), then the built-in references. */
static struct fw89_app *bench_app(unsigned i) {
	unsigned k = 0;
	for (unsigned j = 0; j < nbuiltin; j++)
		if (apps[j].def && (apps[j].stub || apps[j].def->create == ui_package_create) && k++ == i)
			return &apps[j];
	for (unsigned j = 0; j < sizeof(bench_builtin) / sizeof(bench_builtin[0]); j++) {
		struct fw89_app *a = app_by_id(bench_builtin[j]);
		if (a && k++ == i)
			return a;
	}
	return NULL;
}

int ui_start_bench(unsigned rounds) {
	if (bench.on)
		return -EBUSY;
	memset(&bench, 0, sizeof(bench));
	bench.rounds = rounds ? rounds : 3;
	mkdir(FW89_CARD_VAR, 0755);
	mkdir(FW89_CARD_LOGS, 0755);
	bench.log = fopen(BENCH_LOG, "a");
	bench.on = true;
	bench_say("start, %u rounds (round 1 cold: the first start since boot), uptime %lu s",
	        bench.rounds, (unsigned long)(ui_ms() / 1000));
	return 0;
}

static void bench_end(void) {
	for (unsigned i = 0; bench_app(i); i++) {
		struct fw89_app *a = bench_app(i);
		unsigned n = bench.rounds > 1 ? bench.rounds - 1 : 1;
		bench_say("hot average %s: open %lu us, load+create %lu frame %lu keys %lu ms", a->def->id,
		        (unsigned long)(bench.sum[i][0] / n),
		        (unsigned long)(bench.sum[i][1] / n / 1000),
		        (unsigned long)(bench.sum[i][2] / n / 1000),
		        (unsigned long)(bench.sum[i][3] / n / 1000));
	}
	struct store_mount_times t;
	int err = store_relink_test(&t);
	if (err)
		bench_say("relink: not measured (%d)", err);
	else
		bench_say("relink: %lu modules in %lu ms, flash %lu ms (%lu erases, %lu KiB programmed); "
		          "the next start relinks them once more",
		        (unsigned long)t.modules, (unsigned long)t.ms, (unsigned long)t.flash_ms,
		        (unsigned long)t.erases, (unsigned long)t.kib);
	bench_say("done");
	if (bench.log)
		fclose(bench.log);
	bench.log = NULL;
	bench.on = false;
}

static void bench_tick(void) {
	struct fw89_app *a = bench.a;
	if (bench.phase == 0) {
		a = bench_app(bench.index);
		if (!a) {
			bench.index = 0;
			if (++bench.round >= bench.rounds) {
				bench_end();
				return;
			}
			a = bench_app(0);
		}
		if (!a || a->running) {
			bench.index++;
			return;
		}
		bench.a = a;
		bool package = a->def->create == ui_package_create;
		g_load_ms = 0;
		bench.t0 = ui_port_us();
		bench.err = user_open(a);
		bench.created = ui_port_us();
		lv_refr_now(NULL);
		bench.framed = ui_port_us();
		struct store_open_times t;
		store_last_open(&t);
		if (!package)
			memset(&t, 0, sizeof(t));
		unsigned i = bench.index;
		uint32_t load = package ? t.total_us : 0;
		bench.phase = 1;
		if (bench.err < 0) {
			bench_say("%s: FAIL %d", a->def->id, bench.err);
			return;
		}
		bench_say("%s %s round %u %s: open %lu us (find %lu, data %lu for %lu KiB, hot %lu for "
		          "%lu KiB), load+create %lu frame %lu ms",
		        a->def->id, package ? "package" : "built-in", bench.round + 1,
		        bench.round ? "hot" : "cold", (unsigned long)load, (unsigned long)t.find_us,
		        (unsigned long)t.data_us, (unsigned long)(t.data_bytes / 1024),
		        (unsigned long)t.hot_us, (unsigned long)(t.hot_bytes / 1024),
		        (unsigned long)((bench.created - bench.t0) / 1000),
		        (unsigned long)((bench.framed - bench.t0) / 1000));
		if (bench.round) {
			bench.sum[i][0] += load;
			bench.sum[i][1] += bench.created - bench.t0;
			bench.sum[i][2] += bench.framed - bench.t0;
		}
	} else if (bench.phase == 1) {
		uint32_t keys = ui_port_us() - bench.t0;
		if (!bench.err) {
			bench_say("%s keys %lu ms", a->def->id, (unsigned long)(keys / 1000));
			if (bench.round)
				bench.sum[bench.index][3] += keys;
		}
		close_app(a);
		show_front();
		bench.phase = 2;
	} else {
		/* unload_closed ran this tick: the next start loads the package again. */
		bench.phase = 0;
		bench.a = NULL;
		bench.index++;
	}
}

static void bench_trigger(void) {
	FILE *f = fopen(BENCH_TRIGGER, "r");
	if (!f)
		return;
	unsigned rounds = 0;
	if (fscanf(f, "%u", &rounds) != 1)
		rounds = 0;
	fclose(f);
	rename(BENCH_TRIGGER, BENCH_TRIGGER ".done");
	ui_start_bench(rounds);
}

/* Tells a running MIDlet when something covers it, and when it is back (doc/java.md, "Minimized"). */
static void java_front(void) {
	static bool front = true;
	struct fw89_app *java = app_by_id("j2me");
	bool now = true;
	if (java && java->running) {
		const fw89_screen *f = ui_front();
		now = f->app == java && f->ov == UI_OV_NONE && ui_sysmodal_get() == UI_SYS_NONE &&
		      !ui_error_shown();
	}
	if (now != front) {
		front = now;
		sdk_java_front(now);
	}
}

/* One atomic record also serves as the boot guard. An interrupted trial keeps the
 * previous selection. An interrupted normal start falls back to the built-in home. */
struct home_record {
	char selected[48], starting[48], version[48];
};

static int home_write(const char *selected, const struct fw89_store_item *trial) {
	char path[128];
	int err = fw89_app_get_file_path("shell", "home", path, sizeof(path));
	if (err)
		return err;
	struct home_record record = {0};
	snprintf(record.selected, sizeof(record.selected), "%s", selected);
	if (trial) {
		snprintf(record.starting, sizeof(record.starting), "%s", trial->name);
		snprintf(record.version, sizeof(record.version), "%s", trial->version);
	}
	return fw89_file_replace(path, &record, sizeof(record));
}

const char *fw89_launcher_selected(void) {
	return launcher_name;
}

int fw89_launcher_select(const char *name) {
	if (!name || strlen(name) >= sizeof(launcher_name) || fw89_store_running())
		return -EINVAL;
	if (!*name) {
		int err = home_write("", NULL);
		if (!err) {
			launcher_name[0] = 0;
			launcher_armed = false;
			if (launcher)
				close_app(launcher);
			launcher_checked = true;
			show_front();
		}
		return err;
	}
	if (launcher && !strcmp(name, launcher_name))
		return 0;
	int index = fw89_store_find(name);
	struct fw89_store_item it;
	if (index < 0 || fw89_store_item(index, &it) || !it.launcher || it.memory ||
	        it.state != FW89_STORE_READY || strcmp(it.name, name))
		return -ENOENT;
	if (it.open || app_by_id(name))
		return -EBUSY;
	char path[80], why[128], id[sizeof(launcher_name)];
	snprintf(id, sizeof(id), "%s", name);
	snprintf(path, sizeof(path), "/app/bin/%s", id);
	int err = home_write(!strcmp(id, launcher_name) ? "" : launcher_name, &it);
	if (err)
		return err;
	fw89_app *previous = launcher, *caller = fg;
	err = fw89_app_start_from_file(path, NULL, why, sizeof(why));
	fw89_app *trial = app_by_id(id);
	if (err || !trial || !trial->running || trial != fg || !trial->top || trial->top->below) {
		if (trial && trial->running)
			close_app(trial);
		if (caller && caller->running)
			open_app(caller, NULL);
		home_write(previous ? launcher_name : "", NULL);
		return err ? err : -ENOEXEC;
	}
	launcher = trial;
	launcher->top->ret = launcher->ret = NULL;
	if (previous && previous != trial)
		close_app(previous);
	snprintf(launcher_name, sizeof(launcher_name), "%s", id);
	launcher_started = ui_ms();
	launcher_checked = launcher_armed = true;
	return 0;
}

static void launcher_start(void) {
	struct home_record record;
	char path[128];
	launcher_checked = true;
	if (fw89_app_get_file_path("shell", "home", path, sizeof(path)) ||
	        fw89_file_read_all(path, &record, sizeof(record)) != (int)sizeof(record) ||
	        !memchr(record.selected, 0, sizeof(record.selected)) || !record.selected[0])
		return;
	int err = fw89_launcher_select(record.selected);
	if (!err)
		return;
	/* It ran before, so what is open now keeps it from starting. */
	if (launcher_name[0] && (err == -ENOMEM || err == -EBUSY)) {
		launcher_checked = false;
		launcher_tried = true;
	} else {
		launcher_name[0] = 0;
	}
	home_write(launcher_name, NULL);
}

static uint32_t launcher_tick(void) {
	if (UI_SHELL_ONLY || !home_s || fw89_store_running())
		return UI_TICK_NONE;
	if (launcher_armed && launcher &&
	        (ui_ms() - launcher_started >= 60000 || ui_sysmodal_get() == UI_SYS_SHUTDOWN) &&
	        !home_write(launcher_name, NULL))
		launcher_armed = false;
	if (!idle_bare())
		launcher_tried = false;
	else if (!fg && !ui_status.locked && !ui_power.charge_mode && !ui_power.alarm_mode &&
	         ui_sysmodal_get() == UI_SYS_NONE) {
		const struct fw89_app *old = app_by_id(launcher_name);
		if (launcher && launcher->running)
			open_app(launcher, NULL);
		else if (!launcher_checked && !launcher_tried && !(old && going(old)))
			launcher_start();
	}
	return launcher_armed && launcher ? 1000 : UI_TICK_NONE;
}

uint32_t ui_appmgr_tick(void) {
	/* A call or an alarm that comes takes the keys: how to unlock would be wrong over it. */
	if (ui_lock_card() && (alarm_shown() || call_in_front()))
		ui_lock_card_close();
	int h, m, wd, md, mo, y;
	uint32_t next = !UI_SHELL_ONLY && screenshot_tick() ? 100 : UI_TICK_NONE;
	ui_sdk_events_tick();
	ui_work_tick();
	unload_closed();
	if (!UI_SHELL_ONLY && !S66_RAM_UI && home_s && built == home_s && ui_idle_changed())
		ui_idle_redraw();
	next = ui_tick_min(next, launcher_tick());
	if (!UI_SHELL_ONLY)
		java_front();
	static uint32_t trigger_at;
	if (!trigger_at)
		trigger_at = ui_ms() + 10000;
	else if (trigger_at != 1 && (int32_t)(ui_ms() - trigger_at) >= 0) {
		char name[48];
		unsigned pct;
		const char *step;
		/* After the relink a new image brings, which is a job of its own. */
		if (fw89_store_job_get(name, sizeof(name), &pct, &step) == 1) {
			trigger_at = ui_ms() + 1000;
		} else {
			trigger_at = 1;
			bench_trigger();
		}
	}
	if (trigger_at != 1)
		next = ui_tick_min(next, ui_tick_until(trigger_at));
	if (bench.on) {
		bench_tick();
		next = UI_TICK_ACTIVE;
	}
	ui_now(&h, &m, &wd, &md, &mo, &y);
	if (h * 60 + m != last_min) {
		ui_zone_tick();
		if (last_min >= 0) {
			ui_status_changed();
			/* Rows that show the time. */
			if (built)
				ui_list_redraw(built);
		}
		last_min = h * 60 + m;
	}
	/* Dark, the clock is drawn again when the screen lights (the minute is compared then). */
	if (!ui_power.dark)
		next = ui_tick_min(next, ui_next_minute_ms());
	if (built && built->body == UI_BODY_EDITOR) {
		ui_editor_tick(built);
		next = ui_power.dark ? next : UI_TICK_ACTIVE;
	}
	next = ui_tick_min(next, ui_call_tick());
	next = ui_tick_min(next, ui_ussd_tick());
	next = ui_tick_min(next, ui_usb_tick());
	next = ui_tick_min(next, ui_space_tick());
	if (!UI_SHELL_ONLY) {
		next = ui_tick_min(next, ui_ring_tick());
		next = ui_tick_min(next, ui_alarm_tick());
	}
	ui_missed_tick();
	/* Seen once the list is in front, not a message or a draft left open. */
	if (ui_status.message && built && built->app && !strcmp(built->app->def->id, "messages") &&
	        !strcmp(built->def->id, "messages")) {
		ui_message_new(false);
	}
#ifdef FW89_UI_BLUETOOTH
	next = ui_tick_min(next, ui_bt_tick());
#endif
	if (built && built->body == UI_BODY_TERMINAL) {
		ui_term_tick(built);
		next = ui_power.dark ? next : UI_TICK_ACTIVE;
	}
	autolock_tick();
	ui_power_main_screen(home_s && idle_bare() &&
	                     ui_sysmodal_get() == UI_SYS_NONE);
	next = ui_tick_min(next, ui_layer_tick());
	next = ui_tick_min(next, ui_stats_tick());
	return next;
}

static fw89_screen *sys_screen(
        const struct fw89_screen_definition *def, void (*custom)(fw89_screen *, lv_obj_t *)) {
	fw89_screen *s = lv_malloc_zeroed(sizeof(*s));
	LV_ASSERT_MALLOC(s);
	s->def = def;
	s->custom = custom;
	s->sk_icon = FW89_ICON_NONE;
	return s;
}

int ui_relink_test(void) {
	int n = store_relink_prepare();
	if (n > 0 && fw89_store_run(home_s, FW89_STORE_JOB_RELINK, "", NULL))
		return -EBUSY;
	return n;
}

/* The browser on a phone that can't reach a network. The store keeps its place in the menu. */
static bool lacks_network(const char *id) {
#if defined(FW89_SGOLD_FULL) && !UI_HAS_GSM
	return !strcmp(id, "agave") && !fw89_bluetooth_is_supported();
#else
	(void)id;
	return false;
#endif
}

#if !defined(FW89_SGOLD_SHELL) && !defined(FW89_RAMBOOT)
#define RESUME_POLL 2000u /* ms */
#define RESUME_BOOT 20000u /* ms: the card is mounted by then, or there is none */
#define RESUME_LOOK 10000u /* ms: between looks for free space */
#define SAVED       2
static int retry_timer;
static int approved; /* an update waits for its apps: sdk_release_approved() */
static bool error_open, was_online;
static bool behind, leave; /* the Store was started for an attempt, which has ended */
static bool seen;          /* the Store was in front at the last look */
static struct update_retry retry;

/* A connection's default route: mobile data has a /0, the Bluetooth and USB links a pair of /1. */
static bool connected(void) {
	char line[128], mask[16];
	bool found = false;
	FILE *f = fopen("/proc/net/route/ipv4", "r");
	while (f && !found && fgets(line, sizeof(line), f))
		found = sscanf(line, "%*u. %*s %15s", mask) == 1 &&
		        (!strcmp(mask, "0.0.0.0") || !strcmp(mask, "128.0.0.0"));
	if (f)
		fclose(f);
	return found;
}

static struct update_room update_room(void) {
	struct update_room room = {.card = ui_card_state == FW89_CARD_MOUNTED};
	uint64_t total;
	uint32_t area;
	fw89_fs_space(FW89_FOLDER_PHONE, &room.disk, &total, NULL);
	fw89_store_space(&room.apps, &area);
	return room;
}

/* The Store begins behind what is in front, and comes forward itself if there is something new to
 * show. */
static void continue_update(bool online) {
	bool was = fw89_app_is_running("market");
	int err = ui_app_background("market");
	struct fw89_app *market = ui_app_running("market");
	if (err || !market)
		return;
	if (fg != market)
		market->def->pause(market); /* it's created as if it were in front */
	behind |= !was;
	leave = false;
	market->def->open(market, online ? "continue" : "offline");
	seen = fg == market;
}

static void resume_update(void *ctx) {
	(void)ctx;
	retry_timer = 0;
	static uint32_t room_at;
	struct fw89_app *market = ui_app_running("market");
	fw89_screen *front = ui_front();
	if (!market || fg == market)
		behind = false; /* the user has it now */
	if (behind && leave) {
		close_app(market);
		market = NULL;
		behind = false;
	}
	bool online = connected();
	uint32_t now = fw89_uptime_ms();
	if (online && !was_online)
		retry.wait = 0; /* a new connection is worth a try at once */
	was_online = online;
	/* After the error of the last attempt there is time to cancel the update. */
	bool shown = ui_error_shown();
	if (fw89_store_running() || (error_open && !shown))
		retry.from = now;
	bool ready = !market || !market->top ||
	             (market->top->ov == UI_OV_NONE &&
	                     (!strcmp(market->top->def->id, "market") ||
	                             !strcmp(market->top->def->id, "market-updates")));
	bool looks = market && ready && front == market->top;
	bool opened = market && fg == market;
	if (opened && !seen)
		update_retry_free(&retry);
	seen = opened;
	if (retry.blocked && !fw89_store_running() && now - room_at >= RESUME_LOOK) {
		struct update_room room = update_room();
		update_retry_look(&retry, &room);
		room_at = now;
	}
	bool can = online || (approved == SAVED && now >= RESUME_BOOT);
	/* The saved approval is read once, then not again before there is a connection. */
	if (!fw89_store_running() && update_retry_due(&retry, now) && (can || !approved)) {
		int known = sdk_release_approved();
		if (!known) {
			fw89_release_cancel(); /* what a power cut left of one that wasn't approved yet */
			approved = 0;
			return;
		}
		if (known < 0) {
			retry_timer = fw89_timer_start_once(NULL, UPDATE_RETRY_FIRST, resume_update, NULL);
			return;
		}
		if (!approved)
			approved = known;
		if (can && ready && ui_sysmodal_get() == UI_SYS_NONE && (idle_bare() || looks)) {
			update_retry_started(&retry, now);
			continue_update(online); /* which can end at once */
		}
	}
	error_open = shown;
	retry_timer = fw89_timer_start_once(NULL, RESUME_POLL, resume_update, NULL);
}
#endif

void fw89_release_schedule(void) {
#if !defined(FW89_SGOLD_SHELL) && !defined(FW89_RAMBOOT)
	retry = (struct update_retry){.from = fw89_uptime_ms(), .wait = UPDATE_RETRY_FIRST};
	was_online = true;
	if (retry_timer <= 0)
		retry_timer = fw89_timer_start_once(NULL, RESUME_POLL, resume_update, NULL);
#endif
}

void fw89_release_ended(int err) {
	(void)err;
#if !defined(FW89_SGOLD_SHELL) && !defined(FW89_RAMBOOT)
	struct update_room room = update_room();
	update_retry_ended(&retry, fw89_uptime_ms(), err, &room);
	if (!err) { /* the next look finds no approval and is the last */
		approved = 0;
		retry.wait = 0;
	} else if (err == -ENETUNREACH && approved)
		approved = 1;
	leave = true;
#endif
}

void ui_appmgr_init(void) {
	ui_fonts_start();
	napps = 0;
	for (unsigned i = 0; fw89_app_table[i]; i++) {
		if (lacks_network(fw89_app_table[i]->id))
			continue;
#ifndef FW89_SGOLD_SHELL
		/* S68, SP65 and SK65 share an image with phones that have a camera. */
		if (!strcmp(fw89_app_table[i]->id, "camera")) {
			struct platform_board_device device;
			unsigned w, h;
			platform_board_device(&device);
			if (!strcmp(device.model, "S68") || fw89_camera_size(0, &w, &h) == -ENODEV)
				continue;
		}
#endif
		apps[napps++].def = fw89_app_table[i];
	}
	if (app_by_id("shortcuts")) {
		apps[napps++].def = &phone_menu;
		if (display_torch_available())
			apps[napps++].def = &flashlight;
	}
	nbuiltin = napps;
	/* The apps area. After a new image the installed modules are relinked before any of them
	   runs, as a job whose progress shows over the home screen (D131). */
	int stale = fw89_store_start();
#ifdef FW89_CJK_PACKAGE
	ui_cjk_start();
	ui_emoji_start();
#endif
#ifdef FW89_ICONS_PACKAGE
	ui_icons_start();
#endif
#ifdef FW89_T9_PACKAGES
	t9_start();
#endif
	home_s = sys_screen(&home_def, home_body);
	home_s->home = true;
	menu_s = sys_screen(&menu_def, NULL);
	sw_s = sys_screen(&sw_def, sw_body);
	ui_call_init();
#ifdef FW89_UI_BLUETOOTH
	ui_bt_start();
#endif
	show_front();
	if (stale > 0)
		fw89_store_run(home_s, FW89_STORE_JOB_RELINK, "", NULL);
#if !defined(FW89_SGOLD_SHELL) && !defined(FW89_RAMBOOT)
	if (fw89_release_enabled())
		retry_timer = fw89_timer_start_once(NULL, RESUME_POLL, resume_update, NULL);
#endif
}

/* --- ui-bench ------------------------------------------------------------------------------- */

static void bench_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char l[32];
	snprintf(l, sizeof(l), "Row %u with a label", i + 1);
	r->icon = FW89_ICON_FILE_AUDIO;
	r->label = l;
	r->second_line = "4.2 MB";
}

static void bench_build(fw89_screen *s) {
	fw89_screen_set_title(s, "Bench");
	fw89_screen_set_list(s, 40, FW89_ROW_DOUBLE, bench_row, 0);
	fw89_screen_set_softkeys(s, "Options", FW89_ICON_CHECK, "Back");
}

static const struct fw89_screen_definition bench_def = {.id = "bench", .build = bench_build};

void ui_bench(void) {
	fw89_screen *s = sys_screen(&bench_def, NULL);
	if (built)
		ui_screen_unbuild(built);
	built = NULL;
	ui_screen_build(s);
	lv_refr_now(NULL);
	enum {
		RUNS = 10
	};
	uint32_t t0 = ui_port_us();
	for (int i = 0; i < RUNS; i++) {
		lv_obj_invalidate(ui_root());
		lv_refr_now(NULL);
	}
	uint32_t full = (ui_port_us() - t0) / RUNS;
	struct fw89_key down = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_DOWN};
	for (int i = 0; i < 6; i++) {
		ui_screen_key(s, &down);
		lv_refr_now(NULL);
	}
	t0 = ui_port_us();
	for (int i = 0; i < RUNS; i++) {
		ui_screen_key(s, &down);
		lv_refr_now(NULL);
	}
	uint32_t step = (ui_port_us() - t0) / RUNS;
	ui_screen_free(s);
	show_front();
	lv_refr_now(NULL);
	lv_mem_monitor_t mon;
	lv_mem_monitor(&mon);
	printf("ui-bench: full-screen list render+update avg %lu us (%lu.%lu frames/s), list step "
	       "avg %lu us\n",
	        (unsigned long)full, (unsigned long)(1000000 / full),
	        (unsigned long)(10000000 / full % 10), (unsigned long)step);
	printf("ui-bench: heap %lu bytes, used %lu, max used %lu, frag %u %%\n",
	        (unsigned long)mon.total_size, (unsigned long)(mon.total_size - mon.free_size),
	        (unsigned long)mon.max_used, mon.frag_pct);
}
