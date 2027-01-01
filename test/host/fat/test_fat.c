/* SPDX-License-Identifier: MIT */
/*
 * NuttX's FAT driver with FW89's patches, on an image file: "test_fat IMAGE CASE". The caller
 * (run_fat_test.py) makes the image and runs fsck.vfat on it afterwards, which finds what a case
 * leaves wrong on the card.
 */
#include <nuttx/fs/fat.h>
#include <nuttx/fs/fs.h>

#include <stdatomic.h>

#include "fs_fat32.h"

extern const struct mountpt_operations g_fat_operations;
#define FAT g_fat_operations

#define CHECK(cond)   check((cond), #cond, __LINE__)
#define EQ(got, want) equal((long)(got), (long)(want), #got, __LINE__)

static int g_image, g_failures;
static uint32_t g_sectors;
static struct inode g_disk, g_mnt;
static struct fat_mountpt_s *g_fs;
static int g_clu;
static unsigned g_reads; /* sectors read from the card */
static atomic_bool g_hold, g_held, g_gone; /* the card: a read waits, one does, it is pulled */
static off_t g_bad_read = -1, g_bad_write = -1; /* sectors that fail */

static int g_zone;
static time_t g_summer = INT32_MAX; /* an hour more from then on */

time_t fat_localtime(time_t utc) {
	return utc + g_zone * 60 + (utc >= g_summer ? 3600 : 0);
}

time_t fat_utctime(time_t local) {
	time_t utc = local - g_zone * 60;
	return utc - 3600 >= g_summer ? utc - 3600 : utc;
}

pthread_mutex_t shim_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t shim_changed = PTHREAD_COND_INITIALIZER;

static void check(bool ok, const char *what, int line) {
	if (!ok && g_failures++ < 20)
		printf("  line %d: %s\n", line, what);
}

static void equal(long got, long want, const char *what, int line) {
	if (got != want && g_failures++ < 20)
		printf("  line %d: %s is %ld, not %ld\n", line, what, got, want);
}

/* --- The card ------------------------------------------------------------------------------- */

static bool in_card(off_t sector, unsigned n) {
	bool ok = sector >= 0 && (uint32_t)sector + n <= g_sectors;
	CHECK(ok);
	return ok;
}

static ssize_t disk_read(struct inode *i, unsigned char *buf, off_t sector, unsigned n) {
	(void)i;
	while (g_hold) {
		g_held = true;
		usleep(1000);
	}
	if (g_gone)
		return -ENODEV;
	g_reads += n;
	if (!in_card(sector, n) || pread(g_image, buf, n * 512u, sector * 512ll) != n * 512ll)
		return -EIO;
	if (g_bad_read >= sector && g_bad_read < sector + (off_t)n) {
		buf[(g_bad_read - sector) * 512 + 300] ^= 4; /* a CRC error shows when the block is there */
		return -EIO;
	}
	return (ssize_t)n;
}

static ssize_t disk_write(struct inode *i, const unsigned char *buf, off_t sector, unsigned n) {
	(void)i;
	if (g_bad_write >= sector && g_bad_write < sector + (off_t)n)
		return -EIO;
	return in_card(sector, n) && pwrite(g_image, buf, n * 512u, sector * 512ll) == n * 512ll
	               ? (ssize_t)n
	               : -EIO;
}

static int disk_geometry(struct inode *i, struct geometry *g) {
	(void)i;
	*g = (struct geometry){!g_gone, false, true, g_sectors, 512};
	return 0;
}

static const struct block_operations g_disk_ops = {
        .read = disk_read, .write = disk_write, .geometry = disk_geometry};

static void mount_card(void) {
	int ret = FAT.bind(&g_disk, NULL, &g_mnt.i_private);
	if (ret) {
		printf("  bind: %d\n", ret);
		exit(1);
	}
	g_fs = g_mnt.i_private;
	g_clu = g_fs->fs_fatsecperclus * g_fs->fs_hwsectorsize;
}

static void remount(void) {
	EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);
	mount_card();
}

/* --- Files ---------------------------------------------------------------------------------- */

static int open_file(struct file *f, const char *path, int oflags) {
	*f = (struct file){.f_inode = &g_mnt, .f_oflags = oflags};
	return FAT.open(f, path, oflags, 0666);
}

static char byte_at(size_t i, int seed) {
	return (char)(seed + i / 512 * 7 + i + 1);
}

static char *pattern(size_t n, int seed) {
	char *buf = malloc(n + 1);
	for (size_t i = 0; i < n; i++)
		buf[i] = byte_at(i, seed);
	return buf;
}

/* 0 or the first error. */
static int put(const char *path, size_t n, int seed) {
	struct file f;
	int ret = open_file(&f, path, O_WRONLY | O_CREAT | O_TRUNC);
	if (ret)
		return ret;
	char *buf = pattern(n, seed);
	ssize_t done = n ? FAT.write(&f, buf, n) : 0;
	free(buf);
	ret = FAT.close(&f);
	return done < 0 ? (int)done : done != (ssize_t)n ? -ENOSPC : ret;
}

/* How many bytes are wrong in a file that should have `kept` bytes of the pattern, then zeros up
 * to size; a negative error for a file of another size. */
static long wrong(const char *path, size_t kept, size_t size, int seed) {
	struct file f;
	int ret = open_file(&f, path, O_RDONLY);
	if (ret)
		return ret;
	char *buf = malloc(size + 1);
	size_t got = 0;
	ssize_t n;
	while (got <= size && (n = FAT.read(&f, buf + got, size + 1 - got)) > 0)
		got += (size_t)n;
	FAT.close(&f);
	long bad = got == size ? 0 : -EFBIG;
	for (size_t i = 0; !(bad < 0) && i < size; i++)
		bad += buf[i] != (i < kept ? byte_at(i, seed) : 0);
	free(buf);
	return bad;
}

static bool exists(const char *path) {
	struct stat st;
	return FAT.stat(&g_mnt, path, &st) == 0;
}

static int entries(const char *path) {
	struct fs_dirent_s *dir;
	struct dirent e;
	int n = 0;
	if (FAT.opendir(&g_mnt, path, &dir))
		return -1;
	while (FAT.readdir(&g_mnt, dir, &e) == 0)
		n += strcmp(e.d_name, ".") && strcmp(e.d_name, "..");
	FAT.closedir(&g_mnt, dir);
	return n;
}

/* --- Cases ---------------------------------------------------------------------------------- */

/* A write behind the end leaves the old data and zeros the gap. */
static void case_gap(void) {
	const int sizes[] = {0, 100, g_clu, g_clu * 2, g_clu * 2 + 10};
	const int gaps[] = {0, 100, g_clu - 1, g_clu, g_clu * 3 + 5};
	for (unsigned s = 0; s < 5; s++)
		for (unsigned g = 0; g < 5; g++) {
			struct file f;
			int end = sizes[s] + gaps[g];
			char x = byte_at((size_t)end, 1);
			EQ(put("a.bin", (size_t)sizes[s], 1), 0);
			EQ(open_file(&f, "a.bin", O_RDWR), 0);
			EQ(FAT.seek(&f, end, SEEK_SET), end);
			EQ(FAT.write(&f, &x, 1), 1);
			EQ(FAT.truncate(&f, end), 0);
			EQ(FAT.close(&f), 0);
			EQ(wrong("a.bin", (size_t)sizes[s], (size_t)end, 1), 0);
		}
}

