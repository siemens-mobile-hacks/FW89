/* SPDX-License-Identifier: MIT */
/* A sparse FAT16 disk per mounted sieffs volume. Unchanged data comes
 * straight from the original files. Large writes spill to the same volume, a temporary file for
 * each run of sectors, so that a new file's data can become the file without a copy.
 * One worker switches the FatFs drive between LUNs at mount boundaries. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include <platform/paths.h>
#include <platform/usb.h>
#include "usb_disk.h"
#include "usb_fat.h"
#define DIR FAT_DIR
#include <ff.h>
#undef DIR
#include <diskio.h>

#define SECTOR      512
#define PATH_SIZE   512
#define MAX_DEPTH   32
#define PAGE        128
#ifndef RAM_SECTORS /* tests set their own */
#define RAM_SECTORS 4096
#endif
#define MAX_RUNS    64
#define CUT_SECTORS 128
#define LONG_RUN    256
#define RESERVE     (128 * 1024) /* of the volume's free space, which the PC isn't told about */
#define SPARE       (48 * 1024)  /* of that, what stays for names while files are moved */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define TREE_BYTES  (2 * 1024 * 1024)
#define FILE_WORK   4 /* creating, renaming or deleting a file takes about as long as these sectors */

/* A temporary file. Its sectors follow each other on the disk from FIRST, except in a mixed one. */
struct segment {
	struct segment *next;
	uint32_t id, first, count, live, last;
	bool mixed;
	bool trimmed; /* to a file's size: takes no more sectors */
	bool gone;    /* renamed to its final name */
	bool padded;  /* ends in zeros, as a file's last sector */
};

struct block {
	uint8_t *bytes;
	struct segment *segment; /* &lost: a write to the sector failed */
	uint32_t slot;
	bool original; /* a copy of what the volume's file holds */
	bool waits;    /* in RAM and for the volume, as the tables are not */
};

struct extent {
	struct extent *next;
	uint32_t first, count, offset;
};

struct entry {
	struct entry *next, *chain;
	struct extent *runs;
	uint32_t size, hash;
	struct segment *segment; /* the new contents, complete */
	bool directory, changed, kept;
	bool bad;    /* its size and its clusters don't agree */
	bool absent; /* the volume has no such file or folder (any more) */
	bool delete_failed;
	bool marked; /* read-only for the PC: write-protected */
	bool pcs;    /* the PC wrote it since it connected */
	bool unread; /* a folder with a part that can't be read */
	uint32_t alias; /* of its short name, which a file the PC makes anew in its place doesn't get */
	char path[];
};

/* A phone can hold over 10,000 files, each looked up several times in a sync. */
struct tree {
	struct entry *first;
	struct entry *buckets[1024];
	bool unread, root_unread; /* any folder, the top one: as for an entry */
};

struct location {
	struct extent *run;
	struct entry *entry;
};

struct volume {
	const char *root;
	struct tree files;
	struct location *locations; /* the files' runs by sector */
	unsigned location_count;
	struct block **pages;
	uint32_t sectors, first_data;
	uint32_t unsaved; /* data sectors since the last save */
	uint32_t waiting; /* data sectors in RAM */
	size_t tree_left;
	struct segment *segments, *mixed, *writing;
	struct segment *draining; /* takes over a run that is in RAM */
	unsigned segment_count, cluster;
	int fd; /* of the segment being written */
	bool claimed, dirty, failed;
	uint8_t boot[SECTOR];
};

struct usb_work usb_work;

static struct volume *active;
static struct volume *saving;
static struct segment lost;
static unsigned resident;
static int reader = -1;
static char reader_path[PATH_SIZE];
static FATFS fs;
static FILINFO info;
static struct tree incoming;
static char path[PATH_SIZE];
static uint8_t work[4096];
static bool (*idle)(void *);
static void *idle_arg;
static bool stopped;

/* The step can answer reads and writes of the other volumes. */
static void step(uint32_t work_done) {
	if (!saving || active != saving)
		return;
	usb_work.done = MIN(usb_work.done + work_done, usb_work.total);
	if (usb_work.step)
		usb_work.step();
	active = saving;
}

DSTATUS disk_status(BYTE drive) {
	return drive || !active ? STA_NOINIT : 0;
}

DSTATUS disk_initialize(BYTE drive) {
	return disk_status(drive);
}

DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *data) {
	if (disk_status(drive))
		return RES_NOTRDY;
	switch (cmd) {
		case CTRL_SYNC:
			return RES_OK;
		case GET_SECTOR_COUNT:
			*(LBA_t *)data = active->sectors;
			return RES_OK;
		case GET_BLOCK_SIZE:
			*(DWORD *)data = 1;
			return RES_OK;
		default:
			return RES_PARERR;
	}
}

static struct block *cached(uint32_t sector) {
	struct block *page = active->pages[sector / PAGE];
	if (!page)
		return NULL;
	struct block *b = &page[sector % PAGE];
	return b->bytes || b->segment ? b : NULL;
}

static void temporary(char out[40], const struct segment *s, char suffix) {
	snprintf(out, 40, "%s/.fw89-%lx.%c", active->root, (unsigned long)s->id, suffix);
}

static void close_reader(void) {
	if (reader >= 0)
		close(reader);
	reader = -1;
}

/* Opening a file searches its folder: keep the last one open. It has to be opened again after the
 * phone changed it. */
static bool read_file(const char *name, uint32_t offset, uint8_t *data, int n) {
	for (;;) {
		bool fresh = reader < 0 || strcmp(reader_path, name);
		if (fresh) {
			close_reader();
			reader = open(name, O_RDONLY);
			if (reader < 0)
				return false;
			strcpy(reader_path, name);
		}
		bool ok = lseek(reader, offset, SEEK_SET) == (off_t)offset && read(reader, data, n) == n;
		if (!ok || !active->claimed)
			close_reader();
		if (ok || fresh)
			return ok;
	}
}

/* A refused write can take back the ones before it that were still in the file system's buffer,
 * at most 4 KiB. */
static void lose(struct segment *s, uint32_t slot) {
	struct stat st;
	if (fstat(active->fd, &st) < 0) {
		active->failed = true;
		return;
	}
	for (unsigned i = 0; i < (active->sectors + PAGE - 1) / PAGE; i++) {
		for (unsigned j = 0; active->pages[i] && j < PAGE; j++) {
			struct block *b = &active->pages[i][j];
			if (b->segment == s && (b->slot / 8 == slot / 8 || b->slot / 8 == s->last / 8 ||
			        b->slot >= ((uint32_t)st.st_size + SECTOR - 1) / SECTOR)) {
				b->segment = &lost;
				s->live--;
			}
		}
	}
}

static bool stop_writing(void) {
	struct segment *s = active->writing;
	if (!s)
		return true;
	bool ok = fsync(active->fd) == 0;
	if (!ok)
		lose(s, s->last);
	close(active->fd);
	active->writing = NULL;
	return ok;
}

static bool write_to(struct segment *s) {
	if (active->writing == s)
		return true;
	char name[40];
	temporary(name, s, 't');
	if (!stop_writing())
		return false;
	close_reader();
	active->fd = open(name, O_RDWR);
	if (active->fd < 0)
		return false;
	active->writing = s;
	return true;
}

static void remove_segment(struct segment *s) {
	struct segment **p = &active->segments;
	while (*p != s)
		p = &(*p)->next;
	*p = s->next;
	active->segment_count--;
	if (active->mixed == s)
		active->mixed = NULL;
	if (active->draining == s)
		active->draining = NULL;
	if (active->writing == s) {
		close(active->fd);
		active->writing = NULL;
	}
	if (!s->gone) {
		char name[40];
		temporary(name, s, 't');
		close_reader();
		unlink(name);
	}
	free(s);
}

