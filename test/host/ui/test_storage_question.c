/* SPDX-License-Identifier: MIT */
/*
 * The full-screen storage questions (ui/port/sgold_format.c) against a dark screen and against
 * what comes while they wait. The bus stand-in runs one step of the test each time the question
 * looks at it, so keys and events come in a fixed order.
 */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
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

struct ui_power ui_power;
bool ui_call_shown;
static enum ui_sysmodal modal;
static int keys[2], cut = 1, formatted, off;
static bool failed, readonly;
static char shown[1024]; /* the last label with more than a few words */
static int lang;

/* --- The test's steps ------------------------------------------------------------------------ */

enum { DARK = 1000, CALL, LOW };
static const int *steps;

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
	} else {
		struct input_event ev = {.type = INPUT_PRESS, .role = (uint8_t)step, .key = (uint8_t)step};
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
	return !dark || k->role == FW89_ROLE_END;
}

/* --- Stand-ins ------------------------------------------------------------------------------- */

unsigned fw89_storage_cut(const char *points[], unsigned max) {
	assert(max);
	points[0] = "/cache";
	return (unsigned)cut;
}

bool fw89_storage_failed(void) {
	return failed;
}

bool fw89_storage_readonly(void) {
	return readonly;
}

int fw89_storage_format_cut(const char *point) {
	assert(!strcmp(point, "/cache"));
	formatted++;
	cut = 0;
	return 0;
}

enum ui_sysmodal ui_sysmodal_get(void) {
	return modal;
}

const char *ui_tr(const char *key) {
	for (int i = 0; i < UI_STR_COUNT; i++)
		if (!strcmp(ui_str_keys[i], key))
			return ui_str_values[lang][i];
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

int fw89_storage_reset(void) {
	assert(!"nothing here erases the drives");
	return -1;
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
		cut = 0;
		ask((const int[]){CALL, 0});
		ui_call_shown = false;
		ask((const int[]){DARK, FW89_ROLE_CENTER, FW89_ROLE_CENTER, 0});
		assert(!strcmp(shown, ui_tr(unopened ? "settings.drive_unopened" : "settings.drive_readonly")));
		assert(!formatted && !ui_cut_due());
		return 0;
	}

	/* The press that lights the screen answers nothing, END's neither. */
	ask((const int[]){DARK, FW89_ROLE_CENTER, DARK, FW89_ROLE_END, FW89_ROLE_SOFT_RIGHT, 0});
	assert(!formatted && !ui_cut_due()); /* once a boot */

	/* A call or a system dialog puts the question off, and it comes back afterwards. */
	ui_cut_prompt();
	ask((const int[]){CALL, 0});
	assert(!formatted && !ui_cut_due());
	ui_call_shown = false;
	ask((const int[]){LOW, 0});
	assert(!formatted && ui_cut_due()); /* over a battery warning */
	modal = UI_SYS_BATTERY_EMPTY;
	assert(!ui_cut_due());

	/* Every language's question is whole. */
	for (lang = 0; lang < UI_LANG_COUNT; lang++) {
		ui_cut_prompt();
		ask((const int[]){FW89_ROLE_SOFT_RIGHT, 0});
		const char *text = ui_tr("settings.cut_found");
		assert(!strcmp(strstr(shown, "/cache") + 6, strstr(text, "{d}") + 3));
	}
	lang = 0;

	/* Erase drives: a call cancels it. */
	ui_format_prompt();
	ui_call_shown = false;
	modal = UI_SYS_NONE;
	steps = (const int[]){DARK, FW89_ROLE_SOFT_LEFT, FW89_ROLE_SOFT_LEFT, CALL, 0};
	ui_format_run(keys[0], 0, NULL);
	assert(!*steps && !ui_format_pending() && !off);

	/* Yes, on a lit screen. */
	ui_cut_prompt();
	ask((const int[]){FW89_ROLE_CENTER, FW89_ROLE_CENTER, 0});
	assert(formatted == 1);
	printf("storage questions OK\n");
	return 0;
}
