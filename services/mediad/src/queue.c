/* SPDX-License-Identifier: MIT */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <path/path.h>

#include "safefile/safefile.h"
#include "service.h"

#define STATE_MAGIC   0x5144454Du /* "MEDQ" */
#define STATE_VERSION 2
/* The last line of the queue file: a .tmp without it was cut short (D28). */
#define QUEUE_END "#FW89-QUEUE-END\n"
/* Its second line if files of a folder are in it, before the folder: UNREAD holds the opened one
 * only. */
#define QUEUE_FOLDER "#FW89-FOLDER:"
#define QUEUE_UNREAD "#FW89-UNREAD:"

struct state_file {
	uint32_t magic, version;
	uint32_t qlen, cur, position_ms;
	uint8_t shuffle, repeat, reserved[2];
	char current[MDX_PATH_MAX];
	/* then qlen uint32_t: the play order; and since version 2 struct state_end */
};

struct state_end {
	uint32_t seq; /* the higher of the two files' is the newer state */
	uint32_t sum; /* state_sum() of everything before it */
};

static uint32_t rnd(struct mediad *md) {
	uint32_t x = md->rng;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return md->rng = x ? x : 0x2545F491u;
}

static int reserve(struct mediad *md, uint32_t n) {
	if (n > md->cfg.queue_max)
		return MEDIAD_ERANGE;
	if (n <= md->qcap)
		return MEDIAD_EOK;
	uint32_t cap = md->qcap ? md->qcap : 64;
	while (cap < n)
		cap *= 2;
	if (cap > md->cfg.queue_max)
		cap = md->cfg.queue_max;
	uint32_t *items = md_realloc(md->items, cap * sizeof(uint32_t));
	if (!items)
		return MEDIAD_ENOMEM;
	md->items = items;
	uint32_t *order = md_realloc(md->order, cap * sizeof(uint32_t));
	if (!order)
		return MEDIAD_ENOMEM;
	md->order = order;
	md->qcap = cap;
	return MEDIAD_EOK;
}

static uint32_t current_track(const struct mediad *md) {
	return md->cur < md->qlen ? md->items[md->order[md->cur]] : MDX_NONE;
}

static int item_path(struct mediad *md, uint32_t id, char *buf, size_t cap) {
	return mediad_is_file(id) ? md_folder_path(md, id, buf, cap)
	                          : mdx_track_path(&md->idx, id, buf, cap);
}

/* The song goes on or another one starts: nothing waits for the folder. */
static void settled(struct mediad *md) {
	md->steps = 0;
	md->song_over = md->song_failed = false;
}

/* Play order: identity, or a shuffle with the item at base index first at position 0. */
static void make_order(struct mediad *md, uint32_t first) {
	uint32_t i;

	for (i = 0; i < md->qlen; i++)
		md->order[i] = i;
	if (!md->shuffle || md->qlen < 2) {
		md->cur = first < md->qlen ? first : (md->qlen ? 0 : MDX_NONE);
		return;
	}
	if (first < md->qlen) {
		md->order[first] = 0;
		md->order[0] = first;
	}
	for (i = md->qlen - 1; i > 1; i--) {
		uint32_t j = 1 + rnd(md) % i;
		uint32_t t = md->order[i];
		md->order[i] = md->order[j];
		md->order[j] = t;
	}
	md->cur = 0;
}

void md_notify_now(struct mediad *md) {
	struct mediad_now now;

	mediad_now(md, &now);
	md_folder_now(md, now.track, now.pos, now.len);
	if (!md->cfg.events || !md->cfg.events->now_playing)
		return;
	md->cfg.events->now_playing(md->cfg.events_ctx, &now);
}

uint32_t mediad_upcoming(struct mediad *md) {
	if (md->cur >= md->qlen)
		return MDX_NONE;
	if (md->repeat == MEDIAD_REPEAT_ONE)
		return md->cur;
	if (md_folder_reading(md))
		return MDX_NONE;
	if (md->cur + 1 < md->qlen)
		return md->cur + 1;
	return md->repeat == MEDIAD_REPEAT_ALL ? 0 : MDX_NONE;
}

