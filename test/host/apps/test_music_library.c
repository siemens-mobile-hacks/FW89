/* SPDX-License-Identifier: MIT */
/*
 * apps/music/library.c on the host: a scan numbers the library again, and the open lists and Song
 * info stay with the artist, album, genre, folder, playlist or song they were opened on. The
 * library is a table of songs; a group's id is its place in "order". The menus of songs and groups,
 * and deleting a song.
 */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/bluetooth.h>
#include "sdk_stand_in.h"

#include <sys/stat.h>
#include <unistd.h>

#include "music.h"

#define N 4

/* One group of each kind for each song. Folders 2 and 3 differ only past a group's own text. */
#define DEEP "/sd/" "0123456789012345678901234567890123456789012345678901234567890123" \
	"0123456789012345678901234567890123456789012345678901234567890123"
static const struct {
	const char *name, *sub, *folder;
} groups[N] = {{"Best of", "Abba", "/sd/a"}, {"Best of", "Queen", "/sd/b"},
        {"", "", DEEP "/one"}, {"Zoo", "U2", DEEP "/two"}};
static uint32_t order[N], n_groups;
static const uint32_t old_file = UINT32_C(0x80000000);
static unsigned old_file_lookups;
static uint32_t queue_ids[4];
static uint32_t queue_len;
static unsigned focus;
static uint32_t many; /* songs, for the pages and the scan */
static const char *file; /* the path of an opened file, numbered OPENED */
#define OPENED UINT32_C(0x80000001)

static bool top(int view) {
	return view <= FW89_MEDIA_VIEW_PLAYLISTS;
}

uint32_t fw89_media_view_count(enum fw89_media_view view, uint32_t parent) {
	if (view == FW89_MEDIA_VIEW_QUEUE)
		return queue_len;
	if (view == FW89_MEDIA_VIEW_SONGS && many)
		return many;
	return top(view) ? n_groups : parent < n_groups ? 1 : 0;
}

/* A group has the song of its own number. */
uint32_t fw89_media_view_get_ids(enum fw89_media_view view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n) {
	if (view == FW89_MEDIA_VIEW_QUEUE) {
		uint32_t got = 0;
		for (; got < n && offset + got < queue_len; got++)
			ids[got] = queue_ids[offset + got];
		return got;
	}
	if (!n || offset >= fw89_media_view_count(view, parent))
		return 0;
	*ids = top(view) ? offset : parent;
	return 1;
}

int fw89_media_get_group(enum fw89_media_view view, uint32_t id, struct fw89_media_group *out) {
	memset(out, 0, sizeof(*out));
	if (id >= n_groups)
		return -ENOENT;
	out->id = id;
	snprintf(out->name, sizeof(out->name), "%s", groups[order[id]].name);
	snprintf(out->subtitle, sizeof(out->subtitle), "%s",
	        view == FW89_MEDIA_VIEW_FOLDERS ? groups[order[id]].folder : groups[order[id]].sub);
	return 0;
}

int fw89_media_get_song(uint32_t id, struct fw89_media_song *out) {
	/* The folder queue changed after the page lookup. */
	if (id == old_file) {
		old_file_lookups++;
		return -ENOENT;
	}
	memset(out, 0, sizeof(*out));
	if (id >= n_groups)
		return -ENOENT;
	out->id = id;
	snprintf(out->title, sizeof(out->title), "Song %u", (unsigned)order[id]);
	return 0;
}

int fw89_media_get_song_path(uint32_t id, char *buf, size_t len) {
	if (id == OPENED && file)
		return snprintf(buf, len, "%s", file);
	if (id >= n_groups)
		return -ENOENT;
	return snprintf(buf, len, "%s/%u.mp3", groups[order[id]].folder, (unsigned)order[id]);
}

