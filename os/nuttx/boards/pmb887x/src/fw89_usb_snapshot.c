/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <platform/usb.h>
#include "fw89_usb_snapshot.h"
#include "sieffs_internal.h"

#define RECORDS_MAX 512
#define COPY_MAX    (64 * 1024) /* takes about 3 s, with the volume locked */
#define COPY_CHUNK  1024
#define NAMES_MAX   99
#define STEM_SHORT  60 /* bytes of a name too long to add to */
/* The replacement under way: the backup's path and the file's, a line each. */
#define RECORD      "/.fw89-put.o"
#define RECORD_MAX  (40 + SIEFFS_PATH_MAX)

_Static_assert(USB_VOLUME_NAME_MAX == SIEFFS_NAME_MAX, "the name a PC's file can have");

static uint32_t unit(const char **p) {
	const uint8_t *s = (const uint8_t *)*p;
	uint32_t c = *s++;
	int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
	if (more)
		c &= 0x3f >> more;
	for (; more && (*s & 0xc0) == 0x80; more--)
		c = c << 6 | (*s++ & 0x3f);
	*p = (const char *)s;
	return c < 0x10000 ? nm_fold((uint16_t)c) : c;
}

/* As the volume finds names: in any case. True also when A starts with the folder B. */
static bool same(const char *a, const char *b, const char **rest) {
	while (*b) {
		if (!*a)
			return false;
		if (*a == *b && !(*a & 0x80)) {
			a++;
			b++;
		} else if (unit(&a) != unit(&b)) {
			return false;
		}
	}
	if (rest)
		*rest = a;
	return !*a || (rest && *a == '/');
}

static struct usb_record *find(struct usb_snapshot *s, int kind, const char *path) {
	for (struct usb_record *r = s->records; r; r = r->next)
		if ((int)r->kind == kind && same(r->path, path, NULL))
			return r;
	return NULL;
}

static struct usb_record *moved_from(struct usb_snapshot *s, const char *path) {
	for (struct usb_record *r = s->records; r; r = r->next)
		if (r->kind == USB_MOVED && same(r->from, path, NULL))
			return r;
	return NULL;
}

static void discard(struct usb_record *r) {
	if (r) {
		free(r->path);
		free(r->fresh);
		free(r->from);
		free(r);
	}
}

static void forget(struct usb_snapshot *s, struct usb_record *r) {
	if (!r)
		return;
	struct usb_record **p = &s->records;
	while (*p != r)
		p = &(*p)->next;
	*p = r->next;
	s->count--;
	discard(r);
}

static int add(struct usb_snapshot *s, int kind, const char *path, const char *from, struct usb_record **out) {
	if (s->count >= RECORDS_MAX)
		return SIEFFS_ERR_BUSY;
	struct usb_record *r = calloc(1, sizeof(*r));
	if (!r)
		return SIEFFS_ERR_OVERFLOW;
	r->kind = kind;
	r->path = strdup(path);
	r->from = from ? strdup(from) : NULL;
	if (!r->path || (from && !r->from)) {
		discard(r);
		return SIEFFS_ERR_OVERFLOW;
	}
	r->next = s->records;
	s->records = r;
	s->count++;
	*out = r;
	return SIEFFS_OK;
}

/* The phone's own file at PATH. */
static int own(struct usb_snapshot *s, const char *path, struct usb_record **out) {
	*out = find(s, USB_OWN, path);
	return *out ? SIEFFS_OK : add(s, USB_OWN, path, NULL, out);
}

static bool holds(struct usb_snapshot *s, const char *path) {
	struct usb_record *o = find(s, USB_OWN, path);
	return !o || o->holds;
}

static void hidden_name(struct usb_snapshot *s, char out[24]) {
	snprintf(out, 24, "/.fw89-%lx.o", (unsigned long)++s->id);
}

/* A rename to a hidden name nothing has yet. */
static int rename_hidden(struct usb_snapshot *s, const char *path, char name[24]) {
	int r;
	do {
		hidden_name(s, name);
		r = sieffs_rename(s->vol, path, name);
	} while (r == SIEFFS_ERR_EXIST);
	return r;
}

static bool ends_in(const char *name, const char *end) {
	size_t n = strlen(name), m = strlen(end);
	return n > m && !strcmp(name + n - m, end);
}

