/* SPDX-License-Identifier: MIT */
/*
 * NuttX's binding of the sieffs driver (fs/sieffs/sieffs_vfs.c, made by os/nuttx/patches) on a
 * flash in RAM of each phone's size:
 *
 * - fill: a drive takes files until its flash is full, of 3 MB and of 20 KB; the free space
 *   statfs() gives is never more than what can then be written, and the full drive mounts again.
 * - small: small files use up the record index before the flash, and statfs() says so.
 * - regrow: a drive with more records than the index of an earlier version (records=) mounts with
 *   a larger one, has room again and keeps its files.
 * - pieces: a write gives the volume free between a file's pieces, a seek to a place leaves it
 *   alone, and a refused write leaves the position.
 * - erase: while a block is erased for a change, the other calls read the volume, and no change to
 *   a full volume erases with the volume held.
 * - turns: a more urgent thread's change waits for one erase at most when another thread's needs
 *   several, and finds the volume whole.
 * - priority: whoever waits for the volume while a thread writes, in whatever order they come, that
 *   thread runs at the highest one's priority until it is done, and then at its own again.
 * - nomem: a mount that gets no memory, at any of its allocations, fails with ENOMEM, gives back
 *   what it took and leaves the flash as it was.
 */
#include <nuttx/config.h>

#include <fcntl.h>
#include <malloc.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>

#define CHECK(c)                                                                    \
	do {                                                                            \
		if (!(c)) {                                                                 \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			exit(1);                                                                \
		}                                                                           \
	} while (0)

static const struct drive {
	const char *name, *options;
	uint32_t block, blocks, index_kib;
} drives[] = {
        {"el71", "layout=elka,name=FFS_0", 0x40000, 157, 512},
        {"s68", "layout=elka,name=FFS_0", 0x40000, 189, 512},
        {"s75", "layout=sgold2,name=FFS_0", 0x20000, 381, 512},
        {"s66", "layout=sgold,chunk=1024,name=FW89", 0x20000, 144, 512},
        /* Every id there is fits the largest index. */
        {"sk65", "layout=sgold,chunk=1024,name=FW89", 0x20000, 399, 1024},
};

static const struct drive *drive;
static uint8_t *flash;
static unsigned long writes;
static size_t taken, largest;
static unsigned allocations, refuse, locks, held;
static void (*beside)(void), (*programming)(void), (*woken)(void);

/* The threads: 1 runs the tests; another one runs until it has to wait for a lock. */
#define OWN 80
static pid_t running = 1;
static struct tcb_s threads[8] = {[1] = {.sched_priority = OWN}};
static jmp_buf asleep;

int nxmutex_lock(mutex_t *m) {
	if (m->sem.holder && m->sem.holder != running) {
		struct tcb_s *me = threads + running, **at = &m->sem.waitlist.head;
		while (*at && (*at)->sched_priority >= me->sched_priority)
			at = &(*at)->next;
		me->next = *at;
		*at = me;
		me->waitobj = &m->sem;
		longjmp(asleep, 1);
	}
	CHECK(!m->sem.holder);
	m->sem.holder = running;
	locks++;
	held++;
	return 0;
}

pid_t nxsched_gettid(void) {
	return running;
}

struct tcb_s *nxsched_get_tcb(pid_t pid) {
	return threads + (pid ? pid : running);
}

int nxmutex_trylock(mutex_t *m) {
	return m->sem.holder ? -EAGAIN : nxmutex_lock(m);
}

/* The threads that waited are gone with it: WOKEN does what one of them still had to do. */
int nxmutex_unlock(mutex_t *m) {
	const bool waited = m->sem.waitlist.head;
	CHECK(m->sem.holder == running);
	m->sem.holder = 0;
	m->sem.waitlist.head = NULL;
	held--;
	if (waited && woken)
		woken();
	return 0;
}

int nxsched_get_param(pid_t pid, struct sched_param *p) {
	p->sched_priority = nxsched_get_tcb(pid)->sched_priority;
	return 0;
}

