/* SPDX-License-Identifier: MIT */
/*
 * The folder queue (music.h): a file Files plays that the library doesn't have goes on to the
 * next audio file of its folder at its end, in Files' order (by name, fw89_collate), with the
 * repeat and shuffle modes of the library's queue. Nothing is kept per file: each step reads the
 * folder once (at most MUSIC_FOLDER_MAX audio files), finding the files before and after the one
 * playing, its place and the count, and for a shuffle a file not played yet in this round. Every
 * read runs on a thread: the first, as the file opens, so Now playing shows at once
 * (doc/ui/README.md, "Opening a song"), and each step's, so a large folder or a run of files that
 * can't be opened never holds the UI thread; it opens the chosen file when the read is done.
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fs.h>

#include "music.h"

#define NONE       UINT32_MAX
#define WALK_STACK 16384
#define POLL_MS    40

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
	        "mp3", "m4a", "aac", "wav", "amr", "awb",
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
	        "flac", "ogg", "oga", "mid", "midi", "kar",
#endif
	};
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


/* --- Reads off the UI thread ---------------------------------------------------------------- */

#define FIRST_READ (-1)

/* Shared by the app and the thread; the last of the two to let go frees it. */
struct music_walk_job {
	atomic_int refs;
	atomic_bool done;
	int how;        /* enum music_step, or FIRST_READ */
	uint8_t repeat; /* the app's repeat mode as the step began */
	int err;
	struct music_folder f; /* a copy, which a step's choice updates: the app may close meanwhile */
	struct walk w;
	/* A step's choice: to at pos, or back to the start of the file playing. */
	bool seek;
	uint32_t pos;
	char to[MUSIC_NAME_MAX + 1];
};

#ifdef FW89_DEBUG
/* Test hook of debug builds (test/emu/player_test.py): while this file exists, a read waits, so a
   test can act while a step is under way; a read that waited says when it is done. */
#define HOLD_FILE FW89_DIR_APPS "/music.hold"

static bool test_hold(void) {
	struct stat st;
	bool held = false;
	while (stat(HOLD_FILE, &st) == 0) {
		held = true;
		usleep(50 * 1000);
	}
	return held;
}

static void test_held_done(int how, int err) {
	printf("music: held read %d done %d\n", how, err);
}
#else
static bool test_hold(void) {
	return false;
}

static void test_held_done(int how, int err) {
	(void)how;
	(void)err;
}
#endif

static void job_put(struct music_walk_job *j) {
	if (atomic_fetch_sub(&j->refs, 1) == 1)
		free(j);
}

/* A step's choice, from one read (two when a shuffle's round ends): 0 with to or seek set,
   -ERANGE when there is no file that way, or the read's error. */
static int choose(struct music_walk_job *j) {
	struct music_folder *f = &j->f;
	struct walk *w = &j->w;
	uint32_t back =
	        j->how == MUSIC_STEP_PREV && f->shuffled && f->n_back ? f->back[f->n_back - 1] : NONE;
	int err = walk(f, w, back);
	if (err)
		return err;
	f->len = w->n;
	const char *to = NULL;
	if (j->how == MUSIC_STEP_PREV && f->shuffled) {
		if (back == NONE || !w->at[0])
			return -ERANGE;
		/* The file left goes back among those to come. */
		f->n_back--;
		set_played(f, w->ix, false);
		f->n_played = f->n_played ? f->n_played - 1 : 0;
		to = w->at;
		j->pos = f->n_played;
	} else if (j->how == MUSIC_STEP_PREV) {
		to = w->prev[0] ? w->prev : j->repeat == FW89_REPEAT_ALL ? w->last : NULL;
		j->pos = w->prev[0] ? w->rank - 1 : w->n - 1;
		if (!to) {
			j->seek = true;
			return 0;
		}
	} else if (f->shuffled) {
		bool round = false;
		if (!w->pick[0] && j->repeat == FW89_REPEAT_ALL && w->n > 1) {
			/* The round is over: a new one, the current file played already. */
			memset(f->played, 0, sizeof(f->played));
			f->n_played = f->n_back = 0;
			set_played(f, w->ix, true);
			if ((err = walk(f, w, NONE)) != 0)
				return err;
			set_played(f, w->ix, false);
			round = true;
		}
		if (!w->pick[0])
			return -ERANGE;
		set_played(f, w->ix, true);
		set_played(f, w->pick_ix, true);
		if (f->n_back == sizeof(f->back) / sizeof(f->back[0]))
			memmove(f->back, f->back + 1, sizeof(f->back) - sizeof(f->back[0]));
		else
			f->n_back++;
		f->back[f->n_back - 1] = (uint16_t)(w->ix == NONE ? 0 : w->ix);
		to = w->pick;
		j->pos = f->n_played = round ? 0 : f->n_played + 1;
	} else {
		to = w->next[0] ? w->next : j->repeat == FW89_REPEAT_ALL ? w->first : NULL;
		j->pos = w->next[0] ? w->rank + (w->ix != NONE) : 0;
		if (!to)
			return -ERANGE;
	}
	keep(j->to, to);
	return 0;
}