static void preload(struct mediad *md) {
	char path[MDX_PATH_MAX];
	uint32_t up = mediad_upcoming(md), track = MDX_NONE;

	if (!md->cfg.player || !md->cfg.player->preload ||
	        (md->state != MEDIAD_PLAYING && md->state != MEDIAD_PAUSED))
		return;
	path[0] = '\0';
	if (up != MDX_NONE) {
		track = md->items[md->order[up]];
		if (item_path(md, track, path, sizeof(path)) < 0)
			track = MDX_NONE;
	}
	md->cfg.player->preload(md->cfg.player_ctx, track, path);
}

static int play(struct mediad *md, uint32_t start_ms) {
	char path[MDX_PATH_MAX];
	uint32_t track = current_track(md);

	if (track == MDX_NONE || item_path(md, track, path, sizeof(path)) < 0)
		return MEDIAD_ERANGE;
	settled(md);
	md->queue_held = false;
	md->state = MEDIAD_PLAYING;
	md->position_ms = start_ms;
	if (md->cfg.player && md->cfg.player->play)
		md->cfg.player->play(md->cfg.player_ctx, track, path, start_ms);
	preload(md);
	md_notify_now(md);
	return MEDIAD_EOK;
}

static void stop(struct mediad *md) {
	settled(md);
	md->state = MEDIAD_STOPPED;
	md->position_ms = 0;
	if (md->cfg.player && md->cfg.player->stop)
		md->cfg.player->stop(md->cfg.player_ctx);
}

/* A view longer than the queue: the part of it around the chosen song. */
static uint32_t window(uint32_t total, uint32_t max, uint32_t start) {
	if (total <= max || start < max / 2)
		return 0;
	return start - max / 2 < total - max ? start - max / 2 : total - max;
}

int mediad_queue_set(struct mediad *md, uint32_t view, uint32_t parent, uint32_t start) {
	uint32_t total = mediad_view_count(md, view, parent), n = 0;
	int r;

	if (view == MEDIAD_V_QUEUE)
		return mediad_queue_jump(md, start);
	if (total == 0 || start >= total)
		return MEDIAD_ERANGE;
	uint32_t first = window(total, md->cfg.queue_max, start);
	start -= first;
	if (total > md->cfg.queue_max)
		total = md->cfg.queue_max;
	if ((r = reserve(md, total)) != MEDIAD_EOK)
		return r;
	md->queue_saved = false;
	md->queue_unread = md->queue_held = false;
	while (n < total) {
		uint32_t k = mediad_view_page(md, view, parent, first + n, total - n, md->items + n);
		if (k == 0)
			break;
		n += k;
	}
	md->qlen = n;
	md->failures = 0;
	make_order(md, start < n ? start : 0);
	md_folder_drop(md);
	return play(md, 0);
}

static bool plays(const char *path) {
	enum tags_sound sound = tags_sound_name(path);

	if (sound == TAGS_SOUND_MUSIC || sound == TAGS_SOUND_TONE || tags_sound_only(path))
		return true;
	struct tags *t = md_alloc(sizeof(*t));
	bool ok = t && tags_read_path(path, NULL, t) == TAGS_OK;
	md_free(t);
	return ok;
}

/* The queue gets a new folder, without its files. */
static bool begin_folder(struct mediad *md, const char *path) {
	char dir[MDX_PATH_MAX];
	size_t n = (size_t)(path_basename(path) - path - 1);

	memcpy(dir, path, n);
	dir[n] = '\0';
	return md_folder_begin(md, dir);
}

int mediad_play_file(struct mediad *md, const char *path) {
	if (path[0] != '/' || strlen(path) >= MDX_PATH_MAX || !*path_basename(path) || !plays(path))
		return MEDIAD_EINVAL;
	int r = reserve(md, 1);
	if (r != MEDIAD_EOK)
		return r;
	uint32_t id = begin_folder(md, path) ? md_folder_add(md, path_basename(path)) : MDX_NONE;
	if (id == MDX_NONE) {
		mediad_queue_clear(md);
		return MEDIAD_ENOMEM;
	}
	md->queue_saved = false;
	md->queue_unread = md->queue_held = false;
	md->items[0] = id;
	md->qlen = 1;
	md->failures = 0;
	make_order(md, 0);
	md_folder_want(md);
	return play(md, 0);
}

