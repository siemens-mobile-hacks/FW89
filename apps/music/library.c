/* SPDX-License-Identifier: MIT */
/*
 * The Music app's lists (music.h): the library, groups (artists, albums, genres, folders,
 * playlists), songs, the queue and song info. Rows are read from the library when they come on
 * screen; every list follows the library when mediad scans again (music.c rebuilds it).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"

/* Row texts: the row functions fill one row at a time, and the UI copies them. */
static char row_label[FW89_MEDIA_TEXT], row_sub[FW89_MEDIA_TEXT + 64], row_value[24], row_num[12];

static uint32_t id_at(int view, uint32_t parent, unsigned i) {
	uint32_t id = FW89_MEDIA_NONE;
	fw89_media_ids(view, parent, i, &id, 1);
	return id;
}

static void view_gone(fw89_screen *s) {
	struct music_view *v = fw89_screen_ctx(s);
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
	struct music_view *v = fw89_screen_ctx(s);
	return v->title;
}

/* The top-level view that lists a view's parents; -1 for one without a parent. */
static int parents_of(int view) {
	switch (view) {
		case FW89_MV_ARTIST_ALBUMS:
			return FW89_MV_ARTISTS;
		case FW89_MV_ALBUM_SONGS:
			return FW89_MV_ALBUMS;
		case FW89_MV_GENRE_SONGS:
			return FW89_MV_GENRES;
		case FW89_MV_FOLDER_SONGS:
			return FW89_MV_FOLDERS;
		case FW89_MV_PLAYLIST_SONGS:
			return FW89_MV_PLAYLISTS;
		default:
			return -1;
	}
}

/* What tells a group from the others of its kind in any library: its name and artist, or its
   path. A folder's path comes from one of its songs, as the group's own is cut short. */
static bool group_key(int kind, uint32_t id, char *buf, size_t len) {
	if (kind == FW89_MV_FOLDERS) {
		if (fw89_media_path(id_at(FW89_MV_FOLDER_SONGS, id, 0), buf, len) < 0)
			return false;
		char *slash = strrchr(buf, '/');
		if (slash)
			*slash = '\0';
		return slash != NULL;
	}
	struct fw89_media_group g;
	if (fw89_media_group(kind, id, &g))
		return false;
	snprintf(buf, len, "%s\n%s", g.name, g.sub);
	return true;
}

void music_views_follow(struct music *m) {
	char key[512];
	for (struct music_view *v = m->views; v; v = v->next) {
		int kind = parents_of(v->view);
		if (!v->key || (group_key(kind, v->parent, key, sizeof(key)) && !strcmp(key, v->key)))
			continue;
		uint32_t n = fw89_media_count(kind, FW89_MEDIA_NONE);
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
	bool songs = view == FW89_MV_SONGS || view == FW89_MV_ALBUM_SONGS ||
	             view == FW89_MV_GENRE_SONGS || view == FW89_MV_FOLDER_SONGS ||
	             view == FW89_MV_PLAYLIST_SONGS;
	v->next = m->views;
	m->views = v;
	if (!fw89_screen_push(app, songs ? &music_songs_def : &music_groups_def, v)) {
		m->views = v->next;
		free(v->key);
		free(v);
	}
}

/* --- Library -------------------------------------------------------------------------------- */

static const struct {
	const char *key;
	uint16_t icon;
	int view;
} lib_rows[] = {
        {"music.all_songs", FW89_ICON_MUSIC_NOTE, FW89_MV_SONGS},
        {"music.artists", FW89_ICON_MICROPHONE_STAGE, FW89_MV_ARTISTS},
        {"music.albums", FW89_ICON_VINYL_RECORD, FW89_MV_ALBUMS},
        {"music.genres", FW89_ICON_TAG, FW89_MV_GENRES},
        {"music.folders", FW89_ICON_FOLDER_SIMPLE, FW89_MV_FOLDERS},
        {"music.playlists", FW89_ICON_PLAYLIST, FW89_MV_PLAYLISTS},
        {"music.queue", FW89_ICON_QUEUE, FW89_MV_QUEUE},
};
#define LIB_N (sizeof(lib_rows) / sizeof(lib_rows[0]))

static void lib_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = lib_rows[i].icon;
	r->label = fw89_tr(lib_rows[i].key);
	uint32_t n;
	struct fw89_now now;
	/* The queue's from the UI's cache: mediad may be opening the track that brought Music up. */
	if (lib_rows[i].view == FW89_MV_QUEUE)
		n = fw89_media_now_cached(&now) == 0 && now.song != FW89_MEDIA_NONE ? now.len : 0;
	else
		n = fw89_media_count(lib_rows[i].view, FW89_MEDIA_NONE);
	snprintf(row_value, sizeof(row_value), "%u", (unsigned)n);
	r->tail = FW89_TAIL_VALUE;
	r->value = row_value;
}