bool usb_snapshot_hidden(const char *name) {
	return !strncmp(name, ".fw89-", 6) && (ends_in(name, ".o") || ends_in(name, ".t"));
}

/* Without it the backup of a replacement that is cut short gets a name of its own. */
static void record(struct usb_snapshot *s, const char *backup, const char *path) {
	char *text = malloc(RECORD_MAX);
	uint8_t *piece = malloc(sieffs_piece_size(s->vol->chunk_size));
	sieffs_file_t *file = calloc(1, sizeof(*file));
	int r = SIEFFS_ERR_OVERFLOW;
	if (text && piece && file)
		r = sieffs_open(s->vol, RECORD, SIEFFS_O_WRONLY | SIEFFS_O_CREAT | SIEFFS_O_TRUNC, piece, file);
	if (!r) {
		int n = snprintf(text, RECORD_MAX, "%s\n%s\n", backup, path);
		r = sieffs_write(file, text, (uint32_t)n) == n ? 0 : SIEFFS_ERR_IO;
		int closed = sieffs_close(file);
		r = r ? r : closed;
	}
	if (r)
		sieffs_unlink(s->vol, RECORD);
	s->recorded = true;
	free(text);
	free(piece);
	free(file);
}

/* The backup's path, with the file's in *PATH. */
static char *read_record(struct usb_snapshot *s, const char **path) {
	char *text = calloc(1, RECORD_MAX + 1);
	sieffs_file_t *file = calloc(1, sizeof(*file));
	int n = 0;
	if (text && file && !sieffs_open(s->vol, RECORD, SIEFFS_O_RDONLY, NULL, file)) {
		n = sieffs_read(file, text, RECORD_MAX);
		sieffs_close(file);
	}
	free(file);
	char *line = text ? strchr(text, '\n') : NULL, *end = line ? strchr(line + 1, '\n') : NULL;
	if (n > 0 && end) {
		*line = *end = 0;
		*path = line + 1;
		return text;
	}
	free(text);
	return NULL;
}

static bool is_file(struct usb_snapshot *s, const char *path) {
	return !sieffs_stat(s->vol, path, &s->st) && !(s->st.attributes & SIEFFS_ATTR_DIR);
}

/* Where nothing tells whose old contents they are, the user decides. */
static bool give_name(struct usb_snapshot *s, const char *path) {
	char name[32];
	int r = SIEFFS_ERR_EXIST;
	for (unsigned n = 1; r == SIEFFS_ERR_EXIST && n < 1000; n++) {
		snprintf(name, sizeof(name), "/USB backup %u", n);
		r = sieffs_rename(s->vol, path, name);
	}
	return !r;
}

/* A replacement that was cut short: finished, or taken back if the new file is gone. */
static void settle(struct usb_snapshot *s) {
	const char *path;
	char *backup = read_record(s, &path);
	if (backup && is_file(s, backup)) {
		char temp[40];
		snprintf(temp, sizeof(temp), "%.*st", (int)strlen(backup) - 1, backup);
		bool fresh = is_file(s, temp);
		int r = sieffs_stat(s->vol, path, &s->st);
		if (r == SIEFFS_ERR_NOENT && sieffs_rename(s->vol, fresh ? temp : backup, path) == 0) {
			if (fresh)
				sieffs_unlink(s->vol, backup);
		} else if (!r && !fresh && !(s->st.attributes & SIEFFS_ATTR_DIR)) {
			sieffs_unlink(s->vol, backup);
		}
	}
	free(backup);
	sieffs_dir_t *dir = malloc(sizeof(*dir));
	sieffs_dirent_t *e = malloc(sizeof(*e));
	bool found = dir && e;
	while (found) {
		found = false;
		if (sieffs_opendir(s->vol, "/", dir))
			break;
		while (!found && sieffs_readdir(dir, e) > 0)
			found = !strncmp(e->name, ".fw89-", 6) && ends_in(e->name, ".b") && !e->is_dir;
		sieffs_closedir(dir);
		if (found) {
			char name[sizeof(e->name) + 1];
			int n = snprintf(name, sizeof(name), "/%s", e->name);
			found = give_name(s, name);
			name[n - 1] = 't';
			if (is_file(s, name))
				give_name(s, name);
		}
	}
	free(dir);
	free(e);
}

