/* SPDX-License-Identifier: MIT */
/*
 * The music library and the play queue (mediad, doc/mediad.md; sdk/README.md).
 *
 * mediad indexes the audio files on the memory card and in /data/music. The library is read
 * through views: lists of ids (songs, artists, albums, genres, folders, playlists), top-level or
 * inside a parent (an album's songs). Ids stay valid until the library changes, which an
 * FW89_EV_MEDIA event with library set announces (fw89/bus.h); lists then read their views
 * again.
 *
 * The queue belongs to mediad: a view (fw89_media_play) or the folder of a file
 * (fw89_media_play_file) becomes the queue, mediad plays it
 * through the audio service in order, shuffled or repeated, keeps playing when the app closes,
 * and restores it after a restart without playing. FW89_EV_MEDIA events with now set report the
 * current song, its place in the queue and the modes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FW89_MEDIA_NONE UINT32_MAX

enum fw89_media_view {
	FW89_MV_SONGS,   /* all songs, by title */
	FW89_MV_ARTISTS, /* artists with songs, by name */
	FW89_MV_ALBUMS,  /* by name, then artist */
	FW89_MV_GENRES,
	FW89_MV_FOLDERS,        /* folders with songs, by path */
	FW89_MV_PLAYLISTS,      /* .m3u and .m3u8 files */
	FW89_MV_ARTIST_ALBUMS,  /* parent: an artist; by year */
	FW89_MV_ALBUM_SONGS,    /* parent: an album; by disc and track number */
	FW89_MV_GENRE_SONGS,    /* parent: a genre */
	FW89_MV_FOLDER_SONGS,   /* parent: a folder; by file name */
	FW89_MV_PLAYLIST_SONGS, /* parent: a playlist; the songs in the library */
	FW89_MV_QUEUE,          /* the queue, in play order */
	FW89_MV_ARTIST_SONGS,   /* parent: an artist; its albums' songs (SDK 0.105) */
	FW89_MV_COUNT,
};

enum fw89_media_format {
	FW89_FMT_UNKNOWN,
	FW89_FMT_MP3,
	FW89_FMT_AAC, /* ADTS */
	FW89_FMT_M4A, /* AAC in MP4 */
	FW89_FMT_MP4, /* another codec in MP4: not playable */
	FW89_FMT_FLAC,
	FW89_FMT_VORBIS,
	FW89_FMT_WAV,
	FW89_FMT_AMR,
	FW89_FMT_AMR_WB,
	FW89_FMT_MIDI, /* the DSP synth plays it (doc/audiod.md "MIDI") */
	FW89_FMT_SRT,  /* a Siemens phone's tone */
	FW89_FMT_IMY,
};

enum fw89_repeat {
	FW89_REPEAT_OFF,
	FW89_REPEAT_ONE,
	FW89_REPEAT_ALL,
};

/* Where a song's cover comes from. */
enum fw89_cover_source {
	FW89_COVER_NONE,
	FW89_COVER_EMBEDDED, /* a picture in the file's tags */
	FW89_COVER_FOLDER,   /* cover.jpg, folder.jpg, ... next to the file */
};

/* Text fields are UTF-8, as stored in the tags, cut at a character boundary. */
#define FW89_MEDIA_TEXT 128

#define FW89_STRUCT_V_SONG 1
struct fw89_song {
	uint32_t id;
	uint32_t artist_id, album_id, genre_id, folder_id; /* FW89_MEDIA_NONE outside the library */
	uint32_t cover;                                    /* key for fw89_media_cover(), 0 for none */
	uint32_t duration_ms;
	uint32_t size; /* bytes */
	uint16_t year; /* 0 when unknown */
	uint16_t track_no;
	uint16_t bitrate_kbps;
	uint8_t disc_no;
	uint8_t format;       /* enum fw89_media_format */
	uint8_t cover_source; /* enum fw89_cover_source */
	bool title_from_name; /* no title tag: the file name without its extension */
	bool damaged;         /* the tags were partly unreadable */
	uint16_t tag_types;   /* FW89_TAG_* */
	char title[FW89_MEDIA_TEXT];
	char artist[FW89_MEDIA_TEXT]; /* "" when unknown */
	char album[FW89_MEDIA_TEXT];
	char genre[FW89_MEDIA_TEXT];
};

/* Bits of fw89_song.tag_types. */
#define FW89_TAG_ID3V1  0x01
#define FW89_TAG_ID3V22 0x02
#define FW89_TAG_ID3V23 0x04
#define FW89_TAG_ID3V24 0x08
#define FW89_TAG_MP4    0x10
#define FW89_TAG_VORBIS 0x20 /* Vorbis comments: Ogg, FLAC */
#define FW89_TAG_RIFF   0x40 /* WAV LIST/INFO */

/* An artist, album, genre, folder or playlist. */
#define FW89_STRUCT_V_MEDIA_GROUP 1
struct fw89_media_group {
	uint32_t id;
	uint32_t songs;             /* songs in it (playlists: entries) */
	uint32_t albums;            /* artists */
	uint32_t artist_id;         /* albums */
	uint32_t cover;             /* albums */
	uint32_t duration_ms;       /* albums */
	uint16_t year;              /* albums */
	char name[FW89_MEDIA_TEXT]; /* "" for the unknown artist, album or genre; a folder's last part
	                             */
	char sub[FW89_MEDIA_TEXT];  /* albums: the artist; folders: the path, cut if longer */
};

