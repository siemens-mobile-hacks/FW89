/* SPDX-License-Identifier: MIT */
/*
 * The stock volumes of an SGOLD phone after a cut of power: os/.../fw89_sgold_storage.c as it is
 * built for the installed image, with the sieffs driver, on 32 MiB of NOR in RAM at the phone's
 * addresses. Every start is a process of its own that a cut ends in the middle of a flash
 * operation; the flash is shared memory and stays.
 *
 * The NOR model checks what the storage must never do: a program or an erase outside the blocks the
 * NOR guard was opened for, of a locked block, or one that sets bits.
 */
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include "fw89_sgold_storage.c"

#include <sieffs.h>

#define NOR_BASE 0xa0000000u
#define NOR_SIZE 0x2000000u
#define CHECK(x)                                                                    \
	do {                                                                            \
		if (!(x)) {                                                                 \
			printf("FAIL %s:%d: %s (%s)\n", __func__, __LINE__, #x, what);          \
			fflush(stdout);                                                         \
			_exit(1);                                                               \
		}                                                                           \
	} while (0)

static char what[160] = "setup";

/* --- NOR ----------------------------------------------------------------------------------- */

/* What a cut leaves of the operation it stops. */
enum cut { CUT_BEFORE, CUT_HALF, CUT_ZEROS, CUT_BITS, CUT_KINDS };

static struct shared {
	long ops;
} *shared;

static long cut_at = -1; /* the operation the power fails in */
static enum cut cut_kind;
static long fail_at = -1; /* the operation the chip refuses, and every one after it */
static uint16_t device_id = 0x880d;
static uint8_t unlocked[NOR_SIZE / 0x8000];
static uint32_t open_runs[2][16][2];
static unsigned open_count[2];

static uint8_t *nor(uint32_t addr) {
	return (uint8_t *)(uintptr_t)addr;
}

static bool power_fails(void) {
	return shared->ops++ == cut_at;
}

int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *c) {
	(void)query;
	*c = (struct hal_cfi_chip){.base = NOR_BASE, .size = NOR_SIZE, .vendor = 0x89,
	        .device = device_id, .cmdset = HAL_CFI_CMDSET_INTEL_EXT};
	return 0;
}

int hal_cfi_block(const struct hal_cfi_chip *c, uint32_t addr, uint32_t *start, uint32_t *size) {
	(void)c;
	if (addr < NOR_BASE || addr >= NOR_BASE + NOR_SIZE)
		return HAL_CFI_ERR_PARAM;
	*size = addr >= NOR_BASE + NOR_SIZE - SECTOR ? 0x8000 : SECTOR;
	*start = addr & ~(*size - 1);
	return 0;
}

int hal_cfi_partition(const struct hal_cfi_chip *c, uint32_t addr, uint32_t *start, uint32_t *size) {
	(void)c;
	*size = 0x200000;
	*start = addr & ~(*size - 1);
	return 0;
}

static uint8_t *lock_of(uint32_t addr) {
	uint32_t start = 0, size = 0;
	CHECK(!hal_cfi_block(NULL, addr, &start, &size));
	return &unlocked[(start - NOR_BASE) / 0x8000];
}

int hal_cfi_lock_state(const struct hal_cfi_chip *c, uint32_t addr) {
	(void)c;
	return !*lock_of(addr);
}

int hal_cfi_unlock(const struct hal_cfi_chip *c, uint32_t addr) {
	CHECK(hal_cfi_writable(addr, 2));
	*lock_of(addr) = 1;
	return hal_cfi_lock_state(c, addr);
}

int hal_cfi_lock(const struct hal_cfi_chip *c, uint32_t addr) {
	(void)c;
	*lock_of(addr) = 0;
	return 0;
}

static void open_set(unsigned set, const uint32_t (*runs)[2], unsigned n) {
	open_count[set] = n;
	for (unsigned i = 0; i < n; i++)
		memcpy(open_runs[set][i], runs[i], sizeof(runs[i]));
}

void hal_cfi_sgold_disk(const uint32_t (*runs)[2], unsigned n) {
	open_set(1, runs, n);
}

void hal_cfi_sgold_volumes(const uint32_t (*runs)[2], unsigned n) {
	open_set(0, runs, n);
}

void hal_cfi_sgold_layout_a(bool found) {
	static const uint32_t a[][2] = {{0xa0260000, 0xa0800000}, {0xa1800000, 0xa2000000}};
	open_set(0, a, found ? 2 : 0);
}

