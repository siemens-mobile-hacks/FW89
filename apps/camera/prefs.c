/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>

#include <fw89/fw89.h>
#include <fw89/system/camera.h>
#include "prefs.h"
#include "view.h"

enum key {
	KEY_SIZE = 1,
	KEY_QUALITY,
	KEY_FORMAT,
	KEY_VIDEO_SIZE,
	KEY_VIDEO, /* the viewfinder's mode, not a row */
	KEY_VIDEO_FORMAT,
	KEY_LOCATION, /* Gallery reads it too, by its number */
	KEY_VIDEO_PREVIEW,
	KEY_EXPOSURE,
	KEY_FLASH,
	ROW_HELP, /* a row, not a setting */
};

/* The most still sizes fw89_camera_size() lists on a phone. Default: the stock's largest still (its
   own default was not found). */
#define CAMERA_SIZE_ROWS 4
static const struct fw89_setting keys[] = {
        {KEY_SIZE, FW89_SETTING_INT, "size", 0, CAMERA_SIZE_ROWS - 1, 0, 0, NULL},
        {KEY_QUALITY, FW89_SETTING_INT, "quality", 0, 2, 1, 0, NULL},
        {KEY_FORMAT, FW89_SETTING_INT, "format", 0, 1, FW89_CAMERA_JPEG, 0, NULL},
        {KEY_VIDEO_SIZE, FW89_SETTING_INT, "video_size", 0, 1, 0, 0, NULL},
        {KEY_VIDEO, FW89_SETTING_INT, "video", 0, 1, 0, 0, NULL},
        {KEY_VIDEO_FORMAT, FW89_SETTING_INT, "video_format", 0, 1, 0, 0, NULL},
        {KEY_LOCATION, FW89_SETTING_STRING, "location", 0, 0, 0, CAMERA_LOCATION_SIZE, ""},
        {KEY_VIDEO_PREVIEW, FW89_SETTING_INT, "video_preview", 0, 3, 1, 0, NULL},
        {KEY_EXPOSURE, FW89_SETTING_INT, "exposure", -FW89_CAMERA_EXPOSURE_MAX,
                FW89_CAMERA_EXPOSURE_MAX, 0, 0, NULL},
        {KEY_FLASH, FW89_SETTING_INT, "flash", FW89_CAMERA_FLASH_OFF, FW89_CAMERA_FLASH_AUTO,
                FW89_CAMERA_FLASH_AUTO, 0, NULL},
};
static const struct fw89_settings_definition def = {"camera", 1, keys, sizeof(keys) / sizeof(keys[0])};

static const unsigned qualities[] = {60, 80, 92};
static const char *const quality_names[] = {"camera.low", "camera.normal", "camera.high"};
static const char *const format_names[] = {"camera.jpeg", "camera.bmp"};
static const char *const video_format_names[] = {"camera.mp4", "camera.avi"};
/* Every 1 << i pictures. */
static const char *const video_preview_names[] = {
        "camera.every", "camera.every_2", "camera.every_4", "camera.every_8"};
static const char *const flash_names[] = {[FW89_CAMERA_FLASH_OFF] = "camera.flash_off",
        [FW89_CAMERA_FLASH_ON] = "camera.flash_on",
        [FW89_CAMERA_FLASH_AUTO] = "camera.flash_auto"};
/* Beside a label there is less room than in a list of choices. */
static const char *const format_short[] = {"camera.jpeg", "camera.bmp_short"};
static const char *const video_format_short[] = {"camera.mp4_short", "camera.avi_short"};
static const char *const video_preview_short[] = {"camera.every_short", "camera.every_2_short",
        "camera.every_4_short", "camera.every_8_short"};

#define ROWS 7 /* of one list, at most */

struct prefs_screen {
	fw89_settings *st;
	enum key editing;
	enum key rows[ROWS]; /* the rows shown */
	unsigned count;
	bool video, flash;
	void (*pressed)(void *ctx);
	void (*closed)(void *ctx);
	void *ctx;
};

static struct prefs_screen screen;

fw89_settings *camera_prefs_open(void) {
	fw89_settings *st;
	fw89_settings_open(&def, &st);
	return st;
}

/* A setting's highest value on this phone. */
static int most(enum key k) {
	unsigned w, h, count = 0;
	if (k != KEY_SIZE)
		return (int)keys[k - 1].max;
	while (count < CAMERA_SIZE_ROWS && !fw89_camera_size(count, &w, &h))
		count++;
	return count ? (int)count - 1 : 0;
}

static bool makes_bmp(void) {
	return fw89_camera_shoot(0, 0, FW89_CAMERA_FLASH_OFF, FW89_CAMERA_BMP, 80, -1) != -ENOTSUP;
}