int nxsched_set_param(pid_t pid, const struct sched_param *p) {
	nxsched_get_tcb(pid)->sched_priority = p->sched_priority;
	return 0;
}

void *fs_heap_malloc(size_t n) {
	if (++allocations == refuse)
		return NULL;
	void *p = malloc(n);
	CHECK(p);
	memset(p, 0xa5, n);
	taken += malloc_usable_size(p);
	if (n > largest)
		largest = n;
	return p;
}

void *fs_heap_zalloc(size_t n) {
	void *p = fs_heap_malloc(n);
	return p ? memset(p, 0, n) : NULL;
}

void fs_heap_free(void *p) {
	taken -= p ? malloc_usable_size(p) : 0;
	free(p);
}

ssize_t MTD_READ(struct mtd_dev_s *dev, off_t off, size_t n, uint8_t *buf) {
	(void)dev;
	memcpy(buf, flash + off, n);
	return (ssize_t)n;
}

ssize_t MTD_BWRITE(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf) {
	(void)dev;
	writes++;
	if (programming)
		programming();
	for (size_t i = 0; i < n * 32; i++)
		flash[(size_t)block * 32 + i] &= buf[i];
	return (ssize_t)n;
}

int MTD_ERASE(struct mtd_dev_s *dev, off_t block, size_t n) {
	(void)dev;
	writes++;
	if (beside)
		beside();
	memset(flash + (size_t)block * drive->block, 0xff, n * drive->block);
	return (int)n;
}

int MTD_IOCTL(struct mtd_dev_s *dev, int cmd, unsigned long arg) {
	(void)dev;
	if (cmd != MTDIOC_GEOMETRY)
		return -ENOTTY;
	*(struct mtd_geometry_s *)arg = (struct mtd_geometry_s){32, drive->block, drive->blocks};
	return 0;
}

static struct inode mounted = {.u.i_mops = &g_sieffs_operations};

int platform_volume_tidy(const char *path, uint32_t room);
int platform_volume_pack(const char *path, uint32_t blocks, uint32_t *live);

int inode_find(struct inode_search_s *d) {
	d->node = &mounted;
	return 0;
}

void inode_release(struct inode *node) {
	CHECK(node == &mounted);
}

static int try_mount(const char *more) {
	static struct mtd_dev_s mtd;
	static struct inode device = {.u.i_mtd = &mtd};
	char options[100];
	snprintf(options, sizeof(options), "%s%s", drive->options, more);
	largest = allocations = 0;
	return g_sieffs_operations.bind(&device, options, &mounted.i_private);
}

static void mount(const char *more) {
	int ret = try_mount(more);
	if (ret)
		fprintf(stderr, "%s: mount %s: %d\n", drive->name, more, ret);
	CHECK(!ret);
}

static void unmount(void) {
	CHECK(!g_sieffs_operations.unbind(mounted.i_private, NULL, 0));
	CHECK(!taken);
}

static uint64_t space(void) {
	struct statfs st;
	CHECK(!g_sieffs_operations.statfs(&mounted, &st));
	return st.f_bavail * st.f_bsize;
}

static uint8_t *content(unsigned seed) {
	static uint8_t buf[4096];
	for (size_t i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i * 7 + seed + i / 251);
	return buf;
}

/* The bytes written before it was refused. */
static uint32_t put(const char *name, uint32_t size) {
	struct file f = {.f_inode = &mounted};
	char buf[4096]; /* content() is also used beside an erase */
	uint32_t done = 0;
	int ret = g_sieffs_operations.open(&f, name, O_WRONLY | O_CREAT, 0666);
	if (ret) {
		CHECK(ret == -ENOSPC);
		return 0;
	}
	while (done < size) {
		uint32_t n = size - done < 4096 ? size - done : 4096;
		memcpy(buf, content(done / 4096), sizeof(buf));
		ssize_t put = g_sieffs_operations.write(&f, buf, n);
		CHECK(put > 0 || put == -ENOSPC);
		if (put <= 0)
			break;
		done += (uint32_t)put;
	}
	ret = g_sieffs_operations.close(&f);
	CHECK(!ret || ret == -ENOSPC);
	return ret ? 0 : done;
}

