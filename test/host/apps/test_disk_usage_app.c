/* SPDX-License-Identifier: MIT */
/*
 * Disk usage (apps/disk_usage/disk_usage.c, included). As on the phone, a screen pushed behind
 * another app is not built until its app is in front again.
 *
 *   test_disk_usage_app WORKDIR
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include "sdk_stand_in.h"

#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static bool front = true, card_there = true, told;
static fw89_event_callback card_event;
static void (*cancelled)(fw89_screen *s); /* of the progress dialog */

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
	out->card = card_there ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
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
bool fw89_device_has_card_slot(void) {
	return true;
}
const char *fw89_card_missing(bool named, const char **hint) {
	(void)named, (void)hint;
	return card_there ? NULL : "missing";
}
void fw89_card_missing_show(void) {
	told = true;
}
const char *fw89_path_file_name(const char *path) {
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
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*stopped)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	cancelled = stopped;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s;
	(void)item;
	(void)counts;
	(void)percent;
	(void)bytes;
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
}
int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return 0;
}

static unsigned rescans;
int fw89_media_rescan(void) {
	rescans++;
	return 0;
}
static struct fw89_dialog asked;
static char asked_name[64], asked_meta[64];
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	asked = *d;
	snprintf(asked_name, sizeof(asked_name), "%s", d->subject);
	snprintf(asked_meta, sizeof(asked_meta), "%s", d->subject_info);
}

static fw89_screen *push(fw89_app *a, const struct fw89_screen_definition *def, void *ctx) {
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
/* A read of the drive that doesn't come back. */
static atomic_bool hold, held;
struct dirent *__real_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d) {
	while (hold) {
		held = true;
		usleep(1000);
	}
	return __real_readdir(d);
}

/* An ordinary user can't have a real-time thread. */
#define pthread_attr_setinheritsched(attr, how) ((void)(attr))
#undef FW89_FOLDER_CARD
#define FW89_FOLDER_CARD "card"
#include "../../../apps/disk_usage/disk_usage.c"

static void card(bool in) {
	struct fw89_event ev = {.type = FW89_EVENT_CARD};
	card_there = in;
	ev.data.card.state = in ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
	card_event(&ev, NULL);
}

static void read_card(void) {
	the_app.top->def->row_chosen(the_app.top, 1);
	CHECK(g.job);
	for (int i = 0; i < 1000 && g.job; i++) {
		usleep(5000);
		fire_timers();
	}
	CHECK(!g.job);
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
	struct fw89_row r = {0};
	drives_row(the_app.top, 1, &r);
	CHECK(r.dimmed && !strcmp(r.second_line, "missing"));
	told = false;
	the_app.top->def->row_chosen(the_app.top, 1);
	CHECK(told && at("drives"));
	card(true);
	read_card();
	CHECK(at("folder") && the_app.top->rows == 2);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
}

static void stuck(int sig) {
	(void)sig;
	static const char text[] = "FAIL: the UI waits for the scan\n";
	if (write(STDERR_FILENO, text, sizeof(text) - 1) > 0)
		_exit(1);
}

/* Starts reading the card and returns with the thread inside a read. */
static void read_held(void) {
	held = false;
	hold = true;
	the_app.top->def->row_chosen(the_app.top, 1);
	for (int i = 0; i < 1000 && !held; i++)
		usleep(5000);
	CHECK(held && g.job);
}

static unsigned threads(void) {
	unsigned n = 0;
	DIR *d = opendir("/proc/self/task");
	for (struct dirent *e; d && (e = __real_readdir(d));)
		n += e->d_name[0] != '.';
	if (d)
		closedir(d);
	return n;
}

static void let_go(void) {
	hold = false;
	for (int i = 0; i < 1000 && threads() > 1; i++)
		usleep(5000);
	CHECK(threads() == 1);
}

enum { PULLED, CANCELLED, CLOSED };

/* A held read never holds up the UI, which can read again meanwhile. */
static void test_held(int how) {
	CHECK(fw89_app_disk_usage.create(&the_app) == 0);
	read_held();
	last_error[0] = '\0';
	alarm(10);
	if (how == PULLED) {
		card(false);
		CHECK(!strcmp(last_error, "files.err_removed"));
		card(true);
	} else if (how == CANCELLED) {
		cancelled(the_app.top);
		CHECK(!last_error[0]);
	}
	if (how != CLOSED) {
		CHECK(!g.job && !g.busy && !g.poll && at("drives"));
		read_held(); /* closes the app during this one */
	}
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
	alarm(0);
	fw89_timer_stop((int)0 + 1); /* the app manager stops a closed app's */
	/* The app again, before the threads left behind have ended. */
	CHECK(fw89_app_disk_usage.create(&the_app) == 0);
	let_go();
	read_card();
	CHECK(at("folder") && the_app.top->rows == 2);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
}