void usb_snapshot_begin(struct usb_snapshot *s, sieffs_volume_t *vol) {
	sieffs_dir_t *dir = malloc(sizeof(*dir));
	sieffs_dirent_t *e = malloc(sizeof(*e));
	bool found = dir && e;
	s->vol = vol;
	s->recorded = false;
	settle(s);
	while (found) {
		found = false;
		if (sieffs_opendir(vol, "/", dir))
			break;
		while (!found && sieffs_readdir(dir, e) > 0)
			found = !strncmp(e->name, ".fw89-", 6) && ends_in(e->name, ".o") && !e->is_dir;
		sieffs_closedir(dir);
		if (found) {
			char name[sizeof(e->name) + 1];
			snprintf(name, sizeof(name), "/%s", e->name);
			found = sieffs_unlink(vol, name) == 0;
		}
	}
	free(dir);
	free(e);
}

bool usb_snapshot_end(struct usb_snapshot *s) {
	if (s->recorded) {
		s->recorded = false;
		settle(s);
		sieffs_unlink(s->vol, RECORD);
	}
	for (struct usb_record *r = s->records; r; r = r->next) {
		if (r->kind == USB_MOVED && r->hidden) {
			sieffs_unlink(s->vol, r->path);
			forget(s, r);
			return true;
		}
	}
	struct usb_record **p = &s->records;
	while (*p) {
		if ((*p)->kind == USB_HANDLE) {
			(*p)->keep = false;
			p = &(*p)->next;
		} else {
			forget(s, *p);
		}
	}
	return false;
}

/* The phone's rename, of a file or folder at FROM to a free name. */
static int move(struct usb_snapshot *s, const char *from, const char *to, bool dir) {
	struct usb_record *o = find(s, USB_OWN, from), *new_own = NULL, *new_moved = NULL, *r;
	int ret = SIEFFS_OK;
	if (!o) {
		if ((ret = add(s, USB_OWN, from, NULL, &new_own)))
			return ret;
		o = new_own;
		o->dir = dir;
		o->holds = !dir;
	}
	if (o->holds && !find(s, USB_MOVED, from))
		ret = add(s, USB_MOVED, from, from, &new_moved);
	for (r = s->records; !ret && r; r = r->next) {
		const char *rest;
		if (!same(r->path, from, &rest))
			continue;
		size_t n = strlen(to) + strlen(rest) + 1;
		r->fresh = malloc(n);
		if (r->fresh)
			snprintf(r->fresh, n, "%s%s", to, rest);
		else
			ret = SIEFFS_ERR_OVERFLOW;
	}
	if (!ret)
		ret = sieffs_rename(s->vol, from, to);
	for (r = s->records; r; r = r->next) {
		if (r->fresh && !ret) {
			free(r->path);
			r->path = r->fresh;
		} else {
			free(r->fresh);
		}
		r->fresh = NULL;
	}
	if (ret) {
		forget(s, new_moved);
		forget(s, new_own);
		return ret;
	}
	/* Back at its old name. */
	r = find(s, USB_MOVED, to);
	if (r && same(r->from, to, NULL)) {
		forget(s, r);
		if (!o->changed)
			forget(s, o);
	}
	return SIEFFS_OK;
}

/* Takes the file at PATH, which the PC still reads, out of the phone's way. */
static int hide(struct usb_snapshot *s, const char *path) {
	struct usb_record *m = find(s, USB_MOVED, path), *added = NULL;
	char name[24];
	if (find(s, USB_HANDLE, path))
		return SIEFFS_ERR_BUSY;
	if (!m) {
		int r = add(s, USB_MOVED, path, path, &added);
		if (r)
			return r;
		m = added;
	}
	char *now = malloc(sizeof(name));
	int r = now ? rename_hidden(s, path, name) : SIEFFS_ERR_OVERFLOW;
	if (r) {
		free(now);
		forget(s, added);
		return r;
	}
	strcpy(now, name);
	free(m->path);
	m->path = now;
	m->hidden = true;
	forget(s, find(s, USB_OWN, path));
	return SIEFFS_OK;
}

