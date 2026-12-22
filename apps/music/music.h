/* SPDX-License-Identifier: MIT */
/*
 * The Music app (doc/ui/README.md, "Player"): Now playing, the library and its lists, the queue,
 * the options, the equalizer and song info. It only uses the SDK: the library and the queue are
 * mediad's (fw89/media.h), playback and volume audiod's (fw89/audio.h).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/fw89.h>

#define MUSIC_NAME_MAX   255  /* bytes of a file name the folder queue takes */
#define MUSIC_FOLDER_MAX 2000 /* audio files of a folder it reads, at most */

/* The folder queue of a file outside the library (folder.c): the folder's audio files in
   Files' order, read again at each step. */
struct music_folder {
	bool on;
	bool shuffled; /* played, back and n_played are a shuffle's */
	char dir[512];
	char name[MUSIC_NAME_MAX + 1]; /* the file playing */
	uint32_t pos, len;             /* its place (in play order when shuffled) and the files */
	uint32_t n_played;
	uint8_t played[MUSIC_FOLDER_MAX / 8]; /* by number in directory order */
	uint16_t back[16];                    /* shuffled: the files played before, for Previous */
	uint8_t n_back;
	uint32_t rng;
};

struct music_walk_job;

enum music_step {
	MUSIC_STEP_END, /* the file ended: the next, or the same one again (Repeat one) */
	MUSIC_STEP_NEXT,
	MUSIC_STEP_PREV, /* or the start of the file after its first 3 s */
};

/* What the screen in front is, for the events. */
enum music_kind {
	MK_NOW,
	MK_LIBRARY,
	MK_LIST,
	MK_QUEUE,
	MK_EQ,
	MK_INFO,
};

struct music {
	fw89_app *app;
	int sub;
	fw89_screen *front; /* the screen built last, while it is in front */
	uint8_t front_kind; /* enum music_kind */
	struct fw89_now now;
	struct fw89_playback play;
	struct fw89_song song; /* now.song's, or the loose file's */
	bool have_song;
	/* A file outside the library that Files started (music_open's "now-playing:PATH"): shown
	 * while audiod still plays the track it opened; at its end the next file of its folder
	 * plays (folder). */
	bool loose;
	uint32_t loose_track;
	char loose_path[512];
	struct music_folder folder; /* the loose file's folder */
	/* The folder's read under way, on a thread of its own (folder.c): the first (folder.on waits
	   for it) or a step's. A step asked for during the first follows it; folder_tries counts the
	   files a step passed over. */
	struct music_walk_job *folder_job;
	fw89_timer *folder_poll;
	bool folder_queued;
	uint8_t folder_queued_how; /* enum music_step */
	uint32_t folder_tries;
	uint8_t folder_failed; /* the loose track reported an error */
	/* The song changed: play still describes audiod's track old_track, the one before. */
	bool switching;
	uint32_t old_track;
	/* audiod went on to a new track (gapless) before mediad announced its song. */
	bool track_ahead;
	/* Now playing's elements, valid while it is in front, and what they were built for. */
	fw89_el el_pos, el_bar, el_dur, el_of, el_fmt, el_title, el_artist, el_album, el_img;
	int built_edge; /* the cover's edge, 0 for the placeholder */
	uint8_t built_shuffle, built_repeat;
	uint32_t cover_key;
	int cover_edge;
	uint16_t *cover; /* player size, square */
	int eq_before;   /* the equalizer screen restores it on Back */
	/* Left or right held on Now playing: its role while down, and whether the hold is scrubbing
	   (the shown position is scrub_ms; the release seeks there instead of changing the song). */
	uint8_t lr_role;
	bool scrubbing;
	uint32_t scrub_ms, scrub_track;
	struct music_view *views; /* the open lists' */
};

/* A list screen's context: a view of the library. */
struct music_view {
	int view;
	uint32_t parent; /* FW89_MEDIA_NONE too while the library doesn't have it */
	char *key;       /* the parent's name or path: a new library numbers everything again */
	struct music_view *next;
	char title[FW89_MEDIA_TEXT];
};

struct music *music_of(fw89_screen *s);
void music_built(fw89_screen *s, int kind);
/* A screen's destroy: forgets it if it was in front. */
void music_screen_gone(fw89_screen *s);

/* Screens of the library (library.c). */
extern const struct fw89_screen_def music_library_def, music_groups_def, music_songs_def,
        music_queue_def, music_info_def;
/* Pushes a list of a view (groups or songs) with its title. */
void music_push_view(fw89_app *app, int view, uint32_t parent, const char *title);
/* The library changed: the open lists' parents are looked up again. */
void music_views_follow(struct music *m);
/* Song info of a song, as it is now. */
void music_push_info(fw89_app *app, uint32_t song);
/* Now playing (music.c). */
void music_push_now(fw89_app *app);
void music_push_queue(fw89_app *app);

/* The folder queue (folder.c). Start reads path's folder on a thread: folder.on is set, and
   music_folder_ready called, once it found the file among the folder's audio files (false: the
   path can't be one of them, or no thread). A step opens the file again (Repeat one) or seeks to
   0 (Previous) at once (0, or that call's error); otherwise it reads the folder on a thread and
   returns -EINPROGRESS, and music_folder_shown is called once it opened a file, sought to 0, or
   failed (no file that way, or none it could open). A step asked for during the first read
   waits for it (-EINPROGRESS too); during another step's it is dropped (-EBUSY). -ENOENT: no
   folder queue. Stop forgets the read, and nothing plays from it (closing: the app's timers are
   stopped already). */
bool music_is_audio(const char *name);
bool music_folder_start(struct music *m, const char *path);
bool music_folder_pending(const struct music *m);
int music_folder_step(struct music *m, enum music_step how);
void music_folder_stop(struct music *m, bool closing);
void music_folder_ready(struct music *m);
void music_folder_shown(struct music *m);

/* Text helpers. */
void music_mmss(char *buf, size_t len, uint32_t ms);
/* fw89_tr(key) with "{i}" and "{n}" replaced. */
const char *music_of_n(char *buf, size_t len, uint32_t i, uint32_t n);
const char *music_or(const char *s, const char *key);
