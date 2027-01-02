/* SPDX-License-Identifier: MIT */
/*
 * The library and the queue (fw89/media.h). Names, paths and covers are read from mediad's index
 * and thumbnail pack with mediad's read-only readers (mediad/index.h, thumbs.h), which the UI
 * thread opens itself; the queue's views and every change go to mediad over the bus
 * (mediad/msg.h). The index is opened again when mediad announces a new library
 * (sdk_media_library_changed, from the UI's bus handler).
 */
#include <fw89/system/media.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <audiod/audiod.h>
#include <bus/bus.h>
#include <mediad/daemon.h>
#include <mediad/folder.h>
#include <mediad/index.h>
#include <mediad/msg.h>
#include <mediad/thumbs.h>
#include <text/text.h>

#include <fw89/audio.h>
#include <fw89/media.h>
#include <fw89/system/jars.h>
#include <fw89/ui.h>

#include <platform/lagtrace.h>

#include "sdk_port.h"

#define CALL_MS 3000

static struct mdx idx = {.fd = -1};
static struct mdt thumbs = {.fd = -1};
static bool stale = true;
static const char *cache_dir = MEDIAD_CACHE_DIR;

void sdk_media_set_dir(const char *dir) {
	cache_dir = dir;
	sdk_media_library_changed();
}

void sdk_media_library_changed(void) {
	stale = true;
}

void sdk_media_close_index(void) {
	mdx_close(&idx);
	mdt_close(&thumbs);
	stale = true;
}

static bool open_index(void) {
	char path[192];
	if (!stale && mdx_is_open(&idx))
		return true;
	sdk_media_close_index();
	stale = false;
	snprintf(path, sizeof(path), "%s/library.idx", cache_dir);
	if (mdx_open(&idx, path) != MDX_OK)
		return false;
	snprintf(path, sizeof(path), "%s/thumbs.pack", cache_dir);
	mdt_open(&thumbs, path);
	return true;
}

/* --- Requests ------------------------------------------------------------------------------- */

int sdk_media_call(uint16_t type, const struct mediad_msg *req, struct mediad_msg *reply) {
	struct bus *b = sdk_port_bus();
	struct bus_msg r;
	struct mediad_msg m;
	if (!b)
		return -ENOSYS;
	if (req)
		m = *req;
	else
		memset(&m, 0, sizeof(m));
	m.type = type;
	int n = bus_call(b, BUS_EP_MEDIAD, type, &m, sizeof(m), &r, CALL_MS);
	if (n < 0)
		return n == -ENOENT ? -ENOSYS : n;
	if (reply) {
		memset(reply, 0, sizeof(*reply));
		memcpy(reply, r.data, (size_t)n < sizeof(*reply) ? (size_t)n : sizeof(*reply));
	}
	switch (r.h.status) {
		case MEDIAD_EOK:
			return 0;
		case MEDIAD_ERANGE:
			return -ERANGE;
		case MEDIAD_EBUSY:
			return -EBUSY;
		case MEDIAD_ESOUND:
			return -EAGAIN;
		case MEDIAD_EIO:
			return -EIO;
		case MEDIAD_ENOMEM:
			return -ENOMEM;
		default:
			return -EINVAL;
	}
}

static int item_call(uint16_t type, uint32_t id, uint8_t flag) {
	struct mediad_msg m;
	memset(&m, 0, sizeof(m));
	m.u.item.id = id;
	m.u.item.flag = flag;
	return sdk_media_call(type, &m, NULL);
}

int fw89_media_get_library_status(struct fw89_media_library_status *out) {
	struct mediad_msg r;
	memset(out, 0, sizeof(*out));
	int err = sdk_media_call(MEDIAD_REQ_STATUS, NULL, &r);
	if (err)
		return err;
	out->library_version = r.u.status.generation;
	out->scanning = r.u.status.scanning;
	out->song_count = r.u.status.tracks || !out->scanning ? r.u.status.tracks : r.u.status.scanned;
	return 0;
}

int fw89_media_rescan(void) {
	/* The apps that change files say so here, the packaged ones too. */
	jars_check();
	return sdk_media_call(MEDIAD_REQ_RESCAN, NULL, NULL);
}

/* --- Views ---------------------------------------------------------------------------------- */

static bool via_bus(int view) {
	return view == FW89_MEDIA_VIEW_QUEUE || view == FW89_MEDIA_VIEW_PLAYLIST_SONGS || view == FW89_MEDIA_VIEW_ARTIST_SONGS;
}