bool hal_cfi_writable(uint32_t addr, uint32_t len) {
	for (unsigned s = 0; s < 2; s++)
		for (unsigned i = 0; i < open_count[s]; i++)
			if (addr >= open_runs[s][i][0] && addr < open_runs[s][i][1] &&
			    len <= open_runs[s][i][1] - addr)
				return true;
	return false;
}

int hal_cfi_program(const struct hal_cfi_chip *c, uint32_t addr, const void *src, size_t len) {
	const uint8_t *from = src;
	CHECK(hal_cfi_writable(addr, (uint32_t)len) && !hal_cfi_lock_state(c, addr));
	if (fail_at >= 0 && shared->ops >= fail_at) {
		shared->ops++;
		return HAL_CFI_ERR_PROGRAM;
	}
	bool cut = power_fails();
	if (cut && cut_kind == CUT_BEFORE)
		_exit(0);
	for (size_t i = 0; i < len; i++) {
		uint8_t v = from[i];
		CHECK((nor(addr)[i] & v) == v);
		if (cut && cut_kind == CUT_HALF && i >= len / 2)
			break;
		/* Some of the bits to clear are, by the time the power goes. */
		if (cut && cut_kind == CUT_BITS)
			v |= nor(addr)[i] & 0xaa;
		nor(addr)[i] = v;
	}
	if (cut)
		_exit(0);
	return 0;
}

int hal_cfi_erase(const struct hal_cfi_chip *c, uint32_t addr) {
	uint32_t start = 0, size = 0;
	CHECK(!hal_cfi_block(c, addr, &start, &size));
	CHECK(hal_cfi_writable(start, size) && !hal_cfi_lock_state(c, addr));
	if (fail_at >= 0 && shared->ops >= fail_at) {
		shared->ops++;
		return HAL_CFI_ERR_ERASE;
	}
	if (power_fails()) {
		/* The chip programs the block to zeros, then erases it. */
		if (cut_kind == CUT_ZEROS)
			memset(nor(start), 0, size);
		else if (cut_kind == CUT_HALF)
			memset(nor(start), 0xff, size / 2);
		else if (cut_kind == CUT_BITS)
			memset(nor(start), 0x33, size);
		_exit(0);
	}
	memset(nor(start), 0xff, size);
	return 0;
}

int hal_cfi_busy(void) {
	return 0;
}

/* The rest of the port: nothing the storage of these tests depends on. */
void hal_cfi_exit_region(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	(void)c, (void)start, (void)size;
}

int memprot_flash_cache(uint32_t addr, size_t size) {
	(void)addr, (void)size;
	return 0;
}

uint64_t hal_time_us(void) {
	return 0;
}

const struct hal_board_facts *hal_board_facts(void) {
	static struct hal_board_facts f;
	f.die[0].size_log2 = 25;
	return &f;
}

uint32_t storage_progress_ms(void) {
	return 0;
}
void storage_progress_begin(unsigned total, unsigned block_kib) {
	(void)total, (void)block_kib;
}
void storage_progress_block(uint32_t started_ms, bool erased) {
	(void)started_ms, (void)erased;
}
void storage_progress_phase(enum fw89_storage_phase phase) {
	(void)phase;
}
void storage_progress_end(int result) {
	(void)result;
}
void storage_cut_check(const char *device, const char *point, const char *options, bool writable) {
	(void)device, (void)point, (void)options, (void)writable;
}

static bool lock_times_out;

int nxmutex_lock(mutex_t *m) {
	CHECK(!m->held);
	m->held = true;
	return 0;
}

int nxmutex_trylock(mutex_t *m) {
	return m->held ? -EBUSY : nxmutex_lock(m);
}

int nxmutex_timedlock(mutex_t *m, unsigned timeout_ms) {
	(void)timeout_ms;
	return lock_times_out ? -ETIMEDOUT : nxmutex_lock(m);
}

int nxmutex_unlock(mutex_t *m) {
	CHECK(m->held);
	m->held = false;
	return 0;
}

/* --- The file system layer: what NuttX patches 0005 and 0010 do of a mount -------------------- */

static struct drive {
	const char *path;
	struct mtd_dev_s *mtd;
	char point[32];
	bool mounted;
	unsigned blocks;
	uint8_t image[4096 + UNIT];
	sieffs_flash_t flash;
	sieffs_volume_t vol;
	sieffs_block_t block[512];
	uint32_t keys[65536], vals[65536];
	uint8_t scratch[16384];
} drives[4];

