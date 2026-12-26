/* SPDX-License-Identifier: MIT */
#define VOLUME_IMPL
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <platform/usb.h>
#include "fw89_usb_snapshot.h"
#include "sieffs_internal.h"
#include "volume.h"

#define BLOCK  0x20000u
#define BLOCKS 64u
#define SLOTS  65536u
#define ROOT   5 /* strlen("/data") */
#define FILES  40

bool phone;

static uint8_t flash_bytes[BLOCK * BLOCKS];
static uint32_t keys[SLOTS], vals[SLOTS];
static uint8_t after_cut[sizeof(flash_bytes)];
static unsigned cut_at; /* the power goes before this operation from now, 0 for never */
static bool was_cut;
static sieffs_block_t blocks[BLOCKS];
static sieffs_volume_t vol;
static struct usb_snapshot snapshot;
static bool claimed;
static unsigned writers;

static struct handle {
	bool used, dir;
	uint8_t *piece;
	int flags;
	uint32_t epoch;
	struct usb_record *usb;
	sieffs_file_t file;
	sieffs_dir_t folder;
	char path[300];
	struct dirent entry;
} handles[FILES];

static int fl_read(sieffs_flash_t *f, uint32_t off, void *buf, uint32_t len) {
	(void)f;
	memcpy(buf, flash_bytes + off, len);
	return 0;
}

static void operation(void) {
	if (cut_at && !--cut_at) {
		memcpy(after_cut, flash_bytes, sizeof(flash_bytes));
		was_cut = true;
	}
}

static int fl_program(sieffs_flash_t *f, uint32_t off, const void *buf, uint32_t len) {
	(void)f;
	operation();
	for (uint32_t i = 0; i < len; i++)
		flash_bytes[off + i] &= ((const uint8_t *)buf)[i];
	return 0;
}

static int fl_erase(sieffs_flash_t *f, uint32_t block) {
	(void)f;
	operation();
	memset(flash_bytes + block * BLOCK, 0xff, BLOCK);
	return 0;
}

static sieffs_flash_t flash = {.read = fl_read, .program = fl_program, .erase = fl_erase,
        .block_size = BLOCK, .nblocks = BLOCKS};

static void mount(bool fresh) {
	static uint8_t *scratch;
	if (fresh)
		memset(flash_bytes, 0xff, sizeof(flash_bytes));
	if (!scratch)
		scratch = malloc(sieffs_scratch_size());
	sieffs_config_t cfg = {.layout = SIEFFS_LAYOUT_SGOLD2, .name = "FFS_0", .chunk_size = 2048,
	        .index = {keys, vals, SLOTS}, .blocks = blocks, .scratch = scratch,
	        .scratch_size = sieffs_scratch_size(), .id_limit = 0xfffa};
	assert(!writers && !claimed);
	if (!fresh && vol.flash)
		assert(!sieffs_unmount(&vol));
	assert(!sieffs_mount(&vol, &flash, &cfg));
	if (fresh)
		assert(!sieffs_format(&vol));
	assert(!vol.readonly);
}

void volume_mount(bool fresh) {
	mount(fresh);
	assert(!vol.repairs && !vol.mended);
}

void volume_cut(unsigned operations) {
	cut_at = operations;
	was_cut = false;
}

/* The volume as it is found after the cut. False if there were not as many operations. */
bool volume_after_cut(void) {
	cut_at = 0;
	if (!was_cut)
		return false;
	assert(!writers && !claimed && !sieffs_unmount(&vol));
	memcpy(flash_bytes, after_cut, sizeof(flash_bytes));
	memset(&vol, 0, sizeof(vol));
	mount(false);
	return true;
}

static int fail(int r) {
	static const int codes[] = {[0] = 0, [1] = EIO, [2] = EINVAL, [3] = ENOENT, [4] = EEXIST,
	        [5] = ENOTDIR, [6] = EISDIR, [7] = ENOTEMPTY, [8] = ENOSPC, [9] = EROFS,
	        [10] = ENAMETOOLONG, [11] = ENOMEM, [12] = ENOMEM, [13] = EFBIG, [14] = EBUSY, [15] = EACCES};
	if (r >= 0)
		return r;
	errno = codes[-r];
	return -1;
}

static const char *inside(const char *name) {
	assert(!strncmp(name, "/data", ROOT));
	return name[ROOT] ? name + ROOT : "/";
}

static bool shared(void) {
	return claimed && phone;
}