uint32_t fw89_media_find_song_by_path(const char *path) {
	char song_path[FW89_MEDIA_TEXT_SIZE + 64];
	for (uint32_t id = 0; id < n_groups; id++) {
		int len = fw89_media_get_song_path(id, song_path, sizeof(song_path));
		if (len >= 0 && (size_t)len < sizeof(song_path) && !strcmp(path, song_path))
			return id;
	}
	return FW89_MEDIA_NONE;
}

static char started[200];
int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}

static char done[400]; /* what the library was asked to do, in order */
static void did(const char *fmt, unsigned a, unsigned b) {
	size_t n = strlen(done);
	snprintf(done + n, sizeof(done) - n, fmt, a, b);
}
static bool was_done(const char *what) {
	bool same = !strcmp(done, what);
	if (!same)
		fprintf(stderr, "done: %s, not %s\n", done, what);
	done[0] = 0;
	return same;
}

int fw89_media_queue_clear(void) {
	did("clear ", 0, 0);
	return 0;
}
int fw89_media_queue_remove(uint32_t pos) {
	did("dequeue:%u ", pos, 0);
	queue_len--;
	memmove(queue_ids + pos, queue_ids + pos + 1, (queue_len - pos) * sizeof(queue_ids[0]));
	return 0;
}
static int enqueue_answer;
int fw89_media_queue_add_song(uint32_t song, enum fw89_media_queue_place place) {
	bool next = place == FW89_MEDIA_QUEUE_PLAY_NEXT;
	did("enqueue:%u,%u ", song, next);
	return enqueue_answer;
}
int fw89_media_queue_add_view(enum fw89_media_view view, uint32_t parent, enum fw89_media_queue_place place) {
	bool next = place == FW89_MEDIA_QUEUE_PLAY_NEXT;
	did(next ? "next:%u,%u " : "add:%u,%u ", (unsigned)view, parent);
	return enqueue_answer;
}
int fw89_media_set_shuffle(bool on) {
	did("shuffle:%u ", on, 0);
	return 0;
}
int fw89_media_rescan(void) {
	did("rescan ", 0, 0);
	return 0;
}
int fw89_ringtone_set(enum fw89_ringtone_use use, const char *tone) {
	did("ringtone:%u ", (unsigned)use, 0);
	CHECK(!strcmp(tone, "/sd/b/1.mp3"));
	return 0;
}
enum fw89_file_kind fw89_file_get_kind(const char *path) {
	(void)path;
	return FW89_FILE_AUDIO;
}
const char *fw89_path_file_name(const char *path) {
	return strrchr(path, '/') + 1;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u B", (unsigned)bytes);
}
static bool bluetooth = true;
static struct fw89_bluetooth_status bt = {.state = FW89_BLUETOOTH_READY};
static unsigned bonds = 1;
bool fw89_bluetooth_is_supported(void) {
	return bluetooth;
}
void fw89_bluetooth_get_status(struct fw89_bluetooth_status *out) {
	*out = bt;
}
unsigned fw89_bluetooth_bonds(char *out, unsigned capacity) {
	(void)out;
	(void)capacity;
	return bonds;
}
static struct fw89_dialog asked;
static char asked_name[64];
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	(void)s;
	asked = *d;
	snprintf(asked_name, sizeof(asked_name), "%s", d->subject ? d->subject : "");
}
const char *fw89_media_format_name(enum fw89_media_format format) {
	(void)format;
	return "MP3";
}
int fw89_media_queue_play(uint32_t pos) {
	did("jump:%u ", pos, 0);
	return 0;
}
int fw89_media_query_now_playing(struct fw89_media_now_playing *out) {
	memset(out, 0, sizeof(*out));
	out->song_id = queue_len ? queue_ids[0] : FW89_MEDIA_NONE;
	out->queue_length = queue_len;
	return 0;
}
int fw89_media_get_now_playing(struct fw89_media_now_playing *out) {
	return fw89_media_query_now_playing(out);
}
int fw89_media_play_view(enum fw89_media_view view, uint32_t parent, uint32_t index) {
	did("play:%u,%u ", (unsigned)view, parent);
	CHECK(index == (view == FW89_MEDIA_VIEW_SONGS ? focus : 0)); /* one song in each group */
	return 0;
}
static struct fw89_media_library_status scan;
int fw89_media_get_library_status(struct fw89_media_library_status *out) {
	*out = scan;
	return 0;
}
bool fw89_device_has_card_slot(void) {
	return true;
}
void fw89_list_enable_digit_shortcuts(fw89_screen *s) {
	(void)s;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return focus;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned row) {
	(void)s;
	focus = row;
}
static int screen_w = 132, screen_h = 176;
int fw89_theme_size(enum fw89_size size) {
	return size == FW89_SIZE_SCREEN_W ? screen_w : screen_h;
}
const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	snprintf(buf, len, "%ld %s", n, key);
	return buf;
}

