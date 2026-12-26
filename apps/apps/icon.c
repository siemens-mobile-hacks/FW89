/* SPDX-License-Identifier: MIT */
/*
 * MIDlet suites' icons (icon.h). The name is MIDlet-Icon of the .jad, else of the jar's manifest,
 * else the icon of the first MIDlet-1 entry ("name, icon, class") of either. The jar is a zip:
 * its central directory is read, then the manifest and the icon, each inflated whole.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/jars.h>

#include "icon.h"
#include "work.h"

#define DIR_MAX      (256u * 1024u) /* a larger central directory is not read */
#define MANIFEST_MAX (64u * 1024u)
#define ICON_MAX     (256u * 1024u) /* an icon file, packed or not */
#define TAIL_MAX     1024u          /* where the end record is looked for: a short comment */
#define NAME_MAX_LEN 128
#define ICONS_MAX    96
#define POLL_MS      100
#define STACK_SIZE   (16 * 1024)

/* --- The jar ------------------------------------------------------------------------------- */

static uint16_t le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool read_at(int fd, off_t off, void *buf, size_t len) {
	for (size_t got = 0; got < len;) {
		ssize_t n = pread(fd, (uint8_t *)buf + got, len - got, off + (off_t)got);
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	return true;
}

struct jar {
	int fd;
	uint8_t *dir;
	uint32_t dir_len, entries;
};

static int jar_open(struct jar *z, const char *path) {
	struct stat st;
	uint8_t tail[TAIL_MAX];
	memset(z, 0, sizeof(*z));
	z->fd = open(path, O_RDONLY);
	if (z->fd < 0)
		return -errno;
	if (fstat(z->fd, &st) != 0 || st.st_size < 22)
		return -EINVAL;
	size_t n = st.st_size < (off_t)sizeof(tail) ? (size_t)st.st_size : sizeof(tail);
	if (!read_at(z->fd, st.st_size - (off_t)n, tail, n))
		return -EIO;
	for (size_t i = n - 22 + 1; i-- > 0;) {
		const uint8_t *e = tail + i;
		if (le32(e) != 0x06054b50)
			continue;
		uint32_t len = le32(e + 12), off = le32(e + 16);
		if (len > DIR_MAX || (uint64_t)off + len > (uint64_t)st.st_size)
			return -EFBIG;
		z->dir = malloc(len ? len : 1);
		if (!z->dir)
			return -ENOMEM;
		if (!read_at(z->fd, off, z->dir, len))
			return -EIO;
		z->dir_len = len;
		z->entries = le16(e + 10);
		return 0;
	}
	return -EINVAL;
}

static void jar_close(struct jar *z) {
	if (z->fd >= 0)
		close(z->fd);
	free(z->dir);
}

/* Name equal to want (a leading '/' and case left out when exact fails, as phones do). */
static bool same_name(const uint8_t *name, size_t n, const char *want, bool fold) {
	size_t k = strlen(want);
	return n == k && (fold ? strncasecmp((const char *)name, want, k) == 0
	                       : memcmp(name, want, k) == 0);
}

/* The entry's contents, unpacked into a new buffer of *len bytes; NULL if missing or too large.
 */
static uint8_t *jar_read(struct jar *z, const char *want, uint32_t max, uint32_t *len, int *err) {
	while (*want == '/')
		want++;
	*err = -ENOENT;
	for (int fold = 0; fold < 2; fold++) {
		const uint8_t *p = z->dir, *end = z->dir + z->dir_len;
		for (uint32_t i = 0; i < z->entries && end - p >= 46 && le32(p) == 0x02014b50; i++) {
			uint16_t method = le16(p + 10), nlen = le16(p + 28);
			uint32_t csize = le32(p + 20), usize = le32(p + 24), off = le32(p + 42);
			size_t step = 46u + nlen + le16(p + 30) + le16(p + 32);
			if ((size_t)(end - p) < step)
				break;
			if (!same_name(p + 46, nlen, want, fold)) {
				p += step;
				continue;
			}
			uint8_t local[30];
			*err = -EFBIG;
			if (csize > max || usize > max || (method != 0 && method != 8))
				return NULL;
			*err = -EIO;
			if (!read_at(z->fd, off, local, sizeof(local)) || le32(local) != 0x04034b50)
				return NULL;
			off_t data = (off_t)off + 30 + le16(local + 26) + le16(local + 28);
			uint8_t *packed = malloc(csize ? csize : 1);
			uint8_t *out = method == 0 ? packed : malloc(usize ? usize : 1);
			*err = -ENOMEM;
			if (!packed || !out) {
				free(packed);
				if (out != packed)
					free(out);
				return NULL;
			}
			*err = -EIO;
			bool ok = read_at(z->fd, data, packed, csize);
			if (ok && method == 8) {
				long n = fw89_inflate(out, usize, packed, csize);
				ok = n == (long)usize;
				*err = n < 0 ? (int)n : -EBADMSG;
			}
			if (out != packed)
				free(packed);
			if (!ok) {
				free(out);
				return NULL;
			}
			*len = method == 0 ? csize : usize;
			*err = 0;
			return out;
		}
	}
	return NULL;
}

/* --- Attributes ---------------------------------------------------------------------------- */

/* The value of key in a .jad or manifest (a line starting with a space continues the one
   before); out is empty when there is none. */
static void attribute(const char *text, size_t len, const char *key, char *out, size_t cap) {
	size_t klen = strlen(key), n = 0;
	bool in = false;
	out[0] = 0;
	for (size_t i = 0; i < len;) {
		size_t j = i;
		while (j < len && text[j] != '\n' && text[j] != '\r')
			j++;
		const char *line = text + i;
		size_t ll = j - i;
		if (ll && line[0] == ' ') {
			if (in) {
				size_t k = ll - 1 < cap - 1 - n ? ll - 1 : cap - 1 - n;
				memcpy(out + n, line + 1, k);
				n += k;
				out[n] = 0;
			}
		} else if (in) {
			return;
		} else if (ll > klen && line[klen] == ':' && strncasecmp(line, key, klen) == 0) {
			in = true;
			size_t s = klen + 1;
			while (s < ll && line[s] == ' ')
				s++;
			n = ll - s < cap - 1 ? ll - s : cap - 1;
			memcpy(out, line + s, n);
			out[n] = 0;
		}
		i = j;
		if (i < len && text[i] == '\r')
			i++;
		if (i < len && text[i] == '\n')
			i++;
	}
}

static void trim(char *s) {
	size_t n = strlen(s), i = 0;
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = 0;
	while (s[i] == ' ' || s[i] == '\t')
		i++;
	memmove(s, s + i, n - i + 1);
}

/* The icon of "name, icon, class". */
static void midlet_icon(const char *midlet, char *out, size_t cap) {
	const char *a = strchr(midlet, ','), *b = a ? strchr(a + 1, ',') : NULL;
	out[0] = 0;
	if (!b)
		return;
	size_t n = (size_t)(b - a - 1) < cap - 1 ? (size_t)(b - a - 1) : cap - 1;
	memcpy(out, a + 1, n);
	out[n] = 0;
	trim(out);
}

static char *read_file(const char *path, uint32_t max, size_t *len) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return NULL;
	char *buf = malloc(max);
	ssize_t n = buf ? read(fd, buf, max) : -1;
	close(fd);
	if (n < 0) {
		free(buf);
		return NULL;
	}
	*len = (size_t)n;
	return buf;
}

