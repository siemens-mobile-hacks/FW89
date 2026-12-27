/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <path/path.h>
#include <text/text.h>

#include "service.h"

#define BLOCK 4096u
/* Of names read between two requests. */
#define STEP_MS 10
/* A cover is decoded once the screens a new song brings up have what they ask mediad for. */
#ifndef COVER_AFTER_MS
#define COVER_AFTER_MS 500
#endif

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct md_folder *shown;
static uint32_t count;

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* --- Names ---------------------------------------------------------------------------------- */

static const char *name_at(const struct md_folder *f, uint32_t i) {
	return f->blocks[f->names[i] >> 16] + (f->names[i] & 0xFFFF);
}

static int file_path(const struct md_folder *f, uint32_t id, char *buf, size_t cap) {
	uint32_t i = id & 0xFFFF;
	if (!f->first_id || (id & ~0xFFFFu) != f->first_id || i >= f->n)
		return -1;
	int n = snprintf(buf, cap, "%s/%s", f->dir, name_at(f, i));
	return n > 0 && (size_t)n < cap ? n : -1;
}

int md_folder_path(const struct mediad *md, uint32_t id, char *buf, size_t cap) {
	return file_path(&md->folder, id, buf, cap);
}

int mediad_file_path(uint32_t id, char *buf, size_t cap) {
	pthread_mutex_lock(&mu);
	int n = shown ? file_path(shown, id, buf, cap) : -1;
	pthread_mutex_unlock(&mu);
	return n;
}

/* Room for n elements of 4 bytes. */
static bool grow(uint32_t **a, uint32_t *cap, uint32_t n) {
	if (n <= *cap)
		return true;
	uint32_t want = *cap ? *cap * 2 : 64;
	uint32_t *p = md_realloc(*a, want * sizeof(*p));
	if (!p)
		return false;
	*a = p;
	*cap = want;
	return true;
}

uint32_t md_folder_add(struct mediad *md, const char *name) {
	struct md_folder *f = &md->folder;
	size_t size = strlen(name) + 1;
	uint32_t id = MDX_NONE;

	if (!f->first_id || size > BLOCK || strlen(f->dir) + 1 + size > MDX_PATH_MAX || f->n > 0xFFFF)
		return MDX_NONE;
	pthread_mutex_lock(&mu);
	if (!grow(&f->names, &f->cap, f->n + 1))
		goto out;
	if (!f->n_blocks || f->used + size > BLOCK) {
		char **b = md_realloc(f->blocks, (f->n_blocks + 1) * sizeof(*b));
		if (!b)
			goto out;
		f->blocks = b;
		b[f->n_blocks] = md_alloc(BLOCK);
		if (!b[f->n_blocks])
			goto out;
		f->n_blocks++;
		f->used = 0;
	}
	memcpy(f->blocks[f->n_blocks - 1] + f->used, name, size);
	f->names[f->n] = (f->n_blocks - 1) << 16 | f->used;
	f->used += (uint32_t)size;
	id = f->first_id | f->n++;
out:
	pthread_mutex_unlock(&mu);
	return id;
}

const char *md_folder_name(const struct mediad *md, const char *path) {
	const char *slash = strrchr(path, '/');
	return md->folder.first_id && slash && slash[1] &&
	                       (size_t)(slash - path) == strlen(md->folder.dir) &&
	                       path_is_within(path, md->folder.dir[0] ? md->folder.dir : "/")
	               ? slash + 1
	               : NULL;
}

uint32_t md_folder_find(const struct mediad *md, const char *path) {
	const struct md_folder *f = &md->folder;
	const char *name = md_folder_name(md, path);
	for (uint32_t i = 0; name && i < f->n; i++)
		if (!strcmp(name_at(f, i), name))
			return f->first_id | i;
	return MDX_NONE;
}

/* Only the first n names stay. Block 0 holds the first ones. */
static void keep_names(struct md_folder *f, uint32_t n) {
	uint32_t blocks = n ? 1 : 0;
	while (f->n_blocks > blocks)
		md_free(f->blocks[--f->n_blocks]);
	f->n = n;
	f->used = n ? (f->names[n - 1] & 0xFFFF) + (uint32_t)strlen(name_at(f, n - 1)) + 1 : 0;
}

