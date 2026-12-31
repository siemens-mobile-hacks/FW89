/* SPDX-License-Identifier: MIT */
/* The drives of Files (apps/files/drives.c, included): what the apps area's row says. */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include "sdk_stand_in.h"

#include "../../../apps/files/drives.c"

static uint32_t store_free, store_total;
static int screen_w = 240;
static struct fw89_usb usb;
static const char *opened;
static unsigned focus;
static const int drives[] = {DRIVE_PHONE, DRIVE_APPS, DRIVE_CARD};

int fw89_theme_size(enum fw89_size which) {
	CHECK(which == FW89_SIZE_SCREEN_W);
	return screen_w;
}

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	if (bytes < 1024 * 1024)
		snprintf(buf, len, "%u KB", (unsigned)(bytes / 1024));
	else
		snprintf(buf, len, "%.1f MB", (double)bytes / (1024 * 1024));
}
static uint8_t card = FW89_CARD_NONE;
void fw89_status_get(struct fw89_status *st) {
	memset(st, 0, sizeof(*st));
	st->card = card;
}

void fw89_usb_get(struct fw89_usb *out) {
	*out = usb;
}

void fw89_store_space(uint32_t *free_bytes, uint32_t *total) {
	*free_bytes = store_free;
	*total = store_total;
}
bool files_drive_readonly(int drive) {
	return drive == DRIVE_APPS;
}
bool files_drive_ready(int drive) {
	return drive != DRIVE_CARD;
}
const char *files_drive_root(int drive) {
	return drive == DRIVE_APPS ? "/app" : "/data";
}
const char *files_drive_name(int drive) {
	return drive == DRIVE_APPS ? "Apps" : "Phone";
}
unsigned files_drives(int out[DRIVE_COUNT]) {
	memcpy(out, drives, sizeof(drives));
	return sizeof(drives) / sizeof(drives[0]);
}
bool files_space(int drive, uint64_t *avail, uint64_t *total, uint64_t *bsize) {
	(void)bsize;
	if (drive == DRIVE_CARD)
		return false;
	*avail = 250;
	*total = 1000;
	return drive != DRIVE_CARD;
}
void files_free_text(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u free", (unsigned)bytes);
}
const char *files_subst(
        char *buf, size_t len, const char *key, const char *name, const char *value) {
	(void)name;
	const bool narrow = !strcmp(key, "files.used_of_short");
	CHECK(narrow || !strcmp(key, "files.used_of"));
	snprintf(buf, len, "%s of {total}%s", value, narrow ? "" : " used");
	return buf;
}
void files_front(fw89_screen *s) {
	(void)s;
}
void files_screen_gone(fw89_screen *s) {
	(void)s;
}
void files_push_folder(fw89_app *app, const char *path) {
	(void)app;
	opened = path;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned i) {
	(void)s;
	focus = i;
}
struct files *files_of(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	(void)d;
	CHECK(false);
}
void fw89_app_close(fw89_app *app) {
	(void)app;
	CHECK(false);
}

static struct fw89_row row(unsigned i) {
	struct fw89_row r = {.icon = FW89_ICON_NONE, .usage_per_mille = -1};
	the_app.top->row(the_app.top, i, &r);
	return r;
}

int main(void) {
	static struct files files = {.app = &the_app};
	fw89_app_set_data(&the_app, &files);
	fw89_screen_push(&the_app, &files_drives_def, NULL);
	fw89_screen_rebuild(the_app.top);
	CHECK(the_app.top->rows == 3);
	CHECK(!strcmp(row(0).second_line, "250 free") && row(0).usage_per_mille == 750);

	/* "store: 40 modules, 14092 of 20480 KiB free" */
	store_free = 14092 * 1024;
	store_total = 20480 * 1024;
	CHECK(!strcmp(row(1).second_line, "6.2 of 20.0 MB used"));
	CHECK(row(1).usage_per_mille == 311);
	screen_w = 132;
	CHECK(!strcmp(row(1).second_line, "6.2 of 20.0 MB"));
	screen_w = 240;
	/* Units that differ both stay. */
	store_free = store_total - 300 * 1024;
	CHECK(!strcmp(row(1).second_line, "300 KB of 20.0 MB used"));
	CHECK(row(1).usage_per_mille == 14);

	/* Packages in memory in a RAM boot, or an install that runs: no area to measure. */
	store_free = store_total = 0;
	CHECK(!strcmp(row(1).second_line, "files.read_only") && row(1).usage_per_mille == -1);

	/* A drive's own number opens it, whatever its place in the list. */
	struct fw89_key key = {.type = FW89_KEY_PRESS, .code = FW89_KEY_CODE_3};
	CHECK(files_drives_def.key(the_app.top, &key));
	CHECK(focus == 1 && opened && !strcmp(opened, FILES_PACKAGES));
	key.code = FW89_KEY_CODE_1;
	opened = NULL;
	CHECK(!files_drives_def.key(the_app.top, &key) && !opened);

	/* The card's row: not in, in a PC's hands, unreadable. */
	CHECK(!strcmp(row(2).second_line, "files.not_inserted") && row(2).usage_per_mille == -1);
	usb = (struct fw89_usb){.disks = true, .phase = FW89_USB_CONNECTED};
	CHECK(!strcmp(row(2).second_line, "usb.card"));
	usb.phase = FW89_USB_OFF;
	CHECK(!strcmp(row(2).second_line, "files.not_inserted"));
	card = FW89_CARD_FAILED;
	CHECK(!strcmp(row(2).second_line, "files.card_failed"));
	screen_w = 132;
	CHECK(!strcmp(row(2).second_line, "files.card_failed_short"));
	puts(failures ? "test_files_drives: FAIL" : "test_files_drives: ok");
	return failures != 0;
}
