/* SPDX-License-Identifier: MIT */
/*
 * The music library and the play queue (mediad, doc/mediad.md; sdk/README.md).
 *
 * mediad indexes the audio files on the memory card and in /data/music. The library is read
 * through views: lists of ids (songs, artists, albums, genres, folders, playlists), top-level or
 * inside a parent (an album's songs). Ids stay valid until the library changes, which an
 * FW89_EVENT_MEDIA event with library set announces (fw89/bus.h); lists then read their views
 * again.
 *
 * The queue belongs to mediad: a view (fw89_media_play_view) or the folder of a file
 * (fw89_media_play_file) becomes the queue, mediad plays it
 * through the audio service in order, shuffled or repeated, keeps playing when the app closes,
 * and restores it after a restart without playing. FW89_EVENT_MEDIA events with now set report the
 * current song, its place in the queue and the modes.
 */
#pragma once

#include <fw89/theme.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_MEDIA_NONE UINT32_MAX

enum fw89_media_view {
	FW89_MEDIA_VIEW_SONGS,   /* all songs, by title */
	FW89_MEDIA_VIEW_ARTISTS, /* artists with songs, by name */
	FW89_MEDIA_VIEW_ALBUMS,  /* by name, then artist */
	FW89_MEDIA_VIEW_GENRES,
	FW89_MEDIA_VIEW_FOLDERS,        /* folders with songs, by path */
	FW89_MEDIA_VIEW_PLAYLISTS,      /* .m3u and .m3u8 files */
	FW89_MEDIA_VIEW_ARTIST_ALBUMS,  /* parent: an artist; by year */
	FW89_MEDIA_VIEW_ALBUM_SONGS,    /* parent: an album; by disc and track number */
	FW89_MEDIA_VIEW_GENRE_SONGS,    /* parent: a genre */
	FW89_MEDIA_VIEW_FOLDER_SONGS,   /* parent: a folder; by file name */
	FW89_MEDIA_VIEW_PLAYLIST_SONGS, /* parent: a playlist; the songs in the library */
	FW89_MEDIA_VIEW_QUEUE,          /* the queue, in play order */
	FW89_MEDIA_VIEW_ARTIST_SONGS,   /* parent: an artist; its albums' songs (SDK 0.105) */
	FW89_MEDIA_VIEW_COUNT,
};

enum fw89_media_format {
	FW89_MEDIA_FORMAT_UNKNOWN,
	FW89_MEDIA_FORMAT_MP3,
	FW89_MEDIA_FORMAT_AAC, /* ADTS */
	FW89_MEDIA_FORMAT_M4A, /* AAC in MP4 */
	FW89_MEDIA_FORMAT_MP4_OTHER, /* another codec in MP4: not playable */
	FW89_MEDIA_FORMAT_FLAC,
	FW89_MEDIA_FORMAT_VORBIS,
	FW89_MEDIA_FORMAT_WAV,
	FW89_MEDIA_FORMAT_AMR,
	FW89_MEDIA_FORMAT_AMR_WB,
	FW89_MEDIA_FORMAT_MIDI, /* the DSP synth plays it (doc/audiod.md "MIDI") */
	FW89_MEDIA_FORMAT_SIEMENS_TONE,  /* a Siemens phone's tone */
	FW89_MEDIA_FORMAT_IMELODY,
};

enum fw89_media_repeat {
	FW89_MEDIA_REPEAT_OFF,
	FW89_MEDIA_REPEAT_ONE,
	FW89_MEDIA_REPEAT_ALL,
};

/* Where a song's cover comes from. */
enum fw89_media_cover_source {
	FW89_MEDIA_COVER_NONE,
	FW89_MEDIA_COVER_EMBEDDED, /* a picture in the file's tags */
	FW89_MEDIA_COVER_FOLDER,   /* cover.jpg, folder.jpg, ... next to the file */
};

/* Text fields are UTF-8, as stored in the tags, cut at a character boundary. */
#define FW89_MEDIA_TEXT_SIZE 128