/* music.c's part. */
struct music *music_of(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}
void music_built(fw89_screen *s, int kind) {
	(void)s;
	(void)kind;
}
void music_screen_gone(fw89_screen *s) {
	(void)s;
}
void music_push_library(fw89_app *a, const struct fw89_screen_definition *def, void *ctx) {
	fw89_screen_push(a, def, ctx);
}
void music_show_library(fw89_app *a) {
	(void)a;
	did("library ", 0, 0);
}
bool music_started(int err) {
	return err >= 0;
}
void music_show_now(fw89_app *a) {
	(void)a;
	did("now ", 0, 0);
}
void music_show_queue(fw89_app *a) {
	(void)a;
	did("queue ", 0, 0);
}
int music_progress(const struct music *m) {
	(void)m;
	return 250;
}
void music_mmss(char *buf, size_t len, uint32_t ms) {
	snprintf(buf, len, "%u", (unsigned)ms);
}
const char *music_or(const char *text, const char *key) {
	return text[0] ? text : key;
}

static void library(uint32_t n, const uint32_t *ids) {
	n_groups = n;
	for (uint32_t i = 0; i < n; i++)
		order[i] = ids[i];
}

static void key(uint8_t role) {
	const struct fw89_key k = {.type = FW89_KEY_PRESS, .role = role};
	CHECK(the_app.top->def->key(the_app.top, &k));
}

/* The number of the song the list in front has, or -1 without one. */
static int shown(void) {
	fw89_screen_rebuild(the_app.top);
	const struct music_view *v = fw89_screen_data(the_app.top);
	return the_app.top->empty ? -1 : (int)order[v->parent];
}

static void test_lists(struct music *m) {
	static const int views[] = {FW89_MEDIA_VIEW_ARTIST_ALBUMS, FW89_MEDIA_VIEW_ALBUM_SONGS, FW89_MEDIA_VIEW_GENRE_SONGS,
	        FW89_MEDIA_VIEW_FOLDER_SONGS, FW89_MEDIA_VIEW_PLAYLIST_SONGS};
	static const uint32_t first[] = {0, 1, 2, 3}, again[] = {3, 2, 0, 1}, less[] = {0, 1};
	for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++)
		for (uint32_t g = 0; g < N; g++) {
			library(N, first);
			music_push_view(&the_app, FW89_MEDIA_VIEW_ALBUMS, FW89_MEDIA_NONE, "Albums"); /* under it */
			music_push_view(&the_app, views[i], g, "One");
			CHECK(shown() == (int)g);
			library(N, again);
			music_views_follow(m);
			CHECK(shown() == (int)g);
			/* Gone from the library, as with the card out, and there again. */
			library(2, less);
			music_views_follow(m);
			CHECK(shown() == (g < 2 ? (int)g : -1));
			library(N, first);
			music_views_follow(m);
			CHECK(shown() == (int)g);
			fw89_screen_pop(the_app.top);
			music_views_follow(m);
			fw89_screen_pop(the_app.top);
			CHECK(!m->views);
		}
}