static int copy(struct usb_snapshot *s, const char *path, const char *to) {
	struct {
		sieffs_file_t in, out;
		uint8_t chunk[COPY_CHUNK];
	} *w = calloc(1, sizeof(*w));
	uint8_t *piece = malloc(sieffs_piece_size(s->vol->chunk_size));
	int r = w && piece ? sieffs_open(s->vol, path, SIEFFS_O_RDONLY, NULL, &w->in) : SIEFFS_ERR_OVERFLOW;
	if (!r) {
		r = w->in.size > COPY_MAX ? SIEFFS_ERR_BUSY :
		    sieffs_open(s->vol, to, SIEFFS_O_WRONLY | SIEFFS_O_CREAT | SIEFFS_O_EXCL, piece, &w->out);
		if (!r) {
			int n;
			while ((n = sieffs_read(&w->in, w->chunk, sizeof(w->chunk))) > 0 &&
			        (r = sieffs_write(&w->out, w->chunk, (uint32_t)n)) == n)
				;
			r = n < 0 ? n : r < 0 ? r : 0;
			int closed = sieffs_close(&w->out);
			r = r ? r : closed;
			if (r)
				sieffs_unlink(s->vol, to);
		}
		sieffs_close(&w->in);
	}
	free(piece);
	free(w);
	return r;
}

/* Before the phone changes what the PC reads of an open file: the PC gets a copy. */
static int split(struct usb_snapshot *s, struct usb_record *h) {
	struct usb_record *o, *m = find(s, USB_MOVED, h->path), *added = NULL;
	char name[24];
	int r = own(s, h->path, &o);
	if (!r && !m) {
		r = add(s, USB_MOVED, h->path, h->path, &added);
		m = added;
	}
	char *now = malloc(sizeof(name));
	if (!r && !now)
		r = SIEFFS_ERR_OVERFLOW;
	if (!r) {
		do {
			hidden_name(s, name);
			r = copy(s, h->path, name);
		} while (r == SIEFFS_ERR_EXIST);
	}
	if (r) {
		free(now);
		forget(s, added);
		if (o && !o->holds && !o->changed)
			forget(s, o);
		return r;
	}
	strcpy(now, name);
	free(m->path);
	m->path = now;
	m->hidden = true;
	o->holds = false;
	o->changed = true;
	h->keep = false;
	s->epoch++;
	return SIEFFS_OK;
}

int usb_snapshot_open(struct usb_snapshot *s, const char *path, int flags, uint8_t *piece,
                      sieffs_file_t *file, struct usb_record **handle) {
	int r = sieffs_stat(s->vol, path, &s->st);
	if (r && r != SIEFFS_ERR_NOENT)
		return r;
	struct usb_record *h, *o = NULL;
	bool known = !r, old = known && holds(s, path), had = find(s, USB_OWN, path);
	if ((r = add(s, USB_HANDLE, path, NULL, &h)))
		return r;
	h->file = file;
	if (known && old && (flags & SIEFFS_O_TRUNC)) {
		/* First whether it opens at all. */
		r = sieffs_open(s->vol, path, flags & ~(SIEFFS_O_TRUNC | SIEFFS_O_CREAT), piece, file);
		if (!r)
			r = sieffs_close(file);
		if (!r) {
			free(h->path);
			h->path = strdup(""); /* not open yet, for hide() */
			r = h->path ? hide(s, path) : SIEFFS_ERR_OVERFLOW;
		}
		if (r) {
			forget(s, h);
			return r;
		}
		known = had = false;
		flags |= SIEFFS_O_CREAT;
		free(h->path);
		h->path = strdup(path);
		r = h->path ? own(s, path, &o) : SIEFFS_ERR_OVERFLOW;
		if (!r && !(r = sieffs_open(s->vol, path, flags, piece, file))) {
			/* The name stays taken by a file. */
			r = sieffs_flush(file);
			if (r) {
				sieffs_close(file);
				sieffs_unlink(s->vol, path);
			}
		}
		if (r) {
			struct usb_record *m = moved_from(s, path);
			if (m && !sieffs_rename(s->vol, m->path, path))
				forget(s, m);
		}
	} else {
		if (!known && (flags & SIEFFS_O_CREAT))
			r = own(s, path, &o);
		if (!r)
			r = sieffs_open(s->vol, path, flags, piece, file);
		h->keep = known && old;
	}
	if (r) {
		if (o && !had)
			forget(s, o);
		forget(s, h);
		return r;
	}
	if (o)
		o->changed = true;
	*handle = h;
	return SIEFFS_OK;
}