static void drop(struct block *b) {
	struct segment *s = b->segment;
	if (b->bytes) {
		free(b->bytes);
		resident--;
		active->waiting -= b->waits;
	}
	*b = (struct block){0};
	if (s && s != &lost && !--s->live)
		remove_segment(s);
}

static struct segment *new_segment(uint32_t first, bool mixed) {
	static uint32_t id;
	if (!stop_writing())
		return NULL;
	struct segment *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	*s = (struct segment){.first = first, .mixed = mixed};
	do {
		char name[40];
		s->id = ++id;
		temporary(name, s, 't');
		active->fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0666);
	} while (active->fd < 0 && errno == EEXIST);
	if (active->fd < 0) {
		free(s);
		return NULL;
	}
	active->writing = s;
	s->next = active->segments;
	active->segments = s;
	active->segment_count++;
	return s;
}

/* For SECTORS besides the files' data in RAM, which needs room on the volume too, in the end. */
static bool room(uint32_t sectors) {
	struct statfs st;
	return statfs(active->root, &st) == 0 &&
	       (uint64_t)st.f_bfree * st.f_bsize >= (uint64_t)(active->waiting + sectors) * SECTOR + SPARE;
}

static bool put(struct segment *s, uint32_t slot, const uint8_t *src) {
	off_t pos = (off_t)slot * SECTOR;
	if (!write_to(s))
		return false;
	if (lseek(active->fd, pos, SEEK_SET) != pos || write(active->fd, src, SECTOR) != SECTOR) {
		lose(s, slot);
		return false;
	}
	s->last = slot;
	return true;
}

/* SRC can be the block's own bytes. */
static bool append_sector(struct segment *s, struct block *b, const uint8_t *src, bool original) {
	if ((s->count % 64 == 0 && !room(0)) || !put(s, s->count, src))
		return false;
	s->padded = !memcmp(src + SECTOR - 4, "\0\0\0\0", 4);
	drop(b);
	*b = (struct block){.segment = s, .slot = s->count++, .original = original};
	s->live++;
	return true;
}

static struct block *block_at(uint32_t sector) {
	struct block **page = &active->pages[sector / PAGE];
	if (!*page && !(*page = calloc(PAGE, sizeof(struct block)))) {
		active->failed = true;
		return NULL;
	}
	return &(*page)[sector % PAGE];
}

/* The next sector of a run. Where a file seems to end and another to start, that one gets its own
 * segment: moving it out later takes long. A wrong guess costs a copy when the file is saved. */
static struct segment *extend(struct segment *s, struct block *b, const uint8_t *src, uint32_t sector) {
	if (s->padded && s->count >= LONG_RUN && active->segment_count < MAX_RUNS &&
	        (sector - active->first_data) % active->cluster == 0 && memcmp(src, "\0\0\0\0", 4))
		s = new_segment(sector, false);
	if (!s || append_sector(s, b, src, false))
		return s;
	if (!s->live)
		remove_segment(s);
	return NULL;
}

/* Up to N sectors of a run from RAM, a few at a time: a host waits 30 s for a command. */
static bool drain(uint32_t n) {
	while (active->draining && n--) {
		uint32_t sector = active->draining->first + active->draining->count;
		struct block *b = sector < active->sectors ? cached(sector) : NULL;
		if (!b || !b->bytes) {
			active->draining = NULL;
			break;
		}
		struct segment *s = extend(active->draining, b, b->bytes, sector);
		if (!s)
			return false;
		active->draining = s;
		step(1);
	}
	return true;
}

/* False with the block still empty if it can stay in RAM. */
static bool spill(struct block *b, const uint8_t *src, uint32_t sector) {
	if (!active->draining && resident >= RAM_SECTORS) {
		uint32_t first = sector;
		struct block *before;
		while (first > active->first_data && (before = cached(first - 1)) && before->bytes)
			first--;
		if (first < sector)
			active->draining = new_segment(first, false);
	}
	bool ok = drain(2);
	struct segment *s = active->segments;
	while (s && (s->mixed || s->trimmed || s->first + s->count != sector))
		s = s->next;
	if (ok && !s && resident < RAM_SECTORS)
		return false;
	if (ok && s)
		s = extend(s, b, src, sector);
	else if (ok) {
		if (active->segment_count < MAX_RUNS)
			s = new_segment(sector, false);
		else if (!(s = active->mixed))
			s = active->mixed = new_segment(0, true);
		if (s && !append_sector(s, b, src, false)) {
			if (!s->live)
				remove_segment(s);
			s = NULL;
		}
	}
	if (ok && s)
		return true;
	b->segment = &lost;
	return false;
}

static bool store(struct block *b, const uint8_t *src, uint32_t sector) {
	b->original = false;
	if (b->segment == &lost)
		b->segment = NULL;
	if (b->segment) {
		if (put(b->segment, b->slot, src))
			return true;
		if (b->segment != &lost)
			b->segment->live--;
		b->segment = &lost;
		return false;
	}
	if (!b->bytes) {
		/* Keep the boot record, FATs and root directly addressable during import. */
		bool data = sector >= active->first_data;
		if (data && active->claimed && spill(b, src, sector))
			return true;
		if (!b->segment && (!data || resident < RAM_SECTORS))
			b->bytes = malloc(SECTOR);
		if (!b->bytes) {
			b->segment = &lost;
			return false;
		}
		resident++;
		b->waits = data;
		active->waiting += data;
	}
	memcpy(b->bytes, src, SECTOR);
	return true;
}

static int by_sector(const void *a, const void *b) {
	uint32_t x = ((const struct location *)a)->run->first, y = ((const struct location *)b)->run->first;
	return (x > y) - (x < y);
}

static int holds(const void *key, const void *item) {
	uint32_t sector = *(const uint32_t *)key;
	const struct extent *r = ((const struct location *)item)->run;
	return sector < r->first ? -1 : sector - r->first >= r->count;
}

static bool locate(const struct tree *tree, struct location **locations, unsigned *count) {
	unsigned n = 0;
	for (struct entry *e = tree->first; e; e = e->next)
		for (struct extent *r = e->runs; r; r = r->next)
			n++;
	struct location *list = malloc((n + 1) * sizeof(*list));
	if (!list)
		return false;
	*locations = list;
	*count = n;
	for (struct entry *e = tree->first; e; e = e->next)
		for (struct extent *r = e->runs; r; r = r->next)
			*list++ = (struct location){r, e};
	qsort(*locations, n, sizeof(*list), by_sector);
	return true;
}

static bool read_sector(uint32_t sector, uint8_t *data) {
	struct block *block = cached(sector);
	if (block) {
		struct segment *s = block->segment;
		if (s == &lost)
			return false;
		if (s) {
			uint32_t pos = block->slot * SECTOR;
			if (active->writing == s && !s->trimmed)
				return lseek(active->fd, pos, SEEK_SET) == (off_t)pos &&
				       read(active->fd, data, SECTOR) == SECTOR;
			char name[40];
			temporary(name, s, 't');
			int n = SECTOR;
			if (s->trimmed) {
				struct stat st;
				if ((active->writing == s && !stop_writing()) || stat(name, &st) < 0)
					return false;
				memset(data, 0, SECTOR);
				n = MIN(st.st_size - (off_t)pos, SECTOR);
			}
			return read_file(name, pos, data, n);
		}
		memcpy(data, block->bytes, SECTOR);
		return true;
	}
	memset(data, 0, SECTOR);
	struct location *found = active->locations
	        ? bsearch(&sector, active->locations, active->location_count, sizeof(*found), holds) : NULL;
	if (!found)
		return true;
	struct entry *e = found->entry;
	uint32_t offset = (sector - found->run->first + found->run->offset) * SECTOR;
	if (offset >= e->size)
		return true;
	return read_file(e->path, offset, data, MIN(e->size - offset, SECTOR));
}