static void lib_build(fw89_screen *s) {
	music_built(s, MK_LIBRARY);
	fw89_title(s, fw89_tr("music.library"));
	if (!fw89_media_count(FW89_MV_SONGS, FW89_MEDIA_NONE)) {
		struct fw89_media_status st;
		bool scanning = fw89_media_status(&st) == 0 && st.scanning;
		fw89_empty(s, FW89_ICON_MUSIC_NOTES,
		        fw89_tr(scanning ? "music.scanning" : "music.no_music"),
		        scanning ? NULL
		                 : fw89_tr(fw89_has_card_slot() ? "music.no_music_hint"
		                                                : "music.no_music_phone"));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_list(s, LIB_N, FW89_ROW_SINGLE, lib_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void lib_activate(fw89_screen *s, unsigned row) {
	fw89_app *app = fw89_screen_app(s);
	if (row >= LIB_N)
		return;
	if (lib_rows[row].view == FW89_MV_QUEUE)
		music_push_queue(app);
	else
		music_push_view(app, lib_rows[row].view, FW89_MEDIA_NONE, fw89_tr(lib_rows[row].key));
}

const struct fw89_screen_def music_library_def = {.id = "library",
        .build = lib_build,
        .activate = lib_activate,
        .destroy = music_screen_gone};

/* --- Groups --------------------------------------------------------------------------------- */

static void group_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music_view *v = fw89_screen_ctx(s);
	struct fw89_media_group g;
	char a[32], b[32];
	int kind = v->view == FW89_MV_ARTIST_ALBUMS ? FW89_MV_ALBUMS : v->view;
	fw89_media_group(kind, id_at(v->view, v->parent, i), &g);
	snprintf(row_label, sizeof(row_label), "%s", g.name);
	r->label = row_label;
	r->flags = FW89_ROW_DATA;
	switch (kind) {
		case FW89_MV_ARTISTS:
			if (!g.name[0])
				r->label = fw89_tr("music.unknown_artist");
			snprintf(row_sub, sizeof(row_sub), "%s · %s",
			        fw89_trn("music.albums_n", (long)g.albums, a, sizeof(a)),
			        fw89_trn("music.songs_n", (long)g.songs, b, sizeof(b)));
			r->sub = row_sub;
			break;
		case FW89_MV_ALBUMS:
			if (!g.name[0])
				r->label = fw89_tr("music.unknown_album");
			r->icon = FW89_ICON_VINYL_RECORD;
			if (g.year)
				snprintf(row_sub, sizeof(row_sub), "%s · %u",
				        music_or(g.sub, "music.unknown_artist"), (unsigned)g.year);
			else
				snprintf(row_sub, sizeof(row_sub), "%s", music_or(g.sub, "music.unknown_artist"));
			r->sub = row_sub;
			r->flags |= FW89_ROW_DATA2;
			break;
		case FW89_MV_GENRES:
			if (!g.name[0])
				r->label = fw89_tr("music.no_genre");
			r->icon = FW89_ICON_TAG;
			break;
		case FW89_MV_FOLDERS:
			r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
			r->flags |= FW89_ROW_ACCENT | FW89_ROW_DATA2;
			snprintf(row_sub, sizeof(row_sub), "%s", g.sub);
			r->sub = row_sub;
			break;
		default:
			r->icon = FW89_ICON_PLAYLIST;
			break;
	}
	if (kind != FW89_MV_ARTISTS && kind != FW89_MV_ALBUMS) {
		snprintf(row_value, sizeof(row_value), "%u", (unsigned)g.songs);
		r->tail = FW89_TAIL_VALUE;
		r->value = row_value;
	}
}

static int group_kind(int view) {
	return view == FW89_MV_ARTISTS || view == FW89_MV_ALBUMS || view == FW89_MV_FOLDERS ||
	                       view == FW89_MV_ARTIST_ALBUMS
	               ? FW89_ROW_DOUBLE
	               : FW89_ROW_SINGLE;
}

static void group_build(fw89_screen *s) {
	struct music_view *v = fw89_screen_ctx(s);
	music_built(s, MK_LIST);
	fw89_title_data(s, v->title);
	uint32_t n = fw89_media_count(v->view, v->parent);
	if (!n) {
		fw89_empty(s, FW89_ICON_MUSIC_NOTE, fw89_tr("music.no_songs"), NULL);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_list(s, n, group_kind(v->view), group_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void group_activate(fw89_screen *s, unsigned row) {
	struct music_view *v = fw89_screen_ctx(s);
	struct fw89_media_group g;
	uint32_t id = id_at(v->view, v->parent, row);
	int kind = v->view == FW89_MV_ARTIST_ALBUMS ? FW89_MV_ALBUMS : v->view;
	if (fw89_media_group(kind, id, &g))
		return;
	const char *title = g.name;
	int next;
	switch (kind) {
		case FW89_MV_ARTISTS:
			next = FW89_MV_ARTIST_ALBUMS;
			title = music_or(g.name, "music.unknown_artist");
			break;
		case FW89_MV_ALBUMS:
			next = FW89_MV_ALBUM_SONGS;
			title = music_or(g.name, "music.unknown_album");
			break;
		case FW89_MV_GENRES:
			next = FW89_MV_GENRE_SONGS;
			title = music_or(g.name, "music.no_genre");
			break;
		case FW89_MV_FOLDERS:
			next = FW89_MV_FOLDER_SONGS;
			break;
		default:
			next = FW89_MV_PLAYLIST_SONGS;
			break;
	}
	music_push_view(fw89_screen_app(s), next, id, title);
}

const struct fw89_screen_def music_groups_def = {.id = "groups",
        .build = group_build,
        .activate = group_activate,
        .destroy = view_gone,
        .where = view_where};

/* --- Songs ---------------------------------------------------------------------------------- */

static void song_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music_view *v = fw89_screen_ctx(s);
	struct fw89_song song;
	fw89_media_song(id_at(v->view, v->parent, i), &song);
	snprintf(row_label, sizeof(row_label), "%s", song.title);
	r->label = row_label;
	r->flags = FW89_ROW_DATA;
	music_mmss(row_value, sizeof(row_value), song.duration_ms);
	r->tail = FW89_TAIL_VALUE;
	r->value = row_value;
	if (v->view == FW89_MV_ALBUM_SONGS) {
		snprintf(row_num, sizeof(row_num), "%u", (unsigned)song.track_no);
		r->num = song.track_no ? row_num : "–";
		return;
	}
	snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.artist, "music.unknown_artist"));
	r->sub = row_sub;
	r->flags |= FW89_ROW_DATA2;
}

static void song_build(fw89_screen *s) {
	struct music_view *v = fw89_screen_ctx(s);
	music_built(s, MK_LIST);
	fw89_title_data(s, v->title);
	uint32_t n = fw89_media_count(v->view, v->parent);
	if (!n) {
		fw89_empty(s, FW89_ICON_MUSIC_NOTE, fw89_tr("music.no_songs"), NULL);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_list(
	        s, n, v->view == FW89_MV_ALBUM_SONGS ? FW89_ROW_SINGLE : FW89_ROW_DOUBLE, song_row, 0);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_PLAY, fw89_tr("ui.back"));
}

static void play_from(fw89_screen *s, unsigned row) {
	struct music_view *v = fw89_screen_ctx(s);
	if (fw89_media_play(v->view, v->parent, row) == 0)
		music_push_now(fw89_screen_app(s));
}

static void song_chosen(fw89_screen *s, int index) {
	struct music_view *v = fw89_screen_ctx(s);
	unsigned row = fw89_list_focus(s);
	uint32_t id = id_at(v->view, v->parent, row);
	struct fw89_now now;
	switch (index) {
		case 0:
			play_from(s, row);
			break;
		case 1:
		case 2:
			if (fw89_media_now(&now) == 0 && now.song == FW89_MEDIA_NONE) {
				/* Nothing queued: the song plays on its own. */
				if (fw89_media_enqueue(id, false) == 0)
					fw89_media_jump(0);
				break;
			}
			if (fw89_media_enqueue(id, index == 1) == 0)
				fw89_toast(fw89_tr(index == 1 ? "music.plays_next" : "music.added"),
				        FW89_ICON_QUEUE | FW89_ICON_FILL);
			break;
		case 3:
			music_push_info(fw89_screen_app(s), id);
			break;
		default:
			break;
	}
}

static bool song_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	struct music_view *v = fw89_screen_ctx(s);
	if (!fw89_media_count(v->view, v->parent))
		return true;
	const char *items[] = {fw89_tr("music.play"), fw89_tr("music.play_next"),
	        fw89_tr("music.add_to_queue"), fw89_tr("music.song_info")};
	fw89_sheet(s, fw89_tr("ui.options"), items, sizeof(items) / sizeof(items[0]), 0, song_chosen);
	return true;
}

const struct fw89_screen_def music_songs_def = {.id = "songs",
        .build = song_build,
        .key = song_key,
        .activate = play_from,
        .destroy = view_gone,
        .where = view_where};

/* --- Queue ---------------------------------------------------------------------------------- */

static void queue_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct music *m = music_of(s);
	struct fw89_song song;
	if (fw89_media_song(id_at(FW89_MV_QUEUE, FW89_MEDIA_NONE, i), &song) == 0) {
		snprintf(row_label, sizeof(row_label), "%s", song.title);
		snprintf(row_sub, sizeof(row_sub), "%s", music_or(song.artist, "music.unknown_artist"));
		r->label = row_label;
		r->sub = row_sub;
		r->flags = FW89_ROW_DATA | FW89_ROW_DATA2;
	} else
		r->label = fw89_tr("ui.unavailable");
	if (i == m->now.pos) {
		r->icon = FW89_ICON_PLAY | FW89_ICON_FILL;
		r->flags |= FW89_ROW_ACCENT;
	} else {
		snprintf(row_num, sizeof(row_num), "%u", i + 1);
		r->num = row_num;
	}
}

