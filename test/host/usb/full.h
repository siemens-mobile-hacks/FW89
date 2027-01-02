/* SPDX-License-Identifier: MIT */
/* A PC that fills the disk to the last cluster it is told is free. All of it must be saved. */
#define FULL_FILES 24

static FIL full_open[FULL_FILES];
static unsigned full_size[FULL_FILES];

static const char *full_name(unsigned i) {
	static char out[48];
	snprintf(out, sizeof(out), FULL_ROOT "/a song with a long name %u.mp3", i);
	return out;
}

static uint8_t full_byte(unsigned i, unsigned at) {
	return at + at / 512 * 7 + i * 31 + 1;
}

/* One file after the other, or all of them at the same time, which puts their clusters between each
 * other's. Returns the bytes the disk had free. */
static unsigned full_write(unsigned files, bool together) {
	static uint8_t chunk[32768];
	FATFS *fs;
	DWORD left;
	UINT n;
	assert(files <= FULL_FILES && f_getfree("", &left, &fs) == FR_OK && left >= files);
	unsigned cluster = fs->csize * 512, told = left * cluster;
	for (unsigned i = 0; i < files; i++) {
		unsigned share = i + 1 == files ? left : 1 + any(2 * left / (files - i) - 1);
		left -= share;
		full_size[i] = share * cluster - (files > 1 ? any(cluster) : 0);
		assert(f_open(&full_open[i], full_name(i) + sizeof(FULL_ROOT), FA_CREATE_NEW | FA_WRITE) == FR_OK);
	}
	for (unsigned i = 0, done = 0; done < files; i = together || f_tell(&full_open[i]) == full_size[i] ? (i + 1) % files : i) {
		unsigned at = f_tell(&full_open[i]), size = 1 + any(sizeof(chunk));
		if (size > full_size[i] - at)
			size = full_size[i] - at;
		for (unsigned k = 0; k < size; k++)
			chunk[k] = full_byte(i, at + k);
		assert(f_write(&full_open[i], chunk, size, &n) == FR_OK && n == size);
		done += size && at + size == full_size[i];
	}
	for (unsigned i = 0; i < files; i++)
		assert(f_close(&full_open[i]) == FR_OK);
	assert(f_getfree("", &left, &fs) == FR_OK && !left);
	return told;
}

static void full_check(unsigned files) {
	static uint8_t chunk[4096];
	for (unsigned i = 0; i < files; i++) {
		int fd = open(full_name(i), O_RDONLY);
		unsigned at = 0;
		ssize_t n;
		assert(fd >= 0);
		while ((n = read(fd, chunk, sizeof(chunk))) > 0)
			for (ssize_t k = 0; k < n; k++, at++)
				assert(chunk[k] == full_byte(i, at));
		assert(!n && at == full_size[i] && !close(fd) && !unlink(full_name(i)));
	}
}