static void rows(char *buf, size_t len) {
	size_t at = 0;
	fw89_screen_rebuild(the_app.top);
	for (unsigned i = 0; i < the_app.top->rows && at < len; i++) {
		struct fw89_row r = {0};
		the_app.top->row(the_app.top, i, &r);
		at += (size_t)snprintf(buf + at, len - at, "%s\n", r.second_line);
	}
}

static void test_info(void) {
	static const uint32_t first[] = {0, 1, 2, 3}, again[] = {3, 2, 0, 1};
	static char was[2048], now[2048];
	library(N, first);
	music_push_info(&the_app, 1);
	rows(was, sizeof(was));
	CHECK(strstr(was, "Song 1\n") && strstr(was, "/sd/b/1.mp3\n"));
	library(N, again);
	rows(now, sizeof(now));
	CHECK(!strcmp(was, now));
	fw89_screen_pop(the_app.top);
}

static void test_stale_queue_row(struct music *m) {
	m->now.queue_length = queue_len = 1;
	queue_ids[0] = old_file;
	fw89_screen *queue = fw89_screen_push(&the_app, &music_queue_def, NULL);
	CHECK(queue->rows == 1 && queue->row);
	struct fw89_row row = {0};
	queue->row(queue, 0, &row);
	CHECK(old_file_lookups == 1);
	CHECK(row.label && !strcmp(row.label, "ui.unavailable") && !row.second_line);
	CHECK(row.icon == (FW89_ICON_PLAY | FW89_ICON_FILL) && (row.accent_icon));
	CHECK(title_done == 250);

	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strcmp(sheet_items, "music.play|music.remove|music.clear_queue|music.song_info|"));
	sheet_chosen(queue, 0);
	/* The whole queue goes only after a question. */
	asked = (struct fw89_dialog){0};
	sheet_chosen(queue, 2);
	CHECK(was_done("jump:0 ") && asked.answered && !strcmp(asked.title, "music.clear_ask"));
	if (asked.answered) {
		asked.answered(queue, false);
		CHECK(was_done(""));
		asked.answered(queue, true);
	}
	sheet_chosen(queue, 1);
	CHECK(was_done("clear dequeue:0 "));
	m->now.queue_length = queue_len = 0;
	fw89_screen_pop(queue);
}

/* The menus of the groups: all of their songs. */
static void test_groups(void) {
	static const uint32_t ids[] = {0, 1, 2, 3};
	static const struct {
		int view, songs;
	} kinds[] = {{FW89_MEDIA_VIEW_ARTISTS, FW89_MEDIA_VIEW_ARTIST_SONGS}, {FW89_MEDIA_VIEW_ALBUMS, FW89_MEDIA_VIEW_ALBUM_SONGS},
	        {FW89_MEDIA_VIEW_GENRES, FW89_MEDIA_VIEW_GENRE_SONGS}, {FW89_MEDIA_VIEW_FOLDERS, FW89_MEDIA_VIEW_FOLDER_SONGS},
	        {FW89_MEDIA_VIEW_PLAYLISTS, FW89_MEDIA_VIEW_PLAYLIST_SONGS}};
	char want[64];
	library(N, ids);
	focus = 2;
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		int v = kinds[i].songs;
		queue_len = 1;
		queue_ids[0] = 0;
		music_push_view(&the_app, kinds[i].view, FW89_MEDIA_NONE, "x");
		key(FW89_KEY_ROLE_SOFT_LEFT);
		CHECK(!strcmp(
		        sheet_items, "music.play|music.shuffle|music.play_next_all|music.add_to_queue|"));
		sheet_chosen(the_app.top, -1);
		CHECK(was_done(""));
		sheet_chosen(the_app.top, 0);
		snprintf(want, sizeof(want), "play:%d,2 now ", v);
		CHECK(was_done(want));
		sheet_chosen(the_app.top, 1);
		snprintf(want, sizeof(want), "shuffle:1 play:%d,2 now ", v);
		CHECK(was_done(want));
		sheet_chosen(the_app.top, 2);
		snprintf(want, sizeof(want), "next:%d,2 ", v);
		CHECK(was_done(want) && !strcmp(last_toast, "music.play_next_all"));
		sheet_chosen(the_app.top, 3);
		snprintf(want, sizeof(want), "add:%d,2 ", v);
		CHECK(was_done(want) && !strcmp(last_toast, "music.added_all"));
		/* Nothing queued: they play. */
		queue_len = 0;
		sheet_chosen(the_app.top, 3);
		snprintf(want, sizeof(want), "add:%d,2 jump:0 now ", v);
		CHECK(was_done(want));
		fw89_screen_pop(the_app.top);
	}
	focus = 0;
}

