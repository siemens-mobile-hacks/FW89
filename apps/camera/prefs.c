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
	KEY_VIDEO_FORMAT,
	KEY_LOCATION,
	KEY_VIDEO_PREVIEW,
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
        {KEY_VIDEO_FORMAT, FW89_SETTING_INT, "video_format", 0, 1, 0, NULL},
        {KEY_LOCATION, FW89_SETTING_STR, "location", 0, CAMERA_LOCATION_SIZE, 0, ""},
        {KEY_VIDEO_PREVIEW, FW89_SETTING_INT, "video_preview", 0, 3, 1, NULL},
};
static const struct fw89_settings_def def = {"camera", 1, keys, sizeof(keys) / sizeof(keys[0])};

static const unsigned qualities[] = {60, 80, 92};
static const char *const quality_names[] = {"camera.low", "camera.normal", "camera.high"};
static const char *const format_names[] = {"camera.jpeg", "camera.bmp"};
static const char *const video_format_names[] = {"camera.mp4", "camera.avi"};
/* Every 1 << i pictures. */
static const char *const video_preview_names[] = {
        "camera.every", "camera.every_2", "camera.every_4", "camera.every_8"};
static const char *const format_short[] = {"camera.jpeg", "camera.bmp_short"};
static const char *const video_format_short[] = {"camera.mp4_short", "camera.avi_short"};
static const char *const video_preview_short[] = {"camera.every_short", "camera.every_2_short",
        "camera.every_4_short", "camera.every_8_short"};

#define ROWS 7

struct prefs_screen {
	fw89_settings *st;
	enum key editing;
	enum key rows[ROWS]; /* the rows shown */
	unsigned count;
	void (*closed)(void *ctx);
	void *ctx;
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
	p->video_format = get(st, KEY_VIDEO_FORMAT);
	p->video_preview = 1u << get(st, KEY_VIDEO_PREVIEW);
	p->video = get(st, KEY_VIDEO) != 0;
	p->location[0] = '\0';
	if (st)
		fw89_settings_get_str(st, KEY_LOCATION, p->location, sizeof(p->location));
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
	return k == KEY_SIZE           ? CAMERA_SIZE_ROWS
	       : k == KEY_VIDEO_PREVIEW ? 4
	       : k == KEY_QUALITY       ? 3
	                                : 2;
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
	if (k == KEY_VIDEO_FORMAT)
		return fw89_tr(video_format_names[i]);
	if (k == KEY_VIDEO_PREVIEW)
		return fw89_tr(video_preview_names[i]);
	return fw89_tr(k == KEY_QUALITY ? quality_names[i] : format_names[i]);
}

static const char *const titles[] = {[KEY_SIZE] = "camera.resolution",
        [KEY_QUALITY] = "camera.quality",
        [KEY_FORMAT] = "camera.format",
        [KEY_VIDEO_SIZE] = "camera.video_size",
        [KEY_VIDEO_FORMAT] = "camera.video_format",
        [KEY_VIDEO_PREVIEW] = "camera.video_preview",
        [KEY_LOCATION] = "camera.location"};

/* --- Save location -------------------------------------------------------------------------- */

static bool location_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)ctx;
	if (screen.st && fw89_settings_set_str(screen.st, KEY_LOCATION, path ? path : "")) {
		fw89_error(fw89_tr("camera.location_failed"));
		return false;
	}
	return true;
}

static void location_pick(fw89_screen *s) {
	struct camera_prefs p;
	camera_prefs_get(screen.st, &p);
	struct fw89_status status;
	fw89_status_get(&status);
	char start[CAMERA_LOCATION_SIZE];
	if (p.location[0])
		snprintf(start, sizeof(start), "%s", p.location);
	else
		snprintf(start, sizeof(start), "%s/Pictures",
		        status.card == FW89_CARD_MOUNTED ? FW89_DIR_CARD : FW89_DIR_DATA);
	struct fw89_folder_pick def = {.title = fw89_tr("camera.location"),
	        .start = start,
	        .reset = fw89_tr("camera.default_location"),
	        .reset_sub = fw89_tr("camera.location_default"),
	        .new_folder = true,
	        .done = location_chosen};
	fw89_folder_pick(fw89_screen_app(s), &def, NULL);
}

static const char *location_name(char *buf, size_t len) {
	char at[CAMERA_LOCATION_SIZE] = "";
	if (screen.st)
		fw89_settings_get_str(screen.st, KEY_LOCATION, at, sizeof(at));
	if (!at[0])
		return fw89_tr("camera.default_location");
	fw89_folder_display(buf, len, at);
	return buf;
}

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
	static char value[ROWS][CAMERA_LOCATION_SIZE];
	(void)s;
	enum key k = screen.rows[i];
	r->label = fw89_tr(titles[k]);
	if (k == KEY_LOCATION) {
		/* A path: on a line of its own, ending in an ellipsis when long. */
		r->kind = FW89_ROW_DOUBLE;
		r->flags = FW89_ROW_DATA2;
		r->sub = location_name(value[i], sizeof(value[i]));
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	r->kind = FW89_ROW_SINGLE;
	r->tail = FW89_TAIL_VALUE;
	unsigned v = get(screen.st, k);
	/* These full names don't fit beside the label. */
	r->value = k == KEY_FORMAT          ? fw89_tr(format_short[v])
	           : k == KEY_VIDEO_FORMAT  ? fw89_tr(video_format_short[v])
	           : k == KEY_VIDEO_PREVIEW ? fw89_tr(video_preview_short[v])
	                                    : choice_name(k, v, value[i], sizeof(value[i]));
}

static void prefs_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("camera.settings"));
	fw89_list(s, screen.count, -1, prefs_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void prefs_activate(fw89_screen *s, unsigned row) {
	if (row >= screen.count)
		return;
	screen.editing = screen.rows[row];
	if (screen.editing == KEY_LOCATION)
		location_pick(s);
	else
		fw89_screen_push(fw89_screen_app(s), &choice_def, NULL);
}

static void prefs_destroy(fw89_screen *s) {
	(void)s;
	if (screen.closed)
		screen.closed(screen.ctx);
}

static const struct fw89_screen_def prefs_def = {.id = "settings",
        .build = prefs_build,
        .activate = prefs_activate,
        .destroy = prefs_destroy};

void camera_prefs_push(
        fw89_app *app, fw89_settings *st, void (*closed)(void *ctx), void *ctx) {
	screen.st = st;
	screen.closed = closed;
	screen.ctx = ctx;
	unsigned w, h;
	screen.count = 0;
	if (!fw89_camera_size(0, &w, &h))
		screen.rows[screen.count++] = KEY_SIZE;
	screen.rows[screen.count++] = KEY_QUALITY;
	screen.rows[screen.count++] = KEY_FORMAT;
	if (!fw89_camera_video_size(0, &w, &h)) {
		screen.rows[screen.count++] = KEY_VIDEO_SIZE;
		screen.rows[screen.count++] = KEY_VIDEO_FORMAT;
		screen.rows[screen.count++] = KEY_VIDEO_PREVIEW;
	}
	screen.rows[screen.count++] = KEY_LOCATION;
	fw89_screen_push(app, &prefs_def, NULL);
}