void md_queue_folder(struct mediad *md, bool read) {
	const struct md_folder *f = &md->folder;
	bool there = true;

	if (read && reserve(md, f->n_sorted) == MEDIAD_EOK) {
		for (uint32_t i = 0; i < f->n_sorted; i++)
			md->items[i] = f->first_id | f->sorted[i];
		md->qlen = f->n_sorted;
		make_order(md, f->opened_at);
		there = f->opened_seen;
	}
	md->queue_saved = false;
	int64_t at = (int64_t)md->cur + md->steps;
	if (md->repeat == MEDIAD_REPEAT_ALL)
		at = (at % md->qlen + md->qlen) % md->qlen;
	bool past = at >= md->qlen;
	uint32_t to = past ? md->qlen - 1 : at < 0 ? 0 : (uint32_t)at;
	bool over = md->song_over, failed = md->song_failed, moved = md->steps != 0;
	settled(md);
	if ((over && past) || (failed && (!there || to == md->cur))) {
		stop(md);
		md_notify_now(md);
	} else if (moved && !(past && to == md->cur)) {
		md->cur = to;
		play(md, 0);
	} else {
		preload(md);
		md_notify_now(md);
	}
}

static void reverse(uint32_t *v, uint32_t n) {
	for (uint32_t i = 0; i < n / 2; i++) {
		uint32_t t = v[i];
		v[i] = v[n - 1 - i];
		v[n - 1 - i] = t;
	}
}

/* The last N of V's LEN values come first. */
static void to_front(uint32_t *v, uint32_t len, uint32_t n) {
	reverse(v, len - n);
	reverse(v + len - n, n);
	reverse(v, len);
}

/* The N tracks after the last item become items of the queue, there or after the current one. */
static void added(struct mediad *md, uint32_t n, bool next) {
	uint32_t was = md->qlen, i;

	md->queue_saved = false;
	md->queue_unread = md->queue_held = false;
	for (i = 0; i < n; i++)
		md->order[was + i] = was + i;
	md->qlen += n;
	if (was && next) {
		uint32_t b = md->order[md->cur] + 1, at = md->cur + 1;
		to_front(md->items + b, md->qlen - b, n);
		for (i = 0; i < was; i++)
			if (md->order[i] >= b)
				md->order[i] += n;
		for (i = 0; i < n; i++)
			md->order[was + i] = b + i;
		to_front(md->order + at, md->qlen - at, n);
	}
	if (md->cur == MDX_NONE)
		md->cur = 0;
	preload(md);
	md_notify_now(md);
}

int mediad_queue_add(struct mediad *md, uint32_t track, bool next) {
	char path[MDX_PATH_MAX];
	int r;

	if (item_path(md, track, path, sizeof(path)) < 0)
		return MEDIAD_ERANGE;
	md_folder_finish(md);
	if ((r = reserve(md, md->qlen + 1)) != MEDIAD_EOK)
		return r;
	md->items[md->qlen] = track;
	added(md, 1, next);
	return MEDIAD_EOK;
}

int mediad_queue_add_view(struct mediad *md, uint32_t view, uint32_t parent, bool next) {
	uint32_t total = view == MEDIAD_V_QUEUE ? 0 : mediad_view_count(md, view, parent), n = 0;
	int r;

	md_folder_finish(md);
	if (total > md->cfg.queue_max - md->qlen)
		total = md->cfg.queue_max - md->qlen;
	if (!total)
		return MEDIAD_ERANGE;
	if ((r = reserve(md, md->qlen + total)) != MEDIAD_EOK)
		return r;
	while (n < total) {
		uint32_t k = mediad_view_page(md, view, parent, n, total - n, md->items + md->qlen + n);
		if (k == 0)
			break;
		n += k;
	}
	if (!n)
		return MEDIAD_ERANGE;
	added(md, n, next);
	return MEDIAD_EOK;
}