#define FW89_STRUCT_V_MEDIA_STATUS 1
struct fw89_media_status {
	uint32_t generation; /* changes with every new library */
	uint32_t songs;
	bool scanning;
};

/* 0, or -ENOSYS when the library isn't there (no mediad). */
int fw89_media_status(struct fw89_media_status *out);
/* Scans the card and /data/music again (mediad also does so when a card goes in or out). */
int fw89_media_rescan(void);

/* Items in a view (parent: FW89_MEDIA_NONE for the top-level views); 0 when empty or missing. */
uint32_t fw89_media_count(int view, uint32_t parent);
/* Up to n ids of a view from offset; returns how many. */
uint32_t fw89_media_ids(int view, uint32_t parent, uint32_t offset, uint32_t *ids, uint32_t n);
/* The index of id in a view, or FW89_MEDIA_NONE. */
uint32_t fw89_media_find(int view, uint32_t parent, uint32_t id);

int fw89_media_song(uint32_t id, struct fw89_song *out);
/* view: FW89_MV_ARTISTS, _ALBUMS, _GENRES, _FOLDERS or _PLAYLISTS. */
int fw89_media_group(int view, uint32_t id, struct fw89_media_group *out);
/* The song's absolute path; its length, or a negative errno. */
int fw89_media_path(uint32_t id, char *buf, size_t len);
/* The song at an absolute path, or FW89_MEDIA_NONE when it isn't in the library. */
uint32_t fw89_media_song_at(const char *path);
/* "MP3", "AAC", "FLAC", ... */
const char *fw89_media_format_name(int format);

/*
 * A cover as square RGB565 pixels at a theme size (FW89_SIZE_COVER_THUMB, _WIDGET or _PLAYER,
 * fw89/ui.h) into px (cap_px pixels). Returns the edge length (smaller than asked when the
 * library has only a smaller one), 0 when there is no such cover, or a negative errno.
 */
int fw89_media_cover(uint32_t cover, int size, uint16_t *px, size_t cap_px);

/* --- The queue ---------------------------------------------------------------------------- */

#define FW89_STRUCT_V_NOW 1
struct fw89_now {
	uint32_t song;        /* FW89_MEDIA_NONE: the queue is empty */
	uint32_t pos;         /* the song's position in the queue (play order), or FW89_MEDIA_NONE */
	uint32_t len;         /* songs in the queue */
	uint32_t position_ms; /* where mediad last heard the song was (fw89_audio_state is exact) */
	uint32_t generation;  /* of the library the ids belong to */
	uint8_t state;        /* enum fw89_play_state (fw89/audio.h) */
	bool shuffle;
	uint8_t repeat; /* enum fw89_repeat */
};

int fw89_media_now(struct fw89_now *out);
/* The same as of the last event the UI received: never waits for mediad, which answers nothing
   while a track opens. */
int fw89_media_now_cached(struct fw89_now *out);

/* What starts a song (play, play_file, play_pause, next, prev, jump) returns -EAGAIN while a call, a
   ringing alarm or a recording has the sound: the queue then stays as it is. */

/* The view becomes the queue, and its item index plays (the shuffle starts with it). */
int fw89_media_play(int view, uint32_t parent, uint32_t index);
/*
 * Plays a file at once. The audio files of its folder become the queue, in the order of Files: all
 * that the phone can play, whether the library has them or not (MIDI and tones too), without those
 * in folders inside it. mediad reads the folder afterwards: until then fw89_now.pos is
 * FW89_MEDIA_NONE. Returns 0 or a negative errno: -EINVAL for a file without sound. A file that
 * turns out damaged is passed over.
 *
 * Such a queue's ids name its files as long as it is the queue. fw89_media_song() has what the
 * library or the file's tags tell; mediad reads the tags and the cover of the file that plays and
 * then sends FW89_EV_MEDIA again. Of a file that isn't in the library and doesn't play, only the
 * name is known.
 */
int fw89_media_play_file(const char *path);
/* Pauses or plays: a paused song goes on, a stopped queue plays from where it stopped, and an
   empty one plays all songs. */
int fw89_media_play_pause(void);
int fw89_media_next(void);
/* The previous song, or the start of this one after its first 3 s. */
int fw89_media_prev(void);
/* Plays the queue's song at pos. */
int fw89_media_jump(uint32_t pos);
/* Adds a song at the end of the queue, or after the current one (next). */
int fw89_media_enqueue(uint32_t song, bool next);
/* All songs of a view, in its order (SDK 0.105); those the queue has no room for are left out.
   -ERANGE: none, or no room. */
int fw89_media_enqueue_view(int view, uint32_t parent, bool next);
int fw89_media_dequeue(uint32_t pos);
/* Empties the queue and stops. */
int fw89_media_clear(void);
int fw89_media_set_shuffle(bool on);
int fw89_media_set_repeat(int repeat);
