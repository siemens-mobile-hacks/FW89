/* SPDX-License-Identifier: MIT */
/*
 * The Apps list (apps/apps/apps.c and packages.c, included) while a store job refuses to list the
 * packages: it keeps what it showed, or says why it shows none, and is built again afterwards.
 *
 *   test_apps_app
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in.h"

#include <fw89/system/program.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>

static bool job;
static int npackages = 2, removals;

bool fw89_store_running(void) {
	return job;
}
int fw89_store_item(int index, struct fw89_store_item *out) {
	static const char *const names[] = {"alarm", "notes", "spin"};
	if (job || index < 0 || index >= npackages)
		return -ENOENT;
	*out = (struct fw89_store_item){.name = names[index],
	        .title = names[index],
	        .kind = FW89_MODULE_UI,
	        .state = FW89_STORE_READY,
	        .icon = FW89_ICON_NONE};
	return 0;
}
int fw89_store_packages(struct fw89_store_package **out) {
	*out = NULL;
	if (job || !npackages)
		return 0;
	*out = calloc((size_t)npackages, sizeof(**out));
	if (!*out)
		abort();
	return npackages;
}
int fw89_store_package(const char *name, struct fw89_store_package *out) {
	if (job)
		return -ENOENT;
	memset(out, 0, sizeof(*out));
	snprintf(out->name, sizeof(out->name), "%s", name);
	snprintf(out->title, sizeof(out->title), "%s", name);
	out->parts = 1;
	return 0;
}
int fw89_store_find(const char *name) {
	(void)name;
	return -1;
}
int fw89_store_requires(
        int index, unsigned n, char *name, size_t len, char *min, size_t min_len) {
	(void)index;
	(void)n;
	(void)name;
	(void)len;
	(void)min;
	(void)min_len;
	return 0;
}
bool fw89_store_available(void) {
	return true;
}
bool fw89_store_unused(const struct fw89_store_package *p) {
	(void)p;
	return false;
}
unsigned fw89_store_users(const char *what, char *buf, size_t len) {
	(void)what;
	(void)buf;
	(void)len;
	return 0;
}
unsigned fw89_store_uninstall_text(const char *what, char *text, size_t len) {
	(void)what;
	snprintf(text, len, "text");
	return 0;
}
const char *fw89_store_titled(
        const char *title, const char *name, const char *said, char *buf, size_t len) {
	(void)title;
	(void)name;
	(void)said;
	(void)len;
	return buf;
}
int fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	(void)s;
	(void)kind;
	(void)arg;
	(void)done;
	removals++;
	return 0;
}
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	(void)d;
	removals++;
}

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	(void)mask;
	(void)fn;
	(void)ctx;
	return 1;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_keep_focus_on_row(fw89_screen *s, unsigned index) {
	(void)s;
	(void)index;
}
int fw89_name_compare(const char *a, const char *b) {
	return strcmp(a, b);
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%llu B", (unsigned long long)bytes);
}
const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	snprintf(buf, len, "%ld %s", n, key);
	return buf;
}
void fw89_folder_display(char *buf, size_t len, const char *path) {
	snprintf(buf, len, "%s", path);
}
const char *fw89_device_model(void) {
	return "EL71";
}
const char *fw89_build_commit(void) {
	return "0000000";
}
int fw89_camera_size(unsigned i, unsigned *w, unsigned *h) {
	(void)i;
	(void)w;
	(void)h;
	return 0;
}
uint16_t fw89_theme_color(enum fw89_color color) {
	(void)color;
	return 0;
}
int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 24;
}
uint32_t fw89_uptime_ms(void) {
	return 0;
}
const struct fw89_app_definition *fw89_app_at(unsigned i) {
	(void)i;
	return NULL;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}
int fw89_app_start_from_file(const char *path, const char *arg, char *why, size_t len) {
	(void)path;
	(void)arg;
	(void)why;
	(void)len;
	return 0;
}

bool jars_get(struct jars *l) {
	(void)l;
	return true;
}
void jars_put(struct jars *l) {
	(void)l;
}
bool jars_newer(const struct jars *l) {
	(void)l;
	return true;
}
void jars_at(const struct jars *l, unsigned i, struct java_jar *out) {
	(void)l;
	(void)i;
	memset(out, 0, sizeof(*out));
}
const char *jars_path(const struct jars *l, unsigned i) {
	(void)l;
	(void)i;
	return "/data/Java/a.jar";
}
const char *jars_title(const struct jars *l, unsigned i, char name[FW89_JAVA_NAME_MAX + 1]) {
	(void)l;
	(void)i;
	(void)name;
	return "a";
}
void jars_open(void) {
}
bool jars_wait(unsigned ms) {
	(void)ms;
	return true;
}
bool java_running(char *path, size_t len) {
	(void)path;
	(void)len;
	return false;
}

#include "../../../apps/apps/apps.h"
#include "../../../apps/apps/icon.h"

struct icons *icons_new(fw89_app *app, unsigned box, uint32_t bg) {
	(void)app;
	(void)box;
	(void)bg;
	return NULL;
}
void icons_free(struct icons *c) {
	(void)c;
}
void icons_set_screen(struct icons *c, fw89_screen *s) {
	(void)c;
	(void)s;
}
void icons_row(struct icons *c, const char *path, uint32_t stamp, struct fw89_row *row) {
	(void)c;
	(void)path;
	(void)stamp;
	(void)row;
}
void icons_again(struct icons *c) {
	(void)c;
}
void java_show(fw89_app *app, const struct java_jar *jar) {
	(void)app;
	(void)jar;
}
void java_uninstall(fw89_screen *s, const struct java_jar *jar, gone_fn gone) {
	(void)s;
	(void)jar;
	(void)gone;
}
bool java_removing(void) {
	return false;
}
void java_stop(void) {
}
void java_options_show(fw89_app *app, const struct java_jar *jar) {
	(void)app;
	(void)jar;
}

#include "../../../apps/apps/apps.c"
#define g            package_g
#define info_build   package_info_build
#include "../../../apps/apps/packages.c"
#undef g

static void close_apps(void) {
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
		CHECK(!timers[i]);
	fw89_app_apps.destroy(&the_app);
}

/* A job begins and ends with the screen that is open: it had ROWS before and has MORE after. */
static void job_passes(unsigned rows, unsigned more) {
	CHECK(the_app.top->rows == rows);
	job = true;
	fw89_screen_rebuild(the_app.top);
	CHECK(the_app.top->rows == rows && !the_app.top->empty);
	fire_timers();
	CHECK(the_app.top->rows == rows);
	npackages++;
	job = false;
	fire_timers();
	CHECK(the_app.top->rows == more && !waiting);
	npackages--;
}