int mediad_queue_remove(struct mediad *md, uint32_t pos) {
	uint32_t r, i;

	bool reading = md_folder_reading(md);

	if (pos >= md->qlen)
		return MEDIAD_ERANGE;
	md_folder_finish(md);
	if (reading)
		pos = md->cur;
	bool was_current = pos == md->cur;
	md->queue_saved = false;
	md->queue_held = false;
	r = md->order[pos];
	memmove(md->items + r, md->items + r + 1, (md->qlen - r - 1) * sizeof(uint32_t));
	memmove(md->order + pos, md->order + pos + 1, (md->qlen - pos - 1) * sizeof(uint32_t));
	md->qlen--;
	for (i = 0; i < md->qlen; i++)
		if (md->order[i] > r)
			md->order[i]--;
	if (md->qlen == 0) {
		return mediad_queue_clear(md);
	}
	if (pos < md->cur)
		md->cur--;
	if (was_current) {
		if (md->cur >= md->qlen)
			md->cur = md->repeat == MEDIAD_REPEAT_ALL ? 0 : md->qlen - 1;
		if (md->state == MEDIAD_PLAYING)
			return play(md, 0);
		/* Resume must open the replacement at zero, not unpause the removed song. */
		if (md->state == MEDIAD_PAUSED)
			stop(md);
		else
			md->position_ms = 0;
	}
	preload(md);
	md_notify_now(md);
	return MEDIAD_EOK;
}

int mediad_queue_clear(struct mediad *md) {
	md->queue_saved = false;
	md->queue_unread = md->queue_held = false;
	md->qlen = 0;
	md->cur = MDX_NONE;
	md_folder_drop(md);
	stop(md);
	md_notify_now(md);
	return MEDIAD_EOK;
}

int mediad_queue_jump(struct mediad *md, uint32_t pos) {
	if (pos >= md->qlen)
		return MEDIAD_ERANGE;
	md->cur = pos;
	md->failures = 0;
	return play(md, 0);
}

int mediad_next(struct mediad *md) {
	if (md->cur >= md->qlen)
		return MEDIAD_ERANGE;
	if (md_folder_reading(md)) {
		md->steps++;
		return MEDIAD_EOK;
	}
	if (md->cur + 1 < md->qlen)
		md->cur++;
	else if (md->repeat == MEDIAD_REPEAT_ALL)
		md->cur = 0;
	else
		return MEDIAD_ERANGE;
	return play(md, 0);
}

int mediad_prev(struct mediad *md) {
	if (md->cur >= md->qlen)
		return MEDIAD_ERANGE;
	/* Past 3 s, "previous" restarts the song (doc/ui/README.md, now-playing). */
	if (md->position_ms <= 3000) {
		if (md_folder_reading(md)) {
			md->steps--;
			return MEDIAD_EOK;
		}
		if (md->cur > 0)
			md->cur--;
		else if (md->repeat == MEDIAD_REPEAT_ALL)
			md->cur = md->qlen - 1;
	}
	return play(md, 0);
}

void mediad_set_shuffle(struct mediad *md, bool on) {
	uint32_t base = md->cur < md->qlen ? md->order[md->cur] : 0;

	if (md->shuffle == on)
		return;
	md->shuffle = on;
	make_order(md, base);
	preload(md);
	md_notify_now(md);
}

void mediad_set_repeat(struct mediad *md, enum mediad_repeat mode) {
	md->repeat = (uint8_t)mode;
	preload(md);
	md_notify_now(md);
}

void mediad_now(struct mediad *md, struct mediad_now *now) {
	now->generation = md->generation;
	now->track = current_track(md);
	now->pos = md->cur < md->qlen && !md_folder_unread(md) ? md->cur : MDX_NONE;
	now->len = md->qlen;
	now->position_ms = md->position_ms;
	now->state = md->state;
	now->shuffle = md->shuffle;
	now->repeat = md->repeat;
}