static void queue_build(fw89_screen *s) {
	struct music *m = music_of(s);
	music_built(s, MK_QUEUE);
	fw89_title(s, fw89_tr("music.queue"));
	if (!m->now.len) {
		fw89_empty(s, FW89_ICON_QUEUE, fw89_tr("music.queue_empty"),
		        fw89_tr("music.queue_empty_hint"));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	unsigned focus = m->now.pos < m->now.len ? m->now.pos : 0;
	fw89_list(s, m->now.len, FW89_ROW_DOUBLE, queue_row, focus);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_PLAY, fw89_tr("ui.back"));
}

static void queue_activate(fw89_screen *s, unsigned row) {
	(void)s;
	fw89_media_jump(row);
}

static void queue_chosen(fw89_screen *s, int index) {
	if (index == 0)
		fw89_media_dequeue(fw89_list_focus(s));
	else if (index == 1)
		fw89_media_clear();
}

static bool queue_key(fw89_screen *s, const struct fw89_key *k) {
	struct music *m = music_of(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	if (!m->now.len)
		return true;
	const char *items[] = {fw89_tr("music.remove"), fw89_tr("music.clear_queue")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 2, 0, queue_chosen);
	return true;
}

const struct fw89_screen_def music_queue_def = {.id = "queue",
        .build = queue_build,
        .key = queue_key,
        .activate = queue_activate,
        .destroy = music_screen_gone};

void music_push_queue(fw89_app *app) {
	fw89_screen_push(app, &music_queue_def, NULL);
}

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
	} names[] = {{FW89_TAG_ID3V24, "ID3v2.4"}, {FW89_TAG_ID3V23, "ID3v2.3"},
	        {FW89_TAG_ID3V22, "ID3v2.2"}, {FW89_TAG_ID3V1, "ID3v1"}, {FW89_TAG_MP4, "MP4"},
	        {FW89_TAG_VORBIS, "Vorbis comments"}, {FW89_TAG_RIFF, "RIFF INFO"}};
	size_t n = 0;
	buf[0] = '\0';
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (t & names[i].bit)
			n += (size_t)snprintf(
			        buf + n, n < len ? len - n : 0, "%s%s", n ? ", " : "", names[i].name);
	if (!buf[0])
		snprintf(buf, len, "%s", fw89_tr("music.none"));
}

