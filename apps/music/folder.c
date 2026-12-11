/* SPDX-License-Identifier: MIT */
/*
 * The folder queue (music.h): a file Files plays that the library doesn't have goes on to the
 * next audio file of its folder at its end, in Files' order (by name, fw89_collate), with the
 * repeat and shuffle modes of the library's queue. Nothing is kept per file: each step reads the
 * folder once (at most MUSIC_FOLDER_MAX audio files), finding the files before and after the one
 * playing, its place and the count, and for a shuffle a file not played yet in this round.
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "music.h"

#define NONE UINT32_MAX

struct walk {
	uint32_t n;    /* audio files */
	uint32_t rank; /* those before the current one */
	uint32_t ix;   /* the current one's number in directory order, or NONE */
	uint32_t unplayed;
	uint32_t pick_ix; /* the shuffle's choice */
	char next[MUSIC_NAME_MAX + 1], prev[MUSIC_NAME_MAX + 1], first[MUSIC_NAME_MAX + 1],
	        last[MUSIC_NAME_MAX + 1], pick[MUSIC_NAME_MAX + 1], at[MUSIC_NAME_MAX + 1];
};

/* Files' list of audio files (apps/files, files_is_audio). */
bool music_is_audio(const char *name) {
	static const char *const ext[] = {
	        "mp3", "m4a", "aac", "flac", "ogg", "oga", "wav", "amr", "awb", "mid", "midi", "kar"};
	const char *dot = strrchr(name, '.');
	if (!dot)
		return false;
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
		if (!strcasecmp(dot + 1, ext[i]))
			return true;
	return false;
}

static int order(const char *a, const char *b) {
	int c = fw89_collate(a, b);
	return c ? c : strcmp(a, b);
}

static uint32_t rnd(struct music_folder *f) {
	uint32_t x = f->rng ? f->rng : fw89_ms() | 1;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return f->rng = x;
}

static bool played(const struct music_folder *f, uint32_t ix) {
	return ix < MUSIC_FOLDER_MAX && (f->played[ix / 8] >> (ix % 8) & 1);
}

static void set_played(struct music_folder *f, uint32_t ix, bool on) {
	if (ix >= MUSIC_FOLDER_MAX)
		return;
	if (on)
		f->played[ix / 8] |= (uint8_t)(1u << (ix % 8));
	else
		f->played[ix / 8] &= (uint8_t)~(1u << (ix % 8));
}

static void keep(char *dst, const char *name) {
	snprintf(dst, MUSIC_NAME_MAX + 1, "%s", name);
}

/* One read of the folder; at_ix: the number of a file wanted by its place in directory order. */
static int walk(struct music_folder *f, struct walk *w, uint32_t at_ix) {
	memset(w, 0, sizeof(*w));
	w->ix = w->pick_ix = NONE;
	DIR *d = opendir(f->dir);
	if (!d)
		return -errno;
	struct dirent *e;
	while (w->n < MUSIC_FOLDER_MAX && (e = readdir(d))) {
		const char *name = e->d_name;
		if (e->d_type == DT_DIR || !music_is_audio(name) || strlen(name) > MUSIC_NAME_MAX)
			continue;
		uint32_t k = w->n++;
		int c = order(name, f->name);
		if (c == 0) {
			w->ix = k;
		} else if (c < 0) {
			w->rank++;
			if (!w->prev[0] || order(name, w->prev) > 0)
				keep(w->prev, name);
		} else if (!w->next[0] || order(name, w->next) < 0) {
			keep(w->next, name);
		}
		if (!w->first[0] || order(name, w->first) < 0)
			keep(w->first, name);
		if (!w->last[0] || order(name, w->last) > 0)
			keep(w->last, name);
		if (k == at_ix)
			keep(w->at, name);
		if (c != 0 && !played(f, k) && rnd(f) % ++w->unplayed == 0) {
			keep(w->pick, name);
			w->pick_ix = k;
		}
	}
	closedir(d);
	return 0;
}

bool music_folder_start(struct music *m, const char *path) {
	struct music_folder *f = &m->folder;
	const char *slash = strrchr(path, '/');
	memset(f->played, 0, sizeof(f->played));
	f->on = false;
	f->n_played = f->n_back = 0;
	f->shuffled = m->now.shuffle;
	if (!slash || (size_t)(slash - path) >= sizeof(f->dir) || strlen(slash + 1) > MUSIC_NAME_MAX)
		return false;
	snprintf(f->dir, sizeof(f->dir), "%.*s", (int)(slash - path), path);
	if (!f->dir[0])
		strcpy(f->dir, "/");
	keep(f->name, slash + 1);
	struct walk *w = malloc(sizeof(*w));
	if (!w || walk(f, w, NONE) != 0 || w->ix == NONE) {
		free(w);
		return false;
	}
	f->len = w->n;
	f->pos = f->shuffled ? 0 : w->rank;
	f->on = true;
	free(w);
	return true;
}