static void case_shrink(void) {
	const int lengths[] = {1, g_clu, g_clu + 10, g_clu * 2, g_clu * 4 - 1};
	char path[32];
	for (int i = 0; i < 5; i++) {
		struct file f, other;
		char buf[8] = "";
		int length = lengths[i];
		snprintf(path, sizeof(path), "a%d.bin", i);
		EQ(put(path, (size_t)g_clu * 4, i), 0);
		EQ(open_file(&f, path, O_RDWR), 0);
		EQ(open_file(&other, path, O_RDWR), 0);
		EQ(FAT.seek(&other, g_clu * 3 + 5, SEEK_SET), g_clu * 3 + 5);
		EQ(FAT.read(&other, buf, 4), 4);
		EQ(FAT.truncate(&f, length), 0);

		/* Both handles go on in the shortened file. */
		if (length <= g_clu * 3)
			EQ(FAT.read(&other, buf, 4), 0);
		EQ(FAT.seek(&other, 0, SEEK_SET), 0);
		EQ(FAT.read(&other, buf, 1), 1);
		EQ(buf[0], byte_at(0, i));
		EQ(FAT.seek(&f, length - 1, SEEK_SET), length - 1);
		buf[0] = byte_at((size_t)length - 1, i);
		EQ(FAT.write(&f, buf, 1), 1);
		EQ(FAT.close(&other), 0);
		EQ(FAT.close(&f), 0);
		EQ(wrong(path, (size_t)length, (size_t)length, i), 0);
	}

	/* A new file that is on the card only in part. */
	struct file f;
	char *buf = pattern((size_t)g_clu * 3, 9);
	EQ(open_file(&f, "new.bin", O_RDWR | O_CREAT), 0);
	EQ(FAT.write(&f, buf, (size_t)g_clu * 3), g_clu * 3);
	EQ(FAT.truncate(&f, g_clu + 1), 0);
	EQ(FAT.close(&f), 0);
	EQ(wrong("new.bin", (size_t)g_clu + 1, (size_t)g_clu + 1, 9), 0);
	EQ(open_file(&f, "new0.bin", O_RDWR | O_CREAT), 0);
	EQ(FAT.write(&f, buf, (size_t)g_clu * 3), g_clu * 3);
	EQ(FAT.truncate(&f, 0), 0);
	EQ(FAT.close(&f), 0);
	EQ(open_file(&f, "new1.bin", O_RDWR | O_CREAT), 0);
	EQ(FAT.write(&f, buf, (size_t)g_clu * 3), g_clu * 3);
	EQ(put("new1.bin", 5, 3), 0);
	EQ(FAT.close(&f), 0);
	free(buf);

	/* The freed clusters go to other files, not the kept ones. After the mount FAT looks for
	 * free ones from the start. */
	remount();
	for (int i = 0; i < 12; i++) {
		snprintf(path, sizeof(path), "b%d.bin", i);
		EQ(put(path, (size_t)g_clu * 2, 50 + i), 0);
	}
	for (int i = 0; i < 5; i++) {
		snprintf(path, sizeof(path), "a%d.bin", i);
		EQ(wrong(path, (size_t)lengths[i], (size_t)lengths[i], i), 0);
	}
	EQ(wrong("new.bin", (size_t)g_clu + 1, (size_t)g_clu + 1, 9), 0);

	/* The card's count of free clusters is right without another write. */
	EQ(put("last.bin", (size_t)g_clu * 4, 7), 0);
	EQ(open_file(&f, "last.bin", O_RDWR), 0);
	EQ(FAT.truncate(&f, g_clu + 10), 0);
	EQ(FAT.close(&f), 0);
}

static void case_extend(void) {
	const int sizes[] = {0, 100, 512, g_clu, g_clu * 3, g_clu * 3 + 100};
	const int more[] = {1, g_clu, g_clu * 2 + 7};
	for (unsigned s = 0; s < 6; s++)
		for (unsigned m = 0; m < 3; m++)
			for (int at = 0; at < 4; at++) { /* opened, read from, at the end, written to */
				struct file f, other;
				char buf[4] = "";
				int size = sizes[s], length = size + more[m];
				EQ(put("a.bin", (size_t)size, 1), 0);
				EQ(open_file(&f, "a.bin", O_RDWR), 0);
				EQ(open_file(&other, "a.bin", O_RDONLY), 0);
				if (at == 1 && size)
					EQ(FAT.read(&f, buf, 1), 1);
				if (at == 2)
					EQ(FAT.seek(&f, size, SEEK_SET), size);
				if (at == 3 && size) {
					buf[0] = byte_at(0, 1);
					EQ(FAT.write(&f, buf, 1), 1);
				}
				int pos = f.f_pos;
				EQ(FAT.truncate(&f, length), 0);
				EQ(f.f_pos, pos);

				/* The handle still reads and writes where it was. */
				EQ(FAT.read(&f, buf, 1), 1);
				EQ(buf[0], pos < size ? byte_at((size_t)pos, 1) : 0);
				EQ(FAT.seek(&other, length - 1, SEEK_SET), length - 1);
				EQ(FAT.read(&other, buf, 4), 1);
				EQ(buf[0], 0);
				EQ(FAT.close(&other), 0);
				EQ(FAT.close(&f), 0);
				EQ(wrong("a.bin", (size_t)size, (size_t)length, 1), 0);
			}
}

/* Long names take several entries, which cross the root directory's sectors. */
static void case_root_names(void) {
	static const char *const old = "A considerably longer file name, number %d.txt";
	static const char *const new = "Renamed, and still a rather long name, %d.txt";
	char a[80], b[80];
	enum {
		N = 40
	};
	for (int i = 0; i < N; i++) {
		snprintf(a, sizeof(a), old, i);
		EQ(put(a, 600, i), 0);
	}
	for (int i = 0; i < N; i++) {
		snprintf(a, sizeof(a), old, i);
		snprintf(b, sizeof(b), new, i);
		EQ(FAT.rename(&g_mnt, a, b), 0);
		CHECK(!exists(a));
	}
	EQ(entries(""), N);

	/* The old name was once left beside the new one, for the same clusters: deleting either gave
	 * the other's to the next file. */
	for (int i = 0; i < N; i += 2) {
		snprintf(a, sizeof(a), old, i);
		snprintf(b, sizeof(b), new, i);
		EQ(FAT.unlink(&g_mnt, a), -ENOENT);
		EQ(FAT.unlink(&g_mnt, b), 0);
		CHECK(!exists(b));
	}
	EQ(entries(""), N / 2);
	remount();
	for (int i = 0; i < 10; i++) {
		snprintf(a, sizeof(a), "other%d.bin", i);
		EQ(put(a, 5000, 100 + i), 0);
	}
	for (int i = 1; i < N; i += 2) {
		snprintf(b, sizeof(b), new, i);
		EQ(wrong(b, 600, 600, i), 0);
		EQ(FAT.unlink(&g_mnt, b), 0);
	}
	EQ(entries(""), 10);
}

/* A directory without a free entry behind the last one. */
static void case_full_directory(void) {
	char path[32];
	for (int clusters = 1; clusters <= 2; clusters++) {
		int n = g_clu * clusters / 32 - 2;
		EQ(FAT.mkdir(&g_mnt, "dir", 0777), 0);
		for (int i = 0; i < n; i++) {
			snprintf(path, sizeof(path), "dir/F%d.TXT", i);
			EQ(put(path, 0, 0), 0);
		}
		EQ(entries("dir"), n);
		EQ(FAT.rmdir(&g_mnt, "dir"), -ENOTEMPTY);
		for (int i = 0; i < n; i++) {
			snprintf(path, sizeof(path), "dir/F%d.TXT", i);
			if (i == n - 1)
				EQ(FAT.rmdir(&g_mnt, "dir"), -ENOTEMPTY);
			EQ(FAT.unlink(&g_mnt, path), 0);
		}
		EQ(FAT.rmdir(&g_mnt, "dir"), 0);
	}
}

/* The numbers of the first two get three digits. */
#define SHORT_NAMES(f) ((f) < 2 ? 105 : 12)