static int touch(struct usb_snapshot *s, struct usb_record *h, bool apart) {
	struct usb_record *o;
	if (!h->keep)
		return SIEFFS_OK;
	if (!apart)
		return split(s, h);
	o = find(s, USB_OWN, h->path);
	if (!o) {
		int r = add(s, USB_OWN, h->path, NULL, &o);
		if (r)
			return r;
		o->holds = true;
	}
	o->changed = true;
	return SIEFFS_OK;
}

int usb_snapshot_write(struct usb_snapshot *s, struct usb_record *h, uint32_t pos) {
	return touch(s, h, pos >= h->file->size);
}

int usb_snapshot_truncate(struct usb_snapshot *s, struct usb_record *h, uint32_t size) {
	return touch(s, h, size >= h->file->size);
}

void usb_snapshot_close(struct usb_snapshot *s, struct usb_record *h) {
	forget(s, h);
}

int usb_snapshot_unlink(struct usb_snapshot *s, const char *path) {
	int r = sieffs_stat(s->vol, path, &s->st);
	if (r)
		return r;
	if (!(s->st.attributes & SIEFFS_ATTR_DIR) && holds(s, path))
		return hide(s, path);
	r = sieffs_unlink(s->vol, path);
	if (!r)
		forget(s, find(s, USB_OWN, path));
	return r;
}

int usb_snapshot_mkdir(struct usb_snapshot *s, const char *path) {
	struct usb_record *o;
	int r = add(s, USB_OWN, path, NULL, &o);
	if (r)
		return r;
	o->dir = o->changed = true;
	r = sieffs_mkdir(s->vol, path);
	if (r)
		forget(s, o);
	return r;
}

/* The PC goes on seeing a folder it knows. Saving makes it again for a file in it. */
int usb_snapshot_rmdir(struct usb_snapshot *s, const char *path) {
	int r = sieffs_rmdir(s->vol, path);
	if (!r)
		forget(s, find(s, USB_OWN, path));
	return r;
}

int usb_snapshot_rename(struct usb_snapshot *s, const char *from, const char *to) {
	int r = sieffs_stat(s->vol, from, &s->st);
	if (r)
		return r;
	if (same(from, to, NULL))
		return sieffs_rename(s->vol, from, to);
	bool dir = s->st.attributes & SIEFFS_ATTR_DIR;
	if (dir && !find(s, USB_OWN, from))
		return SIEFFS_ERR_BUSY;
	return move(s, from, to, dir);
}

const char *usb_snapshot_source(struct usb_snapshot *s, const char *path) {
	struct usb_record *m = moved_from(s, path);
	return m ? m->path : path;
}

bool usb_snapshot_entry(struct usb_snapshot *s, const char *path, uint8_t *is_dir, uint32_t *size, uint16_t *attributes) {
	struct usb_record *m = moved_from(s, path), *o = find(s, USB_OWN, path);
	if (m) {
		if (sieffs_stat(s->vol, m->path, &s->st))
			return false;
		*is_dir = 0;
		*size = s->st.size;
		*attributes = s->st.attributes;
		return true;
	}
	if (path[0] == '/' && !strncmp(path + 1, ".fw89-", 6) && ends_in(path, ".o"))
		return false;
	return !o || (o->holds && !find(s, USB_MOVED, path));
}

/* The PC's new state of PATH no longer needs what was listed there. */
static void drop(struct usb_snapshot *s, const char *path) {
	struct usb_record *m = moved_from(s, path), *h, *o;
	const char *at = m ? m->path : path;
	if (m && m->hidden) {
		sieffs_unlink(s->vol, m->path);
	} else if (m || !find(s, USB_MOVED, path)) {
		if ((o = find(s, USB_OWN, at))) {
			o->holds = false;
			o->changed = true;
		}
		if ((h = find(s, USB_HANDLE, at)))
			h->keep = false;
	}
	forget(s, m);
}