static void whole(const char *name, uint32_t size) {
	struct file f = {.f_inode = &mounted};
	char buf[4096];
	CHECK(!g_sieffs_operations.open(&f, name, O_RDONLY, 0));
	for (uint32_t done = 0; done < size; done += sizeof(buf)) {
		ssize_t n = size - done < sizeof(buf) ? size - done : sizeof(buf);
		CHECK(g_sieffs_operations.read(&f, buf, sizeof(buf)) == n);
		CHECK(!memcmp(buf, content(done / 4096), (size_t)n));
	}
	CHECK(!g_sieffs_operations.close(&f));
}

static void path(char *buf, size_t len, unsigned i) {
	snprintf(buf, len, "d%03u/f%05u", i / 200, i);
	if (i % 200 == 0) {
		char dir[5] = "";
		memcpy(dir, buf, 4);
		int ret = g_sieffs_operations.mkdir(&mounted, dir, 0777);
		CHECK(!ret || ret == -EEXIST || ret == -ENOSPC);
	}
}

/* Files until one doesn't fit whole; how many. */
static unsigned fill(unsigned from, uint32_t size, unsigned most) {
	char name[32];
	unsigned i = from;
	for (; i < from + most; i++) {
		path(name, sizeof(name), i);
		if (put(name, size) < size) {
			g_sieffs_operations.unlink(&mounted, name);
			break;
		}
	}
	return i - from;
}

static void fresh(const char *more) {
	char options[40];
	memset(flash, 0xff, (size_t)drive->block * drive->blocks);
	snprintf(options, sizeof(options), ",format%s", more);
	mount(options);
}

static void test_fill(uint32_t size) {
	fresh("");
	CHECK(largest == drive->index_kib * 512); /* keys, values */
	uint64_t room = space(), region = (uint64_t)drive->block * drive->blocks;
	unsigned n = fill(0, size, UINT32_MAX);
	printf("%s: %u files of %u, %.1f of %.1f MB, %.2f left\n", drive->name, n, size,
	        n * (double)size / 1e6, room / 1e6, space() / 1e6);
	CHECK((uint64_t)n * size + size >= region / 100 * 91);
	/* A file's own cost is not in the free space, a piece's unused part neither. */
	CHECK(space() < size + 64 * 1024);
	unmount();
	mount("");
	whole("d000/f00000", size);
	unmount();
}

/* What statfs() says is there: what fits, but for the name and the directory. */
static void test_small(void) {
	fresh("");
	unsigned n = fill(0, 100, UINT32_MAX);
	printf("%s: %u files of 100 bytes, then %.3f MB\n", drive->name, n, space() / 1e6);
	CHECK(n > 20000);
	CHECK(space() < 8192);
	for (unsigned i = 0; i < 1000; i++) {
		char name[32];
		path(name, sizeof(name), i);
		CHECK(!g_sieffs_operations.unlink(&mounted, name));
	}
	uint32_t room = (uint32_t)space();
	CHECK(room > 990 * 1024);
	CHECK(put("back", room - 8192) == room - 8192);
	unmount();
}

static void test_regrow(void) {
	fresh(",records=64");
	uint64_t before = space();
	unsigned n = fill(0, 20000, UINT32_MAX);
	CHECK(space() < 40000);
	unmount();
	mount("");
	uint64_t after = space();
	CHECK(after > before / 2);
	n += fill(n, 20000, 200);
	unmount();
	mount(",records=32");
	printf("%s: %u files, %.1f MB free and then %.1f\n", drive->name, n, before / 1e6,
	        after / 1e6);
	char name[32];
	path(name, sizeof(name), n - 1);
	whole(name, 20000);
	unmount();
}

