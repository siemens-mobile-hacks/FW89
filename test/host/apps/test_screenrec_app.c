/* SPDX-License-Identifier: MIT */
/*
 * What the screen recorder says when a recording can't start, and its open list of recordings
 * (apps/screenrec/screenrec.c, included).
 *
 *   test_screenrec_app WORKDIR
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/clock.h>
#include "sdk_stand_in.h"

#include <unistd.h>

#include <fw89/system/screenrec.h>

static struct fw89_status phone = {.battery = 80, .card = FW89_CARD_MOUNTED};
static struct fw89_call_status call;
static fw89_event_callback on_ev;
static unsigned focus;
static uint32_t now_ms;
static int start_error, starts;
static int32_t prefs[9];

void fw89_status_get(struct fw89_status *out) {
	*out = phone;
}
int fw89_call_get_status(struct fw89_call_status *out) {
	*out = call;
	return 0;
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	(void)mask;
	(void)ctx;
	on_ev = fn;
	return 1;
}
static uint64_t space = 64 << 20;
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	(void)unit;
	*avail = *total = space;
	return true;
}
const char *fw89_path_extension(const char *path) {
	const char *s = strrchr(path, '.');
	return s ? s + 1 : "";
}
const char *fw89_path_file_name(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}
int fw89_path_join(const char *dir, const char *name, char *out, size_t size) {
	return (size_t)snprintf(out, size, "%s/%s", dir, name) < size ? 0 : -ENAMETOOLONG;
}
int fw89_format_date_time(uint32_t when, char *buf, size_t len) {
	(void)when;
	snprintf(buf, len, "-");
	return 0;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}
int fw89_file_open_in_app(const char *path) {
	(void)path;
	return 0;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}
int fw89_theme_size(enum fw89_size size) {
	return size == FW89_SIZE_SCREEN_H ? 176 : 132;
}
void fw89_app_set_switcher_name(fw89_app *app, const char *label) {
	(void)app;
	(void)label;
}
void fw89_app_set_keep_running(fw89_app *app, bool on) {
	(void)app;
	(void)on;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return focus;
}
void fw89_list_refresh_visible_rows(fw89_screen *s) {
	(void)s;
}
uint32_t fw89_uptime_ms(void) {
	return now_ms;
}
int fw89_media_rescan(void) {
	return 0;
}
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	for (unsigned i = 0; i < def->count; i++)
		prefs[def->settings[i].id] = def->settings[i].default_value;
	*out = (fw89_settings *)prefs;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
int fw89_settings_get_int(fw89_settings *st, uint16_t id, int32_t *out) {
	(void)st;
	*out = prefs[id];
	return 0;
}
int fw89_settings_set_int(fw89_settings *st, uint16_t id, int32_t value) {
	(void)st;
	prefs[id] = value;
	return 0;
}
int fw89_screenrec_start(const struct fw89_screenrec_config *cfg, int fd) {
	(void)cfg;
	(void)fd;
	starts++;
	return start_error;
}
int fw89_screenrec_stop(struct fw89_screenrec_stats *stats) {
	stats->pictures = 1;
	return 0;
}
int fw89_screenrec_poll(
        bool paused, unsigned indicator, bool keys, struct fw89_screenrec_stats *stats) {
	(void)paused;
	(void)indicator;
	(void)keys;
	stats->pictures = 1;
	return 0;
}
void fw89_screenrec_hide(void) {
}
bool fw89_screenrec_shortcut(void) {
	return true;
}

void fw89_list_keep_focus_on_row(fw89_screen *s, unsigned row) {
	(void)s;
	focus = row;
}

/* The phone's list takes the first focus only when it is new. */
static void list(fw89_screen *s, unsigned count, int kind, fw89_row_callback row, unsigned first) {
	fw89_screen_set_list(s, count, kind, row, first);
	if (focus >= count)
		focus = count - 1;
}
#define fw89_screen_set_list list
/* The app runs on: its first screen stays behind the one in front. */
#define fw89_screen_pop(s) ((void)(s))
#undef FW89_FOLDER_CARD
#undef FW89_FOLDER_PHONE
#define FW89_FOLDER_CARD "card"
#define FW89_FOLDER_PHONE "data"

#include "../../../apps/screenrec/screenrec.c"
#undef fw89_screen_pop

/* From the app's first row. Says at once, without the countdown. */
static void refused(const char *says) {
	last_error[0] = '\0';
	starts = 0;
	main_def.row_chosen(g.main, 0);
	CHECK(!g.tick && !starts && !strcmp(last_error, says));
}

/* What only the start itself finds out, after the countdown. */
static void fails(int err, const char *says) {
	last_error[0] = '\0';
	start_error = err;
	shortcut(&the_app, "toggle");
	CHECK(!g.tick && !strcmp(last_error, says));
	start_error = 0;
}

static void test_reasons(void) {
	phone.battery = 10;
	refused("screenrec.battery");
	phone.battery = 80;
	phone.card = FW89_CARD_NONE;
	prefs[STORAGE] = 2;
	refused("screenrec.no_card");
	prefs[STORAGE] = 0;
	phone.card = FW89_CARD_MOUNTED;
	space = 1000;
	refused("recorder.no_space");
	space = 64 << 20;
	call.state = FW89_CALL_ACTIVE;
	refused("recorder.busy");
	call.state = FW89_CALL_NONE;
	fails(-EALREADY, "screenrec.camera");
	fails(-EBUSY, "recorder.busy");
	fails(-EIO, "screenrec.failed");

	/* During the countdown. */
	last_error[0] = '\0';
	start(false);
	CHECK(g.tick && g.fd < 0);
	const struct fw89_event ev = {.type = FW89_EVENT_CALL, .data.call.state = FW89_CALL_INCOMING};
	on_ev(&ev, NULL);
	CHECK(!g.tick && !strcmp(last_error, "recorder.busy"));
}

static const char *label(unsigned i) {
	struct fw89_row r = {0};
	g.clips->row(g.clips, i, &r);
	return r.label;
}

/* The list is open while recordings start and stop from the switcher. */
static void test_open_list(void) {
	main_def.row_chosen(g.main, 1);
	CHECK(g.clips && g.clips->empty);
	for (unsigned i = 1; i <= 3; i++) {
		char was[32] = "";
		if (i > 1)
			snprintf(was, sizeof(was), "%s", label(focus));
		shortcut(&the_app, "toggle");
		CHECK(g.fd >= 0);
		/* The switcher covers the list, which is built when the app is back. */
		the_app.top = g.main;
		shortcut(&the_app, "toggle");
		the_app.top = g.clips;
		resume(&the_app);
		fw89_screen_rebuild(g.clips);
		CHECK(!g.tick && !g.clips->empty && g.clips->rows == i);
		CHECK(i == 1 || !strcmp(label(focus), was));
	}
	CHECK(!strcmp(last_toast, "screenrec.saved"));
	fw89_screen_pop(g.clips);
	CHECK(!g.clips && !g.n);
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s/card' '%s/data'", argv[1], argv[1], argv[1]);
	if (system(cmd) || chdir(argv[1]))
		return 2;
	CHECK(create(&the_app) == 0);
	test_reasons();
	test_open_list();
	destroy(&the_app);
	if (failures)
		fprintf(stderr, "%d check(s) failed\n", failures);
	return failures != 0;
}
