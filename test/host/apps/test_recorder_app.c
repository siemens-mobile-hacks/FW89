/* SPDX-License-Identifier: MIT */
/*
 * Which recording the voice recorder's list focuses, and what its options act on
 * (apps/recorder/recorder.c, included): after a recording, a rename, and the card going and
 * coming back.
 *
 *   test_recorder_app WORKDIR
 */
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/clock.h>
#include "sdk_stand_in.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#include <text/text.h>

static bool card_there = true;
static fw89_event_callback on_ev;
static unsigned focus;
static char opened[256], asked[256];
static void (*dialog_done)(fw89_screen *s, bool left);
static bool (*edit_done)(fw89_screen *s, const char *text, const char **why, void *context);

/* A pulled card keeps nothing more. */
int fsync(int fd) {
	(void)fd;
	errno = EIO;
	return card_there ? 0 : -1;
}

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
	out->card = card_there ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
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
int fw89_name_compare(const char *a, const char *b) {
	return tx_collate(a, b);
}
void fw89_clock_get(struct fw89_date_time *t) {
	*t = (struct fw89_date_time){.year = 2026, .month = 12, .day = 7, .hour = 14, .minute = 41};
}
int fw89_local_time_from_unix(uint32_t when, struct fw89_date_time *t) {
	(void)when;
	*t = (struct fw89_date_time){.year = 1970, .month = 1, .day = 1};
	return 0;
}
int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	(void)id;
	*value = 0;
	return 0;
}
int fw89_file_open_in_app(const char *path) {
	snprintf(opened, sizeof(opened), "%s", path);
	return 0;
}
int fw89_theme_size(enum fw89_size size) {
	return size == FW89_SIZE_SCREEN_H ? 176 : 132;
}
void fw89_app_set_switcher_name(fw89_app *app, const char *label) {
	(void)app;
	(void)label;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return focus;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned row) {
	(void)s;
	focus = row;
}
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	snprintf(asked, sizeof(asked), "%s", d->subject ? d->subject : "");
	dialog_done = d->answered;
}
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	(void)app;
	(void)ctx;
	edit_done = def->done;
	return NULL;
}
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s;
	(void)gap;
	return 0;
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}
fw89_element fw89_panel_add_icon(
        fw89_screen *s, fw89_element parent, uint32_t flags, uint16_t icon, enum fw89_icon_size size, enum fw89_color color) {
	(void)s;
	(void)flags;
	(void)icon;
	(void)size;
	(void)color;
	return parent;
}
static uint32_t now_ms;
uint32_t fw89_uptime_ms(void) {
	return now_ms;
}
static char first_text[64];
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s;
	(void)el;
	if (!first_text[0])
		snprintf(first_text, sizeof(first_text), "%s", text);
}

static int32_t stored_format;
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	stored_format = def->settings[0].default_value;
	*out = (fw89_settings *)&stored_format;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
int fw89_settings_get_int(fw89_settings *st, uint16_t id, int32_t *out) {
	(void)st;
	(void)id;
	*out = stored_format;
	return 0;
}
int fw89_settings_set_int(fw89_settings *st, uint16_t id, int32_t value) {
	(void)st;
	(void)id;
	stored_format = value;
	return 0;
}

/* The microphone: silence, 20 ms at each read. */
static uint64_t mic_us;
static atomic_int mic_error; /* 1: silent */
static atomic_int mics;
static unsigned mic_tail_blocks, mic_tail_reads;
int fw89_microphone_start(unsigned rate, unsigned buffer_ms, fw89_microphone **out) {
	(void)rate;
	(void)buffer_ms;
	*out = (fw89_microphone *)&mic_us;
	mics++;
	return 0;
}
int fw89_microphone_read(fw89_microphone *c, int timeout_ms, uint64_t *t_us, int16_t *pcm, size_t cap) {
	(void)c;
	usleep(1000);
	int err = atomic_load(&mic_error);
	if (err)
		return err < 0 ? err : 0;
	if (!timeout_ms && (!mic_tail_blocks || mic_tail_reads++ >= mic_tail_blocks))
		return 0;
	memset(pcm, 0, cap * sizeof(*pcm));
	*t_us = mic_us += 20000;
	return (long)cap;
}
int fw89_microphone_stop(fw89_microphone *c) {
	CHECK(c && mics == 1);
	mics--;
	return 0;
}