static void stop_reading(struct md_folder *f) {
	if (f->d)
		closedir(f->d);
	f->d = NULL;
	md_free(f->sorted);
	f->sorted = NULL;
	f->n_sorted = f->sorted_cap = 0;
}

void md_folder_drop(struct mediad *md) {
	struct md_folder *f = &md->folder;

	stop_reading(f);
	pthread_mutex_lock(&mu);
	keep_names(f, 0);
	md_free(f->blocks);
	md_free(f->names);
	md_free(f->pixels);
	f->blocks = NULL;
	f->names = NULL;
	f->pixels = NULL;
	f->cap = f->first_id = f->cover = 0;
	f->state = FOLDER_READ;
	f->cover_wanted = false;
	f->cover_name[0] = '\0';
	f->next.song.id = MDX_NONE;
	if (mediad_is_file(f->now.song.id))
		f->now.song.id = MDX_NONE;
	pthread_mutex_unlock(&mu);
}

bool md_folder_begin(struct mediad *md, const char *dir) {
	static uint32_t serial;
	struct md_folder *f = &md->folder;

	md_folder_drop(md);
	if (strlen(dir) >= sizeof(f->dir))
		return false;
	pthread_mutex_lock(&mu);
	strcpy(f->dir, strcmp(dir, "/") ? dir : "");
	serial = serial % 0x7FFE + 1;
	f->first_id = MEDIAD_FILE | serial << 16;
	pthread_mutex_unlock(&mu);
	return true;
}

/* --- Reading the folder --------------------------------------------------------------------- */

void md_folder_want(struct mediad *md) {
	md->folder.state = FOLDER_WANTED;
}

bool md_folder_reading(const struct mediad *md) {
	return md->folder.state == FOLDER_WANTED || md->folder.state == FOLDER_READING;
}

bool md_folder_unread(const struct mediad *md) {
	return md->folder.state != FOLDER_READ;
}

bool md_folder_gone(const struct mediad *md) {
	return access(md->folder.dir[0] ? md->folder.dir : "/", F_OK) < 0;
}

static bool start(struct md_folder *f) {
	f->d = opendir(f->dir[0] ? f->dir : "/");
	if (!f->d)
		return false;
	pthread_mutex_lock(&mu);
	keep_names(f, 1);
	pthread_mutex_unlock(&mu);
	f->opened_seen = f->short_of_memory = false;
	f->opened_at = 0;
	f->cover_rank = MD_COVER_NAMES;
	f->cover_name[0] = '\0';
	if (!grow(&f->sorted, &f->sorted_cap, 1)) {
		stop_reading(f);
		return false;
	}
	f->sorted[0] = 0;
	f->n_sorted = 1;
	f->state = FOLDER_READING;
	return true;
}

