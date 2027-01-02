/* SPDX-License-Identifier: MIT */
/*
 * The full-screen storage questions (ui/port/sgold_format.c) against a dark screen and against
 * what comes while they wait. The bus stand-in runs one step of the test each time the question
 * looks at it, so keys and events come in a fixed order.
 */
#include <fw89/system/app.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <audiod/service.h>
#include <mediad/daemon.h>
#include <powerd/powerd.h>
#include <platform/input.h>
#include <platform/sgold_storage.h>
#include <platform/watchdog.h>

#include "sdk_port.h"
#include "sgold_format.h"
#include "ui/core.h"
#include "ui/port.h"
#include "ui/sounds.h"

struct ui_power ui_power;
bool ui_call_shown;
static enum ui_sysmodal modal;
static int keys[2], cut = 1, formatted, off;
static bool failed, readonly, slot = true, first;
static char shown[1024]; /* the last label with more than a few words */
static int lang;

/* --- The test's steps ------------------------------------------------------------------------ */

enum { DARK = 1000, CALL, LOW, HASH, ALARM };
static const int *steps;
static bool alarm_due;

uint32_t ui_alarm_tick(void) {
	if (alarm_due)
		modal = UI_SYS_ALARM;
	alarm_due = false;
	return UI_TICK_NONE;
}

void ui_port_bus_in(bool services) {
	int waiting = 0;
	if (ioctl(keys[0], FIONREAD, &waiting) == 0 && waiting)
		return; /* the key before is read first */
	int step = steps ? *steps : 0;
	assert(step); /* the question should have been over by now */
	steps++;
	if (step == DARK) {
		ui_power.dark = true;
	} else if (step == CALL) {
		if (services)
			ui_call_shown = true;
	} else if (step == LOW) {
		modal = UI_SYS_LOW_BATTERY;
	} else if (step == ALARM) {
		alarm_due = true;
	} else {
		struct input_event ev = {.type = INPUT_PRESS, .role = (uint8_t)step, .key = (uint8_t)step};
		if (step == HASH) {
			ev.role = FW89_KEY_ROLE_NONE;
			ev.key = FW89_KEY_CODE_HASH;
		}
		assert(write(keys[1], &ev, sizeof(ev)) == sizeof(ev));
		ev.type = INPUT_RELEASE;
		assert(write(keys[1], &ev, sizeof(ev)) == sizeof(ev));
	}
}

/* As sdk_ui.c's, without the swallowed release. */
bool ui_power_key(const struct fw89_key *k) {
	bool dark = ui_power.dark;
	if (k->type == FW89_KEY_PRESS)
		ui_power.dark = false;
	return !dark || k->role == FW89_KEY_ROLE_END;
}

/* --- Stand-ins ------------------------------------------------------------------------------- */

unsigned fw89_storage_cut(const char *points[], unsigned max) {
	assert(max);
	points[0] = "/cache";
	return (unsigned)cut;
}

bool fw89_storage_first(void) {
	return first;
}

void sdk_port_init(struct bus *bus) {
	(void)bus;
}

static bool lit_over_text;
void ui_port_lit(void) {
	lit_over_text = !strcmp(shown, ui_tr("settings.drive_prepare"));
}

bool fw89_storage_failed(void) {
	return failed;
}

bool fw89_device_has_card_slot(void) {
	return slot;
}

bool fw89_storage_readonly(void) {
	return readonly;
}

int fw89_storage_format_cut(const char *point) {
	assert(!strcmp(point, "/cache"));
	assert(!strcmp(shown, ui_tr("settings.drive_prepare")));
	formatted++;
	cut = 0;
	first = false;
	return 0;
}

enum ui_sysmodal ui_sysmodal_get(void) {
	return modal;
}

const char *ui_tr(const char *key) {
	for (int t = 0; t < UI_STR_TABLES; t++)
		for (int i = 0; i < ui_str_tables[t].count; i++)
			if (!strcmp(ui_str_tables[t].rows[i].key, key))
				return ui_str_tables[t].rows[i].values[lang];
	return key;
}

