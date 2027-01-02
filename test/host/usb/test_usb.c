/* SPDX-License-Identifier: MIT */
/* Test the sparse disk with a second FAT mount acting as the host. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <platform/usb.h>
#include <usb/device.h>
#include "usb_disk.h"
#define DIR FAT_DIR
#include <ff.h>
#undef DIR

static bool busy, owned;
static uint8_t command[31], status[13], data[512];
static unsigned received, blocks = 45056, polls, poll_limit = -1u;
static unsigned refusals; /* one write in this many is refused */
static unsigned any(unsigned n);
static uint64_t quota; /* bytes the volume holds, 0 for any */
static bool refuse_deletes;

static uint64_t used(const char *name) {
	uint64_t n = 0;
	DIR *d = opendir(name);
	struct dirent *e;
	assert(d);
	while ((e = readdir(d))) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || fstatat(dirfd(d), e->d_name, &st, 0))
			continue;
		char sub[300];
		snprintf(sub, sizeof(sub), "%s/%s", name, e->d_name);
		n += S_ISDIR(st.st_mode) ? used(sub) : (uint64_t)st.st_size;
	}
	closedir(d);
	return n;
}

int __wrap_statfs(const char *name, struct statfs *st) {
	(void)name;
	st->f_bsize = 1024;
	st->f_blocks = blocks;
	st->f_bfree = blocks / 2;
	if (quota) {
		uint64_t n = used("data");
		st->f_bfree = n < quota ? (quota - n) / 1024 : 0;
	}
	return 0;
}

/* Refused as a write is: the file system still had some of the data. */
int __wrap_fsync(int fd) {
	(void)fd;
	if (!refusals || any(refusals))
		return 0;
	errno = ENOSPC;
	return -1;
}

ssize_t __real_write(int fd, const void *p, size_t n);
ssize_t __wrap_write(int fd, const void *p, size_t n) {
	struct stat st;
	if (refusals && !any(refusals)) {
		errno = ENOSPC;
		return -1;
	}
	assert(!fstat(fd, &st));
	if (quota && lseek(fd, 0, SEEK_CUR) >= st.st_size && used("data") + n > quota) {
		errno = ENOSPC;
		return -1;
	}
	return __real_write(fd, p, n);
}

/* As sieffs: no new name over one that differs only in case, but a file can change its own. */
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	char dir[256];
	const char *base = strrchr(to, '/') + 1;
	snprintf(dir, sizeof(dir), "%.*s", (int)(base - to), to);
	struct dirent *e;
	bool taken = false;
	DIR *d = opendir(dir);
	assert(d);
	while ((e = readdir(d)))
		taken |= !strcasecmp(e->d_name, base);
	closedir(d);
	if (taken && strcasecmp(from, to)) {
		errno = EEXIST;
		return -1;
	}
	return __real_rename(from, to);
}

int usb_volume_claim(const char *name, bool claim) {
	assert(strcmp(name, "data") == 0);
	if (claim && busy)
		return -EBUSY;
	assert(owned != claim);
	owned = claim;
	return 0;
}

static struct {
	int fd;
	DIR *dir;
} folders[40];

static void forget_folders(void) {
	for (unsigned i = 0; i < 40; i++) {
		if (folders[i].dir)
			closedir(folders[i].dir);
		folders[i].dir = NULL;
	}
}