/* Opened during a job. */
static void job_first(unsigned rows) {
	CHECK(the_app.top->empty && !strcmp(empty_line, "store.busy"));
	job = false;
	fire_timers();
	CHECK(the_app.top->rows == rows && !the_app.top->empty);
}

/* An unusable package names what it misses, unless nothing is: then it is for other firmware. */
static void unusable(void) {
	char buf[96];
	CHECK(!strcmp(package_state(FW89_STORE_REBUILD, "foo", buf, sizeof(buf)), "apps.rebuild foo"));
	CHECK(!strcmp(package_state(FW89_STORE_REBUILD, "", buf, sizeof(buf)), "apps.other_firmware"));
	CHECK(!strcmp(package_state(FW89_STORE_STALE, "150 KB", buf, sizeof(buf)), "apps.stale 150 KB"));
}

int main(void) {
	unusable();
	CHECK(!fw89_app_apps.create(&the_app));
	job_passes(2, 3);
	fw89_screen_rebuild(the_app.top);
	push_packages(&the_app);
	job_passes(2, 3);
	close_apps();

	job = true;
	CHECK(!fw89_app_apps.create(&the_app));
	job_first(2);
	job = true;
	push_packages(&the_app);
	job_first(2);
	fw89_screen_pop(the_app.top);

	package_show(&the_app, "alarm");
	const unsigned rows = the_app.top->rows;
	CHECK(rows);
	job = true;
	fw89_screen_rebuild(the_app.top);
	CHECK(the_app.top->rows == rows);
	package_uninstall(the_app.top, "alarm", NULL);
	CHECK(!removals && !strcmp(last_error, "store.busy"));
	fw89_screen_pop(the_app.top);
	package_show(&the_app, "alarm");
	job_first(rows);
	close_apps();

	npackages = 0;
	CHECK(!fw89_app_apps.create(&the_app));
	CHECK(the_app.top->empty && !strcmp(empty_line, "apps.none"));
	close_apps();
	return failures != 0;
}