/* The menu of a song: its own entries and the ones every song has. */
static void test_song(struct music *m) {
	static const uint32_t ids[] = {0, 1, 2, 3};
	library(N, ids);
	focus = 1;
	queue_len = 1;
	queue_ids[0] = 0;
	music_push_view(&the_app, FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE, "x");
	fw89_screen *s = the_app.top;
	bluetooth = false;
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strcmp(sheet_items, "music.play|music.play_next|music.add_to_queue|music.song_info|"
	                           "music.set_ringtone|files.delete|"));
	asked = (struct fw89_dialog){0};
	sheet_chosen(s, 5);
	CHECK(asked.answered && !strcmp(asked_name, "1.mp3"));
	asked.answered(s, false);
	CHECK(!m->target && was_done(""));
	bluetooth = true;
	key(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(strstr(sheet_items, "|music.set_ringtone|files.send_bt|files.delete|"));

	sheet_chosen(s, 0);
	sheet_chosen(s, 1);
	CHECK(was_done("play:0,4294967295 now enqueue:1,1 ") &&
	        !strcmp(last_toast, "music.plays_next"));
	sheet_chosen(s, 2);
	CHECK(was_done("enqueue:1,0 ") && !strcmp(last_toast, "music.added"));
	enqueue_answer = -ERANGE;
	sheet_chosen(s, 2);
	CHECK(was_done("enqueue:1,0 ") && !strcmp(last_error, "music.queue_full"));
	enqueue_answer = 0;
	sheet_chosen(s, 3);
	CHECK(!strcmp(the_app.top->def->id, "song-info"));
	fw89_screen_pop(the_app.top);
	sheet_chosen(s, 4);
	CHECK(was_done("ringtone:0 ") && !strcmp(last_toast, "music.ringtone_set"));

	/* Files comes in front only if it can send. */
	bt.state = FW89_BLUETOOTH_OFF;
	sheet_chosen(s, 5);
	CHECK(!started[0] && !strcmp(last_error, "files.enable_bt"));
	bt.state = FW89_BLUETOOTH_READY;
	bonds = 0;
	sheet_chosen(s, 5);
	CHECK(!started[0] && !strcmp(last_error, "files.pair_bt"));
	bonds = 1;
	sheet_chosen(s, 5);
	CHECK(!strcmp(started, "files send:/sd/b/1.mp3"));
	fw89_screen_pop(s);
	focus = 0;
}

/* A real file, of the library or only opened, is gone from the disk and from the queue. */
static void test_delete(struct music *m, const char *dir) {
	static const uint32_t ids[] = {0, 1, 2, 3};
	char path[300];
	struct stat st;
	library(N, ids);
	mkdir(dir, 0777);
	snprintf(path, sizeof(path), "%s/a song.mp3", dir);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f)
		fclose(f);
	file = path;
	music_push_view(&the_app, FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE, "x");
	m->now_s = the_app.top;
	memcpy(queue_ids, (uint32_t[]){2, OPENED, 3, OPENED}, sizeof(queue_ids));
	queue_len = 4;
	music_song_act(the_app.top, OPENED, 3);
	CHECK(asked.answered && !strcmp(asked_name, "a song.mp3") && !stat(path, &st));
	asked.answered(the_app.top, true);
	CHECK(stat(path, &st) != 0 && was_done("dequeue:3 dequeue:1 rescan "));
	CHECK(queue_len == 2 && !m->target && !strcmp(last_toast, "files.deleted"));
	/* The last one queued: Now playing has nothing to show. */
	queue_ids[0] = OPENED;
	queue_len = 1;
	music_song_act(the_app.top, OPENED, 3);
	asked.answered(the_app.top, true);
	CHECK(was_done("dequeue:0 rescan library "));
	/* A folder can't be deleted this way, and the song stays queued. */
	file = dir;
	queue_ids[0] = OPENED;
	queue_len = 1;
	music_song_act(the_app.top, OPENED, 3);
	asked.answered(the_app.top, true);
	CHECK(was_done("") && queue_len == 1 && !strcmp(last_error, "files.cant_delete"));
	m->now_s = NULL;
	file = NULL;
	queue_len = 0;
	fw89_screen_pop(the_app.top);
	rmdir(dir);
}