static void *job_run(void *arg) {
	struct music_walk_job *j = arg;
	bool held = test_hold();
	j->err = j->how == FIRST_READ ? walk(&j->f, &j->w, NONE) : choose(j);
	if (held)
		test_held_done(j->how, j->err);
	atomic_store(&j->done, true);
	job_put(j);
	return NULL;
}

/* Below the UI thread's priority, so the screen it is reading for still draws. */
static int job_thread(struct music_walk_job *j) {
	pthread_attr_t attr;
	pthread_t t;
	struct sched_param sp;
	int policy;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, WALK_STACK);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_getschedparam(pthread_self(), &policy, &sp) == 0 &&
	        sp.sched_priority > sched_get_priority_min(policy)) {
		sp.sched_priority--;
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, policy);
		pthread_attr_setschedparam(&attr, &sp);
	}
	int r = pthread_create(&t, &attr, job_run, j);
	pthread_attr_destroy(&attr);
	return r;
}

static void poll_stop(struct music *m) {
	if (m->folder_poll)
		fw89_timer_stop(m->folder_poll);
	m->folder_poll = NULL;
}

static void job_poll(void *ctx);

/* A read of m->folder as it is now, on a thread; the poll timer takes its result. */
static int job_begin(struct music *m, int how) {
	struct music_walk_job *j = calloc(1, sizeof(*j));
	if (!j)
		return -ENOMEM;
	atomic_init(&j->refs, 2);
	atomic_init(&j->done, false);
	j->how = how;
	j->repeat = m->now.repeat;
	j->f = m->folder;
	if (!m->folder_poll)
		m->folder_poll = fw89_timer_start(m->app, POLL_MS, true, job_poll, m);
	int r = m->folder_poll ? job_thread(j) : ENOMEM;
	if (r != 0) {
		poll_stop(m);
		free(j);
		return -r;
	}
	m->folder_job = j;
	return 0;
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

static void first_read_done(struct music *m, struct music_walk_job *j) {
	struct music_folder *f = &m->folder;
	poll_stop(m);
	if (!j->err && j->w.ix != NONE) {
		f->rng = j->f.rng;
		f->len = j->w.n;
		f->pos = f->shuffled ? 0 : j->w.rank;
		f->on = true;
	}
	job_put(j);
	music_folder_ready(m);
	if (m->folder_queued) {
		m->folder_queued = false;
		if (music_folder_step(m, m->folder_queued_how) != -EINPROGRESS)
			music_folder_shown(m);
	}
}

/* A step's choice, on the UI thread: one open per poll. A file that can't be opened is passed
   over, as the library's queue does, by another read from it; each file once at most. */
static void step_done(struct music *m, struct music_walk_job *j) {
	struct music_folder *f = &m->folder;
	int err = j->err;
	*f = j->f;
	if (!err && j->seek) {
		err = fw89_audio_seek(0);
	} else if (!err) {
		err = play(m, j->to);
		if (!err) {
			f->pos = j->pos;
		} else {
			keep(f->name, j->to);
			if (++m->folder_tries <= f->len && job_begin(m, j->how) == 0) {
				job_put(j);
				return;
			}
		}
	}
	job_put(j);
	poll_stop(m);
	music_folder_shown(m);
}

static void job_poll(void *ctx) {
	struct music *m = ctx;
	struct music_walk_job *j = m->folder_job;
	if (!j || !atomic_load(&j->done))
		return;
	m->folder_job = NULL;
	if (j->how == FIRST_READ)
		first_read_done(m, j);
	else
		step_done(m, j);
}

bool music_folder_pending(const struct music *m) {
	return m->folder_job != NULL;
}

void music_folder_stop(struct music *m, bool closing) {
	m->folder_queued = false;
	if (!m->folder_job)
		return;
	if (!closing)
		poll_stop(m);
	m->folder_poll = NULL;
	job_put(m->folder_job);
	m->folder_job = NULL;
}

bool music_folder_start(struct music *m, const char *path) {
	struct music_folder *f = &m->folder;
	const char *slash = strrchr(path, '/');
	music_folder_stop(m, false);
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
	return job_begin(m, FIRST_READ) == 0;
}

int music_folder_step(struct music *m, enum music_step how) {
	struct music_folder *f = &m->folder;
	if (m->folder_job) {
		/* Another step under way plays a file already: an end met meanwhile is the old one's. */
		if (m->folder_job->how != FIRST_READ)
			return -EBUSY;
		m->folder_queued = true;
		m->folder_queued_how = (uint8_t)how;
		return -EINPROGRESS;
	}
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
	m->folder_tries = 0;
	int err = job_begin(m, how);
	return err ? err : -EINPROGRESS;
}