static uint32_t mediad_view(int view) {
	return view == FW89_MEDIA_VIEW_QUEUE            ? MEDIAD_V_QUEUE
	       : view == FW89_MEDIA_VIEW_PLAYLIST_SONGS ? MEDIAD_V_PLAYLIST_TRACKS
	       : view == FW89_MEDIA_VIEW_ARTIST_SONGS   ? MEDIAD_V_ARTIST_TRACKS
	                                        : (uint32_t)view;
}

static bool top_level(int view) {
	return view <= FW89_MEDIA_VIEW_PLAYLISTS || view == FW89_MEDIA_VIEW_QUEUE;
}

uint32_t fw89_media_view_count(enum fw89_media_view view, uint32_t parent) {
	if ((unsigned)view >= FW89_MEDIA_VIEW_COUNT)
		return 0;
	if (top_level(view))
		parent = MDX_NONE;
	if (via_bus(view)) {
		struct mediad_msg q, r;
		memset(&q, 0, sizeof(q));
		q.u.query.view = mediad_view(view);
		q.u.query.parent = parent;
		return sdk_media_call(MEDIAD_REQ_COUNT, &q, &r) ? 0 : r.u.page.total;
	}
	return open_index() ? mdx_view_count(&idx, (enum mdx_view)view, parent) : 0;
}

uint32_t fw89_media_view_get_ids(enum fw89_media_view view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n) {
	if ((unsigned)view >= FW89_MEDIA_VIEW_COUNT)
		return 0;
	if (top_level(view))
		parent = MDX_NONE;
	if (!via_bus(view))
		return open_index() ? mdx_view_page(&idx, (enum mdx_view)view, parent, offset, n, ids) : 0;
	uint32_t got = 0;
	while (got < n) {
		struct mediad_msg q, r;
		memset(&q, 0, sizeof(q));
		q.u.query.view = mediad_view(view);
		q.u.query.parent = parent;
		q.u.query.offset = offset + got;
		q.u.query.n = n - got < MEDIAD_PAGE_MAX ? n - got : MEDIAD_PAGE_MAX;
		if (sdk_media_call(MEDIAD_REQ_PAGE, &q, &r) || r.u.page.n == 0)
			break;
		memcpy(ids + got, r.u.page.ids, r.u.page.n * sizeof(uint32_t));
		got += r.u.page.n;
	}
	return got;
}

uint32_t fw89_media_find(int view, uint32_t parent, uint32_t id) {
	if ((unsigned)view >= FW89_MEDIA_VIEW_COUNT)
		return FW89_MEDIA_NONE;
	if (top_level(view))
		parent = MDX_NONE;
	if (!via_bus(view))
		return open_index() ? mdx_view_find(&idx, (enum mdx_view)view, parent, id) : MDX_NONE;
	uint32_t total = fw89_media_view_count(view, parent), page[MEDIAD_PAGE_MAX];
	for (uint32_t off = 0; off < total;) {
		uint32_t n = fw89_media_view_get_ids(view, parent, off, page, MEDIAD_PAGE_MAX);
		if (!n)
			break;
		for (uint32_t i = 0; i < n; i++)
			if (page[i] == id)
				return off + i;
		off += n;
	}
	return FW89_MEDIA_NONE;
}

/* --- Items ---------------------------------------------------------------------------------- */

static void str(uint32_t off, char *buf, size_t cap) {
	if (mdx_string(&idx, off, buf, cap) < 0)
		buf[0] = '\0';
}

static void name_of(enum mdx_table t, uint32_t id, char *buf, size_t cap) {
	struct mdx_artist ar;
	struct mdx_album al;
	struct mdx_genre g;
	buf[0] = '\0';
	if (t == MDX_T_ARTISTS && mdx_artist(&idx, id, &ar) == MDX_OK)
		str(ar.name, buf, cap);
	else if (t == MDX_T_ALBUMS && mdx_album(&idx, id, &al) == MDX_OK)
		str(al.name, buf, cap);
	else if (t == MDX_T_GENRES && mdx_genre(&idx, id, &g) == MDX_OK)
		str(g.name, buf, cap);
}

/* A file of the folder that is the queue: the library's entry if it has one, else what mediad
 * knows of it. */