static unsigned turn(uint8_t role, uint8_t repeats, unsigned from) {
	const struct fw89_key k = {.type = repeats ? FW89_KEY_REPEAT : FW89_KEY_PRESS, .role = role, .repeat_count = repeats};
	focus = from;
	CHECK(the_app.top->def->key(the_app.top, &k));
	return focus;
}

/* Left and Right turn pages of the rows that fit, and stop at the ends. */
static void test_pages(struct music *m) {
	static const uint32_t ids[] = {0, 1, 2, 3};
	library(N, ids);
	many = 1000;
	music_push_view(&the_app, FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE, "x");
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 0, 0) == 4 && turn(FW89_KEY_ROLE_LEFT, 0, 10) == 6);
	CHECK(turn(FW89_KEY_ROLE_LEFT, 0, 2) == 0 && turn(FW89_KEY_ROLE_RIGHT, 0, 997) == 999);
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 19, 0) == 4 && turn(FW89_KEY_ROLE_RIGHT, 20, 0) == 20);
	screen_w = 240, screen_h = 320;
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 0, 0) == 5);
	screen_w = screen_h = 130;
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 0, 0) == 3);
	screen_w = 132, screen_h = 176;
	fw89_screen_pop(the_app.top);
	many = 0;
	/* Rows with one line: half as many again. */
	music_push_view(&the_app, FW89_MEDIA_VIEW_GENRES, FW89_MEDIA_NONE, "x");
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 0, 0) == 3);
	n_groups = 0;
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_RIGHT};
	CHECK(!the_app.top->def->key(the_app.top, &right));
	fw89_screen_pop(the_app.top);
	m->now.queue_length = 12;
	fw89_screen_push(&the_app, &music_queue_def, NULL);
	CHECK(turn(FW89_KEY_ROLE_RIGHT, 0, 6) == 10);
	fw89_screen_pop(the_app.top);
	m->now.queue_length = 0;
	focus = 0;
}

/* A first scan says how many songs it has found, as it goes on. */
static void test_scan(struct music *m) {
	n_groups = 0;
	scan.scanning = true;
	fw89_screen_push(&the_app, &music_library_def, NULL);
	m->front = the_app.top;
	m->front_kind = MK_LIBRARY;
	CHECK(!strcmp(empty_line, "music.scanning") && !empty_hint[0] && m->scan_timer);
	scan.song_count = 640;
	fire_timers();
	CHECK(!strcmp(empty_hint, "640 music.songs_n") && m->scan_timer);
	scan.scanning = false;
	fire_timers();
	CHECK(!strcmp(empty_line, "music.no_music") && !m->scan_timer);
	m->front = NULL;
	fw89_screen_pop(the_app.top);
}

int main(int argc, char **argv) {
	static struct music m;
	m.app = &the_app;
	the_app.data = &m;
	test_lists(&m);
	test_info();
	test_stale_queue_row(&m);
	test_groups();
	test_song(&m);
	test_pages(&m);
	test_scan(&m);
	test_delete(&m, argc > 1 ? argv[1] : "work-music_library");
	return failures ? 1 : 0;
}