/* Grows a picture that fits the box at least twice over by whole pixels (pixel-art icons of
   16x16 in a 36 px square). */
static uint16_t *grow(uint16_t *px, uint16_t *w, uint16_t *h, unsigned box) {
	unsigned side = *w > *h ? *w : *h, f = box / side;
	if (f < 2)
		return px;
	uint16_t *big = malloc((size_t)*w * f * *h * f * sizeof(*big));
	if (!big)
		return px;
	unsigned bw = *w * f;
	for (unsigned y = 0; y < *h * f; y++)
		for (unsigned x = 0; x < bw; x++)
			big[y * bw + x] = px[(y / f) * *w + x / f];
	free(px);
	*w = (uint16_t)(*w * f);
	*h = (uint16_t)(*h * f);
	return big;
}

int jar_icon(const char *path, const char *jad, unsigned box, uint32_t bg, uint16_t **px,
        uint16_t *w, uint16_t *h) {
	struct jar z;
	char name[NAME_MAX_LEN], mid[2 * NAME_MAX_LEN];
	size_t jad_len = 0;
	uint32_t mf_len = 0, len = 0;
	int err;

	*px = NULL;
	char *jd = jad ? read_file(jad, MANIFEST_MAX, &jad_len) : NULL;
	err = jar_open(&z, path);
	char *mf = err ? NULL : (char *)jar_read(&z, "META-INF/MANIFEST.MF", MANIFEST_MAX, &mf_len, &err);
	name[0] = 0;
	if (jd)
		attribute(jd, jad_len, "MIDlet-Icon", name, sizeof(name));
	if (!name[0] && mf)
		attribute(mf, mf_len, "MIDlet-Icon", name, sizeof(name));
	if (!name[0] && jd) {
		attribute(jd, jad_len, "MIDlet-1", mid, sizeof(mid));
		midlet_icon(mid, name, sizeof(name));
	}
	if (!name[0] && mf) {
		attribute(mf, mf_len, "MIDlet-1", mid, sizeof(mid));
		midlet_icon(mid, name, sizeof(name));
	}
	free(jd);
	free(mf);
	trim(name);
	uint8_t *data = NULL;
	if (z.dir && name[0])
		data = jar_read(&z, name, ICON_MAX, &len, &err);
	else if (z.dir)
		err = -ENOENT;
	jar_close(&z);
	if (!data)
		return err ? err : -ENOENT;
	struct fw89_picture_opts o = {.max_w = box, .max_h = box, .bg = bg};
	struct fw89_picture *p = NULL;
	err = fw89_picture_open_mem(data, len, &o, &p);
	if (!err) {
		*w = (uint16_t)p->w;
		*h = (uint16_t)p->h;
		*px = malloc((size_t)p->w * p->h * sizeof(**px));
		if (*px)
			memcpy(*px, p->px, (size_t)p->w * p->h * sizeof(**px));
		else
			err = -ENOMEM;
		fw89_picture_close(p);
	}
	free(data);
	if (*px)
		*px = grow(*px, w, h, box);
	return err;
}

