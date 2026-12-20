/* SPDX-License-Identifier: MIT */
/* Test the sparse disk with a second FAT mount acting as the host. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
static unsigned received;

int __wrap_statfs(const char *name, struct statfs *st) {
	(void)name;
	st->f_bsize = 1024;
	st->f_blocks = 45056;
	return 0;
}

int usb_volume_claim(const char *name, bool claim) {
	assert(strcmp(name, "data") == 0);
	if (claim && busy)
		return -EBUSY;
	assert(owned != claim);
	owned = claim;
	return 0;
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

int main(void) {
	char dir[] = "usb-XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir) && !mkdir("data", 0700));
	put("data/old.txt", "old");
	put("data/gone", "delete me");
	put("data/invalid:name", "kept");
	assert(!symlink("absent", "data/unresolved"));
	struct usb_disk disk = {.label = "data"};
	usb_files_open(&disk, "data");
	assert(owned && disk.writable && disk.sectors == 90112);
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
	check("data/invalid:name", "kept");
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
	usb_files_open(&disk, "data");
	assert(!disk.writable && disk.sectors);
	command[19] = 0;
	assert(request(&disk, 0x28, true, 512));
	received = 0;
	assert(!request(&disk, 0x2a, false, 512) && received == 512 && disk.sense == 0x072700);
	disk.release(disk.ctx);
	assert(!unlink("data/large.bin"));
	assert(!unlink("data/renamed.txt") && !unlink("data/Music/Track 01.txt"));
	assert(!rmdir("data/Music") && !rmdir("data") && !chdir("..") && !rmdir(dir));
	return 0;
}