DRESULT disk_read(BYTE drive, BYTE *dst, LBA_t sector, UINT count) {
	if (disk_status(drive) || sector >= active->sectors || count > active->sectors - sector)
		return RES_PARERR;
	while (count--) {
		if (!read_sector(sector++, dst))
			return RES_ERROR;
		dst += SECTOR;
	}
	return RES_OK;
}

/* A file with a sector that was not taken is not saved. */
static void refuse(uint32_t sector, unsigned count) {
	for (; count && sector < active->sectors; sector++, count--) {
		struct block *b = block_at(sector);
		if (b) {
			drop(b);
			b->segment = &lost;
		}
	}
}

DRESULT disk_write(BYTE drive, const BYTE *src, LBA_t sector, UINT count) {
	if (disk_status(drive) || sector >= active->sectors || count > active->sectors - sector)
		return RES_PARERR;
	for (; count; count--) {
		struct block *b = block_at(sector);
		if (!b || !store(b, src, sector)) {
			refuse(sector, count);
			return RES_ERROR;
		}
		src += SECTOR;
		sector++;
	}
	return RES_OK;
}

static bool transfer(void *ctx, bool write, uint32_t lba, unsigned count, void *data) {
	active = ctx;
	if (!write)
		return disk_read(0, data, lba, count) == RES_OK;
	if (!active->claimed || active->failed)
		return false;
	active->dirty = true;
	for (unsigned i = 0; i < count; i++) {
		if (lba + i >= active->first_data && lba + i < active->sectors && !cached(lba + i)) {
			active->unsaved++;
			usb_work.unsaved++;
		}
	}
	if (data)
		return disk_write(0, data, lba, count) == RES_OK;
	refuse(lba, count);
	return false;
}

static void free_extents(struct entry *e) {
	while (e->runs) {
		struct extent *r = e->runs;
		e->runs = r->next;
		free(r);
	}
}

static void free_entries(struct tree *tree) {
	struct entry *e = tree->first;
	while (e) {
		struct entry *next = e->next;
		free_extents(e);
		free(e);
		e = next;
	}
	*tree = (struct tree){0};
}

static uint32_t folded(const char **s) {
	uint8_t c = (uint8_t)*(*s)++;
	uint32_t u = c;
	int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
	if (more)
		u = c & (0x3fu >> more);
	for (; more && (**s & 0xc0) == 0x80; more--)
		u = u << 6 | (*(*s)++ & 0x3f);
	return ff_wtoupper(u);
}

/* As FAT and sieffs take names: the same but for their case. */
static bool same_path(const char *a, const char *b) {
	while (*a && *b)
		if (*a == *b && !(*a & 0x80)) {
			a++;
			b++;
		} else if (folded(&a) != folded(&b))
			return false;
	return *a == *b;
}

static bool underneath(const char *name, const char *folder) {
	while (*folder)
		if (!*name || folded(&name) != folded(&folder))
			return false;
	return *name == '/';
}

static uint32_t path_hash(const char *s) {
	uint32_t hash = 2166136261u;
	while (*s)
		hash = (hash ^ folded(&s)) * 16777619u;
	return hash;
}

static struct entry *add(struct tree *tree, bool dir, uint32_t size) {
	/* A directory full of empty files costs no data clusters. Bound each
	 * snapshot, including the variable path names and fragmented runs. */
	size_t bytes = sizeof(struct entry) + strlen(path) + 1;
	if (bytes > active->tree_left)
		return NULL;
	active->tree_left -= bytes;
	struct entry *e = calloc(1, bytes);
	if (e) {
		strcpy(e->path, path);
		e->directory = dir;
		e->size = size;
		e->next = tree->first;
		tree->first = e;
		e->hash = path_hash(path);
		struct entry **bucket = &tree->buckets[e->hash % ARRAY_SIZE(tree->buckets)];
		e->chain = *bucket;
		*bucket = e;
	}
	return e;
}

static bool extent(struct entry *e, uint32_t cluster, uint32_t count, uint32_t offset) {
	uint32_t first = fs.database + (cluster - 2) * fs.csize;
	if (e->runs && e->runs->first + e->runs->count == first) {
		e->runs->count += count;
		return true;
	}
	if (sizeof(struct extent) > active->tree_left)
		return false;
	active->tree_left -= sizeof(struct extent);
	struct extent *r = malloc(sizeof(*r));
	if (!r)
		return false;
	*r = (struct extent){e->runs, first, count, offset};
	e->runs = r;
	return true;
}

/* Names the file to the phone's user, if there is room for it. */
static void left_out(const char *name) {
	static const char more[] = "…";
	char *out = usb_work.left_out;
	const char *slash = strrchr(name, '/');
	name = slash ? slash + 1 : name;
	int at = strlen(out), n = strlen(name), room = (int)(sizeof(usb_work.left_out) - sizeof("\n\n…")) - at;
	if (at && !strcmp(out + at - strlen(more), more))
		return;
	bool cut = n > room;
	if (cut)
		for (n = at ? 0 : room; (name[n] & 0xc0) == 0x80; n--)
			;
	sprintf(out + at, "\n%.*s%s", n, name, cut ? more : "");
}

static const char *relative(const char *p) {
	return p + strlen(active->root);
}

static bool append(size_t end, const char *name) {
	size_t n = strlen(name);
	if (!n || end + n + 2 > sizeof(path) || strpbrk(name, "/\\:\"*?<>|") || name[n - 1] == '.' ||
	        name[n - 1] == ' ')
		return false;
	path[end] = '/';
	strcpy(path + end + 1, name);
	return true;
}

static struct entry *lookup(const struct tree *tree, const char *name) {
	uint32_t hash = path_hash(name);
	for (struct entry *e = tree->buckets[hash % ARRAY_SIZE(tree->buckets)]; e; e = e->chain)
		if (e->hash == hash && same_path(e->path, name))
			return e;
	return NULL;
}

/* The view's folders are written directly: FatFs searches a folder up to three times for each new
 * file, which took three quarters of the time with thousands of files. */
struct folder {
	uint32_t first, cluster; /* 0 for the root */
	unsigned entries, names;
};

static uint32_t next_cluster;

static uint8_t *fat_entry(uint32_t cluster) {
	return cached(fs.fatbase + cluster / 256)->bytes + 2 * (cluster % 256);
}

static void put16(uint8_t *p, unsigned n) {
	p[0] = n;
	p[1] = n >> 8;
}

/* A chain of consecutive clusters. */
static bool allocate(uint32_t count, uint32_t *first) {
	if (count > fs.n_fatent - next_cluster)
		return false;
	*first = next_cluster;
	for (; count; count--, next_cluster++)
		put16(fat_entry(next_cluster), count > 1 ? next_cluster + 1 : 0xffff);
	return true;
}