/* The phone's list keeps its focus inside the rows. */
static void list(fw89_screen *s, unsigned count, int kind, fw89_row_callback row, unsigned first) {
	fw89_screen_set_list(s, count, kind, row, first);
	if (focus >= count)
		focus = count - 1;
}

#define fw89_screen_set_list list
/* An ordinary user can't have a real-time thread. */
#define pthread_attr_setinheritsched(attr, how) ((void)(attr))
#undef FW89_FOLDER_CARD
#undef FW89_FOLDER_PHONE
#define FW89_FOLDER_CARD "card"
#define FW89_FOLDER_PHONE "data"
static unsigned rescans;
/* Music's queue: two songs of its library, the recording as a song and as an opened file. */
#define RECORDED 7u
#define OPENED   UINT32_C(0x80000001)
static uint32_t queue[24];
static uint32_t queued;
static const char *deleted_path = "";
uint32_t fw89_media_view_count(enum fw89_media_view view, uint32_t parent) {
	(void)parent;
	return view == FW89_MEDIA_VIEW_QUEUE ? queued : 100;
}
uint32_t fw89_media_view_get_ids(
        enum fw89_media_view view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n) {
	(void)parent;
	uint32_t got = 0;
	for (; view == FW89_MEDIA_VIEW_QUEUE && got < n && offset + got < queued; got++)
		ids[got] = queue[offset + got];
	return got;
}
uint32_t fw89_media_find_song_by_path(const char *path) {
	return strcmp(path, deleted_path) ? FW89_MEDIA_NONE : RECORDED;
}
int fw89_media_get_song_path(uint32_t id, char *buf, size_t len) {
	return snprintf(buf, len, "%s", id == OPENED ? deleted_path : "card/other.mp3");
}
int fw89_media_queue_remove(uint32_t pos) {
	queued--;
	memmove(queue + pos, queue + pos + 1, (queued - pos) * sizeof(queue[0]));
	return 0;
}

int fw89_media_rescan(void) {
	rescans++;
	return 0;
}

#include "../../../apps/recorder/recorder.c"

static void key(uint8_t role) {
	struct fw89_key k = {.type = FW89_KEY_PRESS, .role = role};
	the_app.top->def->key(the_app.top, &k);
}

static void card(bool in) {
	struct fw89_event ev = {.type = FW89_EVENT_CARD};
	card_there = in;
	ev.data.card.state = in ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
	on_ev(&ev, NULL);
}

static void make_recording(void) {
	the_app.top->def->row_chosen(the_app.top, 0);
	CHECK(g.state == RECORDING);
	now_ms += 2000;
	first_text[0] = 0;
	on_tick(NULL);
	CHECK(strstr(first_text, ":02") != NULL);
	for (int i = 0; i < 1000 && atomic_load(&g.ms) < 200; i++)
		usleep(1000);
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(g.state == IDLE && the_app.top == g.list);
}

/* The label of the row, as the user sees it. */
static bool shows(unsigned i, const char *name) {
	struct fw89_row r = {0};
	if (i >= g.list->rows)
		return false;
	g.list->row(g.list, i, &r);
	if (!strcmp(r.label, name))
		return true;
	fprintf(stderr, "row %u is %s, not %s\n", i, r.label, name);
	return false;
}

static void choose(int item) {
	key(FW89_KEY_ROLE_SOFT_LEFT);
	sheet_chosen(g.list, item);
}

static void rename_to(const char *name) {
	const char *why = NULL;
	choose(1);
	CHECK(edit_done(g.list, name, &why, NULL));
}

static void test_same_minute(void) {
	make_recording();
	CHECK(shows(focus, "2026-12-07 14.41.wav"));
	make_recording();
	CHECK(shows(focus, "2026-12-07 14.41 (2).wav"));
	make_recording();
	CHECK(shows(focus, "2026-12-07 14.41 (3).wav"));
	CHECK(shows(1, "2026-12-07 14.41 (3).wav") && shows(2, "2026-12-07 14.41 (2).wav") &&
	        shows(3, "2026-12-07 14.41.wav"));
	choose(0);
	CHECK(!strcmp(opened, "card/Recordings/2026-12-07 14.41 (3).wav"));
}