/* The phone's file or folder at PATH becomes "name (phone).ext". */
static int set_aside(struct usb_snapshot *s, const char *path, bool dir) {
	const char *base = strrchr(path, '/') + 1, *dot = strrchr(base, '.');
	if (!dot || dot == base || dir)
		dot = base + strlen(base);
	size_t folder = (size_t)(base - path), stem = (size_t)(dot - base);
	char *to = malloc(SIEFFS_PATH_MAX);
	int r = to ? SIEFFS_ERR_EXIST : SIEFFS_ERR_OVERFLOW;
	for (unsigned n = 1; r == SIEFFS_ERR_EXIST && n <= NAMES_MAX; n++) {
		char number[8] = "";
		if (n > 1)
			snprintf(number, sizeof(number), " %u", n);
		if (snprintf(to, SIEFFS_PATH_MAX, "%.*s%.*s (phone%s)%s", (int)folder, path, (int)stem, base,
		            number, dot) >= SIEFFS_PATH_MAX)
			r = SIEFFS_ERR_NAMETOOLONG;
		else
			r = move(s, path, to, dir);
		/* The other kind of object has the name. */
		if (r == SIEFFS_ERR_ISDIR || r == SIEFFS_ERR_NOTDIR)
			r = SIEFFS_ERR_EXIST;
		if (r == SIEFFS_ERR_NAMETOOLONG && stem > STEM_SHORT) {
			for (stem = STEM_SHORT; stem && (base[stem] & 0xc0) == 0x80;)
				stem--;
			r = SIEFFS_ERR_EXIST;
			n--;
		} else if (r == SIEFFS_ERR_NAMETOOLONG && *dot) {
			dot = base + strlen(base);
			r = SIEFFS_ERR_EXIST;
			n--;
		}
	}
	free(to);
	return r;
}

static int make_dirs(struct usb_snapshot *s, char *path) {
	int kept = 0;
	for (char *p = path + 1;; p++) {
		if (*p && *p != '/')
			continue;
		char c = *p;
		*p = 0;
		int r = sieffs_stat(s->vol, path, &s->st);
		if (!r && !(s->st.attributes & SIEFFS_ATTR_DIR)) {
			r = set_aside(s, path, false);
			kept = 1;
			r = r ? r : SIEFFS_ERR_NOENT;
		}
		if (r == SIEFFS_ERR_NOENT)
			r = sieffs_mkdir(s->vol, path);
		if (!r)
			forget(s, find(s, USB_OWN, path)); /* the PC knows it now */
		*p = c;
		if (r)
			return r;
		if (!c)
			return kept;
	}
}

int usb_snapshot_make_dir(struct usb_snapshot *s, const char *path) {
	char *copy = strdup(path);
	int r = copy ? make_dirs(s, copy) : SIEFFS_ERR_OVERFLOW;
	free(copy);
	return r;
}

/* In place of the file at PATH, which comes back if that fails. */
static int replace(struct usb_snapshot *s, const char *temp, const char *path) {
	char backup[40];
	size_t n = strlen(temp);
	if (n >= sizeof(backup))
		return SIEFFS_ERR_NAMETOOLONG;
	strcpy(backup, temp);
	backup[n - 1] = 'b';
	record(s, backup, path);
	int r = sieffs_rename(s->vol, path, backup);
	if (r)
		return r;
	r = sieffs_rename(s->vol, temp, path);
	if (r) {
		sieffs_rename(s->vol, backup, path);
		return r;
	}
	sieffs_unlink(s->vol, backup); /* one that stays: settle() */
	return SIEFFS_OK;
}

static int protect(struct usb_snapshot *s, const char *path, bool on) {
	int r = sieffs_stat(s->vol, path, &s->st);
	bool is = s->st.attributes & SIEFFS_ATTR_READONLY;
	if (r || is == on || (s->st.attributes & SIEFFS_ATTR_DIR))
		return r;
	return sieffs_set_attr(s->vol, path, s->st.attributes ^ SIEFFS_ATTR_READONLY);
}

/* The phone may have moved the file the PC sees, or have another one there. */
int usb_snapshot_mark(struct usb_snapshot *s, const char *path, unsigned flags) {
	struct usb_record *m = moved_from(s, path);
	if ((m && m->hidden) || (!m && !holds(s, path)))
		return SIEFFS_OK;
	return protect(s, m ? m->path : path, flags & USB_PROTECTED);
}