static bool grow(struct folder *f) {
	uint32_t cluster;
	if (!allocate(1, &cluster))
		return false;
	memset(work, 0, SECTOR);
	for (unsigned i = 0; i < fs.csize; i++)
		if (disk_write(0, work, fs.database + (cluster - 2) * fs.csize + i, 1) != RES_OK)
			return false;
	if (f->cluster)
		put16(fat_entry(f->cluster), cluster);
	else
		f->first = cluster;
	f->cluster = cluster;
	return true;
}

static uint8_t *next_entry(struct folder *f) {
	unsigned n = f->entries, sector;
	if (f->cluster) {
		n %= fs.csize * 16;
		if (!n && f->entries && !grow(f))
			return NULL;
		sector = fs.database + (f->cluster - 2) * fs.csize + n / 16;
	} else {
		if (n == fs.n_rootdir)
			return NULL;
		sector = fs.dirbase + n / 16;
	}
	f->entries++;
	return cached(sector)->bytes + n % 16 * 32;
}

static bool short_entry(struct folder *f, const char name[11], uint8_t attributes, uint32_t cluster, uint32_t size) {
	uint8_t *p = next_entry(f);
	if (!p)
		return false;
	memcpy(p, name, 11);
	p[11] = attributes;
	put16(p + 24, (FF_NORTC_YEAR - 1980) << 9 | FF_NORTC_MON << 5 | FF_NORTC_MDAY);
	put16(p + 26, cluster);
	put16(p + 28, size);
	put16(p + 30, size >> 16);
	return true;
}

/* The name in UTF-16, or 0 if FAT can't have it. */
static unsigned long_name(const char *s, uint16_t *out) {
	unsigned n = 0;
	while (*s) {
		uint8_t c = *s++;
		int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		if (c < ' ' || c == 0x7f || (c >= 0x80 && c < 0xc2) || c > 0xf4)
			return 0;
		uint32_t u = more ? c & (0x3f >> more) : c;
		for (int i = more; i; i--, s++) {
			if ((*s & 0xc0) != 0x80)
				return 0;
			u = u << 6 | (*s & 0x3f);
		}
		if ((more == 2 && u < 0x800) || (more == 3 && (u < 0x10000 || u > 0x10ffff)) ||
		        (u >= 0xd800 && u < 0xe000) || n + 1 + (u > 0xffff) > FF_MAX_LFN)
			return 0;
		if (u > 0xffff) {
			out[n++] = 0xd7c0 + (u >> 10);
			u = 0xdc00 | (u & 0x3ff);
		}
		out[n++] = u;
	}
	return n;
}

/* Every file gets a long name, with a short name that is just the folder's count: "~000001A". */
static bool is_short_name(const char *name) {
	return name[0] == '~' && strlen(name) == 8 && strspn(name + 1, "0123456789ABCDEFabcdef") == 7;
}

