/* SPDX-License-Identifier: MIT */
#include <fw89/system/fs.h>
#include <assert.h>
#include <fw89/fs.h>

#undef FW89_FOLDER_CARD
#undef FW89_FOLDER_PHONE
#define FW89_FOLDER_CARD "card"
#define FW89_FOLDER_PHONE "data"
#include "../../../sdk/src/download.c"

static bool full;

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)unit;
	*total = 1024;
	*avail = full && !strcmp(dir, FW89_FOLDER_CARD) ? 0 : *total;
	return true;
}

#define FILE_NAME "/Downloads/demo.pkg89"
#define SHA       "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"

static void ram_downloads(void) {
	struct download trial = {0};
	struct fw89_download_buffer ram = {0};
	unsigned request = UPDATER_RAM_RESERVE + 32;
	assert(reserve_ram(&trial, true, 3, SIZE_MAX, request - 1) == -ENOMEM);
	assert(reserve_ram(&trial, true, 3, request + (512u << 10) - 1, SIZE_MAX) == -ENOMEM);
	assert(reserve_ram(&trial, false, 1000, (512u << 10) + 1024, SIZE_MAX) == -ENOMEM);
	assert(!fw89_download_begin_ram(false, 0, SHA) && errno == EFBIG);
	assert(!fw89_download_begin_ram(false, PKG_MAX + 1, SHA) && errno == EFBIG);
	assert(!fw89_download_begin_ram(true, UPDATER_RAM_LIMIT + 1, SHA) && errno == EFBIG);
	assert(!fw89_download_begin_ram(true, UINT32_MAX, SHA) && errno == EFBIG);

	void *d = fw89_download_begin_ram(false, 3, SHA);
	assert(d && !fw89_download_write(d, "a", 1));
	assert(!fw89_download_begin_ram(true, 3, SHA) && errno == EBUSY);
	assert(fw89_download_write(d, "bcd", 3) == -EFBIG);
	fw89_download_abort(d);

	d = fw89_download_begin_ram(true, 4, SHA);
	assert(d && !fw89_download_write(d, "abc", 3));
	assert(fw89_download_finish(d, &ram) == -EBADMSG && !ram.data);
	d = fw89_download_begin_ram(false, 3, SHA);
	assert(d && !fw89_download_write(d, "bad", 3));
	assert(fw89_download_finish(d, &ram) == -EBADMSG && !ram.data);

	for (int firmware = 0; firmware <= 1; firmware++) {
		d = fw89_download_begin_ram(firmware, 3, SHA);
		assert(d && !fw89_download_write(d, "a", 1));
		assert(!fw89_download_write(d, "bc", 2));
		assert(!fw89_download_finish(d, &ram));
		assert(ram.size == 3 && !memcmp(ram.data, "abc", 3));
		assert(!((uintptr_t)ram.data & 31));
		assert(ram.capacity == (firmware ? request : 32));
		if (firmware)
			memset(ram.data + 32, 0, UPDATER_RAM_RESERVE);
		free(ram.data);
		ram = (struct fw89_download_buffer){0};
	}
}

int main(void) {
	char root[] = "test-download-XXXXXX";
	assert(mkdtemp(root) && !chdir(root));
	ram_downloads(); /* Neither volume exists. */
	assert(!mkdir("card", 0700) && !mkdir("data", 0700));
	char path[DOWNLOAD_PATH];
	void *d = fw89_download_begin(true, FILE_NAME, 3, SHA, path);
	assert(d && !strcmp(path, "card" FILE_NAME));
	assert(!fw89_download_write(d, "abc", 3));
	assert(!fw89_download_begin(true, STORE_PACKAGE, 3, SHA, path) && errno == EBUSY);
	assert(!fw89_download_finish(d, NULL));

	full = true;
	path[0] = 0;
	assert(!fw89_download_begin(true, FILE_NAME, 3, SHA, path) && errno == EEXIST);
	assert(!strcmp(path, "card" FILE_NAME));
	d = fw89_download_begin(true, STORE_PACKAGE, 3, SHA, path);
	assert(d && !strcmp(path, "data" STORE_PACKAGE));
	assert(!fw89_download_write(d, "a", 1));
	fw89_download_abort(d);
	d = fw89_download_begin(false, STORE_PACKAGE, 3, SHA, path);
	assert(d && !fw89_download_write(d, "bad", 3));
	assert(fw89_download_finish(d, NULL) == -EBADMSG);

	full = false;
	int left = open("card" STORE_PART, O_CREAT | O_WRONLY, 0600);
	assert(left >= 0 && write(left, "old", 3) == 3 && !close(left));
	d = fw89_download_begin(true, STORE_PACKAGE, 3, SHA, path);
	assert(d && !strcmp(path, "card" STORE_PACKAGE));
	assert(!fw89_download_write(d, "abc", 3) && !fw89_download_finish(d, NULL));
	assert(!unlink("card" STORE_PACKAGE));

	char bytes[4];
	int fd = open("card" FILE_NAME, O_RDONLY);
	assert(fd >= 0 && read(fd, bytes, sizeof(bytes)) == 3 && !memcmp(bytes, "abc", 3));
	assert(!close(fd) && !unlink("card" FILE_NAME));
	assert(!rmdir("data/Downloads") && !rmdir("card/Downloads"));
	assert(!rmdir("data") && !rmdir("card"));
	assert(!chdir("..") && !rmdir(root));
	return 0;
}