/* Called while a drive mounts, before the driver writes anything. */
static void (*mounting)(struct drive *d);

int register_mtddriver(const char *path, struct mtd_dev_s *mtd, mode_t mode, void *priv) {
	(void)mode, (void)priv;
	for (unsigned i = 0; i < 4; i++)
		if (!drives[i].path) {
			drives[i].path = path;
			drives[i].mtd = mtd;
			return 0;
		}
	return -ENOMEM;
}

static int flash_read(sieffs_flash_t *f, uint32_t off, void *buf, uint32_t len) {
	struct drive *d = f->ctx;
	return d->mtd->read(d->mtd, off, len, buf) == (ssize_t)len ? 0 : -1;
}

static int flash_program(sieffs_flash_t *f, uint32_t off, const void *buf, uint32_t len) {
	struct drive *d = f->ctx;
	uint32_t start = off & ~(UNIT - 1), span = (off + len - start + UNIT - 1) & ~(UNIT - 1);
	CHECK(span <= sizeof(d->image));
	if (d->mtd->read(d->mtd, start, span, d->image) != (ssize_t)span)
		return -1;
	memcpy(d->image + (off - start), buf, len);
	return d->mtd->bwrite(d->mtd, start / UNIT, span / UNIT, d->image) == (ssize_t)(span / UNIT) ? 0 : -1;
}

static int flash_erase(sieffs_flash_t *f, uint32_t block) {
	struct drive *d = f->ctx;
	return d->mtd->erase(d->mtd, block, 1) == 1 ? 0 : -1;
}

static int driver_mount(struct drive *d, const char *options) {
	struct mtd_geometry_s geo;
	sieffs_config_t cfg = {.layout = SIEFFS_LAYOUT_SGOLD, .sgold_write = 1, .chunk_size = 1024};
	char name[9] = "";
	const char *p = strstr(options, "name=");
	CHECK(p && sscanf(p, "name=%8[^,]", name) == 1);
	cfg.name = name;
	cfg.readonly = strstr(options, ",ro,") != NULL;
	cfg.trust_blank = strstr(options, "trustblank") != NULL;
	cfg.index.keys = d->keys;
	cfg.index.vals = d->vals;
	cfg.index.n = 65536;
	cfg.blocks = d->block;
	cfg.scratch = d->scratch;
	cfg.scratch_size = sieffs_scratch_size();
	CHECK(sizeof(d->scratch) >= cfg.scratch_size);
	CHECK(!d->mtd->ioctl(d->mtd, MTDIOC_GEOMETRY, (unsigned long)(uintptr_t)&geo));
	d->flash = (sieffs_flash_t){.ctx = d, .read = flash_read, .program = flash_program,
	        .erase = flash_erase, .block_size = geo.erasesize, .nblocks = geo.neraseblocks};
	int ret = sieffs_mount(&d->vol, &d->flash, &cfg);
	if (!ret && !sieffs_formatted(&d->vol) && strstr(options, ",format"))
		ret = sieffs_format(&d->vol);
	if (ret)
		return ret == SIEFFS_ERR_INVAL ? -EINVAL : ret == SIEFFS_ERR_NOENT ? -ENOENT :
		       ret == SIEFFS_ERR_EXIST ? -EEXIST : -EIO;
	return !cfg.readonly && d->vol.readonly && sieffs_formatted(&d->vol) ? -EROFS : 0;
}

int nx_mount(const char *source, const char *target, const char *type, unsigned long flags,
             const void *data) {
	(void)flags;
	if (!strcmp(type, "tmpfs"))
		return 0;
	for (unsigned i = 0; i < 4; i++) {
		struct drive *d = &drives[i];
		if (!d->path || strcmp(d->path, source))
			continue;
		CHECK(!d->mounted);
		if (mounting)
			mounting(d);
		int ret = driver_mount(d, data);
		d->mounted = !ret;
		snprintf(d->point, sizeof(d->point), "%s", target);
		return ret;
	}
	return -ENODEV;
}

static struct drive *at(const char *point) {
	for (unsigned i = 0; i < 4; i++)
		if (drives[i].mounted && !strcmp(drives[i].point, point))
			return &drives[i];
	return NULL;
}

int nx_umount2(const char *target, unsigned int flags) {
	(void)flags;
	struct drive *d = at(target);
	CHECK(d);
	sieffs_unmount(&d->vol);
	d->mounted = false;
	return 0;
}

/* --- The phone's flash ------------------------------------------------------------------------ */

static uint8_t *pristine; /* the flash each case starts from */