static int file_song(uint32_t id, struct fw89_media_song *out) {
	static struct mediad_song s; /* off the UI thread's stack */
	static char path[MDX_PATH_MAX];
	if (!mediad_file_song(id, &s) || mediad_file_path(id, path, sizeof(path)) < 0)
		return -ENOENT;
	uint32_t track = fw89_media_find_song_by_path(path);
	if (track != FW89_MEDIA_NONE && fw89_media_get_song(track, out) == 0) {
		out->id = id;
		return 0;
	}
	memset(out, 0, sizeof(*out));
	out->id = id;
	out->artist_id = out->album_id = out->genre_id = out->folder_id = FW89_MEDIA_NONE;
	out->cover_id = s.cover;
	out->duration_ms = s.duration_ms;
	out->file_size = s.size;
	out->year = s.year;
	out->track_number = s.track_no;
	out->bitrate_kbps = s.bitrate_kbps;
	out->disc_number = s.disc_no;
	out->format = s.format;
	out->cover_source = !s.cover                            ? FW89_MEDIA_COVER_NONE
	                    : (s.flags & MDX_TF_COVER_EMBEDDED) ? FW89_MEDIA_COVER_EMBEDDED
	                                                        : FW89_MEDIA_COVER_FOLDER;
	out->title_from_file_name = s.flags & MDX_TF_TITLE_FROM_NAME;
	out->damaged_tags = s.flags & MDX_TF_DAMAGED;
	out->tag_types = s.tag_types;
	tx_utf8_copy(out->title, sizeof(out->title), s.title);
	tx_utf8_copy(out->artist, sizeof(out->artist), s.artist);
	tx_utf8_copy(out->album, sizeof(out->album), s.album);
	tx_utf8_copy(out->genre, sizeof(out->genre), s.genre);
	if (LAG_MARKED(LAG_NOW_IN))
		LAG_MARK(LAG_SONG);
	return 0;
}

int fw89_media_get_song(uint32_t id, struct fw89_media_song *out) {
	struct mdx_track t;
	if (mediad_is_file(id))
		return file_song(id, out);
	memset(out, 0, sizeof(*out));
	if (!open_index())
		return -ENOSYS;
	if (mdx_track(&idx, id, &t) != MDX_OK)
		return -ENOENT;
	out->id = id;
	out->artist_id = t.artist;
	out->album_id = t.album;
	out->genre_id = t.genre;
	out->folder_id = t.folder;
	out->cover_id = t.cover;
	out->duration_ms = t.duration_ms;
	out->file_size = t.size;
	out->year = t.year;
	out->track_number = t.track_no;
	out->bitrate_kbps = t.bitrate_kbps;
	out->disc_number = t.disc_no;
	out->format = t.format;
	out->cover_source = !t.cover                            ? FW89_MEDIA_COVER_NONE
	                    : (t.flags & MDX_TF_COVER_EMBEDDED) ? FW89_MEDIA_COVER_EMBEDDED
	                                                        : FW89_MEDIA_COVER_FOLDER;
	out->title_from_file_name = t.flags & MDX_TF_TITLE_FROM_NAME;
	out->damaged_tags = t.flags & MDX_TF_DAMAGED;
	out->tag_types = t.tag_types;
	str(t.title, out->title, sizeof(out->title));
	name_of(MDX_T_ARTISTS, t.artist, out->artist, sizeof(out->artist));
	name_of(MDX_T_ALBUMS, t.album, out->album, sizeof(out->album));
	name_of(MDX_T_GENRES, t.genre, out->genre, sizeof(out->genre));
	if (LAG_MARKED(LAG_NOW_IN))
		LAG_MARK(LAG_SONG);
	return 0;
}

int fw89_media_get_group(enum fw89_media_view view, uint32_t id, struct fw89_media_group *out) {
	memset(out, 0, sizeof(*out));
	if (!open_index())
		return -ENOSYS;
	out->id = id;
	switch (view) {
		case FW89_MEDIA_VIEW_ARTISTS: {
			struct mdx_artist a;
			if (mdx_artist(&idx, id, &a) != MDX_OK)
				return -ENOENT;
			str(a.name, out->name, sizeof(out->name));
			out->song_count = a.tracks;
			out->album_count = a.count;
			return 0;
		}
		case FW89_MEDIA_VIEW_ALBUMS: {
			struct mdx_album a;
			if (mdx_album(&idx, id, &a) != MDX_OK)
				return -ENOENT;
			str(a.name, out->name, sizeof(out->name));
			name_of(MDX_T_ARTISTS, a.artist, out->subtitle, sizeof(out->subtitle));
			out->song_count = a.count;
			out->artist_id = a.artist;
			out->cover_id = a.cover;
			out->duration_ms = a.duration_ms;
			out->year = a.year;
			return 0;
		}
		case FW89_MEDIA_VIEW_GENRES: {
			struct mdx_genre g;
			if (mdx_genre(&idx, id, &g) != MDX_OK)
				return -ENOENT;
			str(g.name, out->name, sizeof(out->name));
			out->song_count = g.count;
			return 0;
		}
		case FW89_MEDIA_VIEW_FOLDERS: {
			struct mdx_folder f;
			if (mdx_folder(&idx, id, &f) != MDX_OK)
				return -ENOENT;
			static char path[MDX_PATH_MAX]; /* off the UI thread's stack */
			str(f.path, path, sizeof(path));
			const char *slash = strrchr(path, '/');
			tx_utf8_copy(out->name, sizeof(out->name), slash ? slash + 1 : path);
			tx_utf8_copy(out->subtitle, sizeof(out->subtitle), path);
			out->song_count = f.count;
			return 0;
		}
		case FW89_MEDIA_VIEW_PLAYLISTS: {
			struct mdx_playlist p;
			if (mdx_playlist(&idx, id, &p) != MDX_OK)
				return -ENOENT;
			str(p.name, out->name, sizeof(out->name));
			str(p.path, out->subtitle, sizeof(out->subtitle));
			out->song_count = fw89_media_view_count(FW89_MEDIA_VIEW_PLAYLIST_SONGS, id);
			return 0;
		}
		default:
			return -EINVAL;
	}
}