lv_obj_t *ui_label(lv_obj_t *parent, enum ui_type t, enum ui_color c, const char *text) {
	(void)t;
	(void)c;
	if (strlen(text) > 60)
		snprintf(shown, sizeof(shown), "%s", text);
	return lv_obj_create(parent);
}

lv_obj_t *ui_box(lv_obj_t *parent) {
	return lv_obj_create(parent);
}

void ui_port_switch_off(void) {
	off++;
}

bool ui_error_shown(void) {
	return false;
}

fw89_screen *ui_front(void) {
	return NULL;
}

enum fw89_storage_state fw89_storage_state(void) {
	return FW89_STORAGE_POOLED;
}

const char *ui_trn(const char *key, long n, char *buf, size_t len) {
	(void)n;
	(void)len;
	buf[0] = '\0';
	return key;
}

void ui_label_wrap(lv_obj_t *l, int lines) {
	(void)l;
	(void)lines;
}

void ui_set_bg(lv_obj_t *o, enum ui_color c, lv_opa_t opa) {
	(void)o;
	(void)c;
	(void)opa;
}

void watchdog_beat(int id) {
	(void)id;
}

void fw89_screen_rebuild(fw89_screen *s) {
	(void)s;
}

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u MB", (unsigned)(bytes >> 20));
}

static uint32_t erased = 1, packed_to;
static bool own_disk = true;
static int fits_from; /* the first size the installed apps fit in */

unsigned fw89_storage_splits(struct fw89_storage_split *out, unsigned max) {
	assert(max >= 3);
	for (unsigned i = 0; i < 3; i++)
		out[i] = (struct fw89_storage_split){.border = 0x100 + i, .apps = (8 + 8 * i) << 20,
		        .disk = (48 - 8 * i) << 20, 
		        .current = i == 1 && own_disk, .preset = i == 1};
	return 3;
}

int sdk_store_evacuate(uint32_t limit) {
	packed_to = limit;
	return 0;
}

int fw89_store_job_get(char *name, size_t nlen, unsigned *percent, const char **step) {
	(void)name, (void)nlen, (void)percent, (void)step;
	return 0;
}

int fw89_store_job_end(int *ret, char *why, size_t len) {
	(void)why, (void)len;
	*ret = packed_to < 0x100u + (uint32_t)fits_from ? -ENOSPC : 0;
	return 0;
}

/* powerd, for the erase: a charged battery, one without a valid reading, or (FW89_SGOLD_FULL, READS
 * false) a phone whose battery can't be read. */
static uint8_t level = 80;
static bool reads = true;

#ifdef FW89_SGOLD_FULL
bool powerd_reads_battery(void) {
	return reads;
}
#endif

int __wrap_bus_call(struct bus *bus, enum bus_endpoint to, uint16_t type, const void *data, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	(void)bus, (void)to, (void)type, (void)data, (void)len, (void)timeout_ms;
	struct powerd_status st = {.battery.percent = level};
	*reply = (struct bus_msg){0};
	if (!reads) {
		reply->h.status = -ENODEV;
		return 0;
	}
	memcpy(reply->data, &st, sizeof(st));
	return sizeof(st);
}

int __wrap_bus_send(struct bus *bus, enum bus_endpoint to, uint16_t type, const void *data, size_t len) {
	(void)bus, (void)to, (void)type, (void)data, (void)len;
	return 0;
}

static uint32_t resized;
static int room_from; /* the last size the files fit in */

int fw89_storage_pack(uint32_t border) {
	return border > 0x100u + (uint32_t)room_from ? -ENOSPC : 0;
}

int fw89_storage_resize(uint32_t border) {
	resized = border;
	return 0;
}

int fw89_storage_reset(uint32_t border) {
	erased = border;
	return 0;
}

void fw89_storage_progress(unsigned *done, unsigned *total, enum fw89_storage_phase *phase) {
	*done = *total = 0;
	*phase = FW89_STORAGE_PHASE_IDLE;
}