static int get(fw89_settings *st, enum key k) {
	int32_t v = keys[k - 1].default_value;
	if (st)
		fw89_settings_get_int(st, k, &v);
	return (int)(v < keys[k - 1].min || v > most(k) ? keys[k - 1].default_value : v);
}

void camera_prefs_get(fw89_settings *st, struct camera_prefs *p) {
	p->size = (unsigned)get(st, KEY_SIZE);
	p->quality = qualities[get(st, KEY_QUALITY)];
	p->format = makes_bmp() ? (unsigned)get(st, KEY_FORMAT) : FW89_CAMERA_JPEG;
	p->video_size = (unsigned)get(st, KEY_VIDEO_SIZE);
	p->video_format = (unsigned)get(st, KEY_VIDEO_FORMAT);
	p->video_preview = 1u << get(st, KEY_VIDEO_PREVIEW);
	p->video = get(st, KEY_VIDEO) != 0;
	p->exposure = get(st, KEY_EXPOSURE);
	p->flash = (enum fw89_camera_flash)get(st, KEY_FLASH);
	p->location[0] = '\0';
	if (st)
		fw89_settings_get_string(st, KEY_LOCATION, p->location, sizeof(p->location));
}

static void set(fw89_settings *st, enum key k, int value) {
	if (st)
		fw89_settings_set_int(st, k, value);
}

void camera_prefs_set_video(fw89_settings *st, bool video) {
	set(st, KEY_VIDEO, video);
}

void camera_prefs_set_exposure(fw89_settings *st, int level) {
	set(st, KEY_EXPOSURE, level);
}

void camera_prefs_set_flash(fw89_settings *st, enum fw89_camera_flash flash) {
	set(st, KEY_FLASH, (int)flash);
}

static const char *size_name(unsigned i, bool in_full, char *buf, size_t len) {
	unsigned w = 0, h = 0;
	fw89_camera_size(i, &w, &h);
	if (in_full && h > w)
		snprintf(buf, len, "%u×%u %s", w, h, fw89_tr("camera.wallpaper"));
	else
		snprintf(buf, len, "%u×%u", w, h);
	return buf;
}

/* A setting's choices are its values in order, the exposure's from the brightest. */
static unsigned choices(enum key k) {
	return (unsigned)(most(k) - (int)keys[k - 1].min) + 1;
}

static int value_of(enum key k, unsigned choice) {
	return k == KEY_EXPOSURE ? (int)keys[k - 1].max - (int)choice : (int)choice;
}

static unsigned chosen(enum key k) {
	int value = get(screen.st, k);
	return (unsigned)(k == KEY_EXPOSURE ? keys[k - 1].max - value : value);
}

/* in_full: on the page of the choices. */
static const char *choice_name(enum key k, unsigned i, bool in_full, char *buf, size_t len) {
	unsigned w = 0, h = 0;
	switch (k) {
		case KEY_SIZE:
			return size_name(i, in_full, buf, len);
		case KEY_VIDEO_SIZE:
			fw89_camera_video_size(i, &w, &h);
			snprintf(buf, len, "%u×%u", w, h);
			return buf;
		case KEY_EXPOSURE:
			return camera_exposure_name(value_of(k, i), buf, len);
		case KEY_QUALITY:
			return fw89_tr(quality_names[i]);
		case KEY_FLASH:
			return fw89_tr(flash_names[i]);
		case KEY_VIDEO_FORMAT:
			return fw89_tr((in_full ? video_format_names : video_format_short)[i]);
		case KEY_VIDEO_PREVIEW:
			return fw89_tr((in_full ? video_preview_names : video_preview_short)[i]);
		default:
			return fw89_tr((in_full ? format_names : format_short)[i]);
	}
}

static const char *const titles[] = {[KEY_SIZE] = "camera.resolution",
        [KEY_QUALITY] = "camera.quality",
        [KEY_FORMAT] = "camera.format",
        [KEY_VIDEO_SIZE] = "camera.video_size",
        [KEY_VIDEO_FORMAT] = "camera.video_format",
        [KEY_VIDEO_PREVIEW] = "camera.video_preview",
        [KEY_EXPOSURE] = "camera.exposure",
        [KEY_FLASH] = "camera.flash",
        [KEY_LOCATION] = "camera.location",
        [ROW_HELP] = "camera.help"};

bool camera_prefs_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	(void)k;
	screen.pressed(screen.ctx);
	return false;
}

/* --- Save location -------------------------------------------------------------------------- */

static bool location_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)ctx;
	if (screen.st && fw89_settings_set_string(screen.st, KEY_LOCATION, path ? path : "")) {
		fw89_error_show(fw89_tr("camera.location_failed"));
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
		snprintf(start, sizeof(start), "%s/%s",
		        status.card == FW89_CARD_MOUNTED ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE,
		        screen.video ? "Videos" : "Pictures");
	struct fw89_folder_picker def = {.title = fw89_tr("camera.location"),
	        .start_folder = start,
	        .default_label = fw89_tr("camera.default_location"),
	        .default_subtitle = fw89_tr("camera.location_default"),
	        .can_create_folder = true,
	        .chosen = location_chosen};
	fw89_folder_picker_push(fw89_screen_app(s), &def, NULL);
}

