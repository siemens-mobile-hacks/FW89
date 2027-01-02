/* SPDX-License-Identifier: MIT */
/* The Camera's settings on phones with other cameras: only the still sizes and formats the phone's
   camera has, also when a saved setting names another. */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "prefs.c"

static unsigned sizes, rows, picked;
static bool bmp;
static int32_t saved[16];
static fw89_row_callback row_of;

int fw89_camera_size(unsigned index, unsigned *width, unsigned *height) {
	*width = 1280u >> index;
	*height = 1024u >> index;
	return index < sizes ? 0 : -EINVAL;
}
int fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height) {
	*width = 176;
	*height = 144;
	return index < 2 ? 0 : -EINVAL;
}
int fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd) {
	CHECK(!index && !zoom && !flash && format == FW89_CAMERA_BMP && quality && fd < 0);
	return bmp ? -EBADF : -ENOTSUP;
}

int fw89_settings_open(const struct fw89_settings_definition *d, fw89_settings **out) {
	for (unsigned i = 0; i < d->count; i++)
		saved[d->settings[i].id] = d->settings[i].default_value;
	*out = (fw89_settings *)saved;
	return *out ? 0 : -1;
}
int fw89_settings_get_int(fw89_settings *st, uint16_t id, int32_t *out) {
	*out = ((int32_t *)st)[id];
	return 0;
}
int fw89_settings_set_int(fw89_settings *st, uint16_t id, int32_t value) {
	((int32_t *)st)[id] = value;
	return 0;
}
int fw89_settings_get_string(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	(void)st;
	(void)id;
	if (len)
		buf[0] = 0;
	return 0;
}
int fw89_settings_set_string(fw89_settings *st, uint16_t id, const char *value) {
	(void)st;
	(void)id;
	(void)value;
	return 0;
}

const char *fw89_tr(const char *key) {
	return key;
}
void fw89_error_show(const char *text) {
	(void)text;
}
void fw89_status_get(struct fw89_status *s) {
	memset(s, 0, sizeof(*s));
}
void fw89_folder_display(char *buf, size_t len, const char *path) {
	snprintf(buf, len, "%s", path);
}
fw89_screen *fw89_folder_picker_push(fw89_app *app, const struct fw89_folder_picker *d, void *ctx) {
	(void)app;
	(void)d;
	(void)ctx;
	return NULL;
}
const char *camera_exposure_name(int level, char *buf, size_t len) {
	snprintf(buf, len, "%d", level);
	return buf;
}
void camera_help_push(fw89_app *app, bool flash) {
	(void)app;
	(void)flash;
}
void fw89_screen_set_title(fw89_screen *s, const char *text) {
	(void)s;
	(void)text;
}
void fw89_screen_set_softkeys(fw89_screen *s, const char *left, uint16_t center, const char *right) {
	(void)s;
	(void)left;
	(void)center;
	(void)right;
}
void fw89_screen_set_list(fw89_screen *s, unsigned count, enum fw89_row_kind kind, fw89_row_callback row, unsigned selected) {
	(void)s;
	(void)kind;
	rows = count;
	row_of = row;
	picked = selected;
}
fw89_app *fw89_screen_app(fw89_screen *s) {
	return (fw89_app *)s;
}
fw89_screen *fw89_screen_push(fw89_app *app, const struct fw89_screen_definition *d, void *arg) {
	(void)arg;
	d->build((fw89_screen *)app);
	return (fw89_screen *)app;
}
void fw89_screen_pop(fw89_screen *s) {
	(void)s;
}

static bool lists(const char *label) {
	for (unsigned i = 0; i < rows; i++) {
		struct fw89_row r = {0};
		row_of(NULL, i, &r);
		if (!strcmp(r.label, label))
			return true;
	}
	return false;
}

static void phone(unsigned count, bool has_bmp) {
	struct camera_prefs p;
	sizes = count;
	bmp = has_bmp;
	fw89_settings *st = camera_prefs_open();
	saved[KEY_SIZE] = 3;
	saved[KEY_FORMAT] = FW89_CAMERA_BMP;
	camera_prefs_get(st, &p);
	CHECK(p.size == (count > 3 ? 3 : 0));
	CHECK(p.format == (has_bmp ? FW89_CAMERA_BMP : FW89_CAMERA_JPEG));

	camera_prefs_push(NULL, st, false, true, NULL, NULL, NULL);
	CHECK(rows == (has_bmp ? 7 : 6) && lists("camera.format") == has_bmp);
	CHECK(lists("camera.resolution") && lists("camera.flash") && lists("camera.help"));
	prefs_activate(NULL, 0);
	CHECK(rows == count && picked == p.size);
	choice_activate(NULL, count - 1);
	camera_prefs_get(st, &p);
	CHECK(p.size == count - 1);

	camera_prefs_push(NULL, st, true, true, NULL, NULL, NULL);
	CHECK(rows == 6 && !lists("camera.format"));
}

int main(void) {
	phone(4, true);  /* EL71 */
	phone(4, false); /* S65 */
	phone(3, false); /* C65: CIF */
	return check_result("camera_prefs");
}