/* Plays name of the folder; 0, or the error of fw89_audio_open. */
static int play(struct music *m, const char *name) {
	struct music_folder *f = &m->folder;
	char path[sizeof(m->loose_path)];
	struct fw89_playback p;
	if ((size_t)snprintf(path, sizeof(path), "%s/%s", strcmp(f->dir, "/") ? f->dir : "", name) >=
	        sizeof(path))
		return -ENAMETOOLONG;
	int err = fw89_audio_open(path, 0, true);
	if (err)
		return err;
	keep(f->name, name);
	snprintf(m->loose_path, sizeof(m->loose_path), "%s", path);
	if (fw89_audio_state(&p) == 0) {
		m->play = p;
		m->loose_track = p.track;
	}
	return 0;
}

int music_folder_step(struct music *m, enum music_step how) {
	struct music_folder *f = &m->folder;
	if (!f->on)
		return -ENOENT;
	if (how == MUSIC_STEP_END && m->now.repeat == FW89_REPEAT_ONE)
		return play(m, f->name);
	if (how == MUSIC_STEP_PREV && m->play.position_ms > 3000)
		return fw89_audio_seek(0);
	if (f->shuffled != m->now.shuffle) {
		memset(f->played, 0, sizeof(f->played));
		f->n_played = f->n_back = 0;
		f->shuffled = m->now.shuffle;
	}
	struct walk *w = malloc(sizeof(*w));
	if (!w)
		return -ENOMEM;
	int err = -ERANGE;
	/* A file that can't be opened is passed over, as the library's queue does. */
	for (uint32_t tries = 0; tries <= f->len; tries++) {
		uint32_t back = how == MUSIC_STEP_PREV && f->shuffled && f->n_back ? f->back[f->n_back - 1]
		                                                                     : NONE;
		if ((err = walk(f, w, back)) != 0)
			break;
		f->len = w->n;
		const char *to = NULL;
		uint32_t pos = 0;
		err = -ERANGE;
		if (how == MUSIC_STEP_PREV && f->shuffled) {
			if (back == NONE || !w->at[0])
				break;
			/* The file left goes back among those to come. */
			f->n_back--;
			set_played(f, w->ix, false);
			f->n_played = f->n_played ? f->n_played - 1 : 0;
			to = w->at;
			pos = f->n_played;
		} else if (how == MUSIC_STEP_PREV) {
			to = w->prev[0] ? w->prev : m->now.repeat == FW89_REPEAT_ALL ? w->last : NULL;
			pos = w->prev[0] ? w->rank - 1 : w->n - 1;
			if (!to) {
				err = fw89_audio_seek(0);
				break;
			}
		} else if (f->shuffled) {
			bool round = false;
			if (!w->pick[0] && m->now.repeat == FW89_REPEAT_ALL && w->n > 1) {
				/* The round is over: a new one, the current file played already. */
				memset(f->played, 0, sizeof(f->played));
				f->n_played = f->n_back = 0;
				set_played(f, w->ix, true);
				if ((err = walk(f, w, NONE)) != 0)
					break;
				set_played(f, w->ix, false);
				err = -ERANGE;
				round = true;
			}
			if (!w->pick[0])
				break;
			set_played(f, w->ix, true);
			set_played(f, w->pick_ix, true);
			if (f->n_back == sizeof(f->back) / sizeof(f->back[0]))
				memmove(f->back, f->back + 1, sizeof(f->back) - sizeof(f->back[0]));
			else
				f->n_back++;
			f->back[f->n_back - 1] = (uint16_t)(w->ix == NONE ? 0 : w->ix);
			to = w->pick;
			pos = f->n_played = round ? 0 : f->n_played + 1;
		} else {
			to = w->next[0] ? w->next : m->now.repeat == FW89_REPEAT_ALL ? w->first : NULL;
			pos = w->next[0] ? w->rank + (w->ix != NONE) : 0;
			if (!to)
				break;
		}
		char name[MUSIC_NAME_MAX + 1];
		keep(name, to);
		err = play(m, name);
		if (err == 0) {
			f->pos = pos;
			break;
		}
		/* Past the file that failed, in the same direction. */
		keep(f->name, name);
	}
	free(w);
	return err;
}