static const char *location_name(char *buf, size_t len) {
	char at[CAMERA_LOCATION_SIZE] = "";
	if (screen.st)
		fw89_settings_get_string(screen.st, KEY_LOCATION, at, sizeof(at));
	if (!at[0])
		return fw89_tr("camera.default_location");
	fw89_folder_display(buf, len, at);
	return buf;
}

/* --- One setting's choices ------------------------------------------------------------------ */

static void choice_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char label[48];
	(void)s;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = chosen(screen.editing) == i;
	r->label = choice_name(screen.editing, i, true, label, sizeof(label));
}

static void choice_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr(titles[screen.editing]));
	fw89_screen_set_list(s, choices(screen.editing), FW89_ROW_SINGLE, choice_row, chosen(screen.editing));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void choice_activate(fw89_screen *s, unsigned row) {
	set(screen.st, screen.editing, value_of(screen.editing, row));
	fw89_screen_pop(s);
}

static const struct fw89_screen_definition choice_def = {
        .id = "choice", .build = choice_build, .key = camera_prefs_key, .row_chosen = choice_activate};

/* --- The settings list ---------------------------------------------------------------------- */

static void prefs_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char value[ROWS][CAMERA_LOCATION_SIZE];
	(void)s;
	enum key k = screen.rows[i];
	r->label = fw89_tr(titles[k]);
	r->kind = FW89_ROW_SINGLE;
	r->tail = FW89_ROW_TAIL_VALUE;
	if (k == ROW_HELP) {
		r->tail = FW89_ROW_TAIL_ARROW;
	} else if (k != KEY_LOCATION) {
		r->value = choice_name(k, chosen(k), false, value[i], sizeof(value[i]));
	} else {
		const char *name = location_name(value[i], sizeof(value[i]));
		if (name != value[i]) {
			r->value = name;
			return;
		}
		/* A path: on a line of its own, ending in an ellipsis when long. */
		r->kind = FW89_ROW_DOUBLE;
		r->second_line_scrolls = true;
		r->second_line = name;
		r->tail = FW89_ROW_TAIL_ARROW;
	}
}

static void prefs_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr(screen.video ? "camera.video_settings" : "camera.photo_settings"));
	fw89_screen_set_list(s, screen.count, FW89_ROW_MIXED, prefs_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void prefs_activate(fw89_screen *s, unsigned row) {
	if (row >= screen.count)
		return;
	screen.editing = screen.rows[row];
	if (screen.editing == KEY_LOCATION)
		location_pick(s);
	else if (screen.editing == ROW_HELP)
		camera_help_push(fw89_screen_app(s), screen.flash);
	else
		fw89_screen_push(fw89_screen_app(s), &choice_def, NULL);
}

static void prefs_destroy(fw89_screen *s) {
	(void)s;
	if (screen.closed)
		screen.closed(screen.ctx);
}

static const struct fw89_screen_definition prefs_def = {.id = "settings",
        .build = prefs_build,
        .key = camera_prefs_key,
        .row_chosen = prefs_activate,
        .destroy = prefs_destroy};

void camera_prefs_push(fw89_app *app, fw89_settings *st, bool video, bool flash,
        void (*pressed)(void *ctx), void (*closed)(void *ctx), void *ctx) {
	static const enum key photo[] = {
	        KEY_SIZE, KEY_QUALITY, KEY_FORMAT, KEY_EXPOSURE, KEY_FLASH, KEY_LOCATION, ROW_HELP};
	static const enum key videos[] = {KEY_VIDEO_SIZE, KEY_VIDEO_FORMAT, KEY_VIDEO_PREVIEW,
	        KEY_EXPOSURE, KEY_LOCATION, ROW_HELP};
	_Static_assert(sizeof(photo) / sizeof(photo[0]) <= ROWS, "photo rows");
	_Static_assert(sizeof(videos) / sizeof(videos[0]) <= ROWS, "video rows");
	screen = (struct prefs_screen){
	        .st = st, .video = video, .flash = flash, .pressed = pressed, .closed = closed, .ctx = ctx};
	const enum key *rows = video ? videos : photo;
	unsigned count = video ? sizeof(videos) / sizeof(videos[0]) : sizeof(photo) / sizeof(photo[0]);
	for (unsigned i = 0; i < count; i++)
		if ((rows[i] != KEY_FLASH || flash) && (rows[i] != KEY_FORMAT || makes_bmp()))
			screen.rows[screen.count++] = rows[i];
	fw89_screen_push(app, &prefs_def, NULL);
}