static void info_text(const char *jd, size_t jad_len, const char *mf, size_t mf_len, const char *key,
        char *out, size_t cap) {
	out[0] = 0;
	if (jd)
		attribute(jd, jad_len, key, out, cap);
	trim(out);
	if (!out[0] && mf)
		attribute(mf, mf_len, key, out, cap);
	trim(out);
	int n = jar_utf8(out, cap - 1);
	out[n < 0 ? 0 : n] = 0;
}

void jar_info(const char *path, const char *jad, struct jar_info *out) {
	struct jar z;
	size_t jad_len = 0;
	uint32_t mf_len = 0;
	int err;
	char *jd = read_file(jad, MANIFEST_MAX, &jad_len);
	err = jar_open(&z, path);
	char *mf = err ? NULL : (char *)jar_read(&z, "META-INF/MANIFEST.MF", MANIFEST_MAX, &mf_len, &err);
	jar_close(&z);
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Name", out->name, sizeof(out->name));
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Vendor", out->vendor, sizeof(out->vendor));
	info_text(jd, jad_len, mf, mf_len, "MIDlet-Version", out->version, sizeof(out->version));
	free(jd);
	free(mf);
}

/* --- The cache and its thread -------------------------------------------------------------- */

enum {
	I_NONE,
	I_WANTED,
	I_BUSY,
	I_DONE,
	I_FAILED
};

struct icon {
	char path[FW89_JAVA_PATH_MAX + 1];
	uint32_t stamp;
	uint32_t used; /* c->clock when a row last showed it */
	uint8_t state;
	uint16_t *px;
	uint16_t w, h;
};

struct icons {
	fw89_app *app;
	fw89_screen *screen;
	unsigned box;
	uint32_t bg;
	pthread_mutex_t lock;
	struct icon *items[ICONS_MAX];
	unsigned n;
	uint32_t clock;
	/* Under lock. */
	pthread_t thread;
	bool running, joinable, quit, fresh;
	fw89_timer *poll;
};

struct icons *icons_new(fw89_app *app, unsigned box, uint32_t bg) {
	struct icons *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->app = app;
	c->box = box;
	c->bg = bg;
	pthread_mutex_init(&c->lock, NULL);
	return c;
}

static void destroy(struct icons *c) {
	for (unsigned i = 0; i < c->n; i++) {
		free(c->items[i]->px);
		free(c->items[i]);
	}
	pthread_mutex_destroy(&c->lock);
	free(c);
}

/* Only for a thread that has cleared running. */
static void join(struct icons *c) {
	if (c->joinable) {
		pthread_join(c->thread, NULL);
		c->joinable = false;
	}
}

void icons_free(struct icons *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	fw89_timer_stop(c->poll);
	c->quit = true;
	bool running = c->running;
	if (running) /* it can be long in a read: it frees c when it ends */
		pthread_detach(c->thread);
	pthread_mutex_unlock(&c->lock);
	if (running)
		return;
	join(c);
	destroy(c);
}