/* fsck.vfat finds two files with the same short name. */
static void case_short_names(void) {
	static const char *const formats[] = {"Same beginning %d.txt", "A~B picture %d.jpeg",
	        "a~ x y %d.jpeg", "~ %d x.jpeg", "~~~~~~~~ %d.jpeg", "a~b~c~d %d.jpeg",
	        "IMG~2026 a %d.jpeg", "PHOTO~%d.jpeg", "PIC~9 %d.jpeg", "PIC~99 %d.jpeg",
	        "PICT~9.%d.jpeg", "x~1~9 %d.jpeg"};
	/* Short names that are taken when the long ones' are made. */
	static const char *const taken[] = {"PICABC~9.JPG", "PICAB~99.JPG", "SAMEBE~1.TXT",
	        "SAME_B~9.TXT", "PIC~9.JPE", "PIC~99.JPE", "PHOTO~9.JPE", "PHOTO~99.JPE",
	        "A~B_PI~1.JPE", "A~B_P~10.JPE"};
	const int nformats = sizeof(formats) / sizeof(*formats);
	const int ntaken = sizeof(taken) / sizeof(*taken);
	char path[64];
	EQ(FAT.mkdir(&g_mnt, "dir", 0777), 0);
	for (int i = 0; i < ntaken; i++) {
		snprintf(path, sizeof(path), "dir/%s", taken[i]);
		EQ(put(path, 10, i), 0);
	}
	int count = ntaken + 24;
	for (int f = 0; f < nformats; f++)
		for (int i = 0; i < SHORT_NAMES(f); i++, count++) {
			int n = snprintf(path, sizeof(path), "dir/");
			snprintf(path + n, sizeof(path) - (size_t)n, formats[f], i);
			EQ(put(path, 10, f + i), 0);
		}
	for (int i = 0; i < 12; i++) {
		snprintf(path, sizeof(path), "dir/PICABC picture %d.jpg", i);
		EQ(put(path, 10, i), 0);
		snprintf(path, sizeof(path), "dir/PICABC~9 again %d.jpg", i);
		EQ(put(path, 10, i), 0);
	}
	EQ(FAT.rename(&g_mnt, "dir/Same beginning 1.txt", "dir/PHOTO~119"), 0);
	EQ(FAT.rename(&g_mnt, "dir/Same beginning 2.txt", "dir/PHOTO~119 b"), 0);
	EQ(entries("dir"), count);
	for (int i = 0; i < ntaken; i++) {
		snprintf(path, sizeof(path), "dir/%s", taken[i]);
		EQ(wrong(path, 10, 10, i), 0);
	}
	for (int f = 1; f < nformats; f++)
		for (int i = 0; i < SHORT_NAMES(f); i++) {
			int n = snprintf(path, sizeof(path), "dir/");
			snprintf(path + n, sizeof(path) - (size_t)n, formats[f], i);
			EQ(wrong(path, 10, 10, f + i), 0);
		}
}

/* fsck.vfat checks each folder's "..". One of the folders gets the cluster whose number is the
 * sector of FAT12/16's root directory. */
static void case_parent(void) {
	char path[32];
	int n = g_fs->fs_type == FSTYPE_FAT32 ? 20 : (int)g_fs->fs_rootbase + 4;
	EQ(FAT.mkdir(&g_mnt, "p", 0777), 0);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "p/%d", i);
		EQ(FAT.mkdir(&g_mnt, path, 0777), 0);
	}
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "p/%d/sub", i);
		EQ(FAT.mkdir(&g_mnt, path, 0777), 0);
	}
}

static bool there(const char *path) {
	struct stat st;
	int ret = FAT.stat(&g_mnt, path, &st);
	CHECK(ret == 0 || ret == -ENOENT);
	return ret == 0;
}

static void move(const char *from, const char *to) {
	char path[64];
	EQ(FAT.rename(&g_mnt, from, to), 0);
	CHECK(!there(from) && there(to));
	snprintf(path, sizeof(path), "%s/deep/f.bin", to);
	EQ(wrong(path, 700, 700, 7), 0);
}

/* A folder moves with what is in it, never into itself. fsck.vfat checks its "..". */
static void case_moved(void) {
	static const char *const own[] = {"a long name/x", "A LONG NAME/x", "a long name/deep/x", "%s/x", "%s/Deep/x"};
	struct fat_dirinfo_s info;
	char alias[16], path[32];
	EQ(FAT.mkdir(&g_mnt, "p", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "q", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "p/one", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "p/one/deep", 0777), 0);
	EQ(put("p/one/deep/f.bin", 700, 7), 0);
	move("p/one", "q/a folder from p");
	move("q/a folder from p", "in the root");
	move("in the root", "q/two");
	move("q/two", "q/three");
	EQ(FAT.rename(&g_mnt, "p", "q/three/p"), 0);
	move("q/three", "a long name");
	EQ(fat_finddirentry(g_fs, &info, "a long name"), 0);
	const char *entry = (const char *)&g_fs->fs_buffer[info.fd_seq.ds_offset];
	snprintf(alias, sizeof(alias), "%.*s", (int)strcspn(entry, " "), entry);
	CHECK(strlen(alias) <= 8 && there(alias));
	for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
		snprintf(path, sizeof(path), own[i], alias);
		EQ(FAT.rename(&g_mnt, "a long name", path), -EINVAL);
	}
	EQ(wrong("a long name/deep/f.bin", 700, 700, 7), 0);
	CHECK(there("a long name/p") && there("q") && !there("p"));
}

static void case_card_full(void) {
	struct file f;
	struct stat st;
	char path[32];
	int n = g_clu / 32 - 2;

	/* Everything but a few clusters; a folder without a free entry; two short files. */
	EQ(FAT.mkdir(&g_mnt, "dir", 0777), 0);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "dir/F%d.TXT", i);
		EQ(put(path, 0, 0), 0);
	}
	EQ(put("a.bin", (size_t)g_clu + 100, 1), 0);
	EQ(put("full.bin", (size_t)g_clu, 2), 0);
	EQ(put("empty.bin", 0, 0), 0);
	char *buf = pattern((size_t)g_clu, 3);
	EQ(open_file(&f, "big.bin", O_WRONLY | O_CREAT), 0);
	ssize_t ret = 0;
	long clusters = -1;
	do
		clusters++;
	while ((ret = FAT.write(&f, buf, (size_t)g_clu)) == g_clu);
	EQ(ret, -ENOSPC);
	free(buf);
	EQ(FAT.truncate(&f, (off_t)(clusters - 2) * g_clu), 0);
	EQ(FAT.close(&f), 0);

	/* Two clusters are free: too few to grow by three, and they stay free. */
	const char *const files[] = {"a.bin", "full.bin", "empty.bin"};
	const int sizes[] = {g_clu + 100, g_clu, 0};
	for (int round = 0; round < 2; round++)
		for (int i = 0; i < 3; i++) {
			EQ(open_file(&f, files[i], O_RDWR), 0);
			EQ(FAT.truncate(&f, sizes[i] + g_clu * 4), -ENOSPC);
			EQ(FAT.fstat(&f, &st), 0);
			EQ(st.st_size, sizes[i]);
			EQ(FAT.close(&f), 0);
			EQ(wrong(files[i], (size_t)sizes[i], (size_t)sizes[i], i + 1), 0);
		}
	EQ(put("last.bin", (size_t)g_clu * 2, 4), 0);
	EQ(wrong("last.bin", (size_t)g_clu * 2, (size_t)g_clu * 2, 4), 0);

	/* None is free. */
	EQ(put("dir/ONE.MORE", 0, 0), -ENOSPC);
	EQ(FAT.mkdir(&g_mnt, "none", 0777), -ENOSPC);
	EQ(open_file(&f, "a.bin", O_RDWR), 0);
	EQ(FAT.seek(&f, g_clu * 2, SEEK_SET), g_clu * 2);
	EQ(FAT.write(&f, "x", 1), -ENOSPC);
	EQ(FAT.seek(&f, g_clu * 5, SEEK_SET), g_clu * 5);
	EQ(FAT.write(&f, "x", 1), -ENOSPC);
	EQ(FAT.close(&f), 0);
	EQ(wrong("a.bin", (size_t)g_clu + 100, (size_t)g_clu + 100, 1), 0);
	EQ(open_file(&f, "empty.bin", O_RDWR), 0);
	EQ(FAT.write(&f, "x", 1), -ENOSPC);
	EQ(FAT.close(&f), 0);

	EQ(FAT.unlink(&g_mnt, "last.bin"), 0);
	EQ(put("dir/ONE.MORE", 10, 5), 0);
	EQ(wrong("dir/ONE.MORE", 10, 10, 5), 0);
}

/* Gives path, a new file, a chain for size bytes, unwritten; the image has holes there. */
static void make_big(const char *path, uint32_t size) {
	struct file f;
	uint32_t clusters = size / (uint32_t)g_clu + (size % (uint32_t)g_clu != 0);
	EQ(put(path, 1, 0), 0);
	EQ(open_file(&f, path, O_RDONLY), 0);
	struct fat_shared_s *shared = ((struct fat_file_s *)f.f_priv)->ff_shared;
	uint32_t first = shared->s_startcluster;
	uint32_t sector = (uint32_t)shared->s_dirsector, index = shared->s_dirindex;
	uint32_t table = (uint32_t)g_fs->fs_fatbase, copies = g_fs->fs_fatnumfats;
	uint32_t copy_size = g_fs->fs_nfatsects, info = (uint32_t)g_fs->fs_fsinfo;
	FAT.close(&f);
	CHECK(first + clusters <= g_fs->fs_nclusters + 2);
	EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);

	uint32_t *chain = malloc(clusters * sizeof(*chain));
	for (uint32_t i = 0; i < clusters; i++)
		chain[i] = i + 1 < clusters ? first + i + 1 : 0x0fffffff;
	for (uint32_t c = 0; c < copies; c++)
		EQ(pwrite(g_image, chain, clusters * 4u, (table + c * copy_size) * 512ll + first * 4u),
		        clusters * 4u);
	free(chain);
	EQ(pwrite(g_image, &size, 4, sector * 512ll + index % 16 * 32 + 28), 4);
	uint32_t free_count;
	EQ(pread(g_image, &free_count, 4, info * 512ll + 488), 4);
	free_count -= clusters - 1;
	EQ(pwrite(g_image, &free_count, 4, info * 512ll + 488), 4);
	mount_card();
}