#define FW89_STRUCT_V_MEDIA_SONG 1
struct fw89_media_song {
	uint32_t id;
	uint32_t artist_id, album_id, genre_id, folder_id; /* FW89_MEDIA_NONE outside the library */
	uint32_t cover_id;                                    /* key for fw89_media_get_cover(), 0 for none */
	uint32_t duration_ms;
	uint32_t file_size; /* bytes */
	uint16_t year; /* 0 when unknown */
	uint16_t track_number;
	uint16_t bitrate_kbps;
	uint8_t disc_number;
	uint8_t format;       /* enum fw89_media_format */
	uint8_t cover_source; /* enum fw89_media_cover_source */
	bool title_from_file_name; /* no title tag: the file name without its extension */
	bool damaged_tags;         /* the tags were partly unreadable */
	uint16_t tag_types;   /* FW89_MEDIA_TAG_* */
	char title[FW89_MEDIA_TEXT_SIZE];
	char artist[FW89_MEDIA_TEXT_SIZE]; /* "" when unknown */
	char album[FW89_MEDIA_TEXT_SIZE];
	char genre[FW89_MEDIA_TEXT_SIZE];
};

/* Bits of fw89_media_song.tag_types. */
#define FW89_MEDIA_TAG_ID3V1  0x01
#define FW89_MEDIA_TAG_ID3V22 0x02
#define FW89_MEDIA_TAG_ID3V23 0x04
#define FW89_MEDIA_TAG_ID3V24 0x08
#define FW89_MEDIA_TAG_MP4    0x10
#define FW89_MEDIA_TAG_VORBIS 0x20 /* Vorbis comments: Ogg, FLAC */
#define FW89_MEDIA_TAG_RIFF   0x40 /* WAV LIST/INFO */

/* An artist, album, genre, folder or playlist. */
#define FW89_STRUCT_V_MEDIA_GROUP 1
struct fw89_media_group {
	uint32_t id;
	uint32_t song_count;             /* song_count in it (playlists: entries) */
	uint32_t album_count;            /* artists */
	uint32_t artist_id;         /* album_count */
	uint32_t cover_id;             /* album_count */
	uint32_t duration_ms;       /* album_count */
	uint16_t year;              /* album_count */
	char name[FW89_MEDIA_TEXT_SIZE]; /* "" for the unknown artist, album or genre; a folder's last part
	                             */
	char subtitle[FW89_MEDIA_TEXT_SIZE];  /* album_count: the artist; folders: the path, cut if longer */
};

#define FW89_STRUCT_V_MEDIA_LIBRARY_STATUS 1
struct fw89_media_library_status {
	uint32_t library_version; /* changes with every new library */
	uint32_t song_count;      /* while a scan fills an empty library: those found so far */
	bool scanning;
};

/* 0, or -ENOSYS when the library isn't there (no mediad). */
int fw89_media_get_library_status(struct fw89_media_library_status *out);
/* Scans the card and /data/music again (mediad also does so when a card goes in or out). */
int fw89_media_rescan(void);

/* Items in a view (parent: FW89_MEDIA_NONE for the top-level views); 0 when empty or missing. */
uint32_t fw89_media_view_count(enum fw89_media_view view, uint32_t parent);
/* Up to n ids of a view from offset; returns how many. */
uint32_t fw89_media_view_get_ids(enum fw89_media_view view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n);

int fw89_media_get_song(uint32_t id, struct fw89_media_song *out);
/* view: FW89_MEDIA_VIEW_ARTISTS, _ALBUMS, _GENRES, _FOLDERS or _PLAYLISTS. */
int fw89_media_get_group(enum fw89_media_view view, uint32_t id, struct fw89_media_group *out);
/* The song's absolute path in buf: 0, or a negative errno (-ENOSPC when len is too small). */
int fw89_media_get_song_path(uint32_t id, char *buf, size_t len);
/* The song at an absolute path, or FW89_MEDIA_NONE when it isn't in the library. */
uint32_t fw89_media_find_song_by_path(const char *path);
/* "MP3", "AAC", "FLAC", ... */
const char *fw89_media_format_name(enum fw89_media_format format);