static void size_text(uint32_t bytes, char *buf, size_t len) {
	if (bytes >= 1024 * 1024)
		snprintf(buf, len, "%u.%u MB", (unsigned)(bytes / (1024 * 1024)),
		        (unsigned)(bytes % (1024 * 1024) * 10 / (1024 * 1024)));
	else
		snprintf(buf, len, "%u KB", (unsigned)((bytes + 1023) / 1024));
}

/* A copy: the song's id is another song's once the library changes. */
struct song_info {
	struct fw89_song song;
	char path[FW89_MEDIA_TEXT + 64];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct song_info *in = fw89_screen_ctx(s);
	const struct fw89_song song = in->song;
	r->label = fw89_tr(info_keys[i]);
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
	r->sub = row_sub;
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
			snprintf(row_sub, sizeof(row_sub), song.track_no ? "%u" : "—", (unsigned)song.track_no);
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
			        fw89_tr(song.cover_source == FW89_COVER_EMBEDDED ? "music.cover_embedded"
			                : song.cover_source == FW89_COVER_FOLDER ? "music.cover_folder"
			                                                         : "music.none"));
			break;
		case INFO_FILE:
			snprintf(row_sub, sizeof(row_sub), "%s", in->path);
			break;
		default:
			size_text(song.size, row_sub, sizeof(row_sub));
			break;
	}
}