static void file(const char *path, off_t size) {
	FILE *f = fopen(path, "w");
	CHECK(f && ftruncate(fileno(f), size) == 0);
	if (f)
		fclose(f);
}

/* Asks to delete the largest entry. */
static void ask(const char *name, const char *meta) {
	struct fw89_key k = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT};
	CHECK(the_app.top->def->key(the_app.top, &k));
	sheet_chosen(the_app.top, 2);
	CHECK(!strcmp(asked_name, name) && !strcmp(asked_meta, meta));
}

static void finish_delete(void) {
	for (int i = 0; i < 1000 && g.deleting; i++) {
		usleep(5000);
		fire_timers();
	}
	CHECK(!g.deleting && !g.delete_poll);
}

static void test_delete(void) {
	struct stat st;
	mkdir("card/Del", 0755);
	mkdir("card/Del/in", 0755);
	file("card/Del/in/c.dat", 700000);
	file("card/Del/in/tiny", 10);
	file("card/big.dat", 900000);
	CHECK(fw89_app_disk_usage.create(&the_app) == 0);
	read_card();
	CHECK(the_app.top->rows == 4);
	uint64_t size = g.tree->size;
	uint32_t files = g.tree->files;
	ask("big.dat", "900000 B");
	asked.answered(the_app.top, false);
	CHECK(!g.deleting && stat("card/big.dat", &st) == 0);
	rescans = 0;
	ask("big.dat", "900000 B");
	asked.answered(the_app.top, true);
	finish_delete();
	CHECK(stat("card/big.dat", &st) != 0 && rescans == 1);
	CHECK(the_app.top->rows == 3 && g.tree->size == size - 900000 && g.tree->files == files - 1);
	ask("Del", "2 files.n_files · 700010 B");
	asked.answered(the_app.top, true);
	/* A key under the progress doesn't open the options over it. */
	CHECK(g.deleting);
	sheet_chosen = NULL;
	the_app.top->def->key(the_app.top,
	        &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT});
	CHECK(!sheet_chosen);
	finish_delete();
	CHECK(stat("card/Del", &st) != 0 && the_app.top->rows == 2);
	CHECK(g.tree->size == size - 1600010 && g.tree->files == files - 3);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
}

/* A delete that is in a long read: stopped by the user, by the card going, by the app's end. */
static void test_delete_held(int how) {
	struct stat st;
	mkdir("card/Del", 0755);
	file("card/Del/c.dat", 700000);
	CHECK(fw89_app_disk_usage.create(&the_app) == 0);
	read_card();
	ask("Del", "1 files.n_files · 700000 B");
	held = false;
	hold = true;
	asked.answered(the_app.top, true);
	for (int i = 0; i < 1000 && !held; i++)
		usleep(5000);
	CHECK(held && g.deleting);
	alarm(10);
	if (how == PULLED) {
		card(false);
		CHECK(!g.deleting && at("drives") && !strcmp(last_error, "files.err_removed"));
		card(true);
	} else if (how == CANCELLED) {
		cancelled(the_app.top);
		CHECK(g.deleting);
		hold = false;
		finish_delete();
		CHECK(g.job); /* what is left is read again */
		for (int i = 0; i < 1000 && g.job; i++) {
			usleep(5000);
			fire_timers();
		}
		CHECK(at("folder") && the_app.top->rows == 3);
	}
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_disk_usage.destroy(&the_app);
	CHECK(!g.deleting);
	fw89_timer_stop((int)0 + 1);
	let_go();
	alarm(0);
	CHECK(stat("card/Del/c.dat", &st) == 0);
	unlink("card/Del/c.dat");
	rmdir("card/Del");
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

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	mkdir(argv[1], 0755);
	if (chdir(argv[1]) != 0)
		return 2;
	fop_remove_tree("card"); /* of a run that failed */
	mkdir("card", 0755);
	mkdir("card/Music", 0755);
	file("card/Music/a.wav", 200000);
	file("card/b.dat", 500000);
	signal(SIGALRM, stuck);
	test_card_goes(false);
	test_card_goes(true);
	test_held(PULLED);
	test_held(CANCELLED);
	test_held(CLOSED);
	test_delete();
	test_delete_held(PULLED);
	test_delete_held(CANCELLED);
	test_delete_held(CLOSED);
	test_share();
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