static void test_nomem(void) {
	fresh(",records=64");
	fill(0, 20000, UINT32_MAX);
	unmount();
	writes = 0;
	/* The mount's own, and the driver's five for the first index and for the one that fits. */
	for (refuse = 1; refuse <= 11; refuse++) {
		CHECK(try_mount(",records=32") == -ENOMEM);
		CHECK(!taken);
	}
	refuse = 0;
	CHECK(!writes);
	mount(",records=32");
	CHECK(allocations == 11);
	whole("d000/f00000", 20000);
	unmount();
}

static void test_pieces(void) {
	struct file f = {.f_inode = &mounted};
	char buf[4096];
	fresh("");
	uint32_t piece = strstr(drive->options, "chunk=1024") ? 1024 : 2048;
	CHECK(!g_sieffs_operations.open(&f, "f", O_RDWR | O_CREAT, 0666));
	CHECK(g_sieffs_operations.write(&f, (char *)content(0), 700) == 700);
	locks = 0;
	CHECK(g_sieffs_operations.write(&f, (char *)content(0) + 700, 3396) == 3396);
	CHECK(locks == 2 * 4096 / piece); /* the change's and the volume's for each */
	CHECK(f.f_pos == 4096);
	locks = 0;
	CHECK(g_sieffs_operations.seek(&f, 1000, SEEK_SET) == 1000);
	CHECK(g_sieffs_operations.seek(&f, -10, SEEK_CUR) == 990 && f.f_pos == 990);
	CHECK(g_sieffs_operations.seek(&f, -991, SEEK_CUR) < 0 && f.f_pos == 990);
	CHECK(!locks);
	CHECK(g_sieffs_operations.seek(&f, -6, SEEK_END) == 4090);
	CHECK(g_sieffs_operations.read(&f, buf, 100) == 6 && !memcmp(buf, content(0) + 4090, 6));
	CHECK(!g_sieffs_operations.close(&f));
	whole("f", 4096);
	fill(0, 3000000, 1000);
	CHECK(!g_sieffs_operations.open(&f, "g", O_WRONLY | O_CREAT, 0666));
	ssize_t n;
	off_t at;
	do {
		at = f.f_pos;
		n = g_sieffs_operations.write(&f, (char *)content(0), sizeof(buf));
	} while (n == sizeof(buf));
	CHECK(n == -ENOSPC && f.f_pos == at);
	(void)g_sieffs_operations.close(&f);
	whole("f", 4096);
	unmount();
	mount("");
	whole("f", 4096);
	unmount();
}

static unsigned erases, holding;
static struct file reader;
#define KEPT_SIZE 200000u

static void wait_for(bool change) {
	struct stat st;
	if (setjmp(asleep))
		return;
	if (change)
		g_sieffs_operations.unlink(&mounted, "none");
	else
		g_sieffs_operations.stat(&mounted, "none", &st);
	CHECK(!"the volume was free");
}

/* A thread more urgent than the one that writes, which replaces a file when it gets its turn. */
#define URGENT 7
static bool urgent_waits;
static unsigned turns;

static void urgent_change(void) {
	CHECK(!held && urgent_waits);
	urgent_waits = false;
	running = URGENT;
	CHECK(put("turn.new", 300) == 300);
	CHECK(!turns || !g_sieffs_operations.unlink(&mounted, "turn"));
	CHECK(!g_sieffs_operations.rename(&mounted, "turn.new", "turn"));
	whole("turn", 300);
	whole("kept", KEPT_SIZE);
	running = 1;
	turns++;
}