static void fill(uint8_t *p, size_t n, unsigned seed) {
	for (size_t i = 0; i < n; i++)
		p[i] = (uint8_t)(seed + i * 7 + (i >> 8));
}

static bool file_is(struct drive *d, const char *path, size_t n, unsigned seed) {
	static uint8_t piece[4096], got[8192], want[8192];
	static sieffs_file_t f;
	if (sieffs_open(&d->vol, path, SIEFFS_O_RDONLY, piece, &f))
		return false;
	int len = sieffs_read(&f, got, sizeof(got));
	sieffs_close(&f);
	fill(want, n, seed);
	return len == (int)n && !memcmp(got, want, n);
}

static int put_file(struct drive *d, const char *path, size_t n, unsigned seed) {
	static uint8_t piece[4096], data[8192];
	static sieffs_file_t f;
	fill(data, n, seed);
	int ret = sieffs_open(&d->vol, path, SIEFFS_O_WRONLY | SIEFFS_O_CREAT | SIEFFS_O_TRUNC, piece, &f);
	if (ret)
		return ret;
	ret = sieffs_write(&f, data, (uint32_t)n) == (int)n ? 0 : -1;
	int closed = sieffs_close(&f);
	return ret ? ret : closed;
}

/* lib/safefile's replace. */
static int replace(struct drive *d, size_t n, unsigned seed) {
	int ret = put_file(d, "/SET.TMP", n, seed);
	if (!ret)
		ret = sieffs_unlink(&d->vol, "/SET");
	if (!ret)
		ret = sieffs_rename(&d->vol, "/SET.TMP", "/SET");
	return ret;
}

static const struct fw89_sgold_map *map_named(const char *name) {
	for (unsigned i = 0; i < FW89_SGOLD_MAPS; i++)
		if (!strcmp(fw89_sgold_maps[i].name, name))
			return &fw89_sgold_maps[i];
	CHECK(!"map");
	return NULL;
}

static void put32(uint32_t addr, uint32_t v) {
	memcpy(nor(addr), &v, 4);
}

/* The stock's partition table with map's volumes (doc/hw/sgold-ffs.md fact 1). */
static void make_table(const struct fw89_sgold_map *map, uint32_t window) {
	uint32_t entry = window + 0x100, name = window + 0x200, pairs = window + 0x400;
	memset(nor(window), 0, 0x2000);
	for (unsigned v = 0; v < 4; v++, entry += TABLE_ENTRY, name += 0x20) {
		struct stock s = {.vol = v < 3 ? &map->volume[v] : NULL};
		unsigned n = s.vol ? volume_blocks(s.vol) : 1;
		strcpy((char *)nor(name), s.vol ? s.vol->name : "BCORE");
		put32(entry, name);
		put32(entry + 0x14, n);
		put32(entry + 0x18, pairs);
		for (unsigned i = 0; i < n; i++, pairs += 8) {
			put32(pairs, s.vol ? sector(&s, i) : NOR_BASE);
			put32(pairs + 4, SECTOR);
		}
	}
	CHECK(pairs < window + 0x2000);
}

/* A drive over s's sectors that only setup uses: the storage's own MTD, past its gate. */
static struct stock raw;
static bool raw_blank;

static int raw_erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	(void)dev;
	memset(nor((uint32_t)sector(&raw, (unsigned)block)), 0xff, n * SECTOR);
	return (int)n;
}

static ssize_t raw_write(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf) {
	(void)dev;
	for (size_t i = 0; i < n * UNIT; i++) {
		size_t off = (size_t)block * UNIT + i;
		nor((uint32_t)sector(&raw, (unsigned)(off / SECTOR)))[off % SECTOR] &= buf[i];
	}
	return (ssize_t)n;
}

static struct drive *raw_drive(const struct fw89_sgold_volume *vol, const char *name) {
	static struct drive d;
	char options[64];
	memset(&d, 0, sizeof(d));
	raw = (struct stock){.vol = vol, .count = volume_blocks(vol), .name = name};
	raw.mtd = (struct mtd_dev_s){.erase = raw_erase, .bwrite = raw_write, .read = stock_read,
	        .bread = stock_blocks, .ioctl = stock_ioctl};
	d.mtd = &raw.mtd;
	snprintf(options, sizeof(options), "layout=sgold,name=%s%s", name, raw_blank ? ",format" : "");
	CHECK(!driver_mount(&d, options) && !d.vol.readonly);
	return &d;
}

#define KEEP_SIZE 5000
#define SET_SIZE  2500

