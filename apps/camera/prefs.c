/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include <fw89/fw89.h>
#include <fw89/system/camera.h>
#include "prefs.h"

enum key {
	KEY_SIZE = 1,
	KEY_QUALITY,
	KEY_FORMAT,
	KEY_VIDEO_SIZE,
	KEY_VIDEO, /* the viewfinder's mode, not a row */
};

/* The still sizes fw89_camera_size() lists. Default: the stock's largest still (its own default
   was not found). */
#define CAMERA_SIZE_ROWS 4
static const struct fw89_setting keys[] = {
        {KEY_SIZE, FW89_SETTING_INT, "size", 0, CAMERA_SIZE_ROWS - 1, 0, NULL},
        {KEY_QUALITY, FW89_SETTING_INT, "quality", 0, 2, 1, NULL},
        {KEY_FORMAT, FW89_SETTING_INT, "format", 0, 1, FW89_CAMERA_JPEG, NULL},
        {KEY_VIDEO_SIZE, FW89_SETTING_INT, "video_size", 0, 1, 0, NULL},
        {KEY_VIDEO, FW89_SETTING_INT, "video", 0, 1, 0, NULL},
};
static const struct fw89_settings_def def = {"camera", 1, keys, sizeof(keys) / sizeof(keys[0])};

static const unsigned qualities[] = {60, 80, 92};
static const char *const quality_names[] = {"camera.low", "camera.normal", "camera.high"};
static const char *const format_names[] = {"camera.jpeg", "camera.bmp"};

#define ROWS 4

struct prefs_screen {
	fw89_settings *st;
	enum key editing;
	enum key first, last;
};

static struct prefs_screen screen;

fw89_settings *camera_prefs_open(void) {
	return fw89_settings_open(&def);
}

static unsigned get(fw89_settings *st, enum key k) {
	int32_t v = st ? fw89_settings_get_int(st, k) : keys[k - 1].def;
	return v < keys[k - 1].min || v > keys[k - 1].max ? (unsigned)keys[k - 1].def : (unsigned)v;
}

void camera_prefs_get(fw89_settings *st, struct camera_prefs *p) {
	p->size = get(st, KEY_SIZE);
	p->quality = qualities[get(st, KEY_QUALITY)];
	p->format = get(st, KEY_FORMAT);
	p->video_size = get(st, KEY_VIDEO_SIZE);
	p->video = get(st, KEY_VIDEO) != 0;
}

void camera_prefs_set_video(fw89_settings *st, bool video) {
	if (st)
		fw89_settings_set_int(st, KEY_VIDEO, video);
}

static const char *size_name(unsigned i, char *buf, size_t len) {
	unsigned w = 0, h = 0;
	fw89_camera_size(i, &w, &h);
	if (h > w)
		snprintf(buf, len, "%u×%u %s", w, h, fw89_tr("camera.wallpaper"));
	else
		snprintf(buf, len, "%u×%u", w, h);
	return buf;
}

static unsigned choices(enum key k) {
	return k == KEY_SIZE ? CAMERA_SIZE_ROWS : k == KEY_QUALITY ? 3 : 2;
}

static const char *choice_name(enum key k, unsigned i, char *buf, size_t len) {
	if (k == KEY_SIZE)
		return size_name(i, buf, len);
	if (k == KEY_VIDEO_SIZE) {
		unsigned w = 0, h = 0;
		fw89_camera_video_size(i, &w, &h);
		snprintf(buf, len, "%u×%u", w, h);
		return buf;
	}
	return fw89_tr(k == KEY_QUALITY ? quality_names[i] : format_names[i]);
}

static const char *const titles[] = {[KEY_SIZE] = "camera.resolution",
        [KEY_QUALITY] = "camera.quality",
        [KEY_FORMAT] = "camera.format",
        [KEY_VIDEO_SIZE] = "camera.video_size"};

/* --- One setting's choices ------------------------------------------------------------------ */

static void choice_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char label[48];
	(void)s;
	r->tail = FW89_TAIL_RADIO;
	r->on = get(screen.st, screen.editing) == i;
	r->label = choice_name(screen.editing, i, label, sizeof(label));
}

static void choice_build(fw89_screen *s) {
	fw89_title(s, fw89_tr(titles[screen.editing]));
	fw89_list(s, choices(screen.editing), FW89_ROW_SINGLE, choice_row,
	        get(screen.st, screen.editing));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void choice_activate(fw89_screen *s, unsigned row) {
	if (screen.st)
		fw89_settings_set_int(screen.st, screen.editing, (int32_t)row);
	fw89_screen_pop(s);
}

static const struct fw89_screen_def choice_def = {
        .id = "choice", .build = choice_build, .activate = choice_activate};

/* --- The settings list ---------------------------------------------------------------------- */

static void prefs_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char value[ROWS][48];
	(void)s;
	enum key k = (enum key)(i + screen.first);
	r->tail = FW89_TAIL_VALUE;
	r->label = fw89_tr(titles[k]);
	r->value = choice_name(k, get(screen.st, k), value[i], sizeof(value[i]));
}

static void prefs_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("camera.settings"));
	fw89_list(s, screen.last - screen.first + 1, FW89_ROW_SINGLE, prefs_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void prefs_activate(fw89_screen *s, unsigned row) {
	screen.editing = (enum key)(row + screen.first);
	fw89_screen_push(fw89_screen_app(s), &choice_def, NULL);
}

static const struct fw89_screen_def prefs_def = {
        .id = "settings", .build = prefs_build, .activate = prefs_activate};

void camera_prefs_push(fw89_app *app, fw89_settings *st) {
	screen.st = st;
	unsigned w, h;
	screen.first = fw89_camera_size(0, &w, &h) ? KEY_QUALITY : KEY_SIZE;
	screen.last = fw89_camera_video_size(0, &w, &h) ? KEY_FORMAT : KEY_VIDEO_SIZE;
	fw89_screen_push(app, &prefs_def, NULL);
}