/* A block is about to be erased: with the volume free, whatever another thread may read. */
static void read_beside(void) {
	static unsigned n;
	struct file f = {.f_inode = &mounted};
	struct fs_dirent_s *dir;
	struct dirent entry;
	struct stat st;
	char buf[1000];
	erases++;
	if (held != 1) {
		holding++;
		return;
	}
	uint32_t at = n++ % (KEPT_SIZE / 4096) * 4096;
	reader.f_pos = at;
	CHECK(g_sieffs_operations.read(&reader, buf, sizeof(buf)) == sizeof(buf));
	CHECK(!memcmp(buf, content(at / 4096), sizeof(buf)));
	CHECK(!g_sieffs_operations.open(&f, "kept", O_RDONLY, 0));
	CHECK(g_sieffs_operations.seek(&f, 0, SEEK_END) == KEPT_SIZE);
	CHECK(!g_sieffs_operations.close(&f));
	CHECK(!g_sieffs_operations.stat(&mounted, "kept", &st) && st.st_size == KEPT_SIZE);
	CHECK(!g_sieffs_operations.opendir(&mounted, "d000", &dir));
	CHECK(!g_sieffs_operations.readdir(&mounted, dir, &entry));
	CHECK(!g_sieffs_operations.closedir(&mounted, dir));
	CHECK(space() < 4000000);
	CHECK(held == 1);
	if (woken && running == 1) {
		CHECK(!urgent_waits); /* since the erase before */
		urgent_waits = true;
		running = URGENT;
		threads[URGENT].sched_priority = OWN + 20;
		wait_for(true);
		running = 1;
	}
}

/* A change needs several erases on a full volume with a little to gain in every block. */
static void test_turns(void) {
	char name[32];
	unsigned n = 0;
	fresh("");
	CHECK(put("kept", KEPT_SIZE) == KEPT_SIZE);
	CHECK(!g_sieffs_operations.mkdir(&mounted, "d000", 0777));
	do {
		snprintf(name, sizeof(name), "d000/small%u", n);
		put(name, 300);
		snprintf(name, sizeof(name), "d000/large%u", n++);
	} while (put(name, 40000) == 40000);
	while (n--) {
		snprintf(name, sizeof(name), "d000/small%u", n);
		g_sieffs_operations.unlink(&mounted, name);
	}
	reader = (struct file){.f_inode = &mounted};
	CHECK(!g_sieffs_operations.open(&reader, "kept", O_RDONLY, 0));
	beside = read_beside;
	woken = urgent_change;
	do
		snprintf(name, sizeof(name), "d000/more%u", ++n);
	while (put(name, 4096) == 4096);
	printf("%s: %u erases, %u turns between\n", drive->name, erases, turns);
	CHECK(turns > 20 && !urgent_waits && threads[1].sched_priority == OWN);
	woken = NULL;
	beside = NULL;
	CHECK(!g_sieffs_operations.close(&reader));
	unmount();
	mount("");
	whole("kept", KEPT_SIZE);
	whole("turn", 300);
	while (--n) {
		snprintf(name, sizeof(name), "d000/more%u", n);
		whole(name, 4096);
	}
	unmount();
}

static void test_erase(void) {
	fresh("");
	CHECK(put("kept", KEPT_SIZE) == KEPT_SIZE);
	fill(0, 300000, UINT32_MAX);
	CHECK(!g_sieffs_operations.unlink(&mounted, "d000/f00002"));
	reader = (struct file){.f_inode = &mounted};
	CHECK(!g_sieffs_operations.open(&reader, "kept", O_RDONLY, 0));
	beside = read_beside;
	for (unsigned i = 0; i < 3000; i++) {
		uint32_t size = 100 + i * 7919 % 9000;
		CHECK(put("save", size) == size);
		if (i % 5 == 0) {
			CHECK(!g_sieffs_operations.rename(&mounted, "save", "moved"));
			CHECK(!g_sieffs_operations.unlink(&mounted, "moved"));
		}
	}
	printf("%s: %u erases, %u with the volume held\n", drive->name, erases, holding);
	CHECK(erases > 20 && !holding);
	erases = 0;
	/* Housekeeping erases so too. */
	uint32_t live;
	int ret, packed = platform_volume_pack("", 3, &live);
	CHECK(packed >= 0 && live);
	while ((ret = platform_volume_tidy("", drive->block / 2)) == 1)
		packed++;
	CHECK(!ret && erases == (unsigned)packed && !holding);
	beside = NULL;
	CHECK(!g_sieffs_operations.close(&reader));
	unmount();
	mount("");
	whole("kept", KEPT_SIZE);
	unmount();
}

