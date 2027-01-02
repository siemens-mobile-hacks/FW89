/* SPDX-License-Identifier: MIT */
/*
 * The Music app's lists (music.h): the library, groups (artists, albums, genres, folders,
 * playlists), songs, the queue and song info. Rows are read from the library when they come on
 * screen; every list follows the library when mediad scans again (music.c rebuilds it).
 */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/bluetooth.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "music.h"

/* Row texts: the row functions fill one row at a time, and the UI copies them. */
static char row_label[FW89_MEDIA_TEXT_SIZE], row_sub[FW89_MEDIA_TEXT_SIZE + 64], row_value[24], row_num[12];

static uint32_t id_at(int view, uint32_t parent, unsigned i) {
	uint32_t id = FW89_MEDIA_NONE;
	fw89_media_view_get_ids(view, parent, i, &id, 1);
	return id;
}

static void view_gone(fw89_screen *s) {
	struct music_view *v = fw89_screen_data(s);
	music_screen_gone(s);
	for (struct music_view **p = &music_of(s)->views; *p; p = &(*p)->next)
		if (*p == v) {
			*p = v->next;
			break;
		}
	free(v->key);
	free(v);
}

static const char *view_where(fw89_screen *s) {
	struct music_view *v = fw89_screen_data(s);
	return v->title;
}

/* Left and Right turn pages, and several at a time once they are held for 3 s. */
#define PAGE_FAST 20 /* repeats */
static bool page_key(fw89_screen *s, const struct fw89_key *k, unsigned rows, int kind) {
	bool up = k->role == FW89_KEY_ROLE_LEFT;
	if ((!up && k->role != FW89_KEY_ROLE_RIGHT) || !rows ||
	        (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT))
		return false;
	unsigned page = fw89_display_is_square() ? 3 : fw89_theme_size(FW89_SIZE_SCREEN_W) >= 240 ? 5 : 4;
	if (kind == FW89_ROW_SINGLE)
		page += page / 2;
	if (k->type == FW89_KEY_REPEAT && k->repeat_count >= PAGE_FAST)
		page *= 5;
	unsigned at = fw89_list_focused_row(s), left = up ? at : at < rows ? rows - 1 - at : 0;
	page = page < left ? page : left;
	fw89_list_set_focused_row(s, up ? at - page : at + page);
	return true;
}

/* The top-level view that lists a view's parents; -1 for one without a parent. */
static int parents_of(int view) {
	switch (view) {
		case FW89_MEDIA_VIEW_ARTIST_ALBUMS:
			return FW89_MEDIA_VIEW_ARTISTS;
		case FW89_MEDIA_VIEW_ALBUM_SONGS:
			return FW89_MEDIA_VIEW_ALBUMS;
		case FW89_MEDIA_VIEW_GENRE_SONGS:
			return FW89_MEDIA_VIEW_GENRES;
		case FW89_MEDIA_VIEW_FOLDER_SONGS:
			return FW89_MEDIA_VIEW_FOLDERS;
		case FW89_MEDIA_VIEW_PLAYLIST_SONGS:
			return FW89_MEDIA_VIEW_PLAYLISTS;
		default:
			return -1;
	}
}

/* What tells a group from the others of its kind in any library: its name and artist, or its
   path. A folder's path comes from one of its songs, as the group's own is cut short. */
static bool group_key(int kind, uint32_t id, char *buf, size_t len) {
	if (kind == FW89_MEDIA_VIEW_FOLDERS) {
		if (fw89_media_get_song_path(id_at(FW89_MEDIA_VIEW_FOLDER_SONGS, id, 0), buf, len) < 0)
			return false;
		char *slash = strrchr(buf, '/');
		if (slash)
			*slash = '\0';
		return slash != NULL;
	}
	struct fw89_media_group g;
	if (fw89_media_get_group(kind, id, &g))
		return false;
	snprintf(buf, len, "%s\n%s", g.name, g.subtitle);
	return true;
}

void music_views_follow(struct music *m) {
	char key[512];
	for (struct music_view *v = m->views; v; v = v->next) {
		int kind = parents_of(v->view);
		if (!v->key || (group_key(kind, v->parent, key, sizeof(key)) && !strcmp(key, v->key)))
			continue;
		uint32_t n = fw89_media_view_count(kind, FW89_MEDIA_NONE);
		v->parent = FW89_MEDIA_NONE;
		for (uint32_t i = 0; i < n && v->parent == FW89_MEDIA_NONE; i++) {
			uint32_t id = id_at(kind, FW89_MEDIA_NONE, i);
			if (group_key(kind, id, key, sizeof(key)) && !strcmp(key, v->key))
				v->parent = id;
		}
	}
}

