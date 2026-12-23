/* SPDX-License-Identifier: MIT */
/* A sparse FAT16 disk per mounted sieffs volume. Unchanged data comes
 * straight from the original files. Large writes spill to the same volume.
 * One worker switches the FatFs drive between LUNs at mount boundaries. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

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
#define RAM_SECTORS 4096
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define TREE_BYTES  (RAM_SECTORS * SECTOR)

struct block {
	uint8_t *bytes;
	uint32_t slot; /* 1-based sector in the temporary file, zero if absent */
};

struct extent {
	struct extent *next;
	uint32_t first, count, offset;
};

struct entry {
	struct entry *next, *chain;
	struct extent *runs;
	uint32_t size, hash;
	bool directory, staged;
	char path[];
};

/* A phone can hold over 10,000 files, each looked up several times in a sync. */
struct tree {
	struct entry *first;
	struct entry *buckets[1024];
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
	uint32_t sectors, first_data, slots, spilled;
	size_t tree_left;
	int fd;
	char scratch[40];
	bool claimed, dirty, failed;
	uint8_t boot[SECTOR];
};

static struct volume *active;
static unsigned resident;
static FATFS fs;
static FIL file;
static FILINFO info;
static struct tree incoming;
static char path[PATH_SIZE];
static uint8_t work[4096];
static bool (*idle)(void *);
static void *idle_arg;
static bool stopped;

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
	return b->bytes || b->slot ? b : NULL;
}

static void drop(struct volume *v, struct block *b) {
	if (b->bytes) {
		free(b->bytes);
		resident--;
	} else if (b->slot)
		v->spilled--;
	*b = (struct block){0};
}

static void discard_scratch(struct volume *v) {
	if (v->fd >= 0) {
		close(v->fd);
		unlink(v->scratch);
		v->fd = -1;
		v->slots = 0;
	}
}