void sdk_media_close_index(void) {
}

/* Not the PC's: on a busy one it takes minutes. */
void sync(void) {
}

void mediad_stop(void) {
}

void audiod_stop(void) {
}

void ui_assert_failed(void) {
	assert(!"LVGL");
}

/* --- The tests ------------------------------------------------------------------------------- */

static void ask(const int *with) {
	steps = with;
	modal = UI_SYS_NONE;
	ui_call_shown = ui_power.dark = false;
	formatted = 0;
	assert(ui_cut_due());
	ui_cut_run(keys[0], 0, NULL);
	assert(!*steps); /* and it waited for all of them */
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
	(void)a;
	(void)px;
	lv_display_flush_ready(d);
}

int main(int argc, char **argv) {
	static uint16_t buf[64 * 64];
	assert(pipe(keys) == 0 && fcntl(keys[0], F_SETFL, O_NONBLOCK) == 0);
	lv_init();
	lv_display_t *d = lv_display_create(64, 64);
	lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
	lv_display_set_flush_cb(d, flush);
	lv_display_set_buffers(d, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);

	/* /data did not open, or takes no writes: said once at start, again after a call, and nothing is formatted. */
	if (argc > 1) {
		bool unopened = !strcmp(argv[1], "unopened");
		failed = unopened;
		readonly = !unopened;
		slot = argc == 2;
		cut = 0;
		ask((const int[]){CALL, 0});
		ui_call_shown = false;
		ask((const int[]){DARK, FW89_KEY_ROLE_CENTER, FW89_KEY_ROLE_CENTER, 0});
		assert(!strcmp(shown, ui_tr(unopened ? "settings.drive_unopened"
		                            : slot   ? "settings.drive_readonly"
		                                     : "settings.drive_readonly_phone")));
		assert(!formatted && !ui_cut_due());
		return 0;
	}

	/* The press that lights the screen answers nothing, END's neither. */
	ask((const int[]){DARK, FW89_KEY_ROLE_CENTER, DARK, FW89_KEY_ROLE_END, FW89_KEY_ROLE_SOFT_RIGHT, 0});
	assert(!formatted && !ui_cut_due()); /* once a boot */

	/* A call or a system dialog puts the question off, and it comes back afterwards. */
	ui_cut_prompt();
	ask((const int[]){CALL, 0});
	assert(!formatted && !ui_cut_due());
	ui_call_shown = false;
	ask((const int[]){LOW, 0});
	assert(!formatted && ui_cut_due()); /* over a battery warning */
	/* An alarm's time comes while it waits. */
	ask((const int[]){DARK, ALARM, 0});
	assert(!formatted && modal == UI_SYS_ALARM && !ui_cut_due());
	modal = UI_SYS_NONE;
	assert(ui_cut_due());
	modal = UI_SYS_BATTERY_EMPTY;
	assert(!ui_cut_due());

	/* Format says what it does and how long it takes. */
	ui_cut_prompt();
	ask((const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_CENTER, 0});
	assert(formatted == 1);

	/* A blank drive at the first start: no question, and the light comes with the text. Later
	 * starts do nothing. */
	for (lang = 0; lang < UI_LANG_COUNT; lang++) {
		cut = 1;
		first = true;
		formatted = 0;
		lit_over_text = false;
		ui_format_first(keys[0], NULL);
		assert(formatted == 1 && lit_over_text);
		ui_format_first(keys[0], NULL);
		assert(formatted == 1);
	}
	lang = 0;
	cut = 1;

	/* Every language's question is whole. */
	for (lang = 0; lang < UI_LANG_COUNT; lang++) {
		ui_cut_prompt();
		ask((const int[]){FW89_KEY_ROLE_SOFT_RIGHT, 0});
		const char *text = ui_tr("settings.cut_found");
		assert(!strcmp(strstr(shown, "/cache") + 6, strstr(text, "{d}") + 3));
	}
	lang = 0;

	/* Erase drives: a call or an alarm cancels it. */
	ui_format_prompt();
	ui_call_shown = false;
	modal = UI_SYS_NONE;
	steps = (const int[]){DARK, FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_SOFT_LEFT, CALL, 0};
	ui_format_run(keys[0], 0, NULL);
	assert(!*steps && !ui_format_pending() && !off);
	ui_format_prompt();
	ui_call_shown = false;
	steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, ALARM, 0};
	ui_format_run(keys[0], 0, NULL);
	assert(!*steps && !ui_format_pending() && !off && modal == UI_SYS_ALARM);
	modal = UI_SYS_NONE;

	/* The sizes: from the present one on, no further than the last, and back to them when what is
	 * installed doesn't fit; the keys queued before # answer nothing. */
	struct bus *bus = (struct bus *)keys;
	ui_format_prompt();
	ui_call_shown = false;
	fits_from = 2;
	steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_LEFT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_RIGHT,
	        FW89_KEY_ROLE_UP, FW89_KEY_ROLE_UP, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 1 && packed_to == 0x102 && erased == 0x102);
	erased = 1;
	steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_LEFT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_END, 0};
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 1 && packed_to == 0x100 && erased == 1 && !ui_format_pending());

	/* Drive sizes: the present size is no answer, the files that don't fit bring the choice back,
	 * and what grows on the other side has the apps packed instead. */
	erased = 1;
	packed_to = 0;
	room_from = 1;
	ui_resize_prompt();
	steps = (const int[]){FW89_KEY_ROLE_CENTER, FW89_KEY_ROLE_RIGHT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_LEFT,
	        FW89_KEY_ROLE_LEFT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
	fits_from = 0;
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 2 && resized == 0x100 && packed_to == 0x100 && erased == 1);
	room_from = 2;
	ui_resize_prompt();
	steps = (const int[]){FW89_KEY_ROLE_RIGHT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
	packed_to = 0;
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 3 && resized == 0x102 && !packed_to && erased == 1);
	/* Not with the stock's volumes. */
	own_disk = false;
	resized = 0;
	ui_resize_prompt();
	steps = (const int[]){FW89_KEY_ROLE_CENTER, FW89_KEY_ROLE_RIGHT, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 3 && !resized && erased == 1 && !ui_format_pending());

	/* No valid reading: nothing is erased, on a phone that can read its battery. One that can't is
	 * told to charge first and may go on, in every language. */
	own_disk = true;
	fits_from = 0;
	level = 0;
	erased = 1;
	ui_format_prompt();
	steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
	ui_format_run(keys[0], 0, bus);
	assert(!*steps && off == 4 && erased == 1);