static void case_two_gb(void) {
	const off_t max = INT32_MAX;
	struct file f;
	char c = 0;

	/* Up to off_t's last byte. */
	make_big("a.bin", (uint32_t)max - 1);
	EQ(open_file(&f, "a.bin", O_RDWR), 0);
	EQ(FAT.seek(&f, 5, SEEK_SET), 5);
	EQ(FAT.write(&f, "first", 5), 5);
	EQ(FAT.seek(&f, g_clu * 3, SEEK_SET), g_clu * 3);
	EQ(FAT.write(&f, "third", 5), 5);
	EQ(FAT.seek(&f, max - 3, SEEK_SET), max - 3);
	EQ(FAT.write(&f, "xy", 2), 2);
	EQ(FAT.write(&f, "z", 1), 1);
	EQ(FAT.write(&f, "z", 1), -EFBIG);
	EQ(FAT.seek(&f, 0, SEEK_SET), 0);
	EQ(FAT.seek(&f, max - 2, SEEK_SET), max - 2);
	EQ(FAT.read(&f, &c, 1), 1);
	EQ(c, 'y');
	EQ(FAT.seek(&f, 5, SEEK_SET), 5);
	EQ(FAT.read(&f, &c, 1), 1);
	EQ(c, 'f');
	EQ(FAT.seek(&f, g_clu * 3, SEEK_SET), g_clu * 3);
	EQ(FAT.read(&f, &c, 1), 1);
	EQ(c, 't');
	/* Not in another cluster, at the same place. */
	for (int i = 1; i <= 4; i++) {
		EQ(FAT.seek(&f, g_clu * i - 4, SEEK_SET), g_clu * i - 4);
		EQ(FAT.read(&f, &c, 1), 1);
		EQ(c, 0);
	}
	EQ(FAT.seek(&f, max - 100000, SEEK_SET), max - 100000);
	EQ(FAT.read(&f, &c, 1), 1);
	EQ(c, 0);
	EQ(FAT.truncate(&f, max - 40000), 0);
	EQ(FAT.truncate(&f, max), 0);
	EQ(FAT.close(&f), 0);
	EQ(FAT.unlink(&g_mnt, "a.bin"), 0);
}

/* A file from a PC whose size exceeds off_t. */
static void case_over_two_gb(void) {
	struct file f;
	make_big("b.bin", (uint32_t)INT32_MAX + 100);
	EQ(open_file(&f, "b.bin", O_RDWR), -EFBIG);
	EQ(open_file(&f, "b.bin", O_WRONLY | O_APPEND), -EFBIG);
	EQ(open_file(&f, "b.bin", O_RDONLY), 0);
	EQ(FAT.close(&f), 0);
	EQ(put("b.bin", 100, 1), 0);
	EQ(wrong("b.bin", 100, 100, 1), 0);
}

/* The size of path, or a negative error. */
static long size_of(const char *path) {
	struct stat st;
	int ret = FAT.stat(&g_mnt, path, &st);
	return ret ? ret : (long)st.st_size;
}

static void listed_name(char *out, size_t max, const char *dir, int i) {
	static const char *const forms[] = {"%sIMG_%04d.JPG", "%simg_%04d.jpg", "%sA long name %d.jpeg",
	        "%s\u041f\u0435\u0441\u043d\u044f %d \u2013 \u043f\u0440\u0438\u043c\u0435\u0440.mp3"};
	snprintf(out, max, forms[i % 4], dir, i);
}

/* The same with a second listing of the folder, further on, as when the music scan is there. */
static void two_listings(int names) {
	struct fs_dirent_s *dir, *other;
	struct dirent e;
	char path[300];
	int n = 0;
	EQ(FAT.opendir(&g_mnt, "many", &dir), 0);
	EQ(FAT.opendir(&g_mnt, "many", &other), 0);
	for (int i = 0; i < 50; i++)
		EQ(FAT.readdir(&g_mnt, other, &e), 0);
	g_reads = 0;
	while (FAT.readdir(&g_mnt, dir, &e) == 0) {
		snprintf(path, sizeof(path), "many/%s", e.d_name);
		FAT.readdir(&g_mnt, other, &e);
		CHECK(size_of(path) >= 0);
		n++;
	}
	FAT.closedir(&g_mnt, other);
	FAT.closedir(&g_mnt, dir);
	CHECK(n >= names);
	printf("  with a second listing: %u sectors read\n", g_reads);
	CHECK(g_reads < 8u * (unsigned)names);
}

/* stat() of each name as readdir() gives it finds that file, without a search of the directory:
 * the root and a folder. Then the same with files changed right after they were listed. */
static void case_listing(void) {
	enum { N = 240 };
	static const char *const dirs[] = {"", "many/"};
	char path[300];
	EQ(FAT.mkdir(&g_mnt, "many", 0777), 0);
	for (int d = 1; d >= 0; d--) { /* the root last: each look-up of "many" searches it */
		for (int i = 0; i < N; i++) {
			listed_name(path, sizeof(path), dirs[d], i);
			EQ(put(path, (size_t)i + 1, i), 0);
		}
		struct fs_dirent_s *dir;
		struct dirent e;
		bool seen[N] = {0};
		int n = 0;
		remount();
		g_reads = 0;
		EQ(FAT.opendir(&g_mnt, d ? "many" : "", &dir), 0);
		while (FAT.readdir(&g_mnt, dir, &e) == 0) {
			snprintf(path, sizeof(path), "%s%s", dirs[d], e.d_name);
			if (e.d_type != DTYPE_FILE)
				continue;
			long size = size_of(path);
			char name[300];
			listed_name(name, sizeof(name), dirs[d], (int)size - 1);
			CHECK(size >= 1 && size <= N && !seen[size - 1] && !strcmp(name, path));
			if (size >= 1 && size <= N)
				seen[size - 1] = true;
			n++;
		}
		FAT.closedir(&g_mnt, dir);
		EQ(n, N);
		printf("  %d files listed with their sizes: %u sectors read\n", N, g_reads);
		CHECK(g_reads < 4 * N);
		if (d)
			two_listings(N);
	}
	struct fs_dirent_s *dir;
	struct dirent e;
	int n = 0, renamed = 0;
	EQ(FAT.opendir(&g_mnt, "many", &dir), 0);
	while (FAT.readdir(&g_mnt, dir, &e) == 0) {
		if (e.d_type != DTYPE_FILE || !strncmp(e.d_name, "new", 3))
			continue;
		snprintf(path, sizeof(path), "many/%s", e.d_name);
		long size = size_of(path);
		switch (n++ % 4) {
		case 0:
			EQ(FAT.unlink(&g_mnt, path), 0);
			EQ(size_of(path), -ENOENT);
			break;
		case 1:
			snprintf(e.d_name, sizeof(e.d_name), "many/new name %d.txt", n);
			EQ(FAT.rename(&g_mnt, path, e.d_name), 0);
			EQ(size_of(path), -ENOENT);
			EQ(size_of(e.d_name), size);
			renamed++;
			break;
		case 2:
			EQ(FAT.unlink(&g_mnt, path), 0);
			EQ(put(path, 3000, 7), 0);
			EQ(size_of(path), 3000);
			EQ(wrong(path, 3000, 3000, 7), 0);
			break;
		default:
			EQ(put(path, 5000, 9), 0);
			EQ(size_of(path), 5000);
			/* The same name in another folder is another file. */
			EQ(size_of(path + 5), size);
		}
		if (n > 2 * N)
			break;
	}
	FAT.closedir(&g_mnt, dir);
	CHECK(n >= N && renamed >= N / 4);
}