int usb_snapshot_put(struct usb_snapshot *s, const char *temp, const char *path, bool phone_wins, unsigned flags) {
	int r, kept = 0;
	const char *base = strrchr(path, '/');
	struct usb_record *h = find(s, USB_HANDLE, path), *o = find(s, USB_OWN, path);
	/* A file being created has its name only once it is flushed. */
	if (h && (r = sieffs_flush(h->file)))
		return r;
	if (base != path) {
		char *folder = strndup(path, (size_t)(base - path));
		kept = folder ? make_dirs(s, folder) : SIEFFS_ERR_OVERFLOW;
		free(folder);
		if (kept < 0)
			return kept;
	}
	r = sieffs_stat(s->vol, path, &s->st);
	if (r && r != SIEFFS_ERR_NOENT)
		return r;
	bool exists = !r, dir = exists && (s->st.attributes & SIEFFS_ATTR_DIR);
	bool guarded = exists && !dir && (s->st.attributes & SIEFFS_ATTR_READONLY) && !(flags & USB_UNPROTECTED);
	if (exists && !dir && phone_wins && (o || h)) {
		/* The PC goes on seeing its own. */
		struct usb_record *m;
		char name[24];
		if ((r = own(s, path, &o)) || (r = add(s, USB_MOVED, temp, path, &m)))
			return r;
		o->changed = true;
		if ((r = rename_hidden(s, temp, name))) {
			forget(s, m);
			return r;
		}
		char *now = strdup(name);
		if (!now) {
			sieffs_unlink(s->vol, name);
			forget(s, m);
			return SIEFFS_ERR_OVERFLOW;
		}
		/* drop() must not find this one. */
		m->kind = USB_OWN;
		free(m->path);
		m->path = now;
		drop(s, path);
		m->kind = USB_MOVED;
		m->hidden = true;
		return kept;
	}
	/* Before it gets the name, so that no cut leaves it without. */
	if ((guarded || (flags & USB_PROTECTED)) && (r = protect(s, temp, true)))
		return r;
	if (exists && (dir || o || h || (guarded && !(flags & USB_PCS_OWN)))) {
		if ((r = set_aside(s, path, dir)))
			return r;
		kept = 1;
		exists = false;
	}
	r = exists ? replace(s, temp, path) : sieffs_rename(s->vol, temp, path);
	if (r)
		return r;
	drop(s, path);
	return kept;
}

int usb_snapshot_remove(struct usb_snapshot *s, const char *path, bool dir) {
	struct usb_record *o = find(s, USB_OWN, path), *h = find(s, USB_HANDLE, path), *r;
	int ret;
	if (dir) {
		if (o)
			return SIEFFS_OK;
		ret = sieffs_rmdir(s->vol, path);
		if (ret == SIEFFS_ERR_NOENT)
			return SIEFFS_OK;
		if (ret != SIEFFS_ERR_NOTEMPTY)
			return ret;
		/* For something of the phone's in it, the folder is now the phone's too. */
		for (r = s->records; r; r = r->next) {
			const char *rest;
			if (r->kind != USB_MOVED && same(r->path, path, &rest)) {
				if ((ret = own(s, path, &o)))
					return ret;
				o->dir = o->changed = true;
				return SIEFFS_OK;
			}
		}
		return ret;
	}
	if (!o && !h && !moved_from(s, path)) {
		ret = sieffs_unlink(s->vol, path);
		return ret == SIEFFS_ERR_NOENT ? SIEFFS_OK : ret;
	}
	if (h && (ret = own(s, path, &o)))
		return ret;
	if (h && !moved_from(s, path) && !find(s, USB_MOVED, path))
		o->holds = true;
	drop(s, path);
	return SIEFFS_OK;
}

int usb_snapshot_recase(struct usb_snapshot *s, const char *from, const char *to) {
	if (find(s, USB_OWN, from) || moved_from(s, from))
		return SIEFFS_OK;
	int r = sieffs_rename(s->vol, from, to);
	return r == SIEFFS_ERR_NOENT ? SIEFFS_OK : r;
}