/* Everything of the phone but its volumes holds a pattern; each volume holds files. */
static void make_phone(const char *map_name) {
	const struct fw89_sgold_map *map = map_named(map_name);
	fill(nor(NOR_BASE), NOR_SIZE, 3);
	make_table(map, strcmp(map_name, "a") ? 0xa021c000 : 0xa083a000);
	raw_blank = true;
	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++) {
		struct stock s = {.vol = &map->volume[v]};
		for (unsigned i = 0; i < volume_blocks(s.vol); i++)
			memset(nor((uint32_t)sector(&s, i)), 0xff, SECTOR);
		struct drive *d = raw_drive(&map->volume[v], map->volume[v].name);
		CHECK(!put_file(d, "/KEEP", KEEP_SIZE, v) && !put_file(d, "/SET", SET_SIZE, 100));
		CHECK(!sieffs_mkdir(&d->vol, "/DIR") && !put_file(d, "/DIR/F", 300, 7));
		sieffs_unmount(&d->vol);
	}
	raw_blank = false;
	memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
}

static void back_to_pristine(void) {
	memcpy(nor(NOR_BASE), pristine, NOR_SIZE);
	shared->ops = 0;
}

/* Whether the flash is as pristine outside [start, end). */
static bool same_but(uint32_t start, uint32_t end) {
	return !memcmp(nor(NOR_BASE), pristine, start - NOR_BASE) &&
	       !memcmp(nor(end), pristine + (end - NOR_BASE), NOR_BASE + NOR_SIZE - end);
}

static bool untouched(void) {
	return !memcmp(nor(NOR_BASE), pristine, NOR_SIZE);
}

/* The body in a process of its own, a start of the phone: a cut ends it, a failed check fails the
 * test. */
#define START(body)                                                 \
	do {                                                            \
		fflush(stdout);                                             \
		pid_t child = fork();                                       \
		assert(child >= 0);                                         \
		if (!child) {                                               \
			body;                                                   \
			fflush(stdout);                                         \
			_exit(0);                                               \
		}                                                           \
		int status;                                                 \
		assert(waitpid(child, &status, 0) == child);                \
		if (!WIFEXITED(status) || WEXITSTATUS(status)) {            \
			printf("FAIL line %d: status %x (%s)\n", __LINE__, status, what); \
			exit(1);                                                \
		}                                                           \
	} while (0)

static bool whole(struct drive *d, unsigned keep) {
	return d && !d->vol.readonly && file_is(d, "/KEEP", KEEP_SIZE, keep) && file_is(d, "/DIR/F", 300, 7);
}

/* A start after the cut: every volume mounted, writable, with its files. */
static void check_repaired(unsigned seed) {
	CHECK(fw89_sgold_storage() == 0);
	CHECK(fw89_storage_state() == FW89_STORAGE_STOCK);
	CHECK(whole(at("/data"), 0) && whole(at("/cache"), 1) && whole(at("/config"), 2));
	struct drive *d = at("/cache");
	/* safefile's reader takes .TMP when the name is gone between its two steps. */
	CHECK(file_is(d, "/SET", SET_SIZE, seed) || file_is(d, "/SET", SET_SIZE, seed + 1) ||
	      file_is(d, "/SET.TMP", SET_SIZE, seed + 1));
}

/* --- Cases ------------------------------------------------------------------------------------ */

/* A start of a whole phone writes nothing; two updates are cut in every operation, a reclaim and
 * its erase among them, and every start after it repairs /cache and nothing else. */
