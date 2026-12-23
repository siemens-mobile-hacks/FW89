/* SPDX-License-Identifier: MIT */
/* Test the sparse disk with a second FAT mount acting as the host. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <platform/usb.h>
#include "usb_disk.h"
#define DIR FAT_DIR
#include <ff.h>
#undef DIR

static bool busy, owned;
static uint8_t command[31], status[13], data[512];
static unsigned received, blocks = 45056, polls, poll_limit = -1u;

int __wrap_statfs(const char *name, struct statfs *st) {
	(void)name;
	st->f_bsize = 1024;
	st->f_blocks = blocks;
	st->f_bfree = blocks / 2;
	return 0;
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

int usb_volume_entry(int fd, struct dirent *entry, uint32_t *size) {
	static struct {
		int fd;
		DIR *dir;
	} open[40];
	struct stat st;
	unsigned i = 0;
	while (open[i].dir && open[i].fd != fd)
		assert(++i < 40);
	if (!open[i].dir) {
		open[i].fd = fd;
		open[i].dir = fdopendir(dup(fd));
		assert(open[i].dir);
	}
	struct dirent *de;
	do {
		de = readdir(open[i].dir);
	} while (de && (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")));
	if (!de) {
		closedir(open[i].dir);
		open[i].dir = NULL;
		return 0;
	}
	*entry = *de;
	if (fstatat(fd, de->d_name, &st, 0) < 0)
		entry->d_type = DT_UNKNOWN;
	else
		*size = st.st_size;
	return 1;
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
	poll_limit = -1u;
	for (unsigned i = 0; i < 9000; i++) {
		snprintf(name, sizeof(name), "data/many/a long name %u", i);
		assert(!unlink(name));
	}
	assert(!rmdir("data/many") && !rmdir("data"));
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
	assert(request(&disk, 0x1b, false, 0) && !owned && disk.ejected);
	assert(!request(&disk, 0, false, 0));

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
	assert(!chdir("..") && !rmdir(dir));
	return 0;
}