int fw89_media_get_song_path(uint32_t id, char *buf, size_t len) {
	if (mediad_is_file(id)) {
		int got = mediad_file_path(id, buf, len);
		return got < 0 ? -ENOENT : (size_t)got >= len ? -ENOSPC : 0;
	}
	if (!open_index())
		return -ENOSYS;
	int n = mdx_track_path(&idx, id, buf, len);
	return n < 0 ? -ENOENT : (size_t)n >= len ? -ENOSPC : 0;
}

uint32_t fw89_media_find_song_by_path(const char *path) {
	uint32_t id;
	if (!open_index() || mdx_find_path(&idx, path, &id) != MDX_OK)
		return FW89_MEDIA_NONE;
	return id;
}

const char *fw89_media_format_name(enum fw89_media_format format) {
	static const char *const names[] = {"", "MP3", "AAC", "M4A", "MP4", "FLAC", "Vorbis", "WAV",
	        "AMR", "AMR-WB", "MIDI", "SRT", "iMelody"};
	return (size_t)format < sizeof(names) / sizeof(names[0]) ? names[format] : "";
}

int fw89_media_get_cover(uint32_t cover, enum fw89_size size, uint16_t *px, size_t cap_px) {
	unsigned want = size == FW89_SIZE_COVER_THUMBNAIL    ? MDT_THUMB
	                : size == FW89_SIZE_COVER_WIDGET ? MDT_WIDGET
	                                                 : MDT_PLAYER;
	if (!cover)
		return 0;
	int here = mediad_file_cover(cover, want, px, cap_px);
	if (here)
		return here;
	if (!open_index())
		return -ENOSYS;
	uint32_t mask = mdt_mask(&thumbs, cover);
	while (want > 0 && !(mask & (1u << want)))
		want--;
	if (!(mask & (1u << want)))
		return 0;
	int edge = mdt_get(&thumbs, cover, want, px, cap_px);
	if (LAG_MARKED(LAG_SONG))
		LAG_MARK(LAG_COVER);
	return edge > 0 ? edge : (edge == MDT_ERR_MISSING ? 0 : -EIO);
}

/* --- Queue ---------------------------------------------------------------------------------- */

int fw89_media_query_now_playing(struct fw89_media_now_playing *out) {
	struct mediad_msg r;
	memset(out, 0, sizeof(*out));
	out->song_id = out->queue_position = FW89_MEDIA_NONE;
	int err = sdk_media_call(MEDIAD_REQ_NOW, NULL, &r);
	if (err)
		return err;
	out->song_id = r.u.now.track;
	out->queue_position = r.u.now.pos;
	out->queue_length = r.u.now.len;
	out->position_ms = r.u.now.position_ms;
	out->library_version = r.u.now.generation;
	out->state = r.u.now.state;
	out->shuffle = r.u.now.shuffle;
	out->repeat = r.u.now.repeat;
	return 0;
}

int fw89_media_play_view(enum fw89_media_view view, uint32_t parent, uint32_t index) {
	struct mediad_msg m;
	if ((unsigned)view >= FW89_MEDIA_VIEW_COUNT)
		return -EINVAL;
	if (view == FW89_MEDIA_VIEW_QUEUE)
		return fw89_media_queue_play(index);
	memset(&m, 0, sizeof(m));
	m.u.query.view = mediad_view(view);
	m.u.query.parent = top_level(view) ? MDX_NONE : parent;
	m.u.query.offset = index;
	return sdk_media_call(MEDIAD_REQ_QUEUE_SET, &m, NULL);
}