/* A name of 200 Cyrillic letters, which FW89 can't write: 200 of "q" changed on the card. It is
 * listed by its short name, which finds it. */
static void case_long_utf8(void) {
	char path[300] = "long/";
	memset(path + 5, 'q', 200);
	strcpy(path + 205, ".txt");
	EQ(FAT.mkdir(&g_mnt, "long", 0777), 0);
	EQ(put(path, 321, 1), 0);
	EQ(put("long/other.txt", 5, 1), 0);
	EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);
	int changed = 0;
	for (uint32_t sector = 0; sector < g_sectors; sector++) {
		uint8_t buf[512];
		if (pread(g_image, buf, 512, sector * 512ll) != 512)
			break;
		bool dirty = false;
		for (unsigned at = 0; at < 512; at += 32) {
			uint8_t *d = buf + at;
			if (d[11] != 0x0f || d[12] || d[26] || d[27])
				continue;
			for (unsigned i = 1; i < 31; i += i == 9 ? 5 : i == 24 ? 4 : 2)
				if (d[i] == 'q' && !d[i + 1]) {
					d[i] = 0x36;
					d[i + 1] = 0x04;
					dirty = true;
					changed++;
				}
		}
		if (dirty)
			CHECK(pwrite(g_image, buf, 512, sector * 512ll) == 512);
	}
	EQ(changed, 200);
	mount_card();
	struct fs_dirent_s *dir;
	struct dirent e;
	char name[NAME_MAX + 1] = "";
	EQ(FAT.opendir(&g_mnt, "long", &dir), 0);
	while (FAT.readdir(&g_mnt, dir, &e) == 0)
		if (strcmp(e.d_name, "other.txt"))
			strcpy(name, e.d_name);
	FAT.closedir(&g_mnt, dir);
	snprintf(path, sizeof(path), "long/%s", name);
	CHECK(strlen(name) <= 12);
	remount();
	EQ(size_of(path), 321);
	EQ(wrong(path, 321, 321, 1), 0);
	EQ(FAT.unlink(&g_mnt, path), 0);
	EQ(entries("long"), 1);
	EQ(FAT.unlink(&g_mnt, "long/other.txt"), 0);
	EQ(FAT.rmdir(&g_mnt, "long"), 0);
}

/* A listing goes on in the middle of a long name written meanwhile: a removal by the short name it
 * gives then takes the whole name along, and the next file there is listed. */
static void case_listing_moved(void) {
	struct fs_dirent_s *dir;
	struct dirent e;

	EQ(FAT.mkdir(&g_mnt, "moved", 0777), 0);
	EQ(put("moved/F1.TXT", 10, 1), 0);
	EQ(put("moved/F2.TXT", 10, 2), 0);
	EQ(put("moved/F3.TXT", 10, 3), 0);
	EQ(put("moved/LAST.TXT", 10, 4), 0);
	EQ(FAT.opendir(&g_mnt, "moved", &dir), 0);
	do
		EQ(FAT.readdir(&g_mnt, dir, &e), 0);
	while (strcasecmp(e.d_name, "F1.TXT"));
	EQ(FAT.unlink(&g_mnt, "moved/F1.TXT"), 0);
	EQ(FAT.unlink(&g_mnt, "moved/F2.TXT"), 0);
	EQ(FAT.unlink(&g_mnt, "moved/F3.TXT"), 0);
	EQ(put("moved/A longer name.txt", 10, 5), 0);
	EQ(FAT.readdir(&g_mnt, dir, &e), 0);
	if (strcasecmp(e.d_name, "LAST.TXT")) {
		char path[sizeof(e.d_name) + 8];
		snprintf(path, sizeof(path), "moved/%s", e.d_name);
		EQ(FAT.unlink(&g_mnt, path), 0);
	}
	FAT.closedir(&g_mnt, dir);
	int had = (int)entries("moved");
	EQ(put("moved/F9.TXT", 10, 6), 0);
	EQ(entries("moved"), had + 1);
}

/* --- The card pulled while threads use it --------------------------------------------------- */

static void *look_up(void *arg) {
	struct stat st;
	(void)arg;
	return (void *)(intptr_t)FAT.stat(&g_mnt, "sub/a.bin", &st);
}

static void *close_file(void *arg) {
	return (void *)(intptr_t)FAT.close(arg);
}

static void *list_folder(void *arg) {
	struct dirent e;
	return (void *)(intptr_t)FAT.readdir(&g_mnt, arg, &e);
}

static void *pull(void *arg) {
	(void)arg;
	return (void *)(intptr_t)FAT.unbind(g_mnt.i_private, NULL, MNT_FORCE);
}

/* One thread reads the card, the unmount waits for it, and three more wait behind the unmount. */
static void case_pulled(void) {
	void *(*const run[])(void *) = {look_up, pull, look_up, close_file, list_folder};
	const long want[] = {-ENODEV, 0, -ENODEV, 0, -ENODEV};
	enum { N = sizeof(run) / sizeof(*run) };
	pthread_t t[N];
	struct file f;
	struct fs_dirent_s *dir;
	EQ(FAT.mkdir(&g_mnt, "sub", 0777), 0);
	EQ(put("sub/a.bin", 5000, 1), 0);
	remount();
	EQ(open_file(&f, "sub/a.bin", O_RDONLY), 0);
	EQ(FAT.opendir(&g_mnt, "sub", &dir), 0);
	struct stat st;
	EQ(FAT.stat(&g_mnt, "none", &st), -ENOENT); /* so that the next look-up reads the card */
	void *args[N] = {[3] = &f, [4] = dir};
	g_hold = true;
	for (unsigned i = 0; i < N; i++) {
		pthread_create(&t[i], NULL, run[i], args[i]);
		while (i ? shim_waiting(&g_fs->fs_lock.mutex) < i : !g_held)
			usleep(1000);
	}
	g_gone = true;
	g_hold = false;
	struct timespec end;
	clock_gettime(CLOCK_REALTIME, &end);
	end.tv_sec += 10;
	for (unsigned i = 0; i < N; i++) {
		void *ret = NULL;
		int late = pthread_timedjoin_np(t[i], &ret, &end);
		EQ(late, 0);
		if (!late)
			EQ((intptr_t)ret, want[i]);
	}
	if (g_failures)
		exit(1); /* threads are left */
	free(dir);
	g_gone = false;
	mount_card();
	EQ(wrong("sub/a.bin", 5000, 5000, 1), 0);
}

/* The place of the root's file with the short name NAME ("ONE     BIN") on the card, 0 for none, and
 * its entry. */
static off_t find_entry(const char *name, unsigned char *entry) {
	EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);
	mount_card();
	for (off_t at = 32; at < g_sectors * 512ll && pread(g_image, entry, 32, at) == 32; at += 32)
		if (!memcmp(entry, name, 11))
			return at;
	CHECK(false);
	return 0;
}

/* The attributes of that file, replaced by SET if it isn't negative. */
static int attributes(const char *name, int set) {
	unsigned char entry[32] = {0}, value = (unsigned char)set;
	off_t at = find_entry(name, entry);
	if (at && set >= 0) {
		CHECK(pwrite(g_image, &value, 1, at + 11) == 1);
		EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);
		mount_card();
	}
	return at ? entry[11] : -1;
}

/* Such a file isn't written, but goes, and so does a folder with the attribute. */
static void case_write_protected(void) {
	struct file f;
	struct stat st;
	EQ(put("ONE.BIN", 3 * (size_t)g_clu, 1), 0);
	EQ(FAT.mkdir(&g_mnt, "DIR", 0777), 0);
	CHECK(attributes("ONE     BIN", 0x21) >= 0);
	CHECK(attributes("DIR        ", 0x11) >= 0);
	EQ(FAT.stat(&g_mnt, "ONE.BIN", &st), 0);
	CHECK(!(st.st_mode & S_IWUSR));
	EQ(open_file(&f, "ONE.BIN", O_WRONLY), -EACCES);
	EQ(open_file(&f, "ONE.BIN", O_WRONLY | O_CREAT | O_TRUNC), -EACCES);
	EQ(wrong("ONE.BIN", 3 * (size_t)g_clu, 3 * (size_t)g_clu, 1), 0);
	EQ(FAT.unlink(&g_mnt, "ONE.BIN"), 0);
	EQ(FAT.rmdir(&g_mnt, "DIR"), 0);
	CHECK(!exists("ONE.BIN") && !exists("DIR"));
}