static void test_renamed(void) {
	rename_to("Lecture.wav");
	CHECK(shows(focus, "Lecture.wav") && focus == 1);
	make_recording(); /* the free name again */
	CHECK(shows(focus, "2026-12-07 14.41 (3).wav") && focus == 2);
	choose(0);
	CHECK(!strcmp(opened, "card/Recordings/2026-12-07 14.41 (3).wav"));
	choose(2);
	CHECK(!strcmp(asked, "2026-12-07 14.41 (3).wav"));
	dialog_done(g.list, true);
	CHECK(access("card/Recordings/2026-12-07 14.41 (3).wav", F_OK) != 0);
	CHECK(access("card/Recordings/Lecture.wav", F_OK) == 0);
	CHECK(shows(focus, "2026-12-07 14.41 (2).wav"));
	/* Renamed out of the order: down the list. */
	rename_to("1.wav");
	CHECK(shows(focus, "1.wav") && focus == 3);
}

static void test_card(void) {
	card(false);
	CHECK(g.list->rows == 1 && focus == 0);
	make_recording();
	CHECK(shows(focus, "2026-12-07 14.41.wav") && !g.e[focus - 1].card);
	/* The limit is in characters, not in bytes: 100 letters of two bytes fit on the phone. */
	char russian[256] = "";
	for (int i = 0; i < 100; i++)
		strcat(russian, "Ж");
	rename_to(russian);
	strcat(russian, ".wav");
	CHECK(shows(focus, russian));
	rename_to("2026-12-07 14.41");
	/* The card's recordings come in around the focused one. */
	card(true);
	CHECK(g.n == 4 && shows(focus, "2026-12-07 14.41.wav") && !g.e[focus - 1].card);
	choose(0);
	CHECK(!strcmp(opened, "data/Recordings/2026-12-07 14.41.wav"));

	/* The card goes under the options of a recording on it: they are of nothing else. */
	focus = 1;
	CHECK(shows(focus, "Lecture.wav"));
	opened[0] = asked[0] = '\0';
	key(FW89_KEY_ROLE_SOFT_LEFT);
	card(false);
	sheet_chosen(g.list, 0);
	sheet_chosen(g.list, 2);
	CHECK(!opened[0] && !asked[0]);
	card(true);

	/* Pulled while recording: the file isn't in the list, so no other recording is focused. */
	the_app.top->def->row_chosen(the_app.top, 0);
	card(false);
	CHECK(g.state == IDLE && focus == 0);
	CHECK(!strcmp(last_error, "recorder.removed_none"));
	card(true);

	/* After a second something is on it. */
	the_app.top->def->row_chosen(the_app.top, 0);
	for (int i = 0; i < 5000 && atomic_load(&g.ms) < 1400; i++)
		usleep(1000);
	card(false);
	CHECK(g.state == IDLE && !strcmp(last_error, "recorder.removed"));
	card(true);
}

static void test_delete(void) {
	rescans = 0;
	snprintf(g.target, sizeof(g.target), "%s/none.wav", FW89_FOLDER_PHONE);
	deleted(g.list, true);
	CHECK(rescans == 0);
	int fd = open(g.target, O_CREAT | O_WRONLY, 0644);
	CHECK(fd >= 0 && close(fd) == 0);
	deleted_path = g.target;
	queued = 20;
	for (uint32_t i = 0; i < queued; i++)
		queue[i] = i == 1 || i == 19 ? RECORDED : i == 4 ? OPENED : i + 20;
	deleted(g.list, false);
	CHECK(access(g.target, F_OK) == 0 && rescans == 0 && queued == 20);
	deleted(g.list, true);
	CHECK(access(g.target, F_OK) < 0 && rescans == 1);
	CHECK(queued == 17);
	for (uint32_t i = 0; i < queued; i++)
		CHECK(queue[i] != RECORDED && queue[i] != OPENED);
	deleted_path = "";
	queued = 0;
}

/* The recordings whose WAVE format is tag: 1 PCM, 0x11 IMA ADPCM. */
static unsigned with_tag(int tag) {
	unsigned found = 0;
	for (unsigned i = 0; i < g.n; i++) {
		char p[PATH_MAX_LEN];
		uint8_t h[22] = {0};
		CHECK(entry_path(&g.e[i], p, sizeof(p)));
		int fd = open(p, O_RDONLY);
		CHECK(fd >= 0 && read(fd, h, sizeof(h)) == (ssize_t)sizeof(h));
		close(fd);
		found += h[20] == tag;
	}
	return found;
}