#ifdef FW89_SGOLD_FULL
	reads = false;
	for (lang = 0; lang < UI_LANG_COUNT; lang++) {
		erased = 1;
		ui_format_prompt();
		steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
		ui_format_run(keys[0], 0, bus);
		assert(!*steps && off == 5 + 2 * lang && erased == 0x101);
		resized = 0;
		room_from = 2;
		ui_resize_prompt();
		steps = (const int[]){FW89_KEY_ROLE_RIGHT, FW89_KEY_ROLE_CENTER, HASH, FW89_KEY_ROLE_SOFT_RIGHT, 0};
		ui_format_run(keys[0], 0, bus);
		assert(!*steps && off == 6 + 2 * lang && resized == 0x102);
		/* Backing out of the question changes nothing; its text is the one that asks to charge. */
		ui_format_prompt();
		steps = (const int[]){FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_CENTER, FW89_KEY_ROLE_END, 0};
		ui_format_run(keys[0], 0, bus);
		assert(!*steps && !strcmp(shown, ui_tr("settings.drive_confirm_charge")));
	}
	lang = 0;
	reads = true;
#endif
	level = 80;

	/* Yes, on a lit screen. */
	ui_cut_prompt();
	ask((const int[]){FW89_KEY_ROLE_CENTER, FW89_KEY_ROLE_CENTER, 0});
	assert(formatted == 1);
	printf("storage questions OK\n");
	return 0;
}