/* Hidden and system stay whatever is done to a file's size. */
static void case_attributes(void) {
	struct file f;
	size_t size = 3 * (size_t)g_clu;
	EQ(put("ONE.BIN", size, 1), 0);
	CHECK(attributes("ONE     BIN", 0x06) >= 0);
	EQ(open_file(&f, "ONE.BIN", O_RDWR), 0);
	EQ(FAT.truncate(&f, 100), 0);
	EQ(FAT.close(&f), 0);
	EQ(attributes("ONE     BIN", 0x06), 0x26);
	EQ(wrong("ONE.BIN", 100, 100, 1), 0);
	EQ(open_file(&f, "ONE.BIN", O_RDWR), 0);
	EQ(FAT.truncate(&f, 0), 0);
	EQ(FAT.close(&f), 0);
	EQ(attributes("ONE     BIN", 0x06), 0x26);
	EQ(put("ONE.BIN", size, 2), 0);
	EQ(attributes("ONE     BIN", -1), 0x26);
	EQ(wrong("ONE.BIN", size, size, 2), 0);
}

/* The card's times are local time: what a PC reads, and what it wrote. */
/* A name that starts with a dot has no short form: it gets a long name and an alias. */
static void case_leading_dot(void) {
	static const char *const names[] = {".txt", ".TX", ".nomedia", ".a.b", "sub/.txt"};
	unsigned char entry[32];
	EQ(FAT.mkdir(&g_mnt, "sub", 0777), 0);
	for (int i = 0; i < 5; i++)
		EQ(put(names[i], 600, i), 0);
	remount();
	EQ(entries(""), 5);
	for (int i = 0; i < 5; i++)
		EQ(wrong(names[i], 600, 600, i), 0);
	find_entry("TXT~1      ", entry);
	/* One that was written as a short name of spaces can still be deleted. */
	EQ(put("X.OLD", 600, 9), 0);
	off_t at = find_entry("X       OLD", entry);
	EQ(pwrite(g_image, " ", 1, at), 1);
	remount();
	EQ(wrong(".old", 600, 600, 9), 0);
	EQ(FAT.unlink(&g_mnt, ".old"), 0);
	EQ(entries(""), 5);
}