static void test_quality(void) {
	const unsigned pcm_before = with_tag(1);
	make_recording();
	CHECK(with_tag(1) == pcm_before + 1 && with_tag(0x11) == 0);
	uint64_t pcm = room(true);
	focus = 1;
	choose(3);
	CHECK(!strcmp(sheet_title, "recorder.quality"));
	sheet_chosen(g.list, 1);
	CHECK(stored_format == WAV_IMA);
	CHECK(wav_bytes_ms(chosen_format(), pcm) > 3 * wav_bytes_ms(WAV_PCM, pcm));
	make_recording();
	CHECK(with_tag(0x11) == 1 && with_tag(1) == pcm_before + 1);
	/* Also from New recording's options. */
	focus = 0;
	choose(1);
	CHECK(!strcmp(sheet_title, "recorder.quality"));
	sheet_chosen(g.list, -1);
	CHECK(stored_format == WAV_IMA);
	sheet_chosen(g.list, 0);
	CHECK(stored_format == WAV_PCM);
}

static void ended(int err, bool recorded, const char *says) {
	struct stat st;
	last_error[0] = 0;
	atomic_store(&mic_error, recorded ? 0 : err);
	the_app.top->def->row_chosen(the_app.top, 0);
	CHECK(g.state == RECORDING);
	for (int i = 0; i < 1000 && recorded && atomic_load(&g.ms) < 200; i++)
		usleep(1000);
	atomic_store(&mic_error, err);
	for (int i = 0; err != 1 && i < 1000 && !atomic_load(&g.done); i++)
		usleep(1000);
	/* The switch-off waits for the thread, not for the screen. */
	if (err == -ESHUTDOWN)
		CHECK(g.wav.synced && g.wav.synced == g.wav.bytes && g.wav.fd < 0 && !mics);
	if (err == 1)
		key(FW89_KEY_ROLE_SOFT_LEFT);
	else
		on_tick(NULL);
	atomic_store(&mic_error, 0);
	CHECK(g.state == IDLE && the_app.top == g.list && !strcmp(last_error, says));
	CHECK((stat(g.path, &st) == 0) == recorded);
}

/* A DSP that stops giving frames, a switch-off, and nothing recorded at all. */
static void test_errors(void) {
	ended(-EIO, true, "recorder.failed");
	ended(-EIO, false, "recorder.failed_none");
	ended(-ESHUTDOWN, true, "");
	ended(1, false, "recorder.failed_none");
}

/* The producer can keep reads ready the entire time stop drains its buffered audio. */
static void test_stop_backlog(void) {
	unsigned blocks = BUFFER_MS / 20;
	mic_tail_reads = 0;
	mic_tail_blocks = blocks + 1;
	make_recording();
	CHECK(mic_tail_reads == blocks);
	CHECK(!mics && g.wav.fd < 0 && wav_ms(&g.wav) >= BUFFER_MS);
	struct stat st;
	CHECK(stat(g.path, &st) == 0 && (uint64_t)st.st_size == wav_header(g.wav.format) + g.wav.bytes);
	mic_tail_blocks = 0;
}

/* The drive fills up: what there was room for is kept, and less than 4 s isn't begun. */
static void test_full(void) {
	struct stat st;
	const uint64_t keep = card_in() ? KEEP_CARD : KEEP_PHONE;
	space = keep + 5 * 32000;
	last_error[0] = 0;
	the_app.top->def->row_chosen(the_app.top, 0);
	CHECK(g.state == RECORDING);
	for (int i = 0; i < 5000 && !atomic_load(&g.done); i++)
		usleep(1000);
	on_tick(NULL);
	CHECK(g.state == IDLE && !strcmp(last_error, "recorder.full"));
	CHECK(stat(g.path, &st) == 0 && st.st_size == 44 + 5 * 32000);
	space = keep + 4 * 32000 - 2;
	const unsigned files = g.n;
	the_app.top->def->row_chosen(the_app.top, 0);
	CHECK(g.state == IDLE && g.n == files && !strcmp(last_error, "recorder.no_space"));
	space = 64 << 20;
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	mkdir(argv[1], 0755);
	if (chdir(argv[1]) != 0 || system("rm -rf card data") != 0)
		return 2;
	mkdir("card", 0755);
	mkdir("data", 0755);
	CHECK(fw89_app_recorder.create(&the_app) == 0);
	test_same_minute();
	test_renamed();
	test_card();
	test_delete();
	test_quality();
	test_errors();
	test_stop_backlog();
	test_full();
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_recorder.destroy(&the_app);
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