/*
 * A cover as square RGB565 pixels at a theme size (FW89_SIZE_COVER_THUMBNAIL, _WIDGET or _PLAYER,
 * fw89/ui.h) into px (cap_px pixels). Returns the edge length (smaller than asked when the
 * library has only a smaller one), 0 when there is no such cover, or a negative errno.
 */
int fw89_media_get_cover(uint32_t cover, enum fw89_size size, uint16_t *px, size_t cap_px);

/* --- The queue ---------------------------------------------------------------------------- */

#define FW89_STRUCT_V_MEDIA_NOW_PLAYING 1
struct fw89_media_now_playing {
	uint32_t song_id;        /* FW89_MEDIA_NONE: the queue is empty */
	uint32_t queue_position;         /* the song_id's position in the queue (play order), or FW89_MEDIA_NONE */
	uint32_t queue_length;         /* songs in the queue */
	uint32_t position_ms; /* where mediad last heard the song_id was (fw89_audio_query_playback is exact) */
	uint32_t library_version;  /* of the library the ids belong to */
	uint8_t state;        /* enum fw89_playback_state (fw89/audio.h) */
	bool shuffle;
	uint8_t repeat; /* enum fw89_media_repeat */
};

int fw89_media_query_now_playing(struct fw89_media_now_playing *out);
/* The same as of the last event the UI received: never waits for mediad, which answers nothing
   while a track opens. */
int fw89_media_get_now_playing(struct fw89_media_now_playing *out);

/* What starts a song (play, play_file, play_pause, next, prev, jump) returns -EAGAIN while a call, a
   ringing alarm or a recording has the sound: the queue then stays as it is. */

/* The view becomes the queue, and its item index plays (the shuffle starts with it). */
int fw89_media_play_view(enum fw89_media_view view, uint32_t parent, uint32_t index);
/*
 * Plays a file at once. The audio files of its folder become the queue, in the order of Files: all
 * that the phone can play, whether the library has them or not (MIDI and tones too), without those
 * in folders inside it. mediad reads the folder afterwards: until then fw89_clock_get.pos is
 * FW89_MEDIA_NONE. Returns 0 or a negative errno: -EINVAL for a file without sound. A file that
 * turns out damaged is passed over.
 *
 * Such a queue's ids name its files as long as it is the queue. fw89_media_get_song() has what the
 * library or the file's tags tell; mediad reads the tags and the cover of the file that plays and
 * then sends FW89_EVENT_MEDIA again. Of a file that isn't in the library and doesn't play, only the
 * name is known.
 */
int fw89_media_play_file(const char *path);
/* Pauses or plays: a paused song goes on, a stopped queue plays from where it stopped, and an
   empty one plays all songs. */
int fw89_media_toggle_playback(void);
int fw89_media_skip_to_next_song(void);
/* The previous song, or the start of this one after its first 3 s. */
int fw89_media_skip_to_previous_song(void);
/* Plays the queue's song at pos. */
int fw89_media_queue_play(uint32_t pos);
/* Adds a song at the end of the queue, or after the current one (next). */
enum fw89_media_queue_place { FW89_MEDIA_QUEUE_PLAY_NEXT, FW89_MEDIA_QUEUE_AT_END };
int fw89_media_queue_add_song(uint32_t song, enum fw89_media_queue_place place);
/* All songs of a view, in its order (SDK 0.105); those the queue has no room for are left out.
   -ERANGE: none, or no room. */
int fw89_media_queue_add_view(enum fw89_media_view view, uint32_t parent, enum fw89_media_queue_place place);
int fw89_media_queue_remove(uint32_t pos);
/* Empties the queue and stops. */
int fw89_media_queue_clear(void);
int fw89_media_set_shuffle(bool on);
int fw89_media_set_repeat(enum fw89_media_repeat repeat);

#ifdef __cplusplus
}
#endif