void icons_set_screen(struct icons *c, fw89_screen *s) {
	if (c)
		c->screen = s;
}

/* Decodes the wanted icons, the newest first (the rows on screen now), until none is left. */
static void *run(void *arg) {
	struct icons *c = arg;
	pthread_mutex_lock(&c->lock);
	for (;;) {
		struct icon *ic = NULL;
		for (unsigned i = c->n; i-- > 0 && !c->quit;)
			if (c->items[i]->state == I_WANTED) {
				ic = c->items[i];
				break;
			}
		if (!ic) {
			c->running = false;
			break;
		}
		ic->state = I_BUSY;
		pthread_mutex_unlock(&c->lock);
		uint16_t *px = NULL, w = 0, h = 0;
		char jad[FW89_JAVA_PATH_MAX + 1];
		jar_jad(ic->path, jad, sizeof(jad));
		int err = jar_icon(ic->path, jad, c->box, c->bg, &px, &w, &h);
		pthread_mutex_lock(&c->lock);
		ic->px = px;
		ic->w = w;
		ic->h = h;
		ic->state = err || !px ? I_FAILED : I_DONE;
		c->fresh |= ic->state == I_DONE;
	}
	bool left = c->quit;
	pthread_mutex_unlock(&c->lock);
	if (left)
		destroy(c);
	return NULL;
}

static void icons_poll(void *ctx) {
	struct icons *c = ctx;
	pthread_mutex_lock(&c->lock);
	bool fresh = c->fresh, running = c->running;
	c->fresh = false;
	pthread_mutex_unlock(&c->lock);
	if (fresh && c->screen)
		fw89_list_refresh(c->screen);
	if (!running) {
		fw89_timer_stop(c->poll);
		c->poll = NULL;
		join(c);
	}
}

bool icons_wait(struct icons *c, unsigned ms) {
	for (unsigned t = 0;; t += 10) {
		pthread_mutex_lock(&c->lock);
		bool running = c->running;
		pthread_mutex_unlock(&c->lock);
		if (!running)
			break;
		if (t >= ms)
			return false;
		usleep(10 * 1000);
	}
	if (c->poll)
		icons_poll(c);
	return true;
}

bool icons_busy(const struct icons *c) {
	return c && c->poll;
}

static void start(struct icons *c) {
	pthread_attr_t attr;
	if (c->running)
		return;
	join(c);
	work_attr(&attr, STACK_SIZE);
	c->running = pthread_create(&c->thread, &attr, run, c) == 0;
	c->joinable = c->running;
	pthread_attr_destroy(&attr);
	if (c->running && !c->poll)
		c->poll = fw89_timer_start(c->app, POLL_MS, true, icons_poll, c);
}

/* A place for another icon: with the cache full, that of the one shown longest ago. */
static struct icon *place(struct icons *c) {
	struct icon *old = NULL;
	if (c->n < ICONS_MAX) {
		struct icon *ic = calloc(1, sizeof(*ic));
		if (ic)
			c->items[c->n++] = ic;
		return ic;
	}
	for (unsigned i = 0; i < c->n; i++)
		if (c->items[i]->state != I_BUSY && (!old || c->items[i]->used < old->used))
			old = c->items[i];
	if (old) {
		free(old->px);
		memset(old, 0, sizeof(*old));
	}
	return old;
}

void icons_row(struct icons *c, const char *path, uint32_t stamp, struct fw89_row *row) {
	struct icon *ic = NULL;
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	for (unsigned i = 0; i < c->n && !ic; i++)
		if (c->items[i]->stamp == stamp && !strcmp(c->items[i]->path, path))
			ic = c->items[i];
	if (!ic && (ic = place(c)) != NULL) {
		snprintf(ic->path, sizeof(ic->path), "%s", path);
		ic->stamp = stamp;
	}
	if (ic)
		ic->used = ++c->clock;
	if (ic && ic->state == I_DONE) {
		row->image = ic->px;
		row->image_w = ic->w;
		row->image_h = ic->h;
	} else if (ic && ic->state == I_NONE) {
		ic->state = I_WANTED;
		start(c);
	}
	pthread_mutex_unlock(&c->lock);
}

void icons_again(struct icons *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	for (unsigned i = 0; i < c->n; i++)
		if (c->items[i]->state == I_FAILED)
			c->items[i]->state = I_NONE;
	pthread_mutex_unlock(&c->lock);
}
