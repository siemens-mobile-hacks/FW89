/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <fw89/fs.h>

#undef FW89_DIR_CARD
#undef FW89_DIR_DATA
#define FW89_DIR_CARD "card"
#define FW89_DIR_DATA "data"
#include "../../../sdk/src/download.c"

static bool full;

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)unit;
	*total = 1024;
	*avail = full && !strcmp(dir, FW89_DIR_CARD) ? 0 : *total;
	return true;
}

#define FILE_NAME "/Downloads/demo.pkg89"
#define SHA       "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"

int main(void) {
	char root[] = "test-download-XXXXXX";
	assert(mkdtemp(root) && !chdir(root));
	assert(!mkdir("card", 0700) && !mkdir("data", 0700));
	char path[DOWNLOAD_PATH];
	void *d = fw89_download_begin(true, FILE_NAME, 3, SHA, path);
	assert(d && !strcmp(path, "card" FILE_NAME));
	assert(!fw89_download_write(d, "abc", 3));
	assert(!fw89_download_begin(true, STORE_PACKAGE, 3, SHA, path) && errno == EBUSY);
	assert(!fw89_download_finish(d));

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
	assert(fw89_download_finish(d) == -EBADMSG);

	full = false;
	int left = open("card" STORE_PART, O_CREAT | O_WRONLY, 0600);
	assert(left >= 0 && write(left, "old", 3) == 3 && !close(left));
	d = fw89_download_begin(true, STORE_PACKAGE, 3, SHA, path);
	assert(d && !strcmp(path, "card" STORE_PACKAGE));
	assert(!fw89_download_write(d, "abc", 3) && !fw89_download_finish(d));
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