/* Who waits, in this order: 2 bits each, whether for a change and whether more urgent than all before
 * or less than the last. */
#define WAITERS 4
static unsigned order;
static int highest, highest_change;

static void others_wait(void) {
	int last = OWN + 60;
	if (held != 2)
		return;
	programming = NULL;
	highest = highest_change = OWN;
	for (int i = 0; i < WAITERS; i++) {
		const bool change = order >> 2 * i & 1, more = order >> 2 * i & 2;
		running = 2 + i;
		last = threads[running].sched_priority = more ? (highest > OWN ? highest : last) + 10 : last - 7;
		wait_for(change);
		if (last > highest)
			highest = last;
		if (change && last > highest_change)
			highest_change = last;
		CHECK(threads[1].sched_priority == highest);
	}
	running = 1;
}

static void test_priority(void) {
	struct stat st;
	fresh("");
	CHECK(put("f", 5000) == 5000);
	for (order = 0; order < 1u << 2 * WAITERS; order++) {
		programming = others_wait;
		CHECK(!g_sieffs_operations.mkdir(&mounted, "d", 0777));
		CHECK(!programming && !held && running == 1);
		if (threads[1].sched_priority != OWN)
			fprintf(stderr, "waiters %02x: left at priority %d\n", order, threads[1].sched_priority);
		CHECK(threads[1].sched_priority == OWN);
		CHECK(!g_sieffs_operations.stat(&mounted, "d", &st));
		CHECK(!g_sieffs_operations.rmdir(&mounted, "d"));
	}
	unmount();
}

/* chmod() protects a file from writing and lifts that again; its time and its bytes stay. */
static void test_protect(void) {
	struct file f = {.f_inode = &mounted};
	struct stat st, set = {.st_mode = 0444};
	fresh("");
	put("f", 5000);
	CHECK(!g_sieffs_operations.stat(&mounted, "f", &st) && (st.st_mode & S_IWUSR));
	time_t written = st.st_mtime;
	CHECK(!g_sieffs_operations.chstat(&mounted, "f", &set, CH_STAT_MODE));
	unmount();
	mount("");
	CHECK(!g_sieffs_operations.stat(&mounted, "f", &st) && !(st.st_mode & S_IWUSR));
	CHECK(st.st_mtime == written);
	CHECK(g_sieffs_operations.open(&f, "f", O_WRONLY, 0) == -EACCES);
	CHECK(g_sieffs_operations.open(&f, "f", O_RDWR | O_CREAT | O_TRUNC, 0666) == -EACCES);
	whole("f", 5000);
	set.st_mode = 0644;
	CHECK(!g_sieffs_operations.chstat(&mounted, "f", &set, CH_STAT_MODE));
	CHECK(!g_sieffs_operations.open(&f, "f", O_WRONLY, 0) && !g_sieffs_operations.close(&f));
	CHECK(g_sieffs_operations.chstat(&mounted, "none", &set, CH_STAT_MODE) == -ENOENT);
	whole("f", 5000);
	unmount();
}

int main(int argc, char **argv) {
	CHECK(argc == 3);
	for (unsigned i = 0; i < sizeof(drives) / sizeof(drives[0]); i++)
		if (!strcmp(drives[i].name, argv[1]))
			drive = &drives[i];
	CHECK(drive);
	flash = malloc((size_t)drive->block * drive->blocks);
	CHECK(flash);
	if (!strcmp(argv[2], "fill")) {
		test_fill(3000000);
		test_fill(20000);
	} else if (!strcmp(argv[2], "small")) {
		test_small();
	} else if (!strcmp(argv[2], "pieces")) {
		test_pieces();
	} else if (!strcmp(argv[2], "erase")) {
		test_erase();
	} else if (!strcmp(argv[2], "turns")) {
		test_turns();
	} else if (!strcmp(argv[2], "priority")) {
		test_priority();
	} else if (!strcmp(argv[2], "protect")) {
		test_protect();
	} else {
		test_regrow();
		test_nomem();
	}
	free(flash);
	return 0;
}