static void cut_updates(void) {
	const struct fw89_sgold_volume *b = &map_named("a")->volume[1];
	const uint32_t start = b->run[0].start, end = b->run[0].end;
	uint8_t *aged = malloc(NOR_SIZE);
	long total, erases = 0;
	unsigned seed = 0;

	snprintf(what, sizeof(what), "whole phone");
	make_phone("a");
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(untouched());
	});

	/* Age /cache until the next replace erases a block. */
	struct drive *d = raw_drive(b, "FFS_B");
	for (seed = 100;; seed++) {
		CHECK(seed < 400);
		memcpy(aged, nor(NOR_BASE), NOR_SIZE);
		unsigned counts = 0;
		for (unsigned i = 0; i < 4; i++)
			counts += d->block[i].erase_count;
		CHECK(!replace(d, SET_SIZE, seed + 1));
		for (unsigned i = 0; i < 4; i++)
			erases += d->block[i].erase_count;
		erases -= counts;
		if (erases)
			break;
	}
	memcpy(pristine, aged, NOR_SIZE);
	free(aged);
	back_to_pristine();
	START({
		CHECK(fw89_sgold_storage() == 0);
		CHECK(!replace(at("/cache"), SET_SIZE, seed + 1));
	});
	total = shared->ops;
	CHECK(total > 40);

	long repaired = 0;
	for (int kind = 0; kind < CUT_KINDS; kind++)
		for (long n = 0; n < total; n++) {
			snprintf(what, sizeof(what), "cut %ld of %ld, kind %d", n, total, kind);
			back_to_pristine();
			START({
				cut_at = n;
				cut_kind = (enum cut)kind;
				CHECK(fw89_sgold_storage() == 0);
				replace(at("/cache"), SET_SIZE, seed + 1);
				CHECK(!"cut");
			});
			shared->ops = 0;
			START(check_repaired(seed));
			CHECK(same_but(start, end));
			long wrote = shared->ops;
			repaired += wrote != 0;
			/* The next start finds it whole. */
			shared->ops = 0;
			START(check_repaired(seed));
			CHECK(!shared->ops);
			/* A second cut, in the repair. Not between the bits of a byte: sieffs refuses a
			 * journal slot whose closing (FF to 00) a cut stopped there. */
			const enum cut again = kind == CUT_BITS ? CUT_HALF : (enum cut)kind;
			for (long m = 0; m < wrote; m += 1 + wrote / 4) {
				snprintf(what, sizeof(what), "cut %ld kind %d, then %ld of %ld", n, kind, m, wrote);
				back_to_pristine();
				START({
					cut_at = n;
					cut_kind = (enum cut)kind;
					CHECK(fw89_sgold_storage() == 0);
					replace(at("/cache"), SET_SIZE, seed + 1);
				});
				shared->ops = 0;
				START({
					cut_at = m;
					cut_kind = again;
					fw89_sgold_storage();
				});
				START(check_repaired(seed));
				CHECK(same_but(start, end));
			}
		}
	printf("%ld cut points, %d kinds: %ld starts repaired /cache\n", total, CUT_KINDS, repaired);
	CHECK(repaired > total);
}

/* A block of a volume that holds nothing, and one with live records. */
static uint32_t block_of(const struct fw89_sgold_volume *vol, bool needed) {
	struct drive *d = raw_drive(vol, vol->name);
	for (unsigned i = d->flash.nblocks; i--;)
		if ((d->block[i].valid != 0) == needed)
			return (uint32_t)sector(&raw, i);
	CHECK(!"block");
	return 0;
}

enum left { ERASED, ZEROED, FOREIGN, OTHER_VOLUME };

static void leave(uint32_t block, enum left left) {
	memset(nor(block), left == ERASED ? 0xff : 0, SECTOR);
	if (left == FOREIGN)
		fill(nor(block), SECTOR, 0x5a);
	if (left == OTHER_VOLUME)
		memcpy(nor(block), "FFS_X\0\0\0\1\0\0\0\xf0\xff\xff\xff", 16);
}

static void check_refused(enum fw89_storage_state want) {
	fw89_sgold_storage();
	CHECK(fw89_storage_state() == want);
	CHECK(!at("/data") && !at("/cache") && !at("/config"));
	for (unsigned v = 0; v < STOCK_COUNT; v++)
		CHECK(stock_change(&volumes[v], 0, SECTOR, NULL) < 0);
	CHECK(stock_change(&pool, 0, SECTOR, NULL) < 0);
}

/* Blocks without their volume's name: one the volume is whole without is formatted, and only in the
 * map the stock's table lists; anything else leaves the flash as it is. */
