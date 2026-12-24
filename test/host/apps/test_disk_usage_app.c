/* SPDX-License-Identifier: MIT */
/*
 * Disk usage (apps/disk_usage/disk_usage.c, included). As on the phone, a screen pushed behind
 * another app is not built until its app is in front again.
 *
 *   test_disk_usage_app WORKDIR
 */
#include "sdk_stand_in.h"

#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

static bool front = true, card_there = true;
static fw89_event_fn card_event;

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
	out->card = card_there ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
}
int fw89_subscribe(fw89_app *app, unsigned mask, fw89_event_fn fn, void *ctx) {
	(void)app;
	(void)mask;
	(void)ctx;
	card_event = fn;
	return 1;
}
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	(void)unit;
	*avail = 1 << 20;
	*total = 2 << 20;
	return true;
}
bool fw89_has_card_slot(void) {
	return true;
}
const char *fw89_path_name(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}
const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	snprintf(buf, len, "%ld %s", n, key);
	return buf;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%llu B", (unsigned long long)bytes);
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_progress_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	(void)cancelled;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s;
	(void)item;
	(void)counts;
	(void)percent;
	(void)bytes;
}
void fw89_progress_close(fw89_screen *s) {
	(void)s;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}

static fw89_screen *push(fw89_app *a, const struct fw89_screen_def *def, void *ctx) {
	if (front)
		return fw89_screen_push(a, def, ctx);
	fw89_screen *s = calloc(1, sizeof(*s));
	if (!s)
		abort();
	*s = (fw89_screen){.app = a, .below = a->top, .def = def, .ctx = ctx};
	a->top = s;
	return s;
}
static void rebuild(fw89_screen *s) {
	if (front)
		fw89_screen_rebuild(s);
}

#define fw89_screen_push    push
#define fw89_screen_rebuild rebuild
/* An ordinary user can't have a real-time thread. */
#define pthread_attr_setinheritsched(attr, how) ((void)(attr))
#undef FW89_DIR_CARD
#define FW89_DIR_CARD "card"
#include "../../../apps/disk_usage/disk_usage.c"

static void card(bool in) {
	struct fw89_event ev = {.type = FW89_EV_CARD};
	card_there = in;
	ev.u.card.state = in ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
	card_event(&ev, NULL);
}

static void read_card(void) {
	the_app.top->def->activate(the_app.top, 1);
	CHECK(g.scanning);
	for (int i = 0; i < 1000 && g.scanning; i++) {
		usleep(5000);
		fire_timers();
	}
	CHECK(!g.scanning);
}

static bool at(const char *id) {
	return !strcmp(the_app.top->def->id, id);
}

static void test_card_goes(bool behind) {
	CHECK(fw89_app_disk_usage.create(&the_app) == 0);
	front = !behind;
	read_card();
	CHECK(at("folder"));
	card(false);
	CHECK(at("drives"));
	front = true;
	fw89_screen_rebuild(the_app.top);
	card(true);
	read_card();
	CHECK(at("folder") && the_app.top->rows == 2);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
}

static void test_share(void) {
	static const struct {
		uint64_t size, all;
		const char *want;
	} v[] = {{0, 1000, "0 B · 0 %"}, {1, 1000000, "1 B · <1 %"}, {9, 1000, "9 B · <1 %"},
	        {10, 1000, "10 B · 1 %"}, {1000, 1000, "1000 B · 100 %"}, {0, 0, "0 B · 0 %"}};
	for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		char buf[48];
		struct fw89_row r = {0};
		share(buf, sizeof(buf), v[i].size, v[i].all, &r);
		CHECK(!strcmp(buf, v[i].want));
	}
}

static void file(const char *path, off_t size) {
	FILE *f = fopen(path, "w");
	CHECK(f && ftruncate(fileno(f), size) == 0);
	if (f)
		fclose(f);
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	mkdir(argv[1], 0755);
	if (chdir(argv[1]) != 0)
		return 2;
	mkdir("card", 0755);
	mkdir("card/Music", 0755);
	file("card/Music/a.wav", 200000);
	file("card/b.dat", 500000);
	test_card_goes(false);
	test_card_goes(true);
	test_share();
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