static struct handle *take(int *fd) {
	for (*fd = 0; handles[*fd].used; ++*fd)
		assert(*fd < FILES - 1);
	handles[*fd] = (struct handle){.used = true};
	return &handles[*fd];
}

int vol_open(const char *name, int flags, ...) {
	int fd, r, mode = (flags & O_ACCMODE) == O_WRONLY ? SIEFFS_O_WRONLY :
	        (flags & O_ACCMODE) == O_RDWR ? SIEFFS_O_RDWR : SIEFFS_O_RDONLY;
	struct handle *h = take(&fd);
	mode |= (flags & O_CREAT ? SIEFFS_O_CREAT : 0) | (flags & O_EXCL ? SIEFFS_O_EXCL : 0) |
	        (flags & O_TRUNC ? SIEFFS_O_TRUNC : 0);
	h->flags = flags;
	if ((flags & O_ACCMODE) != O_RDONLY)
		h->piece = malloc(sieffs_piece_size(vol.chunk_size));
	name = inside(name);
	if (h->piece && shared())
		r = usb_snapshot_open(&snapshot, name, mode, h->piece, &h->file, &h->usb);
	else
		r = sieffs_open(&vol, !h->piece && claimed && !phone ? usb_snapshot_source(&snapshot, name) : name,
		                mode, h->piece, &h->file);
	h->epoch = snapshot.epoch;
	if (r) {
		free(h->piece);
		h->used = false;
		return fail(r);
	}
	writers += h->piece != NULL;
	if (flags & O_APPEND)
		h->file.pos = h->file.size;
	return fd;
}

int vol_close(int fd) {
	struct handle *h = &handles[fd];
	assert(h->used && !h->dir);
	int r = sieffs_close(&h->file);
	if (h->usb)
		usb_snapshot_close(&snapshot, h->usb);
	writers -= h->piece != NULL;
	free(h->piece);
	h->used = false;
	return fail(r);
}

ssize_t vol_read(int fd, void *p, size_t n) {
	struct handle *h = &handles[fd];
	if (!h->piece && claimed && !phone && h->epoch != snapshot.epoch) {
		errno = ESTALE;
		return -1;
	}
	return fail(sieffs_read(&h->file, p, n));
}

ssize_t vol_write(int fd, const void *p, size_t n) {
	struct handle *h = &handles[fd];
	if (h->flags & O_APPEND)
		h->file.pos = h->file.size;
	int r = n && shared() && h->usb ? usb_snapshot_write(&snapshot, h->usb, h->file.pos) : 0;
	return fail(r ? r : sieffs_write(&h->file, p, n));
}

off_t vol_lseek(int fd, off_t pos, int whence) {
	return fail(sieffs_seek(&handles[fd].file, pos, whence));
}

int vol_ftruncate(int fd, off_t size) {
	struct handle *h = &handles[fd];
	int r = shared() && h->usb ? usb_snapshot_truncate(&snapshot, h->usb, size) : 0;
	return fail(r ? r : sieffs_truncate(&h->file, size));
}

int vol_fsync(int fd) {
	return fail(sieffs_flush(&handles[fd].file));
}

int vol_fstat(int fd, struct stat *st) {
	st->st_size = handles[fd].file.size;
	return 0;
}

int vol_stat(const char *name, struct stat *st) {
	sieffs_stat_t s;
	int r = sieffs_stat(&vol, inside(name), &s);
	st->st_size = s.size;
	st->st_mode = !r && s.attributes & SIEFFS_ATTR_DIR ? S_IFDIR : S_IFREG;
	return fail(r);
}

/* The phone's chmod(), and what it finds. */
void volume_protect(const char *name, bool on) {
	sieffs_stat_t s;
	assert(!sieffs_stat(&vol, inside(name), &s));
	s.attributes = (s.attributes & ~SIEFFS_ATTR_READONLY) | (on ? SIEFFS_ATTR_READONLY : 0);
	assert(!sieffs_set_attr(&vol, inside(name), s.attributes));
}

bool volume_protected(const char *name) {
	sieffs_stat_t s;
	assert(!sieffs_stat(&vol, inside(name), &s));
	return s.attributes & SIEFFS_ATTR_READONLY;
}

int vol_access(const char *name, int mode) {
	struct stat st;
	(void)mode;
	return vol_stat(name, &st);
}

int vol_rename(const char *from, const char *to) {
	from = inside(from);
	to = inside(to);
	return fail(shared() ? usb_snapshot_rename(&snapshot, from, to) : sieffs_rename(&vol, from, to));
}