/* Puts the name where Files has it. Past the queue's limit those around the opened one stay. */
static bool place(struct mediad *md, const char *name) {
	struct md_folder *f = &md->folder;
	uint32_t lo = 0, hi = f->n_sorted;

	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		if (tx_collate(name_at(f, f->sorted[mid]), name) <= 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (f->n_sorted >= md->cfg.queue_max) {
		bool first = f->opened_at > md->cfg.queue_max / 2;
		if (lo == (first ? 0 : f->n_sorted))
			return true;
		f->n_sorted--;
		if (first) {
			memmove(f->sorted, f->sorted + 1, f->n_sorted * sizeof(*f->sorted));
			f->opened_at--;
			lo--;
		}
	}
	if (!grow(&f->sorted, &f->sorted_cap, f->n_sorted + 1))
		return false;
	uint32_t id = md_folder_add(md, name);
	if (id == MDX_NONE)
		return f->n > 0xFFFF;
	memmove(f->sorted + lo + 1, f->sorted + lo, (f->n_sorted - lo) * sizeof(*f->sorted));
	f->sorted[lo] = id & 0xFFFF;
	f->n_sorted++;
	if (lo <= f->opened_at)
		f->opened_at++;
	return true;
}

/* The drives' names differ in more than their case (path_same()). */
static bool is_opened(const struct md_folder *f, const char *name) {
	const char *opened = name_at(f, MD_FILE_OPENED);
	return !strcmp(name, opened) ||
	       (!strcasecmp(name, opened) &&
	               (path_is_within(f->dir, "/card") || path_is_within(f->dir, "/data")));
}

/* false: out of memory. *looked: a file was opened for it. */
static bool take(struct mediad *md, const struct dirent *e, bool *looked) {
	struct md_folder *f = &md->folder;
	const char *name = e->d_name;
	char path[MDX_PATH_MAX];
	struct stat st;

	if (is_opened(f, name)) {
		f->opened_seen = true;
		return true;
	}
	if (name[0] == '.' || e->d_type == DT_DIR || strchr(name, '\n'))
		return true;
	int rank = md_cover_rank(name);
	if (rank < f->cover_rank) {
		f->cover_rank = rank;
		strcpy(f->cover_name, name);
	}
	enum tags_sound sound = tags_sound_name(name);
	int n = snprintf(path, sizeof(path), "%s/%s", f->dir, name);
	if (sound == TAGS_SOUND_NO || n < 0 || (size_t)n >= sizeof(path))
		return true;
	if (e->d_type != DT_REG && (stat(path, &st) < 0 || !S_ISREG(st.st_mode)))
		return true;
	if (sound == TAGS_SOUND_LOOK) {
		*looked = true;
		if (!tags_sound_only(path))
			return true;
	}
	return place(md, name);
}

static void read_names(struct mediad *md) {
	struct md_folder *f = &md->folder;
	uint32_t t0 = now_ms();
	bool looked = false;

	if (f->state == FOLDER_WANTED && !start(f)) {
		stop_reading(f);
		f->state = md_folder_gone(md) ? FOLDER_LOST : FOLDER_READ;
		md_queue_folder(md, false);
		return;
	}
	while (!looked && now_ms() - t0 < STEP_MS) {
		errno = 0;
		const struct dirent *e = readdir(f->d);
		if (e && take(md, e, &looked))
			continue;
		int err = e ? ENOMEM : errno;
		if (err)
			printf("mediad: folder read up to file %u: %d\n", (unsigned)f->n_sorted, -err);
		if (err && !e && md_folder_gone(md)) {
			stop_reading(f);
			f->state = FOLDER_LOST;
			md_queue_folder(md, false);
			return;
		}
		closedir(f->d);
		f->d = NULL;
		f->state = FOLDER_READ;
		md_queue_folder(md, true);
		stop_reading(f);
		return;
	}
}

void md_folder_finish(struct mediad *md) {
	while (md_folder_reading(md))
		read_names(md);
	md->folder.state = FOLDER_READ;
}

void md_folder_drive(struct mediad *md, const char *root) {
	struct md_folder *f = &md->folder;

	f->out = root;
	/* The files under an open directory are another card's now. */
	if (f->state == FOLDER_READING) {
		stop_reading(f);
		f->state = FOLDER_WANTED;
	}
	if (!root && f->state == FOLDER_LOST)
		f->state = FOLDER_WANTED;
}

/* --- Songs ---------------------------------------------------------------------------------- */

static void text(struct mediad *md, uint32_t off, char *buf) {
	if (mdx_string(&md->idx, off, buf, MEDIAD_TEXT_MAX) < 0)
		buf[0] = '\0';
}

static bool from_library(struct mediad *md, uint32_t track, struct mediad_song *s) {
	struct mdx_track t;
	struct mdx_artist ar;
	struct mdx_album al;
	struct mdx_genre g;

	if (mdx_track(&md->idx, track, &t) != MDX_OK)
		return false;
	s->cover = t.cover;
	s->duration_ms = t.duration_ms;
	s->size = t.size;
	s->year = t.year;
	s->track_no = t.track_no;
	s->bitrate_kbps = t.bitrate_kbps;
	s->tag_types = t.tag_types;
	s->flags = t.flags;
	s->disc_no = t.disc_no;
	s->format = t.format;
	text(md, t.title, s->title);
	if (mdx_artist(&md->idx, t.artist, &ar) == MDX_OK)
		text(md, ar.name, s->artist);
	if (mdx_album(&md->idx, t.album, &al) == MDX_OK)
		text(md, al.name, s->album);
	if (mdx_genre(&md->idx, t.genre, &g) == MDX_OK)
		text(md, g.name, s->genre);
	return true;
}

static void from_name(struct mediad_song *s, const char *name) {
	const char *dot = strrchr(name, '.');
	char stem[MEDIAD_TEXT_MAX * 2];

	snprintf(stem, sizeof(stem), "%.*s", dot > name ? (int)(dot - name) : (int)strlen(name), name);
	tx_utf8_copy(s->title, sizeof(s->title), stem);
	s->flags |= MDX_TF_TITLE_FROM_NAME;
}

static void from_tags(struct mediad *md, const char *path, struct md_known *k) {
	struct mediad_song *s = &k->song;
	struct tags_options opt;
	struct tags *t = md_alloc(sizeof(*t));
	struct stat st;

	if (!t)
		return;
	tags_options_default(&opt);
	opt.legacy = md->cfg.legacy;
	opt.max_picture = md->cfg.thumb_max_input;
	if (tags_read_path(path, &opt, t) != TAGS_OK)
		s->flags |= MDX_TF_UNREADABLE;
	if (t->damaged)
		s->flags |= MDX_TF_DAMAGED;
	if (t->title[0]) {
		tx_utf8_copy(s->title, sizeof(s->title), t->title);
		s->flags &= (uint16_t)~MDX_TF_TITLE_FROM_NAME;
	}
	tx_utf8_copy(s->artist, sizeof(s->artist), t->artist);
	tx_utf8_copy(s->album, sizeof(s->album), t->album);
	tx_utf8_copy(s->genre, sizeof(s->genre), t->genre);
	s->duration_ms = t->duration_ms;
	s->size = stat(path, &st) == 0 ? (uint32_t)st.st_size : 0;
	s->year = t->year;
	s->track_no = t->track;
	s->bitrate_kbps = (uint16_t)(t->bitrate / 1000 > 0xFFFF ? 0xFFFF : t->bitrate / 1000);
	s->tag_types = t->tag_types;
	s->disc_no = (uint8_t)(t->disc > 255 ? 255 : t->disc);
	s->format = t->format;
	k->picture = t->has_picture;
	k->pic = t->picture;
	md_free(t);
}

/* What is known of a song without the drive. */
static void introduce(struct md_folder *f, struct md_known *k, uint32_t id) {
	memset(k, 0, sizeof(*k));
	k->song.id = id;
	if (mediad_is_file(id) && (id & ~0xFFFFu) == f->first_id && (id & 0xFFFF) < f->n)
		from_name(&k->song, name_at(f, id & 0xFFFF));
}

/* A file's path stays in path. */
static void look_up(struct mediad *md, struct md_known *k, char *path) {
	uint32_t id = k->song.id, track = id;

	k->read = true;
	if (mediad_is_file(id)) {
		if (md_folder_path(md, id, path, MDX_PATH_MAX) < 0)
			return;
		k->file = mdx_find_path(&md->idx, path, &track) != MDX_OK;
	}
	if (k->file)
		from_tags(md, path, k);
	else
		from_library(md, track, &k->song);
}

static void put(struct md_known *to, const struct md_known *k) {
	pthread_mutex_lock(&mu);
	*to = *k;
	count++;
	pthread_mutex_unlock(&mu);
}

static bool have_cover(struct mediad *md, uint32_t key) {
	return key && (key == md->folder.cover || mdt_mask(&md->thumbs, key));
}

/* The key of a cover that needs no decoding, or 0. */
static uint32_t cover_at_hand(struct mediad *md, const char *path, const struct tags_picture *pic) {
	struct md_cover c;

	if (!md_cover_open(&c, path, pic))
		return 0;
	uint32_t key = md_cover_key(&c);
	md_cover_close(&c);
	return have_cover(md, key) ? key : 0;
}

static uint32_t cover_from(struct mediad *md, const char *path, const struct tags_picture *pic) {
	struct md_folder *f = &md->folder;
	struct md_cover c;

	if (!md_cover_open(&c, path, pic))
		return 0;
	uint32_t key = md_cover_key(&c);
	if (key && !have_cover(md, key)) {
		pthread_mutex_lock(&mu);
		f->cover = 0;
		if (!f->pixels)
			f->pixels = md_alloc(md_thumb_pixels(&md->tc) * sizeof(*f->pixels));
		pthread_mutex_unlock(&mu);
		if (!f->pixels || md_cover_decode(&c, &md->tc, f->pixels) != MDT_OK)
			key = 0;
		pthread_mutex_lock(&mu);
		f->cover = key;
		pthread_mutex_unlock(&mu);
	}
	md_cover_close(&c);
	return key;
}

/* Whether the folder's picture may be the cover, its path in path. */
static bool folder_picture(const struct md_folder *f, char *path) {
	return f->cover_name[0] &&
	       snprintf(path, MDX_PATH_MAX, "%s/%s", f->dir, f->cover_name) < MDX_PATH_MAX;
}

static void announce(struct mediad *md) {
	struct mediad_now now;

	if (!md->cfg.events || !md->cfg.events->now_playing)
		return;
	mediad_now(md, &now);
	md->cfg.events->now_playing(md->cfg.events_ctx, &now);
}

static void find_cover(struct mediad *md, char *path) {
	struct md_folder *f = &md->folder;
	struct md_known k = f->now;
	uint32_t key = 0;

	f->cover_wanted = false;
	if (k.picture && md_folder_path(md, k.song.id, path, MDX_PATH_MAX) >= 0)
		key = cover_from(md, path, &k.pic);
	if (key) {
		k.song.flags |= MDX_TF_COVER_EMBEDDED;
	} else if (k.picture && f->state != FOLDER_READ) {
		/* The folder's picture, once its name is known. */
		k.picture = false;
		f->cover_wanted = true;
	} else if (folder_picture(f, path) && (key = cover_from(md, path, NULL))) {
		k.song.flags |= MDX_TF_COVER_FOLDER;
	}
	k.song.cover = key;
	put(&f->now, &k);
	if (key)
		announce(md);
}

static uint32_t next_file(struct mediad *md) {
	uint32_t up = mediad_upcoming(md);
	uint32_t id = up != MDX_NONE ? md->items[md->order[up]] : MDX_NONE;
	return mediad_is_file(id) ? id : MDX_NONE;
}

static bool drive_out(const struct md_folder *f) {
	return f->first_id && f->out && path_is_within(f->dir, f->out);
}

enum work { WORK_NONE, WORK_SONG, WORK_COVER, WORK_NAMES, WORK_NEXT };

static enum work work(struct mediad *md, uint32_t *in_ms) {
	struct md_folder *f = &md->folder;
	uint32_t age = now_ms() - f->since_ms;

	*in_ms = 0;
	if (f->now.song.id != MDX_NONE && !f->now.read &&
	        !(drive_out(f) && mediad_is_file(f->now.song.id)))
		return WORK_SONG;
	if (!f->first_id || drive_out(f))
		return WORK_NONE;
	bool cover = f->cover_wanted && (f->now.picture || !md_folder_reading(md));
	if (cover && age >= COVER_AFTER_MS)
		return WORK_COVER;
	if (md_folder_reading(md))
		return WORK_NAMES;
	if (cover) {
		*in_ms = COVER_AFTER_MS - age;
		return WORK_COVER;
	}
	uint32_t next = next_file(md);
	if (md->state == MEDIAD_PLAYING && next != MDX_NONE && next != f->next.song.id &&
	        next != f->now.song.id) {
		if (age < 2 * COVER_AFTER_MS)
			*in_ms = 2 * COVER_AFTER_MS - age; /* after audiod opened it */
		return WORK_NEXT;
	}
	return WORK_NONE;
}

int md_folder_wait(struct mediad *md) {
	uint32_t in_ms;
	return work(md, &in_ms) == WORK_NONE ? -1 : (int)in_ms;
}

void md_folder_step(struct mediad *md) {
	struct md_folder *f = &md->folder;
	char path[MDX_PATH_MAX];
	struct md_known k;
	uint32_t in_ms;

	enum work w = work(md, &in_ms);
	if (in_ms)
		return;
	switch (w) {
		case WORK_SONG:
			k = f->now;
			look_up(md, &k, path);
			f->cover_wanted = k.file;
			put(&f->now, &k);
			if (k.file)
				announce(md);
			break;
		case WORK_COVER:
			find_cover(md, path);
			break;
		case WORK_NAMES:
			read_names(md);
			break;
		case WORK_NEXT:
			introduce(f, &k, next_file(md));
			look_up(md, &k, path);
			if (k.file && k.picture && (k.song.cover = cover_at_hand(md, path, &k.pic)))
				k.song.flags |= MDX_TF_COVER_EMBEDDED;
			else if (k.file && !k.picture && folder_picture(f, path) &&
			         (k.song.cover = cover_at_hand(md, path, NULL)))
				k.song.flags |= MDX_TF_COVER_FOLDER;
			put(&f->next, &k);
			break;
		case WORK_NONE:
			break;
	}
}

void md_folder_now(struct mediad *md, uint32_t id, uint32_t place, uint32_t len) {
	struct md_folder *f = &md->folder;
	bool active = md->state != MEDIAD_STOPPED;
	bool same = id == f->now.song.id &&
	            (mediad_is_file(id) || id == MDX_NONE || f->generation == md->generation);

	if (same && place == f->place && len == f->len && active == f->active)
		return;
	pthread_mutex_lock(&mu);
	count++;
	f->place = place;
	f->len = len;
	f->active = active;
	f->generation = md->generation;
	if (!same) {
		f->since_ms = now_ms();
		if (id != MDX_NONE && f->next.song.id == id)
			f->now = f->next;
		else
			introduce(f, &f->now, id);
		if (f->now.song.cover && !have_cover(md, f->now.song.cover))
			f->now.song.cover = 0;
		f->next.song.id = MDX_NONE;
		f->cover_wanted = f->now.file && !f->now.song.cover;
	}
	pthread_mutex_unlock(&mu);
}

bool mediad_file_song(uint32_t id, struct mediad_song *out) {
	bool ok = false;

	pthread_mutex_lock(&mu);
	struct md_folder *f = shown;
	if (f && f->first_id && (id & ~0xFFFFu) == f->first_id && (id & 0xFFFF) < f->n) {
		if (f->now.song.id == id) {
			*out = f->now.song;
		} else if (f->next.song.id == id) {
			*out = f->next.song;
		} else {
			memset(out, 0, sizeof(*out));
			out->id = id;
			from_name(out, name_at(f, id & 0xFFFF));
		}
		ok = true;
	}
	pthread_mutex_unlock(&mu);
	return ok;
}

int mediad_file_cover(uint32_t key, unsigned size, uint16_t *px, size_t cap_px) {
	int edge = 0;

	pthread_mutex_lock(&mu);
	const struct md_folder *f = shown;
	if (f && key && f->cover == key && size < MDT_SIZES) {
		size_t at = 0;
		for (unsigned i = 0; i < size; i++)
			at += (size_t)f->sizes[i] * f->sizes[i];
		size_t n = (size_t)f->sizes[size] * f->sizes[size];
		if (n <= cap_px) {
			memcpy(px, f->pixels + at, n * sizeof(*px));
			edge = f->sizes[size];
		}
	}
	pthread_mutex_unlock(&mu);
	return edge;
}

bool mediad_song_now(struct mediad_song *out, struct mediad_place *place) {
	pthread_mutex_lock(&mu);
	bool ok = shown && shown->active && shown->now.song.id != MDX_NONE && shown->now.read;
	if (ok) {
		*out = shown->now.song;
		*place = (struct mediad_place){shown->place, shown->len};
	}
	pthread_mutex_unlock(&mu);
	return ok;
}

uint32_t mediad_song_count(void) {
	pthread_mutex_lock(&mu);
	uint32_t n = count;
	pthread_mutex_unlock(&mu);
	return n;
}

/* -------------------------------------------------------------------------------------------- */

void md_folder_init(struct mediad *md) {
	struct md_folder *f = &md->folder;

	f->now.song.id = f->next.song.id = MDX_NONE;
	f->place = MDX_NONE;
	f->sizes = md->tc.sizes;
	pthread_mutex_lock(&mu);
	shown = f;
	pthread_mutex_unlock(&mu);
}

void md_folder_destroy(struct mediad *md) {
	pthread_mutex_lock(&mu);
	if (shown == &md->folder)
		shown = NULL;
	pthread_mutex_unlock(&mu);
	md_folder_drop(md);
}