static bool store(struct block *b, const uint8_t *src, uint32_t sector) {
	/* Keep the boot record, FATs and root directly addressable during import. */
	if (!b->bytes && !b->slot && (sector < active->first_data || resident < RAM_SECTORS)) {
		b->bytes = malloc(SECTOR);
		if (!b->bytes)
			return false;
		resident++;
	}
	if (b->bytes) {
		memcpy(b->bytes, src, SECTOR);
		return true;
	}
	if (active->fd < 0) {
		if (!active->claimed)
			return false;
		snprintf(active->scratch, sizeof(active->scratch), "%s/.fw89-%lx.usb", active->root,
		        (unsigned long)active);
		active->fd = open(active->scratch, O_RDWR | O_CREAT | O_EXCL, 0600);
		if (active->fd < 0)
			return false;
	}
	if (!b->slot) {
		b->slot = ++active->slots;
		active->spilled++;
	}
	off_t pos = (b->slot - 1) * SECTOR;
	return lseek(active->fd, pos, SEEK_SET) == pos && write(active->fd, src, SECTOR) == SECTOR;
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
		if (block->slot) {
			off_t pos = (block->slot - 1) * SECTOR;
			return lseek(active->fd, pos, SEEK_SET) == pos &&
			       read(active->fd, data, SECTOR) == SECTOR;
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
	int fd = open(e->path, O_RDONLY);
	if (fd < 0)
		return false;
	int n = e->size - offset < SECTOR ? e->size - offset : SECTOR;
	bool ok = lseek(fd, offset, SEEK_SET) == (off_t)offset && read(fd, data, n) == n;
	close(fd);
	return ok;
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

DRESULT disk_write(BYTE drive, const BYTE *src, LBA_t sector, UINT count) {
	if (disk_status(drive) || sector >= active->sectors || count > active->sectors - sector)
		return RES_PARERR;
	while (count--) {
		struct block **page = &active->pages[sector / PAGE];
		if (!*page && !(*page = calloc(PAGE, sizeof(struct block))))
			return RES_ERROR;
		if (!store(&(*page)[sector % PAGE], src, sector))
			return RES_ERROR;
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
	active->failed = disk_write(0, data, lba, count) != RES_OK;
	return !active->failed;
}

static void free_entries(struct tree *tree) {
	struct entry *e = tree->first;
	while (e) {
		struct entry *next = e->next;
		while (e->runs) {
			struct extent *r = e->runs;
			e->runs = r->next;
			free(r);
		}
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

static bool short_entry(struct folder *f, const char name[11], bool dir, uint32_t cluster, uint32_t size) {
	uint8_t *p = next_entry(f);
	if (!p)
		return false;
	memcpy(p, name, 11);
	p[11] = dir ? AM_DIR : AM_ARC;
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

static bool named_entry(struct folder *f, const uint16_t *name, unsigned length, bool dir,
                        uint32_t cluster, uint32_t size) {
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
	return short_entry(f, alias, dir, cluster, size);
}

static bool export_tree(struct folder *folder, unsigned depth) {
	static uint16_t name[FF_MAX_LFN];
	if (depth > MAX_DEPTH)
		return false;
	DIR *dir = opendir(path);
	if (!dir)
		return false;
	size_t end = strlen(path);
	bool ok = true;
	struct dirent *de;
	for (;;) {
		if (!idle(idle_arg)) {
			stopped = true;
			ok = false;
			break;
		}
		errno = 0;
		de = readdir(dir);
		if (!de) {
			ok = !errno || errno == ENOENT;
			break;
		}
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		struct stat st;
		unsigned length = is_short_name(de->d_name) ? 0 : long_name(de->d_name, name);
		if (!length || !append(end, de->d_name)) {
			printf("usb: cannot represent %s/%s\n", path, de->d_name);
			continue;
		}
		if (stat(path, &st) < 0) {
			/* Stock directories can list stale records that no longer
			 * resolve. Never include these in the deletion set. */
			if (errno == ENOENT) {
				printf("usb: missing %s\n", path);
				path[end] = 0;
				continue;
			}
			ok = false;
			break;
		}
		if (lookup(&active->files, path)) {
			printf("usb: cannot represent %s\n", path);
			path[end] = 0;
			continue;
		}
		bool isdir = S_ISDIR(st.st_mode);
		uint32_t size = isdir ? 0 : st.st_size, cluster = 0;
		struct entry *e = add(&active->files, isdir, size);
		ok = e != NULL;
		if (isdir) {
			struct folder child = {0};
			ok = ok && grow(&child) &&
			     named_entry(folder, name, length, true, child.first, 0) &&
			     short_entry(&child, ".          ", true, child.first, 0) &&
			     short_entry(&child, "..         ", true, folder->first, 0) &&
			     export_tree(&child, depth + 1);
		} else {
			uint32_t bytes = fs.csize * SECTOR;
			if (ok && size)
				ok = allocate(size / bytes + !!(size % bytes), &cluster) &&
				     extent(e, cluster, (size + SECTOR - 1) / SECTOR, 0);
			ok = ok && named_entry(folder, name, length, false, cluster, size);
		}
		if (!ok)
			break;
		path[end] = 0;
	}
	closedir(dir);
	return ok;
}

/* Reject cycles, shared clusters and chains inconsistent with the length.
 * Validate directories before asking FatFs to iterate them. */
static bool map_chain(struct entry *e, uint32_t cluster, uint8_t *used) {
	uint32_t remaining = (e->size + SECTOR - 1) / SECTOR;
	uint32_t offset = 0;
	if (!e->directory && !e->size)
		return !cluster;
	while (cluster >= 2 && cluster < fs.n_fatent && !used[cluster]) {
		used[cluster] = 1;
		if (!e->directory) {
			uint32_t n = remaining < fs.csize ? remaining : fs.csize;
			if (!n || !extent(e, cluster, n, offset))
				return false;
			remaining -= n;
			offset += n;
		}
		struct block *block = cached(fs.fatbase + cluster / 256);
		if (!block || !block->bytes)
			return false;
		uint8_t *fat = block->bytes + 2 * (cluster % 256);
		cluster = fat[0] | (fat[1] << 8);
		if (cluster >= 0xfff8)
			return e->directory || !remaining;
	}
	return false;
}

/* The first cluster of the file f_readdir() just gave. Opening each file to learn it searches its
 * directory again, too slow for thousands of them. The entry is right before the directory's
 * position, except across sectors. */
static bool first_cluster(const FAT_DIR *dir, uint32_t *cluster) {
	unsigned next = dir->dptr % SECTOR;
	if (next && dir->sect && fs.winsect == dir->sect) {
		const uint8_t *e = fs.win + next - 32;
		uint32_t size = e[28] | e[29] << 8 | e[30] << 16 | (uint32_t)e[31] << 24;
		if (e[11] == info.fattrib && size == info.fsize) {
			*cluster = e[26] | e[27] << 8;
			return true;
		}
	}
	if (f_open(&file, relative(path), FA_READ) != FR_OK)
		return false;
	*cluster = file.obj.sclust;
	return f_close(&file) == FR_OK;
}

static bool scan(struct tree *tree, uint8_t *used, unsigned depth) {
	FAT_DIR dir;
	if (depth > MAX_DEPTH || f_opendir(&dir, relative(path)) != FR_OK)
		return false;
	size_t end = strlen(path);
	bool ok = true;
	while (ok) {
		if (f_readdir(&dir, &info) != FR_OK) {
			ok = false;
			break;
		}
		if (!info.fname[0])
			break;
		if (!append(end, info.fname) || lookup(tree, path) ||
		        info.fsize > active->sectors * SECTOR) {
			ok = false;
			break;
		}
		bool isdir = info.fattrib & AM_DIR;
		struct entry *e = add(tree, isdir, info.fsize);
		struct entry *old = lookup(&active->files, path);
		if (!e || (old && old->directory != isdir))
			ok = false;
		else if (isdir) {
			FAT_DIR child;
			ok = f_opendir(&child, relative(path)) == FR_OK;
			if (ok) {
				ok = map_chain(e, child.obj.sclust, used);
				f_closedir(&child);
				ok = ok && scan(tree, used, depth + 1);
			}
		} else {
			uint32_t cluster;
			ok = first_cluster(&dir, &cluster) && map_chain(e, cluster, used);
		}
		path[end] = 0;
	}
	f_closedir(&dir);
	return ok;
}

static bool unchanged(struct entry *e, struct entry *old) {
	if (!old || old->size != e->size)
		return false;
	for (struct extent *r = e->runs; r; r = r->next) {
		for (unsigned i = 0; i < r->count; ++i) {
			uint32_t sector = r->first + i;
			if (cached(sector))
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

static void temporary(char *out, struct entry *e, char suffix) {
	snprintf(out, 40, "%s/.fw89-%lx.%c", active->root, (unsigned long)e, suffix);
}

/* Stage all changed data before touching an original: a rename or moved
 * chain can still be reading the old file through read_sector(). */
static bool stage(struct entry *e) {
	char temp[40];
	temporary(temp, e, 't');
	int fd = open(temp, O_CREAT | O_EXCL | O_WRONLY, 0666);
	if (fd < 0)
		return false;
	e->staged = true;
	bool ok = f_open(&file, relative(e->path), FA_READ) == FR_OK;
	if (ok) {
		for (uint32_t left = e->size; left;) {
			unsigned n = left < sizeof(work) ? left : sizeof(work), got;
			if (f_read(&file, work, n, &got) != FR_OK || got != n ||
			        write(fd, work, n) != (ssize_t)n) {
				ok = false;
				break;
			}
			left -= n;
		}
		f_close(&file);
	}
	if (ok && fsync(fd) < 0)
		ok = false;
	return close(fd) == 0 && ok;
}

/* A name of which only the case changed: renamed where it is. Children precede parents in the list,
 * so an entry's parents still have their old names. */
static bool rename_cases(struct tree *tree) {
	for (struct entry *e = tree->first; e; e = e->next) {
		struct entry *old = lookup(&active->files, e->path);
		const char *name = strrchr(e->path, '/');
		if (!old || !strcmp(strrchr(old->path, '/'), name))
			continue;
		size_t end = strrchr(old->path, '/') - old->path;
		if (end + strlen(name) >= sizeof(path))
			return false;
		memcpy(path, old->path, end);
		strcpy(path + end, name);
		if (rename(old->path, path) < 0)
			return false;
	}
	return true;
}

static bool install(struct tree *tree) {
	for (struct entry *e = tree->first; e; e = e->next) {
		struct entry *old = lookup(&active->files, e->path);
		if (!e->directory && !unchanged(e, old) && !stage(e))
			return false;
	}
	if (!rename_cases(tree))
		return false;
	/* Children precede parents in the list. Make the full path for each. */
	for (struct entry *e = tree->first; e; e = e->next) {
		if (!e->directory || lookup(&active->files, e->path))
			continue;
		strcpy(path, e->path);
		for (char *p = path + strlen(active->root) + 1;; p++) {
			if (*p && *p != '/')
				continue;
			char c = *p;
			*p = 0;
			if (mkdir(path, 0777) < 0 && errno != EEXIST)
				return false;
			if (!c)
				break;
			*p = c;
		}
	}
	for (struct entry *e = tree->first; e; e = e->next) {
		if (!e->staged)
			continue;
		char temp[40], backup[40];
		temporary(temp, e, 't');
		temporary(backup, e, 'b');
		bool replace = lookup(&active->files, e->path) != NULL;
		if (replace && rename(e->path, backup) < 0)
			return false;
		if (rename(temp, e->path) < 0) {
			if (replace)
				rename(backup, e->path);
			return false;
		}
		e->staged = false;
		if (replace && unlink(backup) < 0)
			return false;
	}
	for (struct entry *e = active->files.first; e; e = e->next) {
		if (!lookup(tree, e->path) && (e->directory ? rmdir(e->path) : unlink(e->path)) < 0)
			return false;
	}
	return true;
}

static bool sync_volume(void *ctx) {
	active = ctx;
	if (!active->dirty)
		return true;
	uint8_t *boot = cached(0)->bytes;
	if (active->failed || memcmp(boot, active->boot, 36) || boot[510] != 0x55 || boot[511] != 0xaa)
		return false;
	strcpy(path, active->root);
	bool ok = f_mount(&fs, "", 1) == FR_OK && fs.fs_type == FS_FAT16;
	uint8_t *used = ok ? calloc(fs.n_fatent, 1) : NULL;
	struct location *locations = NULL;
	unsigned count = 0;
	active->tree_left = TREE_BYTES;
	ok = used && scan(&incoming, used, 0) &&
	     locate(&incoming, &locations, &count) && install(&incoming);
	free(used);
	f_mount(NULL, "", 0);
	for (struct entry *e = incoming.first; e; e = e->next) {
		if (e->staged) {
			char tmp[40];
			temporary(tmp, e, 't');
			unlink(tmp);
		}
		if (ok) {
			for (struct extent *r = e->runs; r; r = r->next) {
				for (unsigned i = 0; i < r->count; ++i) {
					unsigned s = r->first + i;
					if (cached(s))
						drop(active, cached(s));
				}
			}
		}
	}
	if (ok) {
		if (!active->spilled)
			discard_scratch(active);
		free_entries(&active->files);
		active->files = incoming;
		incoming = (struct tree){0};
		free(active->locations);
		active->locations = locations;
		active->location_count = count;
		active->dirty = false;
	} else {
		free(locations);
		free_entries(&incoming);
	}
	return ok;
}

static void release(void *ctx) {
	struct volume *v = ctx;
	discard_scratch(v);
	if (v->claimed)
		usb_volume_claim(v->root, false);
	free_entries(&v->files);
	free(v->locations);
	for (unsigned i = 0; v->pages && i < (v->sectors + PAGE - 1) / PAGE; i++) {
		if (v->pages[i]) {
			for (unsigned j = 0; j < PAGE; j++)
				drop(v, &v->pages[i][j]);
			free(v->pages[i]);
		}
	}
	free(v->pages);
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
	active->fd = -1;
	/* A log append or an index update can still be closing at plug-in. */
	int ret;
	for (unsigned attempt = 0;; attempt++) {
		ret = usb_volume_claim(root, true);
		if (ret != -EBUSY || attempt == 20)
			break;
		nanosleep(&(struct timespec){.tv_nsec = 25000000}, NULL);
	}
	active->claimed = ret == 0;
	if (ret)
		printf("usb: %s read-only: claim %d\n", root, ret);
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
	ok = ok && export_tree(&top, 0) && finish_fat(st.f_bfree * st.f_bsize) &&
	          locate(&active->files, &active->locations, &active->location_count);
	if (!ok) {
		printf("usb: export %s %s at %s\n", root, stopped ? "stopped" : "failed", path);
		release(active);
		return;
	}
	active->first_data = fs.database;
	memcpy(active->boot, cached(0)->bytes, SECTOR);
	disk->ctx = active;
	disk->sectors = active->sectors;
	disk->writable = active->claimed;
	disk->transfer = transfer;
	disk->sync = sync_volume;
	disk->release = release;
}