void mediad_player_event(struct mediad *md, enum mediad_player_event ev, uint32_t position_ms) {
	uint32_t up;

	switch (ev) {
		case MEDIAD_PE_PLAYING:
			md->state = MEDIAD_PLAYING;
			md->position_ms = position_ms;
			md->failures = 0;
			md_notify_now(md);
			break;
		case MEDIAD_PE_PAUSED:
			md->state = MEDIAD_PAUSED;
			md->position_ms = position_ms;
			md_notify_now(md);
			break;
		case MEDIAD_PE_STOPPED:
			settled(md);
			md->state = MEDIAD_STOPPED;
			md->position_ms = position_ms;
			md_notify_now(md);
			break;
		case MEDIAD_PE_POSITION:
			md->position_ms = position_ms;
			md->failures = 0;
			break;
		case MEDIAD_PE_ENDED:
			up = mediad_upcoming(md);
			md->position_ms = 0;
			md->failures = 0;
			if (up == MDX_NONE && md_folder_reading(md)) {
				md->steps++;
				md->song_over = true;
				break;
			}
			if (up == MDX_NONE) {
				md->state = MEDIAD_STOPPED;
				md_notify_now(md);
			} else {
				/* The player went on to the preloaded track by itself. The new song is announced
				 * first: preloading the one after it opens a file. */
				md->cur = up;
				md_notify_now(md);
				preload(md);
			}
			break;
		case MEDIAD_PE_FAILED:
			if (md_folder_reading(md)) {
				md->steps++;
				md->position_ms = 0;
				md->failures = 1;
				md->song_over = md->song_failed = true;
				break;
			}
			up = md->cur + 1 < md->qlen            ? md->cur + 1
			     : md->repeat == MEDIAD_REPEAT_ALL ? 0
			                                       : MDX_NONE;
			if (up == MDX_NONE || ++md->failures >= md->qlen ||
			        (mediad_is_file(current_track(md)) && md_folder_gone(md))) {
				stop(md);
				md_notify_now(md);
				break;
			}
			md->cur = up;
			play(md, 0);
			break;
	}
}

int mediad_resume(struct mediad *md) {
	return play(md, md->position_ms);
}

void mediad_queue_place(struct mediad *md, uint32_t pos, uint32_t position_ms) {
	if (pos == MDX_NONE)
		pos = md->cur;
	if (pos >= md->qlen)
		return;
	settled(md);
	md->cur = pos;
	md->position_ms = position_ms;
	md->state = MEDIAD_STOPPED;
	md->failures = 0;
	md_notify_now(md);
}

void mediad_queue_hold(struct mediad *md, const char *root) {
	char path[MDX_PATH_MAX];
	size_t n = strlen(root);
	uint32_t track = current_track(md);

	if (md->state != MEDIAD_PLAYING && track != MDX_NONE && !mediad_is_file(track) &&
	        item_path(md, track, path, sizeof(path)) >= 0 && !strncmp(path, root, n) &&
	        path[n] == '/' && mediad_save_state(md) == MEDIAD_EOK)
		md->queue_held = true;
}

/*
 * Persistence: the queue as M3U8 in base order, replaced through lib/safefile, and a state in two
 * files written in turn (writer.h). mediad_create() recovers
 * them (md_queue_file_ok, md_state_file_ok).
 */

static void put(struct safefile *f, const char *s) {
	safefile_write(f, s, strlen(s));
}

/* rel_dir NULL: the queue file in the cache, which ends with QUEUE_END. */
static int write_m3u8(struct mediad *md, const char *path, const char *rel_dir) {
	char p[MDX_PATH_MAX], line[MDX_PATH_MAX + 32];
	struct safefile f;
	size_t dl = rel_dir ? strlen(rel_dir) : 0;

	if (safefile_begin(&f, path) < 0)
		return MEDIAD_EIO;
	put(&f, "#EXTM3U\n");
	if (!rel_dir && md->folder.first_id) {
		put(&f, md_folder_unread(md) ? QUEUE_UNREAD : QUEUE_FOLDER);
		put(&f, md->folder.dir);
		put(&f, "\n");
	}
	for (uint32_t i = 0; i < md->qlen && f.err == 0; i++) {
		struct mdx_track t;
		if (item_path(md, md->items[i], p, sizeof(p)) < 0)
			continue;
		if (!mediad_is_file(md->items[i]) && mdx_track(&md->idx, md->items[i], &t) == MDX_OK) {
			snprintf(line, sizeof(line), "#EXTINF:%u,\n", (unsigned)(t.duration_ms / 1000));
			put(&f, line);
		}
		/* Under the playlist's own directory: relative, so the card works elsewhere. */
		const char *out = p;
		if (rel_dir && strncmp(p, rel_dir, dl) == 0 && p[dl] == '/')
			out = p + dl + 1;
		/* Read back, these would be a comment, a trimmed name or a drive letter. */
		if (out != p && (strchr("# \t", out[0]) || out[1] == ':'))
			put(&f, "./");
		put(&f, out);
		put(&f, "\n");
	}
	if (!rel_dir)
		put(&f, QUEUE_END);
	return safefile_commit(&f) == 0 ? MEDIAD_EOK : MEDIAD_EIO;
}