int fw89_media_play_file(const char *path) {
	struct mediad_msg m, r;
	size_t n = strlen(path);
	int err = n && n < MDX_PATH_MAX ? 0 : -ENAMETOOLONG;
	LAG_START(LAG_FILE);
	for (size_t at = 0; !err && at < n; at += MEDIAD_PART_MAX) {
		memset(&m, 0, sizeof(m));
		m.u.part.offset = (uint32_t)at;
		memcpy(m.u.part.text, path + at, n - at < MEDIAD_PART_MAX ? n - at : MEDIAD_PART_MAX);
		err = sdk_media_call(MEDIAD_REQ_PATH, &m, NULL);
	}
	if (!err) {
		memset(&m, 0, sizeof(m));
		m.u.item.id = mdx_path_hash(path, MDX_HASH_INIT);
		err = sdk_media_call(MEDIAD_REQ_PLAY_FILE, &m, &r);
	}
	if (!err)
		sdk_media_now_heard(&r);
	LAG_MARK(LAG_REPLY);
	return err;
}

int fw89_media_toggle_playback(void) {
	struct fw89_playback p;
	if (fw89_audio_query_playback(&p) == 0) {
		struct fw89_media_now_playing now;
		uint8_t state = p.state;
		if (state != FW89_PLAYBACK_STOPPED && fw89_media_query_now_playing(&now) == 0)
			state = sdk_audio_player_state(&p, now.state);
		if (state == FW89_PLAYBACK_PLAYING)
			return fw89_audio_pause();
		if (state == FW89_PLAYBACK_PAUSED) {
			int busy = fw89_audio_resume();
			return busy == -EBUSY ? -EAGAIN : busy;
		}
	}
	int err = sdk_media_call(MEDIAD_REQ_PLAY, NULL, NULL);
	if (err == -ERANGE)
		err = fw89_media_play_view(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE, 0);
	return err;
}

int fw89_media_skip_to_next_song(void) {
	LAG_START(LAG_NEXT);
	int err = sdk_media_call(MEDIAD_REQ_NEXT, NULL, NULL);
	LAG_MARK(LAG_REPLY);
	return err;
}

int fw89_media_skip_to_previous_song(void) {
	LAG_START(LAG_PREV);
	int err = sdk_media_call(MEDIAD_REQ_PREV, NULL, NULL);
	LAG_MARK(LAG_REPLY);
	return err;
}

int fw89_media_queue_play(uint32_t pos) {
	return item_call(MEDIAD_REQ_QUEUE_JUMP, pos, 0);
}

int fw89_media_queue_add_song(uint32_t song, enum fw89_media_queue_place place) {
	bool next = place == FW89_MEDIA_QUEUE_PLAY_NEXT;
	if (!next && place != FW89_MEDIA_QUEUE_AT_END)
		return -EINVAL;
	return item_call(MEDIAD_REQ_QUEUE_ADD, song, next);
}

int fw89_media_queue_add_view(enum fw89_media_view view, uint32_t parent, enum fw89_media_queue_place place) {
	bool next = place == FW89_MEDIA_QUEUE_PLAY_NEXT;
	if (!next && place != FW89_MEDIA_QUEUE_AT_END)
		return -EINVAL;
	struct mediad_msg m;
	if ((unsigned)view >= FW89_MEDIA_VIEW_COUNT || view == FW89_MEDIA_VIEW_QUEUE)
		return -EINVAL;
	memset(&m, 0, sizeof(m));
	m.u.query.view = mediad_view(view);
	m.u.query.parent = top_level(view) ? MDX_NONE : parent;
	m.u.query.n = next;
	return sdk_media_call(MEDIAD_REQ_QUEUE_ADD_VIEW, &m, NULL);
}

int fw89_media_queue_remove(uint32_t pos) {
	return item_call(MEDIAD_REQ_QUEUE_REMOVE, pos, 0);
}

int fw89_media_queue_clear(void) {
	return sdk_media_call(MEDIAD_REQ_QUEUE_CLEAR, NULL, NULL);
}

int fw89_media_set_shuffle(bool on) {
	return item_call(MEDIAD_REQ_SHUFFLE, 0, on);
}

int fw89_media_set_repeat(enum fw89_media_repeat repeat) {
	if ((unsigned)repeat > FW89_MEDIA_REPEAT_ALL)
		return -EINVAL;
	return item_call(MEDIAD_REQ_REPEAT, 0, (uint8_t)repeat);
}