void music_push_view(fw89_app *app, int view, uint32_t parent, const char *title) {
	struct music *m = fw89_app_data(app);
	struct music_view *v = calloc(1, sizeof(*v));
	char key[512];
	if (!v)
		return;
	v->view = view;
	v->parent = parent;
	int kind = parents_of(view);
	if (kind >= 0 && (!group_key(kind, parent, key, sizeof(key)) || !(v->key = strdup(key)))) {
		free(v);
		return;
	}
	snprintf(v->title, sizeof(v->title), "%s", title);
	bool songs = view == FW89_MEDIA_VIEW_SONGS || view == FW89_MEDIA_VIEW_ALBUM_SONGS ||
	             view == FW89_MEDIA_VIEW_GENRE_SONGS || view == FW89_MEDIA_VIEW_FOLDER_SONGS ||
	             view == FW89_MEDIA_VIEW_PLAYLIST_SONGS;
	v->next = m->views;
	m->views = v;
	music_push_library(app, songs ? &music_songs_def : &music_groups_def, v);
}

void music_show_album(fw89_app *app, uint32_t album, const char *title) {
	struct music *m = fw89_app_data(app);
	if (m->lib_n > 1)
		fw89_screen_pop_to(m->lib[0]);
	else if (!m->lib_n)
		music_show_library(app);
	music_push_view(app, FW89_MEDIA_VIEW_ALBUM_SONGS, album, title);
}

/* --- What the menus do with songs ------------------------------------------------------------ */

static void add_failed(int err) {
	fw89_error_show(fw89_tr(err == -ERANGE ? "music.queue_full" : "music.cant_add"));
}

/* A song of a list, or all of a group's: next or at the end; with nothing queued they play. */
struct pick {
	int view; /* FW89_MEDIA_VIEW_COUNT: only song */
	uint32_t parent, song;
};

static void enqueue(fw89_app *app, const struct pick *p, bool next) {
	struct fw89_media_now_playing now;
	bool group = p->view != FW89_MEDIA_VIEW_COUNT;
	bool empty = fw89_media_query_now_playing(&now) == 0 && now.song_id == FW89_MEDIA_NONE;
	enum fw89_media_queue_place place = next ? FW89_MEDIA_QUEUE_PLAY_NEXT : FW89_MEDIA_QUEUE_AT_END;
	int err = group ? fw89_media_queue_add_view(p->view, p->parent, place)
	                : fw89_media_queue_add_song(p->song, place);
	if (err < 0) {
		add_failed(err);
	} else if (empty) {
		if (music_started(fw89_media_queue_play(0)))
			music_show_now(app);
	} else {
		fw89_toast_show(fw89_tr(next    ? (group ? "music.play_next_all" : "music.plays_next")
		                   : group ? "music.added_all"
		                           : "music.added"),
		        FW89_ICON_QUEUE | FW89_ICON_FILL);
	}
}

