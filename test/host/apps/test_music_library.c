/* SPDX-License-Identifier: MIT */
/*
 * apps/music/library.c on the host: a scan numbers the library again, and the open lists and Song
 * info stay with the artist, album, genre, folder, playlist or song they were opened on. The
 * library is a table of songs; a group's id is its place in "order".
 */
#include "sdk_stand_in.h"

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

static bool top(int view) {
	return view <= FW89_MV_PLAYLISTS;
}

uint32_t fw89_media_count(int view, uint32_t parent) {
	return top(view) ? n_groups : parent < n_groups ? 1 : 0;
}

/* A group has the song of its own number. */
uint32_t fw89_media_ids(int view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n) {
	if (view == FW89_MV_QUEUE && n && offset == 0) {
		*ids = old_file;
		return 1;
	}
	if (!n || offset >= fw89_media_count(view, parent))
		return 0;
	*ids = top(view) ? offset : parent;
	return 1;
}

int fw89_media_group(int view, uint32_t id, struct fw89_media_group *out) {
	memset(out, 0, sizeof(*out));
	if (id >= n_groups)
		return -ENOENT;
	out->id = id;
	snprintf(out->name, sizeof(out->name), "%s", groups[order[id]].name);
	snprintf(out->sub, sizeof(out->sub), "%s",
	        view == FW89_MV_FOLDERS ? groups[order[id]].folder : groups[order[id]].sub);
	return 0;
}

int fw89_media_song(uint32_t id, struct fw89_song *out) {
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

int fw89_media_path(uint32_t id, char *buf, size_t len) {
	if (id >= n_groups)
		return -ENOENT;
	return snprintf(buf, len, "%s/%u.mp3", groups[order[id]].folder, (unsigned)order[id]);
}

uint32_t fw89_media_song_at(const char *path) {
	char song_path[FW89_MEDIA_TEXT + 64];
	for (uint32_t id = 0; id < n_groups; id++) {
		int len = fw89_media_path(id, song_path, sizeof(song_path));
		if (len >= 0 && (size_t)len < sizeof(song_path) && !strcmp(path, song_path))
			return id;
	}
	return FW89_MEDIA_NONE;
}

int fw89_app_start(const char *id, const char *arg) {
	(void)id;
	(void)arg;
	return -ENOSYS;
}

int fw89_media_clear(void) {
	return 0;
}
int fw89_media_dequeue(uint32_t pos) {
	(void)pos;
	return 0;
}
int fw89_media_enqueue(uint32_t song, bool next) {
	(void)song;
	(void)next;
	return 0;
}
const char *fw89_media_format_name(int format) {
	(void)format;
	return "MP3";
}
int fw89_media_jump(uint32_t pos) {
	(void)pos;
	return 0;
}
int fw89_media_now(struct fw89_now *out) {
	memset(out, 0, sizeof(*out));
	return 0;
}
int fw89_media_now_cached(struct fw89_now *out) {
	return fw89_media_now(out);
}
int fw89_media_play(int view, uint32_t parent, uint32_t index) {
	(void)view;
	(void)parent;
	(void)index;
	return 0;
}
int fw89_media_status(struct fw89_media_status *out) {
	memset(out, 0, sizeof(*out));
	return 0;
}
bool fw89_has_card_slot(void) {
	return true;
}
void fw89_list_digits(fw89_screen *s, bool on) {
	(void)s;
	(void)on;
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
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
void music_push_now(fw89_app *a) {
	(void)a;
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

/* The number of the song the list in front has, or -1 without one. */
static int shown(void) {
	fw89_screen_rebuild(the_app.top);
	const struct music_view *v = fw89_screen_ctx(the_app.top);
	return the_app.top->empty ? -1 : (int)order[v->parent];
}

static void test_lists(struct music *m) {
	static const int views[] = {FW89_MV_ARTIST_ALBUMS, FW89_MV_ALBUM_SONGS, FW89_MV_GENRE_SONGS,
	        FW89_MV_FOLDER_SONGS, FW89_MV_PLAYLIST_SONGS};
	static const uint32_t first[] = {0, 1, 2, 3}, again[] = {3, 2, 0, 1}, less[] = {0, 1};
	for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++)
		for (uint32_t g = 0; g < N; g++) {
			library(N, first);
			music_push_view(&the_app, FW89_MV_ALBUMS, FW89_MEDIA_NONE, "Albums"); /* under it */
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
		at += (size_t)snprintf(buf + at, len - at, "%s\n", r.sub);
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
	m->now.len = 1;
	fw89_screen *queue = fw89_screen_push(&the_app, &music_queue_def, NULL);
	CHECK(queue->rows == 1 && queue->row);
	struct fw89_row row = {0};
	queue->row(queue, 0, &row);
	CHECK(old_file_lookups == 1);
	CHECK(row.label && !strcmp(row.label, "ui.unavailable") && !row.sub);
	CHECK(row.icon == (FW89_ICON_PLAY | FW89_ICON_FILL) && (row.flags & FW89_ROW_ACCENT));
	fw89_screen_pop(queue);
}

int main(void) {
	static struct music m;
	m.app = &the_app;
	the_app.data = &m;
	test_lists(&m);
	test_info();
	test_stale_queue_row(&m);
	return failures ? 1 : 0;
}