/* Reads up to cap bytes at off of path; the count, or -1. */
static ssize_t read_at(const char *path, void *buf, size_t cap, off_t off, off_t *size) {
	struct stat st;
	int fd = open(path, O_RDONLY);
	ssize_t n = -1;

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) == 0) {
		*size = st.st_size;
		if (off < 0)
			off += st.st_size;
		n = off >= 0 ? pread(fd, buf, cap, off) : -1;
	}
	close(fd);
	return n;
}

bool md_queue_file_ok(const char *path) {
	char head[8], tail[sizeof(QUEUE_END) - 1];
	off_t size;

	return read_at(path, head, sizeof(head), 0, &size) == (ssize_t)sizeof(head) &&
	       !memcmp(head, "#EXTM3U\n", sizeof(head)) &&
	       read_at(path, tail, sizeof(tail), -(off_t)sizeof(tail), &size) ==
	               (ssize_t)sizeof(tail) &&
	       !memcmp(tail, QUEUE_END, sizeof(tail));
}

/* FNV-1a. */
static uint32_t state_sum(const void *data, size_t n) {
	const uint8_t *p = data;
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

/* A whole state file in *OUT, for md_free(), or NULL there. Version 1, before there were two, has no
 * end: *seq 0. MEDIAD_ENOMEM, or MEDIAD_EOK. */
static int state_read(const char *path, struct state_file **out, uint32_t *seq) {
	struct state_file *st = md_calloc(1, sizeof(*st));
	struct state_end e = {0};
	off_t size = 0;

	*out = NULL;
	*seq = 0;
	if (!st)
		return MEDIAD_ENOMEM;
	bool ok = read_at(path, st, sizeof(*st), 0, &size) == (ssize_t)sizeof(*st) &&
	          st->magic == STATE_MAGIC && st->version >= 1 && st->version <= STATE_VERSION;
	size_t n = (size_t)size, end = st->version > 1 ? sizeof(e) : 0;
	ok = ok && n == sizeof(*st) + (uint64_t)st->qlen * sizeof(uint32_t) + end;
	md_free(st);
	if (!ok)
		return MEDIAD_EOK;
	st = md_calloc(1, n);
	if (!st)
		return MEDIAD_ENOMEM;
	ok = read_at(path, st, n, 0, &size) == (ssize_t)n;
	if (ok && end) {
		memcpy(&e, (uint8_t *)st + n - sizeof(e), sizeof(e));
		ok = e.sum == state_sum(st, n - sizeof(e.sum));
	}
	if (!ok) {
		md_free(st);
		return MEDIAD_EOK;
	}
	*seq = e.seq;
	st->current[sizeof(st->current) - 1] = '\0';
	*out = st;
	return MEDIAD_EOK;
}

/* The newer whole state in *OUT, for md_free(), or NULL. The next one goes into the other file. */
static int state_load(struct mediad *md, struct state_file **out) {
	uint32_t seq[2];
	struct state_file *st[2];

	*out = NULL;
	md_writer_wait(&md->state_writer);
	int err = state_read(md->state_writer.path[0], &st[0], &seq[0]);
	int err2 = state_read(md->state_writer.path[1], &st[1], &seq[1]);
	if (err || err2) {
		md_free(st[0]);
		md_free(st[1]);
		return err ? err : err2;
	}
	int newer = !st[0] || (st[1] && (int32_t)(seq[1] - seq[0]) > 0);
	if (st[newer]) {
		md_free(st[!newer]);
		md->state_writer.at = !newer;
		md->state_seq = seq[newer];
		*out = st[newer];
	}
	return MEDIAD_EOK;
}

bool md_state_file_ok(const char *path) {
	uint32_t seq;
	struct state_file *st;
	state_read(path, &st, &seq);
	bool ok = st != NULL;
	md_free(st);
	return ok;
}

int mediad_queue_save(struct mediad *md, const char *name) {
	char path[MDX_PATH_MAX];
	size_t n = strnlen(name, MEDIAD_NAME_MAX);

	if (n == 0 || n >= MEDIAD_NAME_MAX || name[0] == '.' || strchr(name, '/') || md->qlen == 0)
		return MEDIAD_EINVAL;
	if (snprintf(path, sizeof(path), "%s/%.*s.m3u8", md->playlist_dir, (int)n, name) >=
	        (int)sizeof(path))
		return MEDIAD_EINVAL;
	return write_m3u8(md, path, md->playlist_dir);
}

int mediad_save_state(struct mediad *md) {
	size_t n = sizeof(struct state_file) + md->qlen * sizeof(uint32_t) + sizeof(struct state_end);
	struct state_end end;
	struct state_file *st;
	int r;

	if (md->queue_unread || md->queue_held)
		return MEDIAD_EOK;
	/* The position alone is saved while a song plays: the list isn't written again for it. Looking
	 * for the file would wait for a write that runs. */
	if (!md->queue_saved ||
	        (!md_writer_busy(&md->state_writer) && access(md->queue_path, F_OK) < 0)) {
		if ((r = write_m3u8(md, md->queue_path, NULL)) != MEDIAD_EOK)
			return r;
		md->queue_saved = true;
	}
	st = md_calloc(1, n);
	if (!st)
		return MEDIAD_ENOMEM;
	st->magic = STATE_MAGIC;
	st->version = STATE_VERSION;
	st->qlen = md->qlen;
	st->cur = md->cur;
	st->position_ms = md->position_ms;
	st->shuffle = md->shuffle;
	st->repeat = md->repeat;
	if (current_track(md) != MDX_NONE)
		item_path(md, current_track(md), st->current, sizeof(st->current));
	if (md->qlen)
		memcpy(st + 1, md->order, md->qlen * sizeof(uint32_t));
	end.seq = ++md->state_seq;
	memcpy((uint8_t *)st + n - sizeof(end), &end.seq, sizeof(end.seq));
	end.sum = state_sum(st, n - sizeof(end.sum));
	memcpy((uint8_t *)st + n - sizeof(end.sum), &end.sum, sizeof(end.sum));
	md_writer_put(&md->state_writer, st, n);
	return MEDIAD_EOK;
}

bool mediad_saved(struct mediad *md) {
	return md_writer_wait(&md->state_writer);
}

bool md_queue_back(struct mediad *md) {
	struct state_file *st;
	uint32_t id;
	state_load(md, &st);
	bool back = st && mdx_find_path(&md->idx, st->current, &id) == MDX_OK;
	md_free(st);
	return back;
}

static int load_cb(void *ctx, const char *path) {
	struct mediad *md = ctx;
	const char *name = md_folder_name(md, path);
	uint32_t id = name ? md_folder_add(md, name) : MDX_NONE;

	if (!name && mdx_find_path(&md->idx, path, &id) != MDX_OK)
		return 0;
	if (id == MDX_NONE)
		return -1;
	if (reserve(md, md->qlen + 1) != MEDIAD_EOK)
		return -1;
	md->items[md->qlen++] = id;
	return 0;
}

/* Takes over the folder of the queue file. false: it has none. */
static bool load_folder(struct mediad *md, bool *unread) {
	char line[sizeof("#EXTM3U\n") + sizeof(QUEUE_FOLDER) + MDX_PATH_MAX];
	off_t size;
	ssize_t n = read_at(md->queue_path, line, sizeof(line) - 1, 0, &size);
	size_t mark = sizeof(QUEUE_FOLDER) - 1;

	line[n > 0 ? n : 0] = '\0';
	char *s = strchr(line, '\n'), *end = s ? strchr(s + 1, '\n') : NULL;
	if (!end)
		return false;
	s++;
	*end = '\0';
	*unread = !strncmp(s, QUEUE_UNREAD, mark);
	return (*unread || !strncmp(s, QUEUE_FOLDER, mark)) && md_folder_begin(md, s + mark);
}

int md_queue_load(struct mediad *md) {
	struct state_file *st;
	int err = state_load(md, &st);
	bool have_state = st != NULL;

	bool unread = false;

	md->qlen = 0;
	md->cur = MDX_NONE;
	md->queue_held = false;
	md->queue_unread = access(md->queue_path, F_OK) == 0;
	md_folder_drop(md);
	if (!md->queue_unread || (!load_folder(md, &unread) && !mdx_is_open(&md->idx))) {
		md_free(st);
		return MEDIAD_EOK;
	}
	int n = md_playlist_read(md->queue_path, TAGS_LEGACY_LATIN1, load_cb, md);
	if (n <= 0 || err) {
		md->qlen = 0; /* without an order */
		md_folder_drop(md);
		md->queue_unread = n != 0;
		md_free(st);
		return n < 0 ? MEDIAD_EIO : n ? err : MEDIAD_EOK;
	}
	md->queue_unread = false;
	md->shuffle = have_state && st->shuffle;
	md->repeat = have_state && st->repeat <= MEDIAD_REPEAT_ALL ? st->repeat : MEDIAD_REPEAT_OFF;
	md->position_ms = have_state ? st->position_ms : 0;
	bool order_ok = have_state && st->qlen == md->qlen && st->cur < md->qlen;
	if (order_ok)
		memcpy(md->order, st + 1, md->qlen * sizeof(uint32_t));
	if (order_ok) {
		/* A permutation of 0..qlen-1, or it isn't used. */
		uint8_t *seen = md_calloc(md->qlen, 1);
		for (uint32_t i = 0; seen && i < md->qlen && order_ok; i++) {
			order_ok = md->order[i] < md->qlen && !seen[md->order[i]];
			if (order_ok)
				seen[md->order[i]] = 1;
		}
		order_ok = order_ok && seen;
		md_free(seen);
	}
	uint32_t id = have_state ? md_folder_find(md, st->current) : MDX_NONE;
	if (have_state && id == MDX_NONE)
		mdx_find_path(&md->idx, st->current, &id);
	/* A power cut between the two files leaves a new queue with the state of the one before. */
	order_ok = order_ok && md->items[md->order[st->cur]] == id;
	if (order_ok) {
		md->cur = st->cur;
	} else {
		/* The files changed: sequential order, at the saved track if it is still there. */
		uint32_t at = 0;
		while (at < md->qlen && md->items[at] != id)
			at++;
		if (at == md->qlen) {
			at = 0;
			md->position_ms = 0;
		}
		md->shuffle = false;
		make_order(md, at);
	}
	md_free(st);
	md->state = MEDIAD_STOPPED;
	if (unread && md->qlen == 1 && mediad_is_file(md->items[0]))
		md_folder_want(md);
	struct mediad_now now;
	mediad_now(md, &now);
	md_folder_now(md, now.track, now.pos, now.len);
	return MEDIAD_EOK;
}

void mediad_step(struct mediad *md) {
	md_folder_step(md);
}

int mediad_step_wait(struct mediad *md) {
	return md_folder_wait(md);
}

void mediad_drive_out(struct mediad *md, const char *root) {
	md_folder_drive(md, root);
}

void md_queue_remap(struct mediad *md, uint32_t *map) {
	uint32_t i, k = 0;
	if (!md->qlen)
		return;
	md->queue_saved = false;
	/* Reuse the track ids as a map from old to new base positions. */
	for (i = 0; i < md->qlen; i++) {
		if (map[i] != MDX_NONE) {
			md->items[k] = map[i];
			map[i] = k++;
		}
	}
	if (md->cur < md->qlen && map[md->order[md->cur]] == MDX_NONE)
		md->position_ms = 0;
	uint32_t n = 0, cur = MDX_NONE;
	for (i = 0; i < md->qlen; i++) {
		if (map[md->order[i]] == MDX_NONE)
			continue;
		if (i == md->cur)
			cur = n;
		else if (cur == MDX_NONE && i > md->cur && md->cur != MDX_NONE)
			cur = n; /* the current track is gone: the next one */
		md->order[n++] = map[md->order[i]];
	}
	md->qlen = n;
	md->cur = n ? (cur < n ? cur : 0) : MDX_NONE;
	md_notify_now(md);
}