static void set_ringtone(const char *path) {
	if (fw89_file_get_kind(path) != FW89_FILE_AUDIO || strlen(path) >= FW89_RINGTONE_SIZE)
		fw89_error_show(fw89_tr("sound.not_a_sound"));
	else if (fw89_ringtone_set(FW89_RINGTONE_CALL, path) < 0)
		fw89_error_show(fw89_tr("sound.save_failed"));
	else
		fw89_toast_show(fw89_tr("music.ringtone_set"), FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
}

/* Files has the list of devices and the transfer. What keeps it from sending is said here, so that
   it doesn't come in front for nothing. */
static void send_song(const char *path) {
	struct fw89_bluetooth_status st;
	char peers[64][18], arg[MUSIC_PATH + 5];
	fw89_bluetooth_get_status(&st);
	if (st.state != FW89_BLUETOOTH_READY) {
		fw89_error_show(fw89_tr(st.state == FW89_BLUETOOTH_OFF ? "files.enable_bt" : "files.bt_changed"));
		return;
	}
	if (!fw89_bluetooth_bonds((char *)peers, sizeof(peers))) {
		fw89_error_show(fw89_tr("files.pair_bt"));
		return;
	}
	snprintf(arg, sizeof(arg), "send:%s", path);
	if (fw89_app_start("files", arg) < 0)
		fw89_error_show(fw89_tr("files.cant_open"));
}

/* Out of the queue, wherever it is there: as a song of the library, or as a file that was opened
   (their numbers come after the library's songs). */
static void dequeue_file(const char *path) {
	uint32_t ids[16], song = fw89_media_find_song_by_path(path);
	uint32_t songs = fw89_media_view_count(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE);
	char other[MUSIC_PATH];
	/* From the end: a place that is left doesn't move the ones before it. */
	for (uint32_t end = fw89_media_view_count(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE); end > 0;) {
		uint32_t from = end > 16 ? end - 16 : 0;
		uint32_t n = fw89_media_view_get_ids(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE, from, ids, end - from);
		for (uint32_t i = n; i-- > 0;)
			if (ids[i] == song ||
			        (ids[i] >= songs && fw89_media_get_song_path(ids[i], other, sizeof(other)) >= 0 &&
			                !strcmp(other, path)))
				fw89_media_queue_remove(from + i);
		end = from;
	}
}

static void delete_done(fw89_screen *s, bool yes) {
	struct music *m = music_of(s);
	fw89_app *app = fw89_screen_app(s);
	char *path = m->target;
	struct fw89_media_now_playing now;
	m->target = NULL;
	if (yes && path) {
		if (unlink(path) != 0 && errno != ENOENT) {
			fw89_error_show(fw89_tr("files.cant_delete"));
		} else {
			dequeue_file(path);
			fw89_media_rescan();
			fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
			if (m->now_s && fw89_media_query_now_playing(&now) == 0 && now.song_id == FW89_MEDIA_NONE)
				music_show_library(app);
		}
	}
	free(path);
}

static void ask_delete(fw89_screen *s, const char *path) {
	struct music *m = music_of(s);
	struct stat st;
	char size[24] = "", text[160];
	bool there = stat(path, &st) == 0;
	bool protected = there && !(st.st_mode & S_IWUSR);
	if (there)
		fw89_format_size(size, sizeof(size), (uint64_t)st.st_size);
	snprintf(text, sizeof(text), "%s%s%s", protected ? fw89_tr("files.err_protected") : "",
	        protected ? " " : "", fw89_tr("files.cant_undo"));
	free(m->target);
	m->target = strdup(path);
	if (!m->target)
		return;
	const struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("files.delete_file"),
	        .subject = fw89_path_file_name(path),
	        .subject_info = there ? size : NULL,
	        .text = text,
	        .accept_label = fw89_tr("files.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_done};
	fw89_dialog_show(s, &d);
}

enum {
	ACT_INFO,
	ACT_RINGTONE,
	ACT_SEND,
	ACT_DELETE
};

/* Which acts this phone has: act I of them, or -1. */
static int song_act(int i) {
	if (i >= ACT_SEND && !fw89_bluetooth_is_supported())
		i++;
	return i >= 0 && i <= ACT_DELETE ? i : -1;
}

unsigned music_song_items(const char **items) {
	static const char *const keys[MUSIC_SONG_ITEMS] = {
	        "music.song_info", "music.set_ringtone", "files.send_bt", "files.delete"};
	unsigned n = 0;
	for (int act; (act = song_act((int)n)) >= 0; n++)
		items[n] = fw89_tr(keys[act]);
	return n;
}

void music_song_act(fw89_screen *s, uint32_t song, int i) {
	char path[MUSIC_PATH];
	int act = song_act(i);
	if (act == ACT_INFO)
		music_push_info(fw89_screen_app(s), song);
	if (act <= ACT_INFO || fw89_media_get_song_path(song, path, sizeof(path)) < 0)
		return;
	if (act == ACT_RINGTONE)
		set_ringtone(path);
	else if (act == ACT_SEND)
		send_song(path);
	else
		ask_delete(s, path);
}

/* --- Library -------------------------------------------------------------------------------- */

static const struct {
	const char *key;
	uint16_t icon;
	int view;
} lib_rows[] = {
        {"music.all_songs", FW89_ICON_MUSIC_NOTE, FW89_MEDIA_VIEW_SONGS},
        {"music.artists", FW89_ICON_MICROPHONE_STAGE, FW89_MEDIA_VIEW_ARTISTS},
        {"music.albums", FW89_ICON_VINYL_RECORD, FW89_MEDIA_VIEW_ALBUMS},
        {"music.genres", FW89_ICON_TAG, FW89_MEDIA_VIEW_GENRES},
        {"music.folders", FW89_ICON_FOLDER_SIMPLE, FW89_MEDIA_VIEW_FOLDERS},
        {"music.playlists", FW89_ICON_PLAYLIST, FW89_MEDIA_VIEW_PLAYLISTS},
        {"music.queue", FW89_ICON_QUEUE, FW89_MEDIA_VIEW_QUEUE},
};
#define LIB_N (sizeof(lib_rows) / sizeof(lib_rows[0]))

static void lib_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = lib_rows[i].icon;
	r->label = fw89_tr(lib_rows[i].key);
	uint32_t n;
	struct fw89_media_now_playing now;
	/* The queue's from the UI's cache: mediad may be opening the track that brought Music up. */
	if (lib_rows[i].view == FW89_MEDIA_VIEW_QUEUE)
		n = fw89_media_get_now_playing(&now) == 0 && now.song_id != FW89_MEDIA_NONE ? now.queue_length : 0;
	else
		n = fw89_media_view_count(lib_rows[i].view, FW89_MEDIA_NONE);
	snprintf(row_value, sizeof(row_value), "%u", (unsigned)n);
	r->tail = FW89_ROW_TAIL_VALUE;
	r->value = row_value;
}

static void scan_tick(void *ctx) {
	struct music *m = ctx;
	struct fw89_media_library_status st;
	if (fw89_media_get_library_status(&st) || !st.scanning) {
		fw89_timer_stop(m->scan_timer);
		m->scan_timer = 0;
	}
	if (m->front && m->front_kind == MK_LIBRARY)
		fw89_screen_rebuild(m->front);
}

static void lib_build(fw89_screen *s) {
	struct music *m = music_of(s);
	char songs[32];
	music_built(s, MK_LIBRARY);
	fw89_screen_set_title(s, fw89_tr("music.library"));
	if (!fw89_media_view_count(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE)) {
		struct fw89_media_library_status st;
		bool scanning = fw89_media_get_library_status(&st) == 0 && st.scanning;
		const char *hint = NULL;
		if (!scanning)
			hint = fw89_tr(fw89_device_has_card_slot() ? "music.no_music_hint" : "music.no_music_phone");
		else if (st.song_count)
			hint = fw89_trn("music.songs_n", st.song_count, songs, sizeof(songs));
		fw89_screen_set_empty_message(s, FW89_ICON_MUSIC_NOTES,
		        fw89_tr(scanning ? "music.scanning" : "music.no_music"), hint);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		if (scanning && !m->scan_timer)
			m->scan_timer = fw89_timer_start_foreground(m->app, 1000, scan_tick, m);
		return;
	}
	fw89_screen_set_list(s, LIB_N, FW89_ROW_SINGLE, lib_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void lib_activate(fw89_screen *s, unsigned row) {
	fw89_app *app = fw89_screen_app(s);
	if (row >= LIB_N)
		return;
	if (lib_rows[row].view == FW89_MEDIA_VIEW_QUEUE)
		music_show_queue(app);
	else
		music_push_view(app, lib_rows[row].view, FW89_MEDIA_NONE, fw89_tr(lib_rows[row].key));
}

const struct fw89_screen_definition music_library_def = {.id = "library",
        .build = lib_build,
        .row_chosen = lib_activate,
        .destroy = music_screen_gone};

/* --- Groups --------------------------------------------------------------------------------- */

static void group_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music_view *v = fw89_screen_data(s);
	struct fw89_media_group g;
	char a[32], b[32];
	int kind = v->view == FW89_MEDIA_VIEW_ARTIST_ALBUMS ? FW89_MEDIA_VIEW_ALBUMS : v->view;
	fw89_media_get_group(kind, id_at(v->view, v->parent, i), &g);
	snprintf(row_label, sizeof(row_label), "%s", g.name);
	r->label = row_label;
	r->label_scrolls = true;
	switch (kind) {
		case FW89_MEDIA_VIEW_ARTISTS:
			if (!g.name[0])
				r->label = fw89_tr("music.unknown_artist");
			snprintf(row_sub, sizeof(row_sub), "%s · %s",
			        fw89_trn("music.albums_n", (long)g.album_count, a, sizeof(a)),
			        fw89_trn("music.songs_n", (long)g.song_count, b, sizeof(b)));
			r->second_line = row_sub;
			break;
		case FW89_MEDIA_VIEW_ALBUMS:
			if (!g.name[0])
				r->label = fw89_tr("music.unknown_album");
			r->icon = FW89_ICON_VINYL_RECORD;
			if (g.year)
				snprintf(row_sub, sizeof(row_sub), "%s · %u",
				        music_or(g.subtitle, "music.unknown_artist"), (unsigned)g.year);
			else
				snprintf(row_sub, sizeof(row_sub), "%s", music_or(g.subtitle, "music.unknown_artist"));
			r->second_line = row_sub;
			r->second_line_scrolls = true;
			break;
		case FW89_MEDIA_VIEW_GENRES:
			if (!g.name[0])
				r->label = fw89_tr("music.no_genre");
			r->icon = FW89_ICON_TAG;
			break;
		case FW89_MEDIA_VIEW_FOLDERS:
			r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
			r->accent_icon = true;
			r->second_line_scrolls = true;
			snprintf(row_sub, sizeof(row_sub), "%s", g.subtitle);
			r->second_line = row_sub;
			break;
		default:
			r->icon = FW89_ICON_PLAYLIST;
			break;
	}
	if (kind != FW89_MEDIA_VIEW_ARTISTS && kind != FW89_MEDIA_VIEW_ALBUMS) {
		snprintf(row_value, sizeof(row_value), "%u", (unsigned)g.song_count);
		r->tail = FW89_ROW_TAIL_VALUE;
		r->value = row_value;
	}
}

static int group_kind(int view) {
	return view == FW89_MEDIA_VIEW_ARTISTS || view == FW89_MEDIA_VIEW_ALBUMS || view == FW89_MEDIA_VIEW_FOLDERS ||
	                       view == FW89_MEDIA_VIEW_ARTIST_ALBUMS
	               ? FW89_ROW_DOUBLE
	               : FW89_ROW_SINGLE;
}

static void group_build(fw89_screen *s) {
	struct music_view *v = fw89_screen_data(s);
	music_built(s, MK_LIST);
	fw89_title_data(s, v->title);
	uint32_t n = fw89_media_view_count(v->view, v->parent);
	if (!n) {
		fw89_screen_set_empty_message(s, FW89_ICON_MUSIC_NOTE, fw89_tr("music.no_songs"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_screen_set_list(s, n, group_kind(v->view), group_row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void group_activate(fw89_screen *s, unsigned row) {
	struct music_view *v = fw89_screen_data(s);
	struct fw89_media_group g;
	uint32_t id = id_at(v->view, v->parent, row);
	int kind = v->view == FW89_MEDIA_VIEW_ARTIST_ALBUMS ? FW89_MEDIA_VIEW_ALBUMS : v->view;
	if (fw89_media_get_group(kind, id, &g))
		return;
	const char *title = g.name;
	int next;
	switch (kind) {
		case FW89_MEDIA_VIEW_ARTISTS:
			next = FW89_MEDIA_VIEW_ARTIST_ALBUMS;
			title = music_or(g.name, "music.unknown_artist");
			break;
		case FW89_MEDIA_VIEW_ALBUMS:
			next = FW89_MEDIA_VIEW_ALBUM_SONGS;
			title = music_or(g.name, "music.unknown_album");
			break;
		case FW89_MEDIA_VIEW_GENRES:
			next = FW89_MEDIA_VIEW_GENRE_SONGS;
			title = music_or(g.name, "music.no_genre");
			break;
		case FW89_MEDIA_VIEW_FOLDERS:
			next = FW89_MEDIA_VIEW_FOLDER_SONGS;
			break;
		default:
			next = FW89_MEDIA_VIEW_PLAYLIST_SONGS;
			break;
	}
	music_push_view(fw89_screen_app(s), next, id, title);
}

/* The view of a group's songs. */
static int songs_of(int view) {
	return view == FW89_MEDIA_VIEW_ARTISTS     ? FW89_MEDIA_VIEW_ARTIST_SONGS
	       : view == FW89_MEDIA_VIEW_GENRES    ? FW89_MEDIA_VIEW_GENRE_SONGS
	       : view == FW89_MEDIA_VIEW_FOLDERS   ? FW89_MEDIA_VIEW_FOLDER_SONGS
	       : view == FW89_MEDIA_VIEW_PLAYLISTS ? FW89_MEDIA_VIEW_PLAYLIST_SONGS
	                                   : FW89_MEDIA_VIEW_ALBUM_SONGS;
}

static void group_chosen(fw89_screen *s, int index) {
	struct music_view *v = fw89_screen_data(s);
	fw89_app *app = fw89_screen_app(s);
	const struct pick p = {
	        .view = songs_of(v->view), .parent = id_at(v->view, v->parent, fw89_list_focused_row(s))};
	uint32_t first = 0, n;
	if (index < 0)
		return;
	/* A playlist may have none in the library. */
	if (!(n = fw89_media_view_count(p.view, p.parent))) {
		fw89_toast_show(fw89_tr("music.no_songs"), FW89_ICON_MUSIC_NOTE);
		return;
	}
	if (index >= 2) {
		enqueue(app, &p, index == 2);
		return;
	}
	if (index == 1) {
		struct timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		first = (uint32_t)(t.tv_nsec / 1000) % n;
		fw89_media_set_shuffle(true);
	}
	if (music_started(fw89_media_play_view(p.view, p.parent, first)))
		music_show_now(app);
}

static bool group_menu(fw89_screen *s, const struct fw89_key *k) {
	struct music_view *v = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return page_key(s, k, fw89_media_view_count(v->view, v->parent), group_kind(v->view));
	if (!fw89_media_view_count(v->view, v->parent))
		return true;
	const char *items[] = {fw89_tr("music.play"), fw89_tr("music.shuffle"),
	        fw89_tr("music.play_next_all"), fw89_tr("music.add_to_queue")};
	fw89_sheet(s, fw89_tr("ui.options"), items, sizeof(items) / sizeof(items[0]), 0, group_chosen);
	return true;
}

const struct fw89_screen_definition music_groups_def = {.id = "groups",
        .build = group_build,
        .key = group_menu,
        .row_chosen = group_activate,
        .destroy = view_gone,
        .switcher_subtitle = view_where};

/* --- Songs ---------------------------------------------------------------------------------- */

static void song_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music_view *v = fw89_screen_data(s);
	struct fw89_media_song song;
	fw89_media_get_song(id_at(v->view, v->parent, i), &song);
	snprintf(row_label, sizeof(row_label), "%s", song.title);
	r->label = row_label;
	r->label_scrolls = true;
	music_mmss(row_value, sizeof(row_value), song.duration_ms);
	r->tail = FW89_ROW_TAIL_VALUE;
	r->value = row_value;
	if (v->view == FW89_MEDIA_VIEW_ALBUM_SONGS) {
		snprintf(row_num, sizeof(row_num), "%u", (unsigned)song.track_number);
		r->number = song.track_number ? row_num : "–";
		return;
	}
	snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.artist, "music.unknown_artist"));
	r->second_line = row_sub;
	r->second_line_scrolls = true;
}

static int song_kind(int view) {
	return view == FW89_MEDIA_VIEW_ALBUM_SONGS ? FW89_ROW_SINGLE : FW89_ROW_DOUBLE;
}

static void song_build(fw89_screen *s) {
	struct music_view *v = fw89_screen_data(s);
	music_built(s, MK_LIST);
	fw89_title_data(s, v->title);
	uint32_t n = fw89_media_view_count(v->view, v->parent);
	if (!n) {
		fw89_screen_set_empty_message(s, FW89_ICON_MUSIC_NOTE, fw89_tr("music.no_songs"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_screen_set_list(s, n, song_kind(v->view), song_row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_PLAY, fw89_tr("ui.back"));
}

static void play_from(fw89_screen *s, unsigned row) {
	struct music_view *v = fw89_screen_data(s);
	if (music_started(fw89_media_play_view(v->view, v->parent, row)))
		music_show_now(fw89_screen_app(s));
}

#define SONG_OWN 3 /* the entries before music_song_items() */

static void song_chosen(fw89_screen *s, int index) {
	struct music_view *v = fw89_screen_data(s);
	unsigned row = fw89_list_focused_row(s);
	uint32_t id = id_at(v->view, v->parent, row);
	if (index == 0)
		play_from(s, row);
	else if (index == 1 || index == 2)
		enqueue(fw89_screen_app(s), &(struct pick){.view = FW89_MEDIA_VIEW_COUNT, .song = id}, index == 1);
	else if (index >= SONG_OWN)
		music_song_act(s, id, index - SONG_OWN);
}

static bool song_key(fw89_screen *s, const struct fw89_key *k) {
	struct music_view *v = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return page_key(s, k, fw89_media_view_count(v->view, v->parent), song_kind(v->view));
	if (!fw89_media_view_count(v->view, v->parent))
		return true;
	const char *items[SONG_OWN + MUSIC_SONG_ITEMS] = {
	        fw89_tr("music.play"), fw89_tr("music.play_next"), fw89_tr("music.add_to_queue")};
	unsigned n = SONG_OWN + music_song_items(items + SONG_OWN);
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, song_chosen);
	return true;
}

const struct fw89_screen_definition music_songs_def = {.id = "songs",
        .build = song_build,
        .key = song_key,
        .row_chosen = play_from,
        .destroy = view_gone,
        .switcher_subtitle = view_where};

/* --- Queue ---------------------------------------------------------------------------------- */

static void queue_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music *m = music_of(s);
	struct fw89_media_song song;
	if (fw89_media_get_song(id_at(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE, i), &song) == 0) {
		snprintf(row_label, sizeof(row_label), "%s", song.title);
		snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.artist, "music.unknown_artist"));
		r->label = row_label;
		r->second_line = row_sub;
		r->label_scrolls = true;
		r->second_line_scrolls = true;
	} else
		r->label = fw89_tr("ui.unavailable");
	if (i == m->now.queue_position) {
		r->icon = FW89_ICON_PLAY | FW89_ICON_FILL;
		r->accent_icon = true;
	} else {
		snprintf(row_num, sizeof(row_num), "%u", i + 1);
		r->number = row_num;
	}
}

static void queue_build(fw89_screen *s) {
	struct music *m = music_of(s);
	music_built(s, MK_QUEUE);
	fw89_screen_set_title(s, fw89_tr("music.queue"));
	fw89_screen_set_title_progress(s, music_progress(m));
	if (!m->now.queue_length) {
		fw89_screen_set_empty_message(s, FW89_ICON_QUEUE, fw89_tr("music.queue_empty"),
		        fw89_tr("music.queue_empty_hint"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	unsigned focus = m->now.queue_position < m->now.queue_length ? m->now.queue_position : 0;
	fw89_screen_set_list(s, m->now.queue_length, FW89_ROW_DOUBLE, queue_row, focus);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_PLAY, fw89_tr("ui.back"));
}

static void queue_activate(fw89_screen *s, unsigned row) {
	(void)s;
	music_started(fw89_media_queue_play(row));
}

static void clear_answered(fw89_screen *s, bool yes) {
	(void)s;
	if (yes)
		fw89_media_queue_clear();
}

static void ask_clear(fw89_screen *s) {
	const struct fw89_dialog d = {.icon = FW89_ICON_QUEUE,
	        .title = fw89_tr("music.clear_ask"),
	        .text = fw89_tr("music.clear_text"),
	        .accept_label = fw89_tr("ui.clear"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = clear_answered};
	fw89_dialog_show(s, &d);
}

static void queue_chosen(fw89_screen *s, int index) {
	unsigned row = fw89_list_focused_row(s);
	if (index == 0)
		music_started(fw89_media_queue_play(row));
	else if (index == 1)
		fw89_media_queue_remove(row);
	else if (index == 2)
		ask_clear(s);
	else if (index == 3)
		music_push_info(fw89_screen_app(s), id_at(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE, row));
}

static bool queue_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return page_key(s, k, m->now.queue_length, FW89_ROW_DOUBLE);
	if (!m->now.queue_length)
		return true;
	const char *items[] = {fw89_tr("music.play"), fw89_tr("music.remove"),
	        fw89_tr("music.clear_queue"), fw89_tr("music.song_info")};
	fw89_sheet(s, fw89_tr("ui.options"), items, sizeof(items) / sizeof(items[0]), 0, queue_chosen);
	return true;
}

const struct fw89_screen_definition music_queue_def = {.id = "queue",
        .build = queue_build,
        .key = queue_key,
        .row_chosen = queue_activate,
        .destroy = music_screen_gone};

/* --- Song info ------------------------------------------------------------------------------ */

enum {
	INFO_TITLE,
	INFO_ARTIST,
	INFO_ALBUM,
	INFO_YEAR,
	INFO_GENRE,
	INFO_TRACK,
	INFO_LENGTH,
	INFO_FORMAT,
	INFO_TAGS,
	INFO_COVER,
	INFO_FILE,
	INFO_SIZE,
	INFO_N
};

static const char *const info_keys[INFO_N] = {"music.info_title", "music.info_artist",
        "music.info_album", "music.info_year", "music.info_genre", "music.info_track",
        "music.info_length", "music.info_format", "music.info_tags", "music.info_cover",
        "music.info_file", "music.info_size"};

static void tag_names(uint16_t t, char *buf, size_t len) {
	static const struct {
		uint16_t bit;
		const char *name;
	} names[] = {{FW89_MEDIA_TAG_ID3V24, "ID3v2.4"}, {FW89_MEDIA_TAG_ID3V23, "ID3v2.3"},
	        {FW89_MEDIA_TAG_ID3V22, "ID3v2.2"}, {FW89_MEDIA_TAG_ID3V1, "ID3v1"}, {FW89_MEDIA_TAG_MP4, "MP4"},
	        {FW89_MEDIA_TAG_VORBIS, "Vorbis comments"}, {FW89_MEDIA_TAG_RIFF, "RIFF INFO"}};
	size_t n = 0;
	buf[0] = '\0';
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (t & names[i].bit)
			n += (size_t)snprintf(
			        buf + n, n < len ? len - n : 0, "%s%s", n ? ", " : "", names[i].name);
	if (!buf[0])
		snprintf(buf, len, "%s", fw89_tr("music.none"));
}

/* A copy: the song's id is another song's once the library changes. */
struct song_info {
	struct fw89_media_song song;
	char path[FW89_MEDIA_TEXT_SIZE + 64];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct song_info *in = fw89_screen_data(s);
	const struct fw89_media_song song = in->song;
	r->label = fw89_tr(info_keys[i]);
	r->second_line_large = true;
	r->second_line_scrolls = true;
	r->second_line = row_sub;
	switch (i) {
		case INFO_TITLE:
			snprintf(row_sub, sizeof(row_sub), "%s", song.title);
			break;
		case INFO_ARTIST:
			snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.artist, "music.unknown_artist"));
			break;
		case INFO_ALBUM:
			snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.album, "music.unknown_album"));
			break;
		case INFO_YEAR:
			snprintf(row_sub, sizeof(row_sub), song.year ? "%u" : "—", (unsigned)song.year);
			break;
		case INFO_GENRE:
			snprintf(row_sub, sizeof(row_sub), "%s", song.genre[0] ? song.genre : "—");
			break;
		case INFO_TRACK:
			snprintf(row_sub, sizeof(row_sub), song.track_number ? "%u" : "—", (unsigned)song.track_number);
			break;
		case INFO_LENGTH:
			music_mmss(row_sub, sizeof(row_sub), song.duration_ms);
			break;
		case INFO_FORMAT:
			if (song.bitrate_kbps)
				snprintf(row_sub, sizeof(row_sub), "%s, %u kbit/s",
				        fw89_media_format_name(song.format), (unsigned)song.bitrate_kbps);
			else
				snprintf(row_sub, sizeof(row_sub), "%s", fw89_media_format_name(song.format));
			break;
		case INFO_TAGS:
			tag_names(song.tag_types, row_sub, sizeof(row_sub));
			break;
		case INFO_COVER:
			snprintf(row_sub, sizeof(row_sub), "%s",
			        fw89_tr(song.cover_source == FW89_MEDIA_COVER_EMBEDDED ? "music.cover_embedded"
			                : song.cover_source == FW89_MEDIA_COVER_FOLDER ? "music.cover_folder"
			                                                         : "music.none"));
			break;
		case INFO_FILE:
			snprintf(row_sub, sizeof(row_sub), "%s", in->path);
			break;
		default:
			fw89_format_size(row_sub, sizeof(row_sub), song.file_size);
			break;
	}
}

static void info_build(fw89_screen *s) {
	music_built(s, MK_INFO);
	fw89_screen_set_title(s, fw89_tr("music.song_info"));
	struct song_info *in = fw89_screen_data(s);
	uint32_t id = fw89_media_find_song_by_path(in->path);
	if (id != FW89_MEDIA_NONE)
		fw89_media_get_song(id, &in->song);
	fw89_screen_set_list(s, INFO_N, FW89_ROW_DOUBLE, info_row, 0);
	fw89_screen_set_softkeys(s,
	        in->path[0] && in->song.format == FW89_MEDIA_FORMAT_MP3 ? fw89_tr("files.edit_tags") : NULL,
	        FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_gone(fw89_screen *s) {
	music_screen_gone(s);
	free(fw89_screen_data(s));
}

static bool info_key(fw89_screen *s, const struct fw89_key *k) {
	struct song_info *in = fw89_screen_data(s);
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT || k->type != FW89_KEY_PRESS ||
	        in->song.format != FW89_MEDIA_FORMAT_MP3 || !in->path[0])
		return false;
	char arg[sizeof(in->path) + 5];
	snprintf(arg, sizeof(arg), "tags:%s", in->path);
	if (fw89_app_start("files", arg) < 0)
		fw89_error_show(fw89_tr("files.cant_open"));
	return true;
}
const struct fw89_screen_definition music_info_def = {
        .key = info_key, .id = "song-info", .build = info_build, .destroy = info_gone};

void music_push_info(fw89_app *app, uint32_t song) {
	struct song_info *in = calloc(1, sizeof(*in));
	if (!in)
		return;
	if (fw89_media_get_song(song, &in->song)) {
		free(in);
		return;
	}
	if (fw89_media_get_song_path(song, in->path, sizeof(in->path)) < 0)
		in->path[0] = '\0';
	struct music *m = fw89_app_data(app);
	/* From a list it is one of the library's screens. */
	if (!m->now_s && !m->queue_s)
		music_push_library(app, &music_info_def, in);
	else if (!fw89_screen_push(app, &music_info_def, in))
		free(in);
}