int vol_unlink(const char *name) {
	name = inside(name);
	return fail(shared() ? usb_snapshot_unlink(&snapshot, name) : sieffs_unlink(&vol, name));
}

int vol_mkdir(const char *name, mode_t mode) {
	(void)mode;
	name = inside(name);
	return fail(shared() ? usb_snapshot_mkdir(&snapshot, name) : sieffs_mkdir(&vol, name));
}

int vol_rmdir(const char *name) {
	name = inside(name);
	return fail(shared() ? usb_snapshot_rmdir(&snapshot, name) : sieffs_rmdir(&vol, name));
}

int vol_statfs(const char *name, struct statfs *st) {
	uint32_t total, room;
	(void)name;
	sieffs_statvfs(&vol, &total, &room);
	st->f_bsize = 1024;
	st->f_blocks = total / 1024;
	st->f_bfree = room / 1024;
	return 0;
}

DIR *vol_opendir(const char *name) {
	int fd;
	struct handle *h = take(&fd);
	name = inside(name);
	int r = sieffs_opendir(&vol, name, &h->folder);
	if (r) {
		h->used = false;
		fail(r);
		return NULL;
	}
	h->dir = true;
	strcpy(h->path, name);
	return (DIR *)h;
}

int vol_dirfd(DIR *dir) {
	return (int)((struct handle *)dir - handles);
}

int vol_closedir(DIR *dir) {
	struct handle *h = (struct handle *)dir;
	assert(h->used && h->dir);
	sieffs_closedir(&h->folder);
	h->used = false;
	return 0;
}

struct dirent *vol_readdir(DIR *dir) {
	struct handle *h = (struct handle *)dir;
	sieffs_dirent_t e;
	int r;
	do {
		r = sieffs_readdir(&h->folder, &e);
	} while (r > 0 && shared() && !h->path[1] && usb_snapshot_hidden(e.name));
	if (r <= 0)
		return NULL;
	h->entry.d_type = e.is_dir ? DT_DIR : DT_REG;
	snprintf(h->entry.d_name, sizeof(h->entry.d_name), "%.255s", e.name);
	return &h->entry;
}

int usb_volume_entry(int fd, struct dirent *entry, uint32_t *size, bool *is_protected) {
	struct handle *h = &handles[fd];
	sieffs_dirent_t e;
	char path[900];
	int r;
	assert(!phone);
	do {
		r = sieffs_readdir(&h->folder, &e);
		if (r > 0)
			snprintf(path, sizeof(path), "%s/%s", h->path[1] ? h->path : "", e.name);
	} while (r > 0 && claimed && !usb_snapshot_entry(&snapshot, path, &e.is_dir, &e.size, &e.attributes));
	if (r <= 0)
		return fail(r) ? -errno : 0;
	entry->d_type = e.is_dir ? DT_DIR : DT_REG;
	snprintf(entry->d_name, sizeof(entry->d_name), "%.255s", e.name);
	*size = e.size;
	*is_protected = e.attributes & SIEFFS_ATTR_READONLY;
	return 1;
}

int usb_volume_claim(const char *mount, bool claim) {
	assert(!strcmp(mount, "/data") && claimed != claim && !phone);
	if (claim && writers)
		return -EBUSY;
	if (claim)
		usb_snapshot_begin(&snapshot, &vol);
	while (!claim && usb_snapshot_end(&snapshot))
		;
	claimed = claim;
	return 0;
}

int usb_volume_apply(const char *mount, enum usb_change change, unsigned flags, const char *from, const char *path) {
	int r;
	assert(!strcmp(mount, "/data") && claimed && !phone);
	path = inside(path);
	from = from ? inside(from) : NULL;
	switch (change) {
		case USB_PUT:
		case USB_PUT_PHONE_WINS:
			r = usb_snapshot_put(&snapshot, from, path, change == USB_PUT_PHONE_WINS, flags);
			break;
		case USB_RECASE:
			r = usb_snapshot_recase(&snapshot, from, path);
			break;
		case USB_MARK:
			r = usb_snapshot_mark(&snapshot, path, flags);
			break;
		case USB_MAKE_DIR:
			r = usb_snapshot_make_dir(&snapshot, path);
			break;
		default:
			r = usb_snapshot_remove(&snapshot, path, change == USB_REMOVE_DIR);
	}
	return fail(r) < 0 ? -errno : r;
}