static bool named_entry(struct folder *f, const uint16_t *name, unsigned length, struct entry *e,
                        uint32_t cluster) {
	static const uint8_t places[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
	char alias[12];
	snprintf(alias, sizeof(alias), "~%07X   ", f->names++ & 0xfffffff);
	uint8_t sum = 0;
	for (unsigned i = 0; i < 11; i++)
		sum = (sum >> 1 | sum << 7) + alias[i];
	unsigned parts = (length + 12) / 13;
	for (unsigned part = parts; part; part--) {
		uint8_t *p = next_entry(f);
		if (!p)
			return false;
		p[0] = part | (part == parts ? 0x40 : 0);
		p[11] = 0x0f;
		p[13] = sum;
		for (unsigned i = 0; i < 13; i++) {
			unsigned at = (part - 1) * 13 + i;
			put16(p + places[i], at < length ? name[at] : at == length ? 0 : 0xffff);
		}
	}
	uint8_t attributes = e->directory ? AM_DIR : e->marked ? AM_ARC | AM_RDO : AM_ARC;
	if (!short_entry(f, alias, attributes, cluster, e->size))
		return false;
	alias[8] = 0;
	e->alias = path_hash(alias);
	return true;
}

static bool export_tree(struct folder *folder, unsigned depth) {
	static uint16_t name[FF_MAX_LFN];
	if (depth > MAX_DEPTH)
		return false;
	DIR *dir = opendir(path);
	if (!dir)
		return depth && errno == ENOENT; /* the phone just deleted it */
	size_t end = strlen(path);
	bool ok = true;
	static struct dirent entry;
	struct dirent *de = &entry;
	for (;;) {
		if (!idle(idle_arg)) {
			stopped = true;
			ok = false;
			break;
		}
		uint32_t size;
		bool is_protected;
		int got = usb_volume_entry(dirfd(dir), de, &size, &is_protected);
		if (got <= 0) {
			ok = !got || (depth && got == -ENOENT);
			break;
		}
		unsigned length = is_short_name(de->d_name) ? 0 : long_name(de->d_name, name);
		if (!length || !append(end, de->d_name)) {
			printf("usb: cannot represent %s/%s\n", path, de->d_name);
			continue;
		}
		if (de->d_type == DT_UNKNOWN) {
			/* Stock directories can list stale records that no longer
			 * resolve. Never include these in the deletion set. */
			printf("usb: missing %s\n", path);
			path[end] = 0;
			continue;
		}
		if (lookup(&active->files, path)) {
			printf("usb: cannot represent %s\n", path);
			path[end] = 0;
			continue;
		}
		bool isdir = de->d_type == DT_DIR;
		uint32_t cluster = 0;
		if (isdir)
			size = 0;
		struct entry *e = add(&active->files, isdir, size);
		ok = e != NULL;
		if (ok)
			e->marked = is_protected && !isdir;
		usb_work.files += !isdir;
		usb_work.listed += size;
		if (isdir) {
			struct folder child = {0};
			ok = ok && grow(&child) &&
			     named_entry(folder, name, length, e, child.first) &&
			     short_entry(&child, ".          ", AM_DIR, child.first, 0) &&
			     short_entry(&child, "..         ", AM_DIR, folder->first, 0) &&
			     export_tree(&child, depth + 1);
		} else {
			uint32_t bytes = fs.csize * SECTOR;
			if (ok && size)
				ok = allocate(size / bytes + !!(size % bytes), &cluster) &&
				     extent(e, cluster, (size + SECTOR - 1) / SECTOR, 0);
			ok = ok && named_entry(folder, name, length, e, cluster);
		}
		if (!ok)
			break;
		path[end] = 0;
	}
	closedir(dir);
	return ok;
}

static uint32_t sectors_of(const struct entry *e) {
	return e->size / SECTOR + !!(e->size % SECTOR);
}

static bool in_chain(uint32_t cluster) {
	return cluster >= 2 && cluster < fs.n_fatent;
}

static uint32_t next_in_chain(uint32_t cluster) {
	struct block *block = cached(fs.fatbase + cluster / 256);
	if (!block || !block->bytes)
		return 0;
	const uint8_t *fat = block->bytes + 2 * (cluster % 256);
	return fat[0] | fat[1] << 8;
}

static uint32_t first_sector(uint32_t cluster) {
	return fs.database + (cluster - 2) * fs.csize;
}

/* False for cycles and clusters another entry has too: which of them is right can't be told. A file
 * whose length doesn't fit its clusters, as while a host is still writing it, is only marked. */
static bool map_chain(struct entry *e, uint32_t cluster, uint8_t *used) {
	uint32_t size = e->directory ? 0 : sectors_of(e), offset = 0;
	if (!cluster) {
		e->bad = size != 0;
		return !e->directory;
	}
	for (; in_chain(cluster); cluster = next_in_chain(cluster)) {
		if (used[cluster])
			return false;
		used[cluster] = 1;
		if (e->directory)
			continue;
		uint32_t n = offset < size ? MIN(size - offset, fs.csize) : fs.csize;
		if (!extent(e, cluster, n, offset))
			return false;
		offset += n;
	}
	bool ended = cluster >= 0xfff8;
	e->bad = !ended || offset != size;
	return ended || !e->directory;
}

/* Whether a sector's data is that of a file other than OLD, which the host renamed or deleted. */
static bool foreign(uint32_t sector, const struct entry *old) {
	struct block *b = cached(sector);
	if (b && !b->original)
		return false;
	struct location *l = bsearch(&sector, active->locations, active->location_count, sizeof(*l), holds);
	return l && l->entry != old;
}

enum { FOLDER = 2 }; /* in USED: the first cluster of a folder leave_out() has yet to read */

static bool claim_chain(uint32_t first, bool dir, uint8_t *used) {
	for (uint32_t c = first; in_chain(c); c = next_in_chain(c)) {
		if (used[c])
			return false;
		used[c] = 1;
		for (unsigned i = 0; !dir && i < fs.csize; i++)
			if (foreign(first_sector(c) + i, NULL))
				return false;
	}
	if (dir && in_chain(first))
		used[first] = FOLDER;
	return true;
}

static bool claim_folder(uint32_t cluster, uint8_t *used) {
	for (; in_chain(cluster); cluster = next_in_chain(cluster)) {
		for (unsigned i = 0; i < fs.csize; i++) {
			if (!read_sector(first_sector(cluster) + i, work))
				return false;
			for (const uint8_t *e = work; e < work + SECTOR; e += 32) {
				if (!e[0])
					return true;
				if (e[0] == 0xe5 || e[0] == '.' || (e[11] & 0x08))
					continue;
				if (!claim_chain(e[26] | e[27] << 8, e[11] & AM_DIR, used))
					return false;
			}
		}
	}
	return true;
}

/* Passes over a file or folder that can't be saved, by its clusters, as its path can be too long for
 * any call. False if that would lose data of another file. */
static bool leave_out(uint32_t cluster, bool dir, uint8_t *used) {
	if (!claim_chain(cluster, dir, used))
		return false;
	/* Again while there are folders: one can be in a cluster before that of the folder it is in. */
	for (bool more = dir; more;) {
		more = false;
		for (uint32_t c = 2; c < fs.n_fatent; c++) {
			if (used[c] != FOLDER)
				continue;
			used[c] = 1;
			more = true;
			step(0);
			if (!claim_folder(c, used))
				return false;
		}
	}
	return true;
}

/* The first cluster of the entry f_readdir() just gave. Opening each file to learn it searches its
 * directory again, too slow for thousands of them. */
static bool first_cluster(const FAT_DIR *dir, uint32_t *cluster) {
	/* The position is after the entry, except where the directory's clusters end. */
	uint32_t at = dir->sect ? dir->dptr - 32 : dir->dptr;
	const uint8_t *e = fs.win + at % SECTOR;
	if (!dir->sect || !(dir->dptr % SECTOR) || fs.winsect != dir->sect) {
		uint32_t n = at / SECTOR, sector = fs.dirbase + n;
		if (dir->obj.sclust) {
			uint32_t c = dir->obj.sclust;
			for (; n >= fs.csize && in_chain(c); n -= fs.csize)
				c = next_in_chain(c);
			if (!in_chain(c))
				return false;
			sector = first_sector(c) + n;
		}
		if (!read_sector(sector, work))
			return false;
		e = work + at % SECTOR;
	}
	uint32_t size = e[28] | e[29] << 8 | e[30] << 16 | (uint32_t)e[31] << 24;
	*cluster = e[26] | e[27] << 8;
	return (e[11] & 0x3f) == info.fattrib && ((info.fattrib & AM_DIR) || size == info.fsize);
}

/* Whether a sieffs volume takes the name. */
static bool can_be_named(const char *name) {
	static uint16_t units[FF_MAX_LFN];
	unsigned n = long_name(name, units);
	return n && n <= USB_VOLUME_NAME_MAX;
}

static bool scan(struct tree *tree, uint8_t *used, unsigned depth, bool *whole, bool *unread) {
	FAT_DIR dir;
	if (f_opendir(&dir, relative(path)) != FR_OK)
		return false;
	size_t end = strlen(path);
	bool ok = true;
	while (ok) {
		step(0);
		FRESULT ret = f_readdir(&dir, &info);
		if (ret == FR_DISK_ERR) { /* the volume refused a write to the folder */
			printf("usb: cannot read the folder %s\n", path);
			*unread = tree->unread = true;
			*whole = false;
			break;
		}
		if (ret != FR_OK) {
			ok = false;
			break;
		}
		if (!info.fname[0])
			break;
		bool isdir = info.fattrib & AM_DIR;
		uint32_t cluster;
		if (!first_cluster(&dir, &cluster)) {
			ok = false;
			break;
		}
		if (!can_be_named(info.fname) || !append(end, info.fname) || lookup(tree, path) ||
		        (isdir && depth == MAX_DEPTH)) {
			path[end] = 0;
			printf("usb: cannot save %s/%s\n", path, info.fname);
			left_out(info.fname);
			*whole = false;
			ok = leave_out(cluster, isdir, used);
			continue;
		}
		struct entry *e = add(tree, isdir, info.fsize);
		if (e) {
			e->marked = !isdir && (info.fattrib & AM_RDO);
			e->alias = path_hash(info.altname[0] ? info.altname : info.fname);
		}
		ok = e && map_chain(e, cluster, used) && (!isdir || scan(tree, used, depth + 1, whole, &e->unread));
		path[end] = 0;
	}
	f_closedir(&dir);
	return ok;
}

static bool in_unread(const struct tree *tree, const char *name) {
	strcpy(path, name);
	for (char *p; (p = strrchr(path, '/')) > path + strlen(active->root);) {
		*p = 0;
		struct entry *folder = lookup(tree, path);
		if (folder)
			return folder->unread;
	}
	return tree->root_unread;
}

/* Whether the host may have moved OLD, which no folder has, into what can't be read: a file it
 * deleted has no clusters any more. */
static bool may_be_unread(const struct entry *old, const uint8_t *used) {
	for (const struct extent *r = old->runs; r; r = r->next) {
		uint32_t cluster = (r->first - fs.database) / fs.csize + 2;
		if (!used[cluster] && next_in_chain(cluster))
			return true;
	}
	return !old->runs;
}

static bool copy_extents(struct entry *e, const struct entry *old, const uint8_t *used) {
	for (const struct extent *r = old->runs; r; r = r->next)
		for (uint32_t i = 0; i < r->count; i += fs.csize)
			if (used[(r->first - fs.database + i) / fs.csize + 2])
				return true;
	struct extent **at = &e->runs;
	for (const struct extent *r = old->runs; r; r = r->next) {
		struct extent *copy = sizeof(*copy) > active->tree_left ? NULL : malloc(sizeof(*copy));
		if (!copy)
			return false;
		active->tree_left -= sizeof(*copy);
		*copy = (struct extent){NULL, r->first, r->count, r->offset};
		*at = copy;
		at = &copy->next;
	}
	return true;
}

/* While a folder can't be read, what the volume has in it stays, and so does what could be in it
 * now. A file whose clusters the host gave to another keeps none: they aren't its data any more. */
static bool keep_unread(struct tree *tree, const uint8_t *used) {
	struct entry **at = &tree->first; /* children precede parents */
	for (struct entry *old = active->files.first; tree->unread && old; old = old->next) {
		struct entry *now = lookup(tree, old->path);
		if (old->absent || (now && now->directory == old->directory))
			continue;
		bool missing = may_be_unread(old, used);
		if (now) {
			if (missing && old->runs)
				return false;
			continue;
		}
		if (!missing && !in_unread(tree, old->path))
			continue;
		strcpy(path, old->path);
		struct entry *e = add(tree, old->directory, old->size);
		if (!e || !copy_extents(e, old, used))
			return false;
		e->kept = true;
		e->marked = old->marked;
		e->pcs = old->pcs;
		e->alias = old->alias;
		tree->first = e->next;
		e->next = *at;
		*at = e;
		at = &e->next;
	}
	return true;
}

/* What the volume has at the entry's path, if it is of the same kind. */
static struct entry *previous(const struct entry *e) {
	struct entry *old = lookup(&active->files, e->path);
	return old && old->directory == e->directory && !old->absent ? old : NULL;
}

static bool unchanged(struct entry *e, struct entry *old) {
	if (!old || old->size != e->size)
		return false;
	for (struct extent *r = e->runs; r; r = r->next) {
		for (unsigned i = 0; i < r->count; ++i) {
			uint32_t sector = r->first + i;
			struct block *b = cached(sector);
			if (b && !b->original)
				return false;
			struct extent *p = old->runs;
			while (p && sector - p->first >= p->count)
				p = p->next;
			if (!p || p->offset + sector - p->first != r->offset + i)
				return false;
		}
	}
	return true;
}

/* Move the sectors of a segment from slot AT to other ones, so that what is before them can become a
 * file. From the end and in small pieces when the volume has no room for all of them. */
static bool cut(struct segment *s, uint32_t at) {
	bool ok = true;
	s->live++;
	while (ok && s->count > at) {
		uint32_t from = room(s->count - at) ? at : MAX(at, s->count - MIN(s->count, CUT_SECTORS)), slot = from;
		struct segment *tail = NULL;
		for (; ok && slot < s->count; slot++) {
			struct block *b = cached(s->first + slot);
			if (!b || b->segment != s) {
				tail = NULL;
				continue;
			}
			if (!tail)
				tail = new_segment(s->first + slot, false);
			ok = tail && read_sector(s->first + slot, work) && append_sector(tail, b, work, b->original);
			if (tail && !tail->live)
				remove_segment(tail);
			step(1);
		}
		if (ok)
			ok = write_to(s) && ftruncate(active->fd, (off_t)from * SECTOR) == 0;
		if (ok)
			s->count = from;
	}
	if (!--s->live)
		remove_segment(s);
	return ok;
}

/* The segment that holds just this file. */
static struct segment *own_segment(const struct entry *e) {
	struct extent *r = e->runs;
	if (!r || r->next)
		return NULL;
	struct block *b = cached(r->first);
	struct segment *s = b ? b->segment : NULL;
	if (!s || s == &lost || s->mixed || s->first != r->first || s->count != r->count || s->live != r->count)
		return NULL;
	return s;
}

static struct segment *gather(const struct entry *e) {
	struct segment *s = new_segment(e->runs ? e->runs->first : 0, !e->runs || e->runs->next);
	bool ok = s != NULL;
	for (uint32_t done = 0; ok && done < sectors_of(e);) {
		struct extent *r = e->runs;
		while (r->offset != done)
			r = r->next;
		for (uint32_t i = 0; ok && i < r->count; i++) {
			struct block *b = block_at(r->first + i);
			bool original = b && (b->original || (!b->bytes && !b->segment));
			ok = b && read_sector(r->first + i, work) && append_sector(s, b, work, original);
			step(1);
		}
		done += r->count;
	}
	if (s && !ok && !s->live)
		remove_segment(s);
	return ok ? s : NULL;
}

/* Complete all changed data before touching an original: a rename or moved chain can still be
 * reading the old file through read_sector(). The view stays what it is. */
static bool stage(struct entry *e) {
	struct segment *s = own_segment(e);
	if (!s)
		s = gather(e);
	if (!s || !write_to(s))
		return false;
	s->trimmed = true;
	if (ftruncate(active->fd, e->size) < 0 || !stop_writing())
		return false;
	e->segment = s;
	return true;
}

/* Whether some of the file is data of another one: left out, that would be lost. */
static bool has_others(const struct entry *e, const struct entry *old) {
	for (const struct extent *r = e->runs; r; r = r->next)
		for (uint32_t i = 0; i < r->count; i++)
			if (foreign(r->first + i, old))
				return true;
	return false;
}

static void forget(struct tree *tree, struct entry *e) {
	struct entry **p = &tree->first;
	while (*p != e)
		p = &(*p)->next;
	*p = e->next;
	p = &tree->buckets[e->hash % ARRAY_SIZE(tree->buckets)];
	while (*p != e)
		p = &(*p)->chain;
	*p = e->chain;
	e->next = NULL;
	struct tree one = {.first = e};
	free_entries(&one);
}

/* The volume goes on having OLD, or nothing. */
static bool keep(struct entry *e, const struct entry *old) {
	if (has_others(e, old))
		return false;
	e->kept = true;
	if (old) {
		e->size = old->size;
		e->marked = old->marked;
		e->pcs = old->pcs;
	} else
		e->absent = true;
	return true;
}

/* The sectors that saving a changed file has to write, as far as that is known beforehand. */
static uint32_t sectors_to_write(const struct entry *e) {
	const struct extent *r = e->runs;
	if (!r)
		return 0;
	struct block *b = cached(r->first);
	bool in_place = !r->next && b && !b->original && (!b->segment || (b->segment != &lost && !b->segment->mixed));
	if (!in_place)
		return sectors_of(e);
	/* One that shares a segment with data before it is moved out: prepare(). RAM is drained first. */
	struct block *before = cached(r->first - 1);
	bool moved = b->segment ? b->slot > 0 : active->draining && before && !before->original;
	uint32_t n = moved ? r->count : 0;
	for (uint32_t i = 0; i < r->count; i++) {
		b = cached(r->first + i);
		n += b && b->bytes;
	}
	return n;
}

static void plan(const struct tree *tree) {
	uint32_t total = 0;
	for (const struct entry *e = tree->first; e; e = e->next)
		if (e->changed && !e->bad)
			total += 2 * FILE_WORK + sectors_to_write(e);
	for (const struct entry *e = active->files.first; e; e = e->next)
		total += lookup(tree, e->path) ? 0 : FILE_WORK;
	usb_work.total = usb_work.done + total;
}

/* Files that can't be completed, for a failed write, no room or a host still writing them, are left as they were on the volume. */
static bool prepare(struct tree *tree, const struct location *locations, unsigned count, bool *whole) {
	for (struct entry *e = tree->first; e; e = e->next) {
		e->changed = !e->directory && !e->kept && (e->bad || !unchanged(e, previous(e)));
		step(0);
	}
	active->draining = active->segments;
	plan(tree);
	for (struct segment *next, *s = active->segments; s; s = next) {
		next = s->next;
		if (!s->mixed && !s->trimmed) {
			active->draining = s;
			drain(UINT32_MAX);
		}
	}
	active->draining = NULL;
	plan(tree); /* again, now that each file is in its segments */
	/* From the end of each segment, which leaves the first file in place. */
	while (count--) {
		struct extent *r = locations[count].run;
		struct block *b = cached(r->first);
		struct segment *s = b ? b->segment : NULL;
		if (!locations[count].entry->changed || locations[count].entry->bad || !s || s == &lost || s->mixed || s->trimmed || r->offset ||
		        locations[count].entry->runs->next)
			continue;
		uint32_t at = b->slot;
		if (s->count > at + r->count)
			cut(s, at + r->count);
		if (at)
			cut(s, at);
	}
	for (struct entry *next, *e = tree->first; e; e = next) {
		next = e->next;
		if (!e->changed)
			continue;
		step(FILE_WORK);
		if (!e->bad && stage(e))
			continue;
		struct entry *old = previous(e);
		printf("usb: cannot save %s\n", e->path);
		left_out(e->path);
		*whole = false;
		if (active->failed || !keep(e, old))
			return false;
		if (!old)
			forget(tree, e);
	}
	return true;
}

/* A name of which only the case changed: renamed where it is. Children precede parents in the list,
 * so an entry's parents still have their old names. */
static bool rename_cases(struct tree *tree) {
	for (struct entry *e = tree->first; e; e = e->next) {
		struct entry *old = previous(e);
		const char *name = strrchr(e->path, '/');
		if (!old || !strcmp(strrchr(old->path, '/'), name))
			continue;
		size_t end = strrchr(old->path, '/') - old->path;
		if (end + strlen(name) >= sizeof(path))
			return false;
		memcpy(path, old->path, end);
		strcpy(path + end, name);
		if (usb_volume_apply(active->root, USB_RECASE, 0, old->path, path) < 0)
			return false;
	}
	return true;
}

/* What only the phone's own programs read. Two versions of it are of no use to anyone. */
static bool phones_own(const char *name) {
	static const char *const folders[] = {FW89_VAR "/", "/data/System/SMS/"};
	if (strcmp(active->root, "/data"))
		return true;
	for (unsigned i = 0; i < ARRAY_SIZE(folders); i++)
		if (!strncasecmp(name, folders[i], strlen(folders[i])))
			return true;
	return false;
}

/* The volume refused an entry: only that one stays unsaved. */
static bool refused(struct entry *e, int error, bool *whole) {
	struct entry *old = previous(e);
	printf("usb: cannot save %s: %d\n", e->path, -error);
	left_out(e->path);
	*whole = false;
	return keep(e, old);
}

/* A folder in place of this file, or a file in place of this folder or one above. */
static struct entry *replacement(const struct tree *tree, const struct entry *old) {
	struct entry *now = lookup(tree, old->path);
	if (now)
		return now->directory != old->directory ? now : NULL;
	strcpy(path, old->path);
	for (char *p; (p = strrchr(path, '/')) > path + strlen(active->root);) {
		*p = 0;
		if ((now = lookup(tree, path)))
			return now->directory ? NULL : now;
	}
	return NULL;
}

static bool failed_child(const struct entry *folder) {
	for (const struct entry *e = active->files.first; e != folder; e = e->next)
		if (e->delete_failed && underneath(e->path, folder->path))
			return true;
	return false;
}

static void delete_entry(struct entry *e, bool *whole) {
	int ret = usb_volume_apply(active->root, e->directory ? USB_REMOVE_DIR : USB_REMOVE, 0, NULL, e->path);
	if (ret >= 0 || ret == -ENOENT) {
		e->absent = true;
	} else if (!(e->directory && ret == -ENOTEMPTY && !failed_child(e))) {
		/* A folder that holds only files outside the snapshot can stay. */
		printf("usb: cannot delete %s: %d\n", e->path, -ret);
		e->delete_failed = true;
		*whole = false;
	}
	step(FILE_WORK);
}

static bool block_replacement(struct tree *tree, struct entry *e) {
	if (e->directory)
		for (struct entry *child = tree->first; child != e; child = child->next)
			if (underneath(child->path, e->path) && !keep(child, previous(child)))
				return false;
	return keep(e, NULL);
}

/* A file removed to make way for a replacement may itself be moving. */
static bool staged_source(const struct entry *e) {
	for (const struct extent *r = e->runs; r; r = r->next)
		for (uint32_t i = 0; i < r->count; i++) {
			struct block *b = cached(r->first + i);
			if (b && b->original)
				return true;
		}
	return false;
}

/* Try ordinary files first: a refusal can block a move out of the very folder being
 * replaced. Stop before installing files so the same snapshot can retry. */
static bool clear_replacements(struct tree *tree, bool *whole) {
	close_reader();
	bool deferred = false;
	for (unsigned pass = 0; pass < 2; pass++) {
		for (struct entry *e = active->files.first; e; e = e->next) {
			if (!pass)
				e->delete_failed = false;
			if (e->absent || e->delete_failed)
				continue;
			struct entry *next = replacement(tree, e);
			if (!next)
				continue;
			if (!pass && (e->directory || staged_source(e))) {
				deferred = true;
				continue;
			}
			delete_entry(e, whole);
			if (e->delete_failed && !block_replacement(tree, next))
				return false;
		}
		if (!deferred)
			break;
	}
	return true;
}

/* A mark missing from a file made anew says nothing: few programs carry it over. */
static unsigned protection(const struct entry *e, const struct entry *old) {
	bool taken_off = old && old->marked && !e->marked && old->alias == e->alias;
	return (e->marked ? USB_PROTECTED : 0) | (taken_off ? USB_UNPROTECTED : 0) | (old && old->pcs ? USB_PCS_OWN : 0);
}

/* The phone may have changed any of these files since. */
static bool install(struct tree *tree, bool *whole) {
	if (!rename_cases(tree))
		return false;
	for (struct entry *e = tree->first; e; e = e->next) {
		if (!e->directory || e->kept || previous(e))
			continue;
		int ret = usb_volume_apply(active->root, USB_MAKE_DIR, 0, NULL, e->path);
		if (ret >= 0)
			usb_work.conflicts += ret;
		else if (!refused(e, ret, whole))
			return false;
	}
	for (struct entry *e = tree->first; e; e = e->next) {
		if (e->kept)
			continue;
		struct entry *old = previous(e);
		if (!e->segment) {
			if (e->directory || !old)
				continue;
			e->pcs = old->pcs;
			if (e->marked == old->marked)
				continue;
			int ret = usb_volume_apply(active->root, USB_MARK, protection(e, old), NULL, e->path);
			if (ret < 0) {
				printf("usb: cannot protect %s: %d\n", e->path, -ret);
				*whole = false;
				e->marked = old->marked;
			}
			continue;
		}
		char temp[40];
		temporary(temp, e->segment, 't');
		int ret = usb_volume_apply(active->root, phones_own(e->path) ? USB_PUT_PHONE_WINS : USB_PUT, protection(e, old),
		                           temp, e->path);
		if (ret < 0) {
			if (!refused(e, ret, whole))
				return false;
			continue;
		}
		usb_work.conflicts += ret;
		e->pcs = true;
		e->segment->gone = true;
		step(FILE_WORK);
	}
	/* A folder can still hold what the disk couldn't show. */
	for (struct entry *e = active->files.first; e; e = e->next) {
		if (e->absent || lookup(tree, e->path) || replacement(tree, e))
			continue;
		delete_entry(e, whole);
	}
	return true;
}

/* Keep unsuccessful deletions ahead of their parents, without assigning FAT sectors to them. */
static void retain_deletions(struct tree *old, struct tree *tree) {
	struct entry **pending = &tree->first;
	for (struct entry **p = &old->first; *p;) {
		struct entry *e = *p;
		if (!e->delete_failed) {
			p = &e->next;
			continue;
		}
		*p = e->next;
		free_extents(e);
		e->chain = NULL;
		e->next = *pending;
		*pending = e;
		pending = &e->next;
	}
}

static bool import(void) {
	uint8_t *boot = cached(0)->bytes;
	usb_work.left_out[0] = 0;
	if (active->failed || memcmp(boot, active->boot, 36) || boot[510] != 0x55 || boot[511] != 0xaa)
		return false;
	strcpy(path, active->root);
	bool ok = f_mount(&fs, "", 1) == FR_OK && fs.fs_type == FS_FAT16, whole = true;
	uint8_t *used = ok ? calloc(fs.n_fatent, 1) : NULL;
	struct location *locations = NULL;
	unsigned count = 0;
	active->tree_left = TREE_BYTES;
	ok = used && scan(&incoming, used, 0, &whole, &incoming.root_unread) &&
	     keep_unread(&incoming, used) && locate(&incoming, &locations, &count) &&
	     prepare(&incoming, locations, count, &whole);
	free(used);
	f_mount(NULL, "", 0);
	free(locations);
	locations = NULL;
	ok = ok && locate(&incoming, &locations, &count) && clear_replacements(&incoming, &whole);
	if (ok && !install(&incoming, &whole))
		ok = !(active->failed = true);
	for (struct entry *e = incoming.first; e; e = e->next) {
		if (ok && !e->kept)
			for (struct extent *r = e->runs; r; r = r->next)
				for (unsigned i = 0; i < r->count; ++i)
					if (cached(r->first + i))
						drop(cached(r->first + i));
		if (e->segment && !e->runs)
			remove_segment(e->segment);
		e->segment = NULL;
		e->kept = false;
	}
	if (!ok) {
		usb_work.left_out[0] = 0; /* nothing was saved */
		free(locations);
		free_entries(&incoming);
		return false;
	}
	retain_deletions(&active->files, &incoming);
	free_entries(&active->files);
	active->files = incoming;
	incoming = (struct tree){0};
	free(active->locations);
	active->locations = locations;
	active->location_count = count;
	active->dirty = !whole;
	usb_work.saves++;
	return true;
}

static bool sync_volume(void *ctx) {
	saving = active = ctx;
	usb_work.done = usb_work.total = 0;
	/* The first import can make room for the files it had to leave out. */
	bool ok = true;
	for (unsigned i = 0; ok && i < 2 && active->dirty; i++)
		ok = import();
	saving = NULL;
	if (!ok || active->dirty)
		return false;
	usb_work.unsaved -= active->unsaved;
	active->unsaved = 0;
	return true;
}

static bool is_dirty(void *ctx) {
	return ((struct volume *)ctx)->dirty;
}

static void release(void *ctx) {
	struct volume *v = active = ctx;
	usb_work.unsaved -= v->unsaved;
	close_reader();
	free_entries(&v->files);
	free(v->locations);
	for (unsigned i = 0; v->pages && i < (v->sectors + PAGE - 1) / PAGE; i++) {
		if (v->pages[i]) {
			for (unsigned j = 0; j < PAGE; j++)
				drop(&v->pages[i][j]);
			free(v->pages[i]);
		}
	}
	free(v->pages);
	while (v->segments)
		remove_segment(v->segments);
	if (v->claimed)
		usb_volume_claim(v->root, false);
	free(v);
	active = NULL;
}

/* The disk is larger than the volume, for what clusters round up. Mark the surplus as bad, so
 * that the host sees the free space the volume really has. */
static bool finish_fat(uint32_t bytes) {
	uint32_t left = bytes / (fs.csize * SECTOR);
	for (uint32_t c = next_cluster; c < fs.n_fatent; c++) {
		if (left)
			left--;
		else
			put16(fat_entry(c), 0xfff7);
	}
	for (uint32_t i = 0; i < fs.fsize; i++)
		if (disk_write(0, cached(fs.fatbase + i)->bytes, fs.fatbase + fs.fsize + i, 1) != RES_OK)
			return false;
	return true;
}

/* Temporary files of a session that lost power. One with a .b beside it is a file being replaced,
 * whose name is lost: the user gets both. */
static void clean(void) {
	char name[40], backup[40];
	do {
		DIR *dir = opendir(active->root);
		struct dirent *de;
		*name = 0;
		while (dir && !*name && (de = readdir(dir))) {
			char *end = strrchr(de->d_name, '.');
			if (strncmp(de->d_name, ".fw89-", 6) || strlen(de->d_name) > 24 ||
			        (strcmp(end, ".t") && strcmp(end, ".usb")))
				continue;
			snprintf(name, sizeof(name), "%s/%.24s", active->root, de->d_name);
			snprintf(backup, sizeof(backup), "%s/%.*s.b", active->root, (int)(end - de->d_name), de->d_name);
			if (access(backup, F_OK) == 0)
				*name = 0;
		}
		if (dir)
			closedir(dir);
	} while (*name && unlink(name) == 0);
}

void usb_files_open(struct usb_disk *disk, const char *root, bool (*poll)(void *), void *arg) {
	struct statfs st;
	if (statfs(root, &st) < 0)
		return;
	idle = poll;
	idle_arg = arg;
	stopped = false;
	active = calloc(1, sizeof(*active));
	if (!active)
		return;
	active->root = root;
	active->tree_left = TREE_BYTES;
	/* A log append or an index update can still be closing at plug-in. */
	int ret;
	for (unsigned attempt = 0;; attempt++) {
		ret = usb_volume_claim(root, true);
		if (ret != -EBUSY || attempt == 20)
			break;
		nanosleep(&(struct timespec){.tv_nsec = 25000000}, NULL);
	}
	active->claimed = ret == 0;
	if (active->claimed)
		clean();
	else
		printf("usb: %s read-only: claim %d\n", root, ret);
	statfs(root, &st);
	/* Thousands of small files take up to twice their size in FAT clusters. Clusters of 1 KiB
	 * reach 128,000 sectors. */
	uint32_t sectors = st.f_blocks * (st.f_bsize / SECTOR), roomy = MAX(sectors + sectors / 4, 128000);
	active->sectors = MAX(MIN(2 * sectors, roomy), 8192);
	active->first_data = active->sectors;
	active->pages = calloc((active->sectors + PAGE - 1) / PAGE, sizeof(*active->pages));
	MKFS_PARM cfg = {
	        .fmt = FM_SFD | FM_FAT, .n_fat = 2, .n_root = 1024,
	        .au_size = active->sectors > 128000 ? 2048 : active->sectors > 60000 ? 1024 : 512};
	strcpy(path, root);
	bool ok = active->pages && f_mkfs("", &cfg, work, sizeof(work)) == FR_OK &&
	          f_mount(&fs, "", 1) == FR_OK && fs.fs_type == FS_FAT16 &&
	          f_setlabel(root + 1) == FR_OK;
	f_mount(NULL, "", 0);
	next_cluster = 2;
	struct folder top = {.entries = 1}; /* the label */
	ok = ok && export_tree(&top, 0) && finish_fat(st.f_bfree * st.f_bsize > RESERVE ? st.f_bfree * st.f_bsize - RESERVE : 0) &&
	          locate(&active->files, &active->locations, &active->location_count);
	if (!ok) {
		printf("usb: export %s %s at %s\n", root, stopped ? "stopped" : "failed", path);
		release(active);
		return;
	}
	active->first_data = fs.database;
	active->cluster = fs.csize;
	memcpy(active->boot, cached(0)->bytes, SECTOR);
	disk->ctx = active;
	disk->sectors = active->sectors;
	disk->writable = active->claimed;
	disk->transfer = transfer;
	disk->sync = sync_volume;
	disk->dirty = is_dirty;
	disk->release = release;
}