static void info_build(fw89_screen *s) {
	music_built(s, MK_INFO);
	fw89_title(s, fw89_tr("music.song_info"));
	struct song_info *in = fw89_screen_ctx(s);
	uint32_t id = fw89_media_song_at(in->path);
	if (id != FW89_MEDIA_NONE)
		fw89_media_song(id, &in->song);
	fw89_list(s, INFO_N, FW89_ROW_DOUBLE, info_row, 0);
	fw89_softkeys(s,
	        in->path[0] && in->song.format == FW89_FMT_MP3 ? fw89_tr("files.edit_tags") : NULL,
	        FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_gone(fw89_screen *s) {
	music_screen_gone(s);
	free(fw89_screen_ctx(s));
}

static bool info_key(fw89_screen *s, const struct fw89_key *k) {
	struct song_info *in = fw89_screen_ctx(s);
	if (k->role != FW89_ROLE_SOFT_LEFT || k->type != FW89_KEY_PRESS ||
	        in->song.format != FW89_FMT_MP3 || !in->path[0])
		return false;
	char arg[sizeof(in->path) + 5];
	snprintf(arg, sizeof(arg), "tags:%s", in->path);
	if (fw89_app_start("files", arg) < 0)
		fw89_error(fw89_tr("files.cant_open"));
	return true;
}
const struct fw89_screen_def music_info_def = {
        .key = info_key, .id = "song-info", .build = info_build, .destroy = info_gone};

void music_push_info(fw89_app *app, uint32_t song) {
	struct song_info *in = calloc(1, sizeof(*in));
	if (!in)
		return;
	if (fw89_media_song(song, &in->song)) {
		free(in);
		return;
	}
	if (fw89_media_path(song, in->path, sizeof(in->path)) < 0)
		in->path[0] = '\0';
	if (!fw89_screen_push(app, &music_info_def, in))
		free(in);
}