static void case_zone(void) {
	struct stat st;
	unsigned char entry[32];
	time_t before = time(NULL);
	g_zone = 180;
	EQ(put("ONE.BIN", 10, 1), 0);
	EQ(FAT.stat(&g_mnt, "ONE.BIN", &st), 0);
	CHECK(st.st_mtime >= before - 2 && st.st_mtime <= time(NULL));
	time_t written = st.st_mtime;
	off_t at = find_entry("ONE     BIN", entry);
	time_t local = written + 180 * 60;
	struct tm tm;
	gmtime_r(&local, &tm);
	EQ(entry[22] | entry[23] << 8, tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
	EQ(entry[24] | entry[25] << 8, (tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
	CHECK(at > 0);
	g_zone = -300;
	EQ(FAT.stat(&g_mnt, "ONE.BIN", &st), 0);
	EQ(st.st_mtime, written + 8 * 3600);
	/* The offset is that of the file's day. */
	g_zone = 180;
	g_summer = written + 86400;
	EQ(FAT.stat(&g_mnt, "ONE.BIN", &st), 0);
	EQ(st.st_mtime, written);
	g_summer = written - 86400;
	EQ(FAT.stat(&g_mnt, "ONE.BIN", &st), 0);
	EQ(st.st_mtime, written - 3600);
}

/* --- Sectors that can't be read or written -------------------------------------------------- */

/* Entries that are whole in a sector of the FAT. */
static uint32_t fat_entries(void) {
	return g_fs->fs_type == FSTYPE_FAT12 ? 341 : g_fs->fs_type == FSTYPE_FAT16 ? 256 : 128;
}

/* Where the cluster's entry ends. */
static off_t fat_sector(uint32_t cluster) {
	return g_fs->fs_fatbase +
	       (g_fs->fs_type == FSTYPE_FAT12 ? cluster * 3 / 2 + 1
	                                      : cluster * (g_fs->fs_type == FSTYPE_FAT16 ? 2 : 4)) /
	               512;
}

static uint32_t file_cluster(const struct file *f) {
	return (uint32_t)((struct fat_file_s *)f->f_priv)->ff_shared->s_startcluster;
}

static uint32_t first_cluster(const char *folder) {
	struct fs_dirent_s *dir;
	EQ(FAT.opendir(&g_mnt, folder, &dir), 0);
	uint32_t cluster = (uint32_t)((struct fat_dirent_s *)dir)->dir.fd_startcluster;
	FAT.closedir(&g_mnt, dir);
	return cluster;
}

/* A folder with this many clusters, each full but the last, which has one free entry. */
static int fill_folder(const char *folder, int clusters) {
	char path[32];
	int n = g_clu * clusters / 32 - 3;
	EQ(FAT.mkdir(&g_mnt, folder, 0777), 0);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "%s/F%d.TXT", folder, i);
		EQ(put(path, 0, 0), 0);
	}
	return n;
}

/* A move that a bad sector stops leaves one of the two names. The new one's entries begin in every
 * place of a sector in turn. */
static void case_bad_move(void) {
	static const char *const from[] = {"p/one", "p/file.bin"}, *const inside[] = {"/deep/f.bin", ""};
	const char *to = "q/a name that takes several entries.bin";
	char path[80];
	EQ(FAT.mkdir(&g_mnt, "p", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "q", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "p/one", 0777), 0);
	EQ(FAT.mkdir(&g_mnt, "p/one/deep", 0777), 0);
	EQ(put("p/one/deep/f.bin", 700, 7), 0);
	EQ(put("p/file.bin", 700, 7), 0);
	const off_t q = fat_cluster2sector(g_fs, first_cluster("q"));
	for (int round = 0; round < 16; round++) {
		const off_t sectors[] = {fat_cluster2sector(g_fs, first_cluster("p/one")),
		                         fat_cluster2sector(g_fs, first_cluster("p")), q, q + 1};
		for (int i = 0; i < 16; i++) {
			const char *old = from[i / 8];
			off_t *bad = i & 4 ? &g_bad_write : &g_bad_read;
			if (g_clu == 512 && (i & 3) == 3)
				continue;
			*bad = sectors[i & 3];
			int ret = FAT.rename(&g_mnt, old, to);
			*bad = -1;
			CHECK(ret == 0 || ret == -EIO);
			bool moved = there(to);
			EQ(there(old), !moved);
			if (ret == 0)
				CHECK(moved);
			snprintf(path, sizeof(path), "%s%s", moved ? to : old, inside[i / 8]);
			EQ(wrong(path, 700, 700, 7), 0);
			if (moved)
				EQ(FAT.rename(&g_mnt, to, old), 0);
		}
		snprintf(path, sizeof(path), "q/%d", round);
		EQ(put(path, 0, 0), 0);
	}
}

/* Everything that looks for a name in a folder that can't be read to its end: it isn't known
 * whether the name is there. */
static void not_known(const char *folder, const char *name) {
	char path[32], below[48];
	struct stat st;
	struct file f;
	snprintf(path, sizeof(path), "%s/%s", folder, name);
	snprintf(below, sizeof(below), "%s/x", path);
	EQ(FAT.stat(&g_mnt, path, &st), -EIO);
	EQ(FAT.stat(&g_mnt, below, &st), -EIO);
	EQ(open_file(&f, path, O_RDONLY), -EIO);
	EQ(open_file(&f, path, O_WRONLY | O_CREAT), -EIO);
	EQ(FAT.mkdir(&g_mnt, path, 0777), -EIO);
	EQ(FAT.unlink(&g_mnt, path), -EIO);
	EQ(FAT.rmdir(&g_mnt, path), -EIO);
	EQ(FAT.rename(&g_mnt, path, "elsewhere"), -EIO);
	EQ(FAT.rename(&g_mnt, "a.bin", path), -EIO);
}

/* The entries that readdir() gives before it fails, which it keeps doing. */
static int listed(const char *folder) {
	struct fs_dirent_s *dir;
	struct dirent e;
	int n = 0, ret;
	EQ(FAT.opendir(&g_mnt, folder, &dir), 0);
	while (!(ret = FAT.readdir(&g_mnt, dir, &e)) && n < 100000)
		n++;
	EQ(ret, -EIO);
	EQ(FAT.readdir(&g_mnt, dir, &e), -EIO);
	FAT.closedir(&g_mnt, dir);
	return n;
}

static void case_bad_fat(void) {
	struct file log, song, other;
	struct stat st;
	uint32_t per = fat_entries(), chain[400], n = 0;
	size_t first = per / 2 * (size_t)g_clu, second = per * (size_t)g_clu;
	char *buf = pattern(second, 9);
	EQ(put("a.bin", (size_t)g_clu, 9), 0);
	EQ(put("first.bin", first, 2), 0);
	EQ(put("second.bin", second, 3), 0); /* goes on in the FAT's second sector */

	EQ(open_file(&log, "a.bin", O_RDWR | O_APPEND), 0);
	EQ(open_file(&song, "second.bin", O_RDONLY), 0);
	g_bad_read = g_fs->fs_fatbase + 1;
	ssize_t got;
	while ((got = FAT.read(&song, buf, (size_t)g_clu)) > 0)
		;
	EQ(got, -EIO);
	EQ(FAT.read(&song, buf, 1), -EIO);
	free(buf);
	buf = pattern((size_t)g_clu + 100, 9);
	EQ(FAT.write(&log, buf + g_clu, 100), -EIO); /* the free clusters are in that sector */
	g_bad_read = -1;
	EQ(FAT.write(&log, buf + g_clu, 100), 100);
	EQ(FAT.close(&log), 0);
	EQ(FAT.close(&song), 0);
	remount();
	EQ(wrong("a.bin", (size_t)g_clu + 100, (size_t)g_clu + 100, 9), 0);
	EQ(wrong("first.bin", first, first, 2), 0);
	EQ(wrong("second.bin", second, second, 3), 0);

	/* A file is emptied that another handle has open, and half of its clusters can't be freed. */
	EQ(open_file(&other, "second.bin", O_RDWR), 0);
	for (uint32_t c = file_cluster(&other); c >= 2 && c < g_fs->fs_nclusters + 2 && n < 400;
	        c = (uint32_t)fat_getcluster(g_fs, c))
		chain[n++] = c;
	EQ(n, per);
	EQ(FAT.stat(&g_mnt, "none", &st), -ENOENT);
	g_bad_read = g_fs->fs_fatbase + 1;
	EQ(open_file(&song, "second.bin", O_WRONLY | O_TRUNC), -EIO);
	g_bad_read = -1;
	g_fs->fs_fsinextfree = 0;
	EQ(put("new.bin", 10 * (size_t)g_clu, 4), 0);
	EQ(FAT.write(&other, buf, (size_t)g_clu), g_clu);
	EQ(FAT.close(&other), 0);
	EQ(wrong("new.bin", 10 * (size_t)g_clu, 10 * (size_t)g_clu, 4), 0);
	EQ(wrong("second.bin", (size_t)g_clu, (size_t)g_clu, 9), 0);
	EQ(wrong("first.bin", first, first, 2), 0);
	free(buf);
	while (n > 1 && fat_sector(chain[n - 2]) > g_fs->fs_fatbase)
		n--;
	EQ(fat_removechain(g_fs, chain[n - 1]), 0); /* the lost clusters, for fsck.vfat */
	EQ(fat_updatefsinfo(g_fs), 0);

	/* A folder that goes on by way of that sector. */
	EQ(FAT.mkdir(&g_mnt, "sub", 0777), 0);
	g_fs->fs_fsinextfree = per * 3;
	int files = fill_folder("sub/dir", 2);
	g_bad_read = fat_sector(first_cluster("sub/dir"));
	EQ(g_bad_read, g_fs->fs_fatbase + 3);
	EQ(listed("sub/dir"), g_clu / 32 - 2);
	not_known("sub/dir", "NONE.TXT");
	EQ(FAT.stat(&g_mnt, "sub/dir/F0.TXT", &st), 0);
	g_bad_read = -1;
	EQ(entries("sub/dir"), files);
}

static void case_bad_directory(void) {
	struct stat st;
	char last[24];
	EQ(put("a.bin", 100, 1), 0);
	int n = fill_folder("dir", 3);
	snprintf(last, sizeof(last), "F%d.TXT", n - 1);
	remount();
	g_bad_read = fat_cluster2sector(g_fs, (uint32_t)fat_getcluster(g_fs, first_cluster("dir")));
	EQ(listed("dir"), g_clu / 32 - 2);
	EQ(listed("dir"), g_clu / 32 - 2);
	not_known("dir", "NONE.TXT");
	not_known("dir", "A longer name.txt");
	not_known("dir", last);
	EQ(FAT.stat(&g_mnt, "dir/F0.TXT", &st), 0);
	EQ(FAT.rename(&g_mnt, "dir/F0.TXT", "dir/F0.BAK"), -EIO);
	EQ(FAT.stat(&g_mnt, "a.bin", &st), 0);
	EQ(st.st_size, 100);
	EQ(put("b.bin", 3000, 2), 0);
	g_bad_read = -1;
	EQ(entries("dir"), n);
	EQ(entries(""), 3);
	remount();
	EQ(entries("dir"), n);
	EQ(wrong("b.bin", 3000, 3000, 2), 0);
	snprintf(last, sizeof(last), "dir/F%d.TXT", n - 1);
	EQ(FAT.stat(&g_mnt, last, &st), 0);
}

static void case_bad_file(void) {
	struct file f;
	char buf[1024], *data = pattern(3000, 1);
	EQ(put("a.bin", 3000, 1), 0);
	EQ(open_file(&f, "a.bin", O_RDWR), 0);
	off_t at = g_fs->fs_fatsecperclus > 1 ? 512 : 0, good = 1024 - at * 2;
	g_bad_read = fat_cluster2sector(g_fs, file_cluster(&f)) + at / 512;
	EQ(FAT.seek(&f, good + 10, SEEK_SET), good + 10);
	EQ(FAT.read(&f, buf, 100), 100);
	EQ(FAT.seek(&f, at + 10, SEEK_SET), at + 10);
	EQ(FAT.read(&f, buf, 100), -EIO);
	EQ(FAT.read(&f, buf, 100), -EIO);
	EQ(FAT.write(&f, "x", 1), -EIO);
	EQ(FAT.seek(&f, good + 10, SEEK_SET), good + 10);
	EQ(FAT.read(&f, buf, 502), 502);
	EQ(memcmp(buf, data + good + 10, 502), 0);
	g_bad_read = -1;
	EQ(FAT.close(&f), 0);
	EQ(wrong("a.bin", 3000, 3000, 1), 0);

	/* Data that can't be written: neither old data nor a lost write. */
	EQ(open_file(&f, "a.bin", O_RDWR), 0);
	g_bad_write = fat_cluster2sector(g_fs, file_cluster(&f));
	EQ(FAT.write(&f, data + 100, 100), 100);
	EQ(FAT.seek(&f, 10, SEEK_SET), 10);
	EQ(FAT.seek(&f, 0, SEEK_SET), 0);
	EQ(FAT.read(&f, buf, sizeof(buf)), -EIO);
	EQ(FAT.write(&f, data, sizeof(buf)), -EIO);
	EQ(FAT.sync(&f), -EIO);
	g_bad_write = -1;
	EQ(FAT.read(&f, buf, 512), 512);
	EQ(memcmp(buf, data + 100, 100) || memcmp(buf + 100, data + 100, 412), 0);
	EQ(FAT.seek(&f, 0, SEEK_SET), 0);
	EQ(FAT.write(&f, data, 100), 100);
	g_bad_write = fat_cluster2sector(g_fs, file_cluster(&f));
	EQ(FAT.close(&f), -EIO);
	EQ(open_file(&f, "a.bin", O_RDONLY), 0);
	EQ(FAT.read(&f, buf, 1), 1);
	EQ(FAT.close(&f), 0);
	g_bad_write = -1;
	EQ(put("a.bin", 3000, 1), 0);
	free(data);
}

/* A new cluster of a folder that can't be cleared, with something in it that looks like entries. */
static void case_bad_growth(void) {
	struct stat st;
	char junk[512];
	int n = fill_folder("dir", 1);
	EQ(put("dir/LAST.TXT", 0, 0), 0);
	uint32_t next = (uint32_t)g_fs->fs_fsinextfree + 1;
	while (fat_getcluster(g_fs, next))
		next++;
	memset(junk, 'A', sizeof(junk));
	off_t sector = fat_cluster2sector(g_fs, next);
	for (int i = 0; i < g_fs->fs_fatsecperclus; i++)
		EQ(pwrite(g_image, junk, 512, (sector + i) * 512ll), 512);
	g_bad_write = sector + g_fs->fs_fatsecperclus - 1;
	EQ(put("dir/NEW.TXT", 0, 0), -EIO);
	g_fs->fs_fsinextfree = next - 1;
	if (g_fs->fs_fatsecperclus > 1)
		EQ(FAT.mkdir(&g_mnt, "sub", 0777), -EIO);
	EQ(entries("dir"), n + 1);
	EQ(FAT.stat(&g_mnt, "dir/NEW.TXT", &st), -ENOENT);
	g_bad_write = -1;
	remount();
	EQ(entries("dir"), n + 1);
	EQ(put("dir/NEW.TXT", 0, 0), 0);
	EQ(entries("dir"), n + 2);

	/* A new file's entry goes to the card at the latest with the unmount. */
	EQ(put("dir/EMPTY.TXT", 0, 0), 0);
	remount();
	EQ(entries("dir"), n + 3);
}

/* A folder whose last cluster leads back to its first. */
static void case_endless_directory(void) {
	struct stat st;
	EQ(put("a.bin", 100, 1), 0);
	int n = fill_folder("loop", 2);
	EQ(put("loop/LAST.TXT", 0, 0), 0);
	uint32_t first = first_cluster("loop"), last = (uint32_t)fat_getcluster(g_fs, first);
	EQ(fat_putcluster(g_fs, last, first), 0);
	remount();
	alarm(60); /* ends the program */
	CHECK(listed("loop") <= 65536);
	not_known("loop", "NONE.TXT");
	not_known("loop", "A longer name.txt");
	EQ(FAT.stat(&g_mnt, "loop/F0.TXT", &st), 0);
	EQ(FAT.rename(&g_mnt, "loop/F0.TXT", "loop/F0.BAK"), -EIO);
	EQ(FAT.rmdir(&g_mnt, "loop"), -ENOTEMPTY);
	alarm(0);
	EQ(fat_putcluster(g_fs, last, 0x0fffffff), 0);
	EQ(entries("loop"), n + 1);
}

/* A folder of 65536 entries, FAT's limit, is whole and takes no more. */
static void case_largest_directory(void) {
	struct stat st;
	char sector[512], name[24];
	EQ(FAT.mkdir(&g_mnt, "dir", 0777), 0);
	int clusters = 65536 / (g_clu / 32), n = 0;
	for (int32_t c = (int32_t)first_cluster("dir"), i = 0; i < clusters; i++) {
		for (int s = 0; s < g_fs->fs_fatsecperclus; s++) {
			off_t at = (fat_cluster2sector(g_fs, (uint32_t)c) + s) * 512ll;
			EQ(pread(g_image, sector, 512, at), 512);
			for (int e = i || s ? 0 : 2; e < 16; e++) {
				memset(sector + e * 32, 0, 32);
				snprintf(name, sizeof(name), "F%07dTXT", n++);
				memcpy(sector + e * 32, name, 11);
			}
			EQ(pwrite(g_image, sector, 512, at), 512);
		}
		if (i < clusters - 1)
			CHECK((c = fat_extendchain(g_fs, (uint32_t)c)) >= 2);
	}
	EQ(fat_updatefsinfo(g_fs), 0);
	remount();
	EQ(n, 65534);
	EQ(entries("dir"), n);
	EQ(FAT.stat(&g_mnt, "dir/F0065533.TXT", &st), 0);
	EQ(FAT.stat(&g_mnt, "dir/NONE.TXT", &st), -ENOENT);
	EQ(put("dir/NEW.TXT", 0, 0), -ENOSPC);
	EQ(FAT.unlink(&g_mnt, "dir/F0065533.TXT"), 0);
	EQ(put("dir/NEW.TXT", 0, 0), 0);
	EQ(entries("dir"), n);
}

/* --- Cards at the limits between FAT12, FAT16 and FAT32 -------------------------------------- */

static size_t limit_size(void) {
	uint32_t clusters = g_fs->fs_nclusters / 8 < 20 ? g_fs->fs_nclusters / 8 : 20;
	return clusters * (size_t)g_clu - 100;
}

static void limit_files(void) {
	EQ(wrong("sub/first.bin", 3000, 3000, 1), 0);
	EQ(wrong("sub/A long name.bin", limit_size(), limit_size(), 2), 0);
	EQ(wrong("LAST.BIN", limit_size(), limit_size(), 3), 0);
	EQ(wrong("WRAPPED.BIN", limit_size(), limit_size(), 4), 0);
}

/* What statfs() gives, against the FAT itself. */
static void limit_free(void) {
	struct statfs st;
	uint32_t n = 0;
	EQ(FAT.statfs(&g_mnt, &st), 0);
	for (uint32_t c = 2; c < g_fs->fs_nclusters + 2; c++)
		n += fat_getcluster(g_fs, c) == 0;
	EQ(st.f_bfree, n);
}

/* Files in the first and the last clusters. */
static void case_limit_write(void) {
	EQ(FAT.mkdir(&g_mnt, "sub", 0777), 0);
	EQ(put("sub/first.bin", 3000, 1), 0);
	limit_free();
	uint32_t taken = (uint32_t)(limit_size() / (size_t)g_clu + 1) * 5 / 2;
	g_fs->fs_fsinextfree = g_fs->fs_nclusters + 1 - taken;
	EQ(put("sub/A long name.bin", limit_size(), 2), 0);
	EQ(put("LAST.BIN", limit_size(), 9), 0);
	EQ(put("WRAPPED.BIN", limit_size(), 4), 0);
	EQ(FAT.unlink(&g_mnt, "LAST.BIN"), 0);
	EQ(put("LAST.BIN", limit_size(), 3), 0);
	remount();
	limit_free();
	limit_files();
}

static void case_limit_read(void) {
	limit_files();
}

/* A card without room for another cluster. */
static void case_filled(void) {
	char name[16];
	int n = 0, ret;
	const size_t size = 200 * (size_t)g_clu;
	do {
		snprintf(name, sizeof(name), "F%d.BIN", n++);
		ret = put(name, size, n);
	} while (!ret);
	EQ(ret, -ENOSPC);
	remount();
	struct statfs st;
	EQ(FAT.statfs(&g_mnt, &st), 0);
	EQ(st.f_bfree, 0);
	limit_free();
	for (int i = 0; i < n - 1; i++) {
		snprintf(name, sizeof(name), "F%d.BIN", i);
		EQ(wrong(name, size, size, i + 1), 0);
	}
}

int main(int argc, char **argv) {
	static const struct {
		const char *name;
		void (*run)(void);
	} cases[] = {{"gap", case_gap}, {"shrink", case_shrink}, {"extend", case_extend},
	        {"root-names", case_root_names}, {"full-directory", case_full_directory},
	        {"short-names", case_short_names}, {"parent", case_parent}, {"moved", case_moved}, {"bad-move", case_bad_move},
	        {"card-full", case_card_full}, {"two-gb", case_two_gb},
	        {"over-two-gb", case_over_two_gb}, {"listing", case_listing},
	        {"listing-moved", case_listing_moved}, {"long-utf8", case_long_utf8},
	        {"pulled", case_pulled}, {"write-protected", case_write_protected},
	        {"attributes", case_attributes}, {"zone", case_zone}, {"leading-dot", case_leading_dot},
	        {"bad-fat", case_bad_fat}, {"bad-directory", case_bad_directory},
	        {"bad-file", case_bad_file}, {"bad-growth", case_bad_growth},
	        {"endless-directory", case_endless_directory},
	        {"largest-directory", case_largest_directory},
	        {"limit-write", case_limit_write}, {"limit-read", case_limit_read}, {"filled", case_filled}};
	if (argc != 3 || (g_image = open(argv[1], O_RDWR)) < 0)
		return 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	g_sectors = (uint32_t)(lseek(g_image, 0, SEEK_END) / 512);
	g_disk.u.i_bops = &g_disk_ops;
	mount_card();
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
		if (!strcmp(cases[i].name, argv[2])) {
			cases[i].run();
			EQ(FAT.unbind(g_mnt.i_private, NULL, 0), 0);
			return g_failures ? 1 : 0;
		}
	return 2;
}