int usb_volume_entry(int fd, struct dirent *entry, uint32_t *size, bool *is_protected) {
	struct stat st;
	*is_protected = false;
	unsigned i = 0;
	while (i < 40 && (!folders[i].dir || folders[i].fd != fd))
		i++;
	if (i == 40) {
		for (i = 0; folders[i].dir; i++)
			assert(i < 39);
		folders[i].fd = fd;
		folders[i].dir = fdopendir(dup(fd));
		assert(folders[i].dir);
	}
	struct dirent *de;
	do {
		de = readdir(folders[i].dir);
	} while (de && (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")));
	if (!de) {
		closedir(folders[i].dir);
		folders[i].dir = NULL;
		return 0;
	}
	*entry = *de;
	if (fstatat(fd, de->d_name, &st, 0) < 0)
		entry->d_type = DT_UNKNOWN;
	else
		*size = st.st_size;
	return 1;
}

static int refused(int r) {
	return r < 0 ? -errno : 0;
}

/* Without the phone's part, which test_usb_both.c has. */
int usb_volume_apply(const char *mount, enum usb_change change, unsigned flags, const char *from, const char *name) {
	assert(!(flags & (USB_PROTECTED | USB_UNPROTECTED)));
	char path[300];
	assert(owned && !strcmp(mount, "data"));
	if (refuse_deletes && change == USB_REMOVE &&
	        (!strcmp(name, "data/removed/child") || !strcmp(name, "data/swap-file") ||
	         !strcmp(name, "data/swap-folder/child")))
		return -EIO;
	snprintf(path, sizeof(path), "%s", name);
	for (char *p = strchr(path, '/') + 1; (change == USB_MAKE_DIR || change == USB_PUT_PHONE_WINS) && (p = strchr(p, '/')); p++) {
		*p = 0;
		if (mkdir(path, 0777) < 0 && errno != EEXIST)
			return -errno;
		*p = '/';
	}
	switch (change) {
		case USB_MAKE_DIR:
			return mkdir(name, 0777) < 0 && errno != EEXIST ? -errno : 0;
		case USB_RECASE:
			return refused(rename(from, name));
		case USB_REMOVE:
			return unlink(name) < 0 && errno != ENOENT ? -errno : 0;
		case USB_REMOVE_DIR:
			return rmdir(name) < 0 && errno != ENOENT ? -errno : 0;
		default:
			if (unlink(name) < 0 && errno != ENOENT)
				return -errno;
			return refused(rename(from, name));
	}
}

int usb_command(void *p, unsigned capacity) {
	assert(capacity == sizeof(command));
	memcpy(p, command, capacity);
	return capacity;
}

void usb_stall(void) {
	abort();
}

bool usb_send(const void *p, unsigned n) {
	if (n == sizeof(status))
		memcpy(status, p, n);
	else {
		assert(n <= sizeof(data));
		memcpy(data, p, n);
	}
	return true;
}

bool usb_receive(void *p, unsigned n) {
	assert(n == sizeof(data));
	memcpy(p, data, n);
	received += n;
	return true;
}

static bool request(struct usb_disk *disk, unsigned opcode, bool in, unsigned n) {
	memcpy(command, "USBCabcd", 8);
	command[8] = n;
	command[9] = n >> 8;
	command[12] = in ? 128 : 0;
	command[14] = 10;
	command[15] = opcode;
	command[23] = n == 512;
	assert(usb_msc_poll(disk, 1));
	assert(memcmp(status, "USBSabcd", 8) == 0);
	return status[12] == 0;
}

static void put(const char *name, const char *contents) {
	FILE *f = fopen(name, "wb");
	assert(f && fputs(contents, f) >= 0 && !fclose(f));
}

static void check(const char *name, const char *contents) {
	char buf[128] = {0};
	FILE *f = fopen(name, "rb");
	assert(f && fread(buf, 1, sizeof(buf), f) == strlen(contents) && !fclose(f));
	assert(!strcmp(buf, contents));
}

/* The PC's requests while the files are listed: only the identity is answered. */
static bool poll(void *arg) {
	struct usb_disk *disk = arg;
	if (++polls > poll_limit)
		return false;
	disk->opening = true;
	command[19] = 36;
	assert(request(disk, 0x12, true, 36) && !memcmp(data + 16, "data", 4));
	command[19] = 0;
	assert(!request(disk, 0, false, 0));
	command[19] = 18;
	assert(request(disk, 3, true, 18) && data[2] == 2 && data[12] == 4 && data[13] == 1);
	command[19] = 0;
	disk->opening = false;
	return true;
}

/* More files than clusters on a disk of the volume's own size. */
static void many_files(void) {
	char name[32];
	assert(!mkdir("data", 0700) && !mkdir("data/many", 0700));
	for (unsigned i = 0; i < 9000; i++) {
		snprintf(name, sizeof(name), "data/many/a long name %u", i);
		put(name, "x");
	}
	blocks = 4096;
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	assert(owned && disk.sectors == 16384);
	FATFS host, *fs = &host;
	DWORD free;
	assert(f_mount(&host, "", 1) == FR_OK && f_getfree("", &free, &fs) == FR_OK);
	assert(free * host.csize <= blocks / 2 * 2 && f_mount(NULL, "", 0) == FR_OK);
	disk.release(disk.ctx);
	/* Unplugged while the files are listed. */
	disk = (struct usb_disk){.label = "data"};
	poll_limit = polls + 100;
	usb_files_open(&disk, "data", poll, &disk);
	assert(!disk.sectors && !owned && polls == poll_limit + 1);
	forget_folders();
	poll_limit = -1u;
	for (unsigned i = 0; i < 9000; i++) {
		snprintf(name, sizeof(name), "data/many/a long name %u", i);
		assert(!unlink(name));
	}
	assert(!rmdir("data/many") && !rmdir("data"));
}

static void fill(const char *name, unsigned seed, unsigned size, bool taken) {
	FIL f;
	UINT n;
	uint8_t chunk[4096];
	assert(f_open(&f, name, FA_CREATE_NEW | FA_WRITE) == FR_OK);
	/* As a PC, the name and size don't wait for the data to be taken. */
	assert(f_lseek(&f, size) == FR_OK && f_sync(&f) == FR_OK && f_lseek(&f, 0) == FR_OK);
	bool ok = true;
	for (unsigned at = 0; at < size; at += sizeof(chunk)) {
		for (unsigned i = 0; i < sizeof(chunk); i++)
			chunk[i] = seed + at / 4096 * 7 + i;
		if (f_write(&f, chunk, size - at < sizeof(chunk) ? size - at : sizeof(chunk), &n) != FR_OK) {
			/* A PC goes on with the rest, whatever becomes of it. */
			ok = false;
			for (unsigned k = 0; k < sizeof(chunk) && at + k < size; k += 512) {
				f_close(&f);
				assert(f_open(&f, name, FA_WRITE) == FR_OK && f_lseek(&f, at + k) == FR_OK);
				f_write(&f, chunk + k, 512, &n);
				f_sync(&f);
			}
			f_close(&f);
			assert(f_open(&f, name, FA_WRITE) == FR_OK && f_lseek(&f, at + sizeof(chunk)) == FR_OK);
		}
	}
	assert(ok == taken);
	assert(f_close(&f) == FR_OK || !taken);
}

/* FatFs writes below the SCSI commands, which note that there is something to save. */
static bool save(struct usb_disk *disk) {
	assert(f_mount(NULL, "", 0) == FR_OK && request(disk, 0x28, true, 512) && request(disk, 0x2a, false, 512));
	return request(disk, 0x35, false, 0);
}

static void filled(const char *name, unsigned seed, unsigned size) {
	FILE *f = fopen(name, "rb");
	assert(f);
	for (unsigned at = 0; at < size; at++)
		assert(fgetc(f) == (uint8_t)(seed + at / 4096 * 7 + at % 4096));
	assert(fgetc(f) == EOF && !fclose(f));
}

static struct usb_disk *saved;
static unsigned steps, idle_steps; /* at the end of the progress already */
static uint32_t progress;

/* In the background: progress only goes up, and the PC can't start a second save meanwhile. */
static void step(void) {
	assert(usb_work.done >= progress && usb_work.done <= usb_work.total);
	if (usb_work.done == usb_work.total)
		idle_steps++;
	progress = usb_work.done;
	if (steps++ % 16)
		return;
	command[19] = 0;
	assert(!request(saved, 0x35, false, 0) && saved->sense == 0x020401);
}

static void background_save(void) {
	assert(!mkdir("data", 0700));
	put("data/deleted.txt", "x");
	blocks = 45056;
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	FATFS host;
	assert(f_mount(&host, "", 1) == FR_OK && f_unlink("deleted.txt") == FR_OK);
	for (unsigned i = 0; i < 20; i++) {
		char name[16];
		snprintf(name, sizeof(name), "small%u", i);
		fill(name, i, 700, true);
	}
	fill("first.bin", 1, 300000, true);
	fill("second.bin", 2, 100, true);
	assert(f_mount(NULL, "", 0) == FR_OK && request(&disk, 0x28, true, 512) && request(&disk, 0x2a, false, 512));
	assert(disk.dirty(disk.ctx));
	saved = &disk;
	usb_work.step = step;
	assert(disk.sync(disk.ctx));
	usb_work.step = NULL;
	assert(steps > 600 && idle_steps < 60 && usb_work.total && usb_work.done == usb_work.total && !disk.dirty(disk.ctx));
	disk.release(disk.ctx);
	filled("data/first.bin", 1, 300000);
	filled("data/second.bin", 2, 100);
	assert(access("data/deleted.txt", F_OK));
	for (unsigned i = 0; i < 20; i++) {
		char name[24];
		snprintf(name, sizeof(name), "data/small%u", i);
		filled(name, i, 700);
		assert(!unlink(name));
	}
	assert(!unlink("data/first.bin") && !unlink("data/second.bin") && !rmdir("data"));
}

static void retry_deletions(void) {
	assert(!mkdir("data", 0700) && !mkdir("data/removed", 0700) && !mkdir("data/hidden", 0700));
	assert(!mkdir("data/swap-folder", 0700));
	put("data/removed/child", "remove");
	put("data/hidden/invalid:name", "keep");
	put("data/swap-file", "old file");
	put("data/swap-folder/child", "old child");
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	FATFS host;
	assert(f_mount(&host, "", 1) == FR_OK);
	assert(f_unlink("removed/child") == FR_OK && f_unlink("removed") == FR_OK);
	assert(f_unlink("hidden") == FR_OK);
	assert(f_unlink("swap-file") == FR_OK && f_mkdir("swap-file") == FR_OK);
	fill("swap-file/new", 1, 5, true);
	assert(f_unlink("swap-folder/child") == FR_OK && f_unlink("swap-folder") == FR_OK);
	fill("swap-folder", 2, 5, true);
	fill("other", 3, 5, true);
	refuse_deletes = true;
	assert(!save(&disk) && disk.dirty(disk.ctx));
	check("data/removed/child", "remove");
	check("data/swap-file", "old file");
	check("data/swap-folder/child", "old child");
	filled("data/other", 3, 5);
	refuse_deletes = false;
	assert(request(&disk, 0x35, false, 0) && !disk.dirty(disk.ctx));
	assert(access("data/removed", F_OK) < 0 && errno == ENOENT);
	check("data/hidden/invalid:name", "keep");
	filled("data/swap-file/new", 1, 5);
	filled("data/swap-folder", 2, 5);
	disk.release(disk.ctx);
	assert(!unlink("data/swap-file/new") && !rmdir("data/swap-file"));
	assert(!unlink("data/swap-folder") && !unlink("data/other"));
	assert(!unlink("data/hidden/invalid:name") && !rmdir("data/hidden") && !rmdir("data"));
}

/* A full volume refused to take a changed sector of a folder. Everything else is saved, and what
 * the folder has on the volume stays, as does a file the PC moved into it. */
static void unread_folder(bool root) {
	char name[32], seed[32];
	const char *dir = root ? "" : "Album/";
	assert(!mkdir("data", 0700) && !mkdir("data/Album", 0700) && !mkdir("data/Empty", 0700));
	for (unsigned i = 0; i < 40; i++) {
		snprintf(name, sizeof(name), "data/%sphoto %u.jpg", dir, i);
		snprintf(seed, sizeof(seed), "contents %u", i);
		put(name, seed);
	}
	put("data/Album/out.txt", "out");
	put("data/Album/in.txt", "in");
	put("data/Album/deleted.txt", "deleted");
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	FATFS host;
	assert(f_mount(&host, "", 1) == FR_OK);
	/* The new entries are in the folder's last sectors. */
	if (root) {
		assert(f_rename("Album/in.txt", "in.txt") == FR_OK);
		fill("new.bin", 1, 30000, true);
	} else {
		assert(f_rename("Album/out.txt", "out.txt") == FR_OK);
		assert(f_rename("Album/in.txt", "Empty/in.txt") == FR_OK);
		assert(f_rename("Empty/in.txt", "Album/a name that needs more than one entry, in.txt") == FR_OK);
		assert(f_unlink("Album/photo 39.jpg") == FR_OK && f_mkdir("Before") == FR_OK);
		fill("Before/new.bin", 1, 30000, true);
	}
	assert(f_unlink("Album/deleted.txt") == FR_OK);
	uint8_t sector[512];
	FAT_DIR folder;
	assert(f_opendir(&folder, root ? "" : "Album") == FR_OK);
	uint32_t lba = folder.sect + 1; /* still in its first cluster */
	assert(f_closedir(&folder) == FR_OK);
	assert(disk.transfer(disk.ctx, false, lba, 1, sector));
	assert(!disk.transfer(disk.ctx, true, lba, 1, NULL) && !disk.transfer(disk.ctx, false, lba, 1, data));
	for (unsigned attempt = 0; attempt < 2; attempt++) {
		assert(!save(&disk) && disk.dirty(disk.ctx));
		for (unsigned i = 0; i < 40; i++) {
			snprintf(name, sizeof(name), "data/%sphoto %u.jpg", dir, i);
			snprintf(seed, sizeof(seed), "contents %u", i);
			check(name, seed);
		}
		check("data/Album/in.txt", "in");
		if (!root) {
			check("data/out.txt", "out");
			check("data/Album/out.txt", "out");
			filled("data/Before/new.bin", 1, 30000);
		}
		assert(f_mount(&host, "", 1) == FR_OK);
	}
	/* The PC writes the sector again, and the folder is as it has it. */
	assert(disk.transfer(disk.ctx, true, lba, 1, sector));
	assert(save(&disk) && !disk.dirty(disk.ctx));
	for (unsigned i = 0; i < 39u + root; i++) {
		snprintf(name, sizeof(name), "data/%sphoto %u.jpg", dir, i);
		snprintf(seed, sizeof(seed), "contents %u", i);
		check(name, seed);
		assert(!unlink(name));
	}
	const char *in = root ? "data/in.txt" : "data/Album/a name that needs more than one entry, in.txt";
	const char *out = root ? "data/Album/out.txt" : "data/out.txt", *made = root ? "data/new.bin" : "data/Before/new.bin";
	check(in, "in");
	check(out, "out");
	filled(made, 1, 30000);
	disk.release(disk.ctx);
	assert(!unlink(in) && !unlink(out) && !unlink(made) && (root || !rmdir("data/Before")));
	assert(!rmdir("data/Empty") && !rmdir("data/Album") && !rmdir("data"));
}

/* A blocked replacement must not cost a file moved into it, even on unplug. */
static void blocked_move(bool folder) {
	assert(!mkdir("data", 0700));
	const char *source = folder ? "data/source" : "data/swap-folder/source";
	const char *old = folder ? "data/swap-file" : "data/swap-folder/child";
	if (!folder)
		assert(!mkdir("data/swap-folder", 0700));
	put(old, "old");
	put(source, "moved");
	for (unsigned attempt = 0; attempt < 2; attempt++) {
		struct usb_disk disk = {.label = "data"};
		usb_files_open(&disk, "data", poll, &disk);
		FATFS host;
		assert(f_mount(&host, "", 1) == FR_OK);
		if (folder) {
			assert(f_unlink("swap-file") == FR_OK && f_mkdir("swap-file") == FR_OK);
			assert(f_rename("source", "swap-file/new") == FR_OK);
		} else {
			assert(f_rename("swap-folder/source", "source") == FR_OK);
			assert(f_unlink("swap-folder/child") == FR_OK && f_unlink("swap-folder") == FR_OK);
			assert(f_rename("source", "swap-folder") == FR_OK);
		}
		refuse_deletes = true;
		assert(!save(&disk) && disk.dirty(disk.ctx));
		check(source, "moved");
		if (attempt) {
			refuse_deletes = false;
			assert(request(&disk, 0x35, false, 0) && !disk.dirty(disk.ctx));
		}
		disk.release(disk.ctx);
		if (!attempt) {
			check(source, "moved");
			check(old, "old");
		}
	}
	if (folder)
		assert(access(source, F_OK) < 0 && errno == ENOENT);
	const char *dest = folder ? "data/swap-file/new" : "data/swap-folder";
	check(dest, "moved");
	assert(!unlink(dest));
	if (folder)
		assert(!rmdir("data/swap-file"));
	assert(!rmdir("data"));
}

/* A phone with 27 MB: two files of 10 MB can't be on it twice, nor one of them. */
static void large_files(void) {
	enum { MB = 1024 * 1024 };
	blocks = 27 * 1024;
	quota = 21 * MB;
	assert(!mkdir("data", 0700));
	put("data/kept.txt", "kept");
	put("data/.fw89-1a2b.usb", "of a session that lost power");
	put("data/.fw89-3c.t", "too");
	put("data/.fw89-4d.t", "new");
	put("data/.fw89-4d.b", "old");
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	assert(access("data/.fw89-1a2b.usb", F_OK) && access("data/.fw89-3c.t", F_OK));
	assert(!unlink("data/.fw89-4d.t") && !unlink("data/.fw89-4d.b"));
	disk.release(disk.ctx);
	disk = (struct usb_disk){.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	FATFS host;
	assert(f_mount(&host, "", 1) == FR_OK);
	/* Whole clusters: nothing on the disk tells one file from the next. */
	fill("one.bin", 1, 10 * MB, true);
	fill("two.bin", 2, 10 * MB, true);
	assert(save(&disk));
	filled("data/one.bin", 1, 10 * MB);
	filled("data/two.bin", 2, 10 * MB);
	assert(used("data") == 20 * MB + 4);
	/* The host sees room for this one, as it deleted another first. The volume has none yet. What
	 * is saved is told apart from what isn't, and the original stays. */
	assert(f_mount(&host, "", 1) == FR_OK && f_unlink("two.bin") == FR_OK);
	FIL f;
	UINT n;
	assert(f_open(&f, "small.txt", FA_CREATE_NEW | FA_WRITE) == FR_OK);
	assert(f_write(&f, "small", 5, &n) == FR_OK && f_close(&f) == FR_OK);
	assert(f_unlink("one.bin") == FR_OK);
	fill("one.bin", 3, 8 * MB, false);
	assert(!save(&disk) && !strcmp(usb_work.left_out, "\none.bin"));
	check("data/small.txt", "small");
	check("data/kept.txt", "kept");
	filled("data/one.bin", 1, 10 * MB);
	assert(access("data/two.bin", F_OK));
	/* Now it has. */
	assert(f_mount(&host, "", 1) == FR_OK && f_unlink("one.bin") == FR_OK);
	assert(save(&disk));
	assert(f_mount(&host, "", 1) == FR_OK);
	fill("one.bin", 4, 9 * MB + 123, true);
	assert(save(&disk));
	filled("data/one.bin", 4, 9 * MB + 123);
	disk.release(disk.ctx);
	assert(!unlink("data/one.bin") && !unlink("data/small.txt") && !unlink("data/kept.txt"));
	assert(!rmdir("data"));
	quota = 0;
}

#include "random.h"
#define FULL_ROOT "data"
#include "full.h"

static void full_volume(void) {
	FATFS host;
	blocks = 27 * 1024;
	assert(!mkdir("data", 0700));
	put("data/old.txt", "old");
	for (unsigned kib = 150; kib < 9000; kib += kib < 450 ? 50 : 2500) {
		for (unsigned files = 1; files <= 16; files *= 4) {
			for (unsigned together = 0; together <= (kib <= 450); together++) {
				quota = used("data") + kib * 1024;
				struct usb_disk disk = {.label = "data"};
				usb_files_open(&disk, "data", poll, &disk);
				assert(f_mount(&host, "", 1) == FR_OK);
				assert(full_write(files, together) + 130 * 1024 > kib * 1024);
				assert(save(&disk));
				disk.release(disk.ctx);
				full_check(files);
				assert(used("data") == 3);
			}
		}
	}
	quota = 0;
	assert(!unlink("data/old.txt") && !rmdir("data"));
}

/* The phone filled the volume meanwhile. Its user reads which files are missing, as far as the names fit. */
static __attribute__((unused)) void names_left_out(void) {
	static const char *const names[] = {"Отчёт за ноябрь.txt", "b.txt", "c.txt", "a longer name.txt", "d.txt"};
	blocks = 27 * 1024;
	for (unsigned files = 1; files <= 5; files += 2) {
		assert(!mkdir("data", 0700));
		put("data/old.txt", "old");
		quota = 1024 * 1024;
		struct usb_disk disk = {.label = "data"};
		usb_files_open(&disk, "data", poll, &disk);
		FATFS host;
		assert(f_mount(&host, "", 1) == FR_OK);
		for (unsigned i = 0; i < files; i++)
			fill(names[i], i, 100, true);
		quota = used("data");
		assert(!save(&disk));
		assert(!strcmp(usb_work.left_out, files == 1 ? "\nОтчёт за ноябрь.txt" :
		        files == 3 ? "\nc.txt\nb.txt\nОтчёт за ноябрь.txt" : "\nd.txt\na longer name.txt\nc.txt\nb.txt\n…"));
		quota = 0;
		assert(save(&disk) && !usb_work.left_out[0]);
		disk.release(disk.ctx);
		for (unsigned i = 0; i < files; i++) {
			char name[80];
			snprintf(name, sizeof(name), "data/%s", names[i]);
			assert(!unlink(name));
		}
		assert(!unlink("data/old.txt") && !rmdir("data"));
	}
}

int main(void) {
	char dir[] = "usb-XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir) && !mkdir("data", 0700));
	put("data/old.txt", "old");
	put("data/gone", "delete me");
	put("data/case.txt", "same");
	put("data/change.txt", "before");
	put("data/T\u00e4st.txt", "umlaut");
	assert(!mkdir("data/Folder", 0700) && !mkdir("data/Folder/sub", 0700));
	put("data/Folder/sub/track.txt", "deep");
	put("data/invalid:name", "kept");
	put("data/~000000a", "kept"); /* would match a short name */
	put("data/\xf0\x9f\x98\x80 smile", "emoji");
	assert(!symlink("absent", "data/unresolved"));
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	assert(owned && disk.writable && disk.sectors == 128000);
	disk.sense = 0x062800;
	assert(!request(&disk, 0, false, 0));
	command[19] = 18;
	assert(request(&disk, 3, true, 18) && data[2] == 6 && data[12] == 0x28);
	command[19] = 0;
	assert(request(&disk, 0, false, 0));
	assert(request(&disk, 0x28, true, 512));
	assert(!memcmp(data + 54, "FAT     ", 8));
	data[510] = 0;
	assert(request(&disk, 0x2a, false, 512));
	assert(!request(&disk, 0x35, false, 0));
	check("data/old.txt", "old");
	data[510] = 0x55;
	assert(request(&disk, 0x2a, false, 512));
	FATFS host;
	FIL f;
	UINT n;
	assert(f_mount(&host, "", 1) == FR_OK);
	assert(f_rename("old.txt", "renamed.txt") == FR_OK);
	assert(f_unlink("gone") == FR_OK);
	assert(f_rename("case.txt", "CASE.TXT") == FR_OK);
	assert(f_rename("T\u00e4st.txt", "T\u00c4ST.txt") == FR_OK);
	assert(f_rename("Folder/sub/track.txt", "Folder/sub/Track.txt") == FR_OK);
	assert(f_rename("Folder/sub", "Folder/Sub") == FR_OK);
	assert(f_rename("Folder", "FOLDER") == FR_OK);
	assert(f_open(&f, "FOLDER/Sub/new.txt", FA_CREATE_NEW | FA_WRITE) == FR_OK);
	assert(f_write(&f, "new", 3, &n) == FR_OK && n == 3 && f_close(&f) == FR_OK);
	/* As an editor saves: the new contents beside the file, then in its place. */
	assert(f_open(&f, "change.tmp", FA_CREATE_NEW | FA_WRITE) == FR_OK);
	assert(f_write(&f, "after!", 6, &n) == FR_OK && n == 6 && f_close(&f) == FR_OK);
	assert(f_unlink("change.txt") == FR_OK && f_rename("change.tmp", "Change.txt") == FR_OK);
	assert(f_mkdir("Music") == FR_OK);
	assert(f_open(&f, "Music/Track 01.txt", FA_CREATE_NEW | FA_WRITE) == FR_OK);
	assert(f_write(&f, "content", 7, &n) == FR_OK && n == 7);
	assert(f_close(&f) == FR_OK);
	/* More than the in-memory sector cache. */
	uint8_t chunk[4096];
	assert(f_open(&f, "large.bin", FA_CREATE_NEW | FA_WRITE) == FR_OK);
	for (unsigned i = 0; i < 768; ++i) {
		memset(chunk, i, sizeof(chunk));
		assert(f_write(&f, chunk, sizeof(chunk), &n) == FR_OK && n == sizeof(chunk));
	}
	assert(f_close(&f) == FR_OK && f_mount(NULL, "", 0) == FR_OK);
	assert(request(&disk, 0x35, false, 0));
	check("data/renamed.txt", "old");
	const char *const names[] = {"data/CASE.TXT", "same", "data/T\u00c4ST.txt", "umlaut",
	        "data/Change.txt", "after!", "data/FOLDER/Sub/Track.txt", "deep",
	        "data/FOLDER/Sub/new.txt", "new"};
	for (unsigned i = 0; i < 10; i += 2) {
		check(names[i], names[i + 1]);
		assert(!unlink(names[i]));
	}
	assert(!rmdir("data/FOLDER/Sub") && !rmdir("data/FOLDER"));
	check("data/invalid:name", "kept");
	check("data/~000000a", "kept");
	check("data/\xf0\x9f\x98\x80 smile", "emoji");
	assert(!unlink("data/~000000a") && !unlink("data/\xf0\x9f\x98\x80 smile"));
	assert(!unlink("data/invalid:name") && !unlink("data/unresolved"));
	check("data/Music/Track 01.txt", "content");
	FILE *large = fopen("data/large.bin", "rb");
	assert(large);
	for (unsigned i = 0; i < 768; ++i) {
		assert(fread(chunk, 1, sizeof(chunk), large) == sizeof(chunk));
		for (unsigned j = 0; j < sizeof(chunk); ++j)
			assert(chunk[j] == (uint8_t)i);
	}
	assert(fgetc(large) == EOF && !fclose(large));
	assert(access("data/gone", F_OK) && access("data/old.txt", F_OK));
	command[19] = 2;
	assert(request(&disk, 0x1b, false, 0) && disk.ejected && disk.flush);
	assert(!request(&disk, 0, false, 0));
	assert(disk.sync(disk.ctx) && !disk.dirty(disk.ctx));
	disk.release(disk.ctx);
	assert(!owned && !usb_work.unsaved);

	busy = true;
	disk = (struct usb_disk){.label = "data"};
	usb_files_open(&disk, "data", poll, &disk);
	assert(!disk.writable && disk.sectors);
	command[19] = 0;
	assert(request(&disk, 0x28, true, 512));
	received = 0;
	assert(!request(&disk, 0x2a, false, 512) && received == 512 && disk.sense == 0x072700);
	disk.release(disk.ctx);
	assert(!unlink("data/large.bin"));
	assert(!unlink("data/renamed.txt") && !unlink("data/Music/Track 01.txt"));
	assert(!rmdir("data/Music") && !rmdir("data"));
	busy = false;
	many_files();
	large_files();
	full_volume();
#ifndef RAM_SECTORS /* or the data is on the volume before */
	names_left_out();
#endif
	background_save();
	retry_deletions();
	unread_folder(false);
	unread_folder(true);
	blocked_move(true);
	blocked_move(false);
	random_files(30, 0);
	random_files(150, 500);
	assert(!chdir("..") && !rmdir(dir));
	return 0;
}