static void untagged_blocks(const char *map_name) {
	const struct fw89_sgold_map *map = map_named(map_name);
	make_phone(map_name);
	uint8_t *phone = malloc(NOR_SIZE);
	memcpy(phone, pristine, NOR_SIZE);

	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++) {
		uint32_t spare = block_of(&map->volume[v], false), needed = block_of(&map->volume[v], true);
		for (enum left left = ERASED; left <= OTHER_VOLUME; left++) {
			snprintf(what, sizeof(what), "map %s %s, block %08x left %d", map_name,
			         map->volume[v].name, (unsigned)spare, left);
			memcpy(pristine, phone, NOR_SIZE);
			back_to_pristine();
			leave(spare, left);
			memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
			if (left == OTHER_VOLUME) {
				START(check_refused(FW89_STORAGE_DAMAGED));
				CHECK(untouched());
				continue;
			}
			START({
				CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
				CHECK(fw89_sgold_stock_map() == map);
				CHECK(whole(at("/data"), 0) && whole(at("/cache"), 1) && whole(at("/config"), 2));
			});
			CHECK(same_but(spare, spare + SECTOR));
			CHECK(!memcmp(nor(spare), map->volume[v].name, strlen(map->volume[v].name) + 1));

			snprintf(what, sizeof(what), "map %s %s, needed block %08x left %d", map_name,
			         map->volume[v].name, (unsigned)needed, left);
			memcpy(pristine, phone, NOR_SIZE);
			back_to_pristine();
			leave(needed, left);
			memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
			START(check_refused(FW89_STORAGE_DAMAGED));
			CHECK(untouched());
		}
		snprintf(what, sizeof(what), "map %s %s, two blocks", map_name, map->volume[v].name);
		memcpy(pristine, phone, NOR_SIZE);
		back_to_pristine();
		leave(spare, ERASED);
		leave(needed, ERASED);
		memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
		START(check_refused(FW89_STORAGE_DAMAGED));
		CHECK(untouched());
	}
	memcpy(pristine, phone, NOR_SIZE);
	free(phone);
}

/* The last run of map b88's FFS with one untagged block, on a stock whose table lists b72: a wrong
 * map must not be chosen because it nearly fits. And the other way round, no table at all. */
static void nested_maps(void) {
	const struct fw89_sgold_map *b88 = map_named("b88"), *b72 = map_named("b72");
	uint32_t block = b88->volume[0].run[2].start + 3 * SECTOR;
	make_phone("b88");
	leave(block, FOREIGN);
	make_table(b72, 0xa021c000);
	memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
	snprintf(what, sizeof(what), "table b72, blocks b88 but one");
	START({
		fw89_sgold_storage();
		CHECK(fw89_sgold_stock_map() == b72);
		CHECK(fw89_storage_state() == FW89_STORAGE_DAMAGED || fw89_storage_state() == FW89_STORAGE_STOCK);
	});
	CHECK(!memcmp(nor(b88->volume[0].run[2].start), pristine + (b88->volume[0].run[2].start - NOR_BASE),
	              b88->volume[0].run[2].end - b88->volume[0].run[2].start));
	memset(nor(0xa021c000), 0, 0x2000);
	memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
	snprintf(what, sizeof(what), "no table, blocks b88 but one");
	START(check_refused(FW89_STORAGE_RAM));
	CHECK(untouched());
}

static uint32_t spare_b;

static void *write_elsewhere(void *arg) {
	*(int *)arg = stock_change(&volumes[1], 0, SECTOR, NULL);
	return NULL;
}

/* While a volume mounts: no write to another one, none from another thread. */
static void probe_gate(struct drive *d) {
	static const uint8_t zeros[UNIT];
	const struct stock *own = (const struct stock *)d->mtd;
	for (unsigned v = 0; v < STOCK_COUNT; v++)
		if (own != &volumes[v])
			CHECK(stock_change(&volumes[v], 0, UNIT, zeros) == -EROFS);
	CHECK(stock_change(&pool, 0, UNIT, zeros) == -EROFS);
	if (own == &volumes[1]) {
		int ret = 0;
		pthread_t thread;
		CHECK(!pthread_create(&thread, NULL, write_elsewhere, &ret) && !pthread_join(thread, NULL));
		CHECK(ret == -EROFS);
	}
}

static void freeze_now(struct drive *d) {
	if ((const struct stock *)d->mtd == &volumes[1])
		CHECK(flashmap_freeze(10) >= 0);
}

/* The gate around the repair, and every reason to write nothing at all. */
static void gate(void) {
	make_phone("a");
	spare_b = block_of(&map_named("a")->volume[1], false);
	leave(spare_b, ERASED);
	memcpy(pristine, nor(NOR_BASE), NOR_SIZE);

	snprintf(what, sizeof(what), "gate");
	START({
		mounting = probe_gate;
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(!replace(at("/data"), SET_SIZE, 1) && !replace(at("/config"), SET_SIZE, 1));
	});

	back_to_pristine();
	snprintf(what, sizeof(what), "a flash FW89 can't write");
	START({
		device_id = 0x1234;
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(at("/cache") && at("/cache")->vol.readonly && file_is(at("/cache"), "/KEEP", KEEP_SIZE, 1));
		CHECK(stock_change(&volumes[1], 0, SECTOR, NULL) < 0);
	});
	CHECK(untouched() && !shared->ops);

	snprintf(what, sizeof(what), "frozen");
	START({
		mounting = freeze_now;
		CHECK(fw89_sgold_storage() < 0);
	});
	CHECK(untouched() && !shared->ops);

	snprintf(what, sizeof(what), "the chip refuses the repair");
	START({
		fail_at = 0;
		check_refused(FW89_STORAGE_IO);
		CHECK(shared->ops == 1);
		CHECK(fw89_storage_reset() < 0 && shared->ops == 1);
	});
	CHECK(untouched());

	/* L17: a freeze that timed out holds too. */
	back_to_pristine();
	snprintf(what, sizeof(what), "freeze timed out");
	START({
		CHECK(fw89_sgold_storage() == 0);
		shared->ops = 0;
		lock_times_out = true;
		CHECK(flashmap_freeze(10) == -1);
		CHECK(stock_change(&volumes[1], 0, SECTOR, NULL) < 0 && !shared->ops);
		CHECK(!flashmap_apps_hold(true));
	});
}

/* FW89's own disk, and the S66's old one, whose apps area's start may be the untagged block. */
static void own_disk_blocks(void) {
	const struct fw89_sgold_map *map = map_named("a");
	make_phone("a");
	snprintf(what, sizeof(what), "erase drives");
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset() == 0);
	});
	for (int old = 0; old < 2; old++) {
		uint32_t spare = 0, needed = 0;
		if (old)
			memset(nor(0xa1000000), 0xff, 0x7e0000), memset(nor(0xa17e0000), 0xff, SECTOR);
		static struct drive d;
		memset(&d, 0, sizeof(d));
		/* The setup's drive takes the pool's sectors. */
		use_disk(map, old);
		pool.mtd = (struct mtd_dev_s){.read = stock_read, .bread = stock_blocks, .ioctl = stock_ioctl,
		        .erase = stock_erase, .bwrite = stock_write};
		pooled = mounts_ready = true;
		hal_cfi_sgold_layout_a(true);
		hal_cfi_sgold_disk((const uint32_t (*)[2])disk_runs, disk_nruns);
		if (old)
			for (unsigned i = 0; i < pool.count; i++)
				memset(nor((uint32_t)sector(&pool, i)), 0xff, SECTOR);
		d.mtd = &pool.mtd;
		CHECK(!driver_mount(&d, "layout=sgold,name=FW89,format,trustblank"));
		CHECK(!put_file(&d, "/KEEP", KEEP_SIZE, 0));
		CHECK(!sieffs_mkdir(&d.vol, "/DIR") && !put_file(&d, "/DIR/F", 300, 7));
		for (unsigned i = 0; i < pool.count; i++) {
			uint32_t addr = (uint32_t)sector(&pool, i);
			if (d.block[i].valid)
				needed = addr;
			else if (!spare || (old && addr == 0xa1000000))
				spare = addr;
		}
		pooled = mounts_ready = false;
		unsigned count = pool.count;
		CHECK(spare && needed && (!old || (count == OLD_SECTORS && spare == 0xa1000000)));
		memcpy(pristine, nor(NOR_BASE), NOR_SIZE);

		snprintf(what, sizeof(what), "disk (old %d), block %08x", old, (unsigned)spare);
		leave(spare, ERASED);
		START({
			CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_POOLED);
			CHECK(fw89_storage_old_disk() == old && pool.count == count && whole(at("/data"), 0));
		});
		CHECK(same_but(spare, spare + SECTOR) && disk_tag(spare));

		snprintf(what, sizeof(what), "disk (old %d), needed block %08x", old, (unsigned)needed);
		back_to_pristine();
		leave(needed, ERASED);
		memcpy(pristine, nor(NOR_BASE), NOR_SIZE);
		START(check_refused(FW89_STORAGE_DAMAGED));
		CHECK(untouched());
	}
}

int main(void) {
	void *flash = mmap((void *)(uintptr_t)NOR_BASE, NOR_SIZE, PROT_READ | PROT_WRITE,
	                   MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	if (flash != (void *)(uintptr_t)NOR_BASE) {
		perror("mmap");
		return 1;
	}
	shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	pristine = malloc(NOR_SIZE);
	assert(shared != MAP_FAILED && pristine);
	setlogmask(LOG_UPTO(LOG_EMERG));
	cut_updates();
	untagged_blocks("a");
	untagged_blocks("b88");
	nested_maps();
	gate();
	own_disk_blocks();
	puts("PASS");
	return 0;
}
