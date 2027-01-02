/* SPDX-License-Identifier: MIT */
/*
 * The stock volumes of an SGOLD phone after a cut of power: os/.../fw89_sgold_storage.c as it is
 * built for the installed image, with the sieffs driver, on the phone's NOR in RAM at its
 * addresses: an Intel die, the SK65's two or the CF75's Spansion one. Every start is a process of its own that a cut ends in the middle of a flash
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
#include "../flashmap/instant_program.h"

#include <sieffs.h>
#include "../../../third_party/sieffs/src/sieffs_internal.h"

#define NOR_BASE 0xa0000000u
#define DIE_SIZE 0x2000000u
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
static uint32_t nor_size = DIE_SIZE;
static uint16_t device_id2 = 0x881c; /* the second die, with a nor_size of two */
static bool spansion;                /* every sector's volatile protection set at the start */
static uint32_t ppb;                 /* a sector its PPB protects */
static uint8_t unlocked[2 * DIE_SIZE / 0x8000];
static uint32_t open_runs[2][16][2];
static unsigned open_count[2];

static uint8_t *nor(uint32_t addr) {
	return (uint8_t *)(uintptr_t)addr;
}

static bool power_fails(void) {
	return shared->ops++ == cut_at;
}

int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *c) {
	CHECK(query >= NOR_BASE && query < NOR_BASE + nor_size);
	bool second = query >= NOR_BASE + DIE_SIZE;
	*c = (struct hal_cfi_chip){.base = second ? NOR_BASE + DIE_SIZE : NOR_BASE, .size = DIE_SIZE,
	        .vendor = 0x89, .device = second ? device_id2 : device_id,
	        .cmdset = HAL_CFI_CMDSET_INTEL_EXT};
	if (spansion) {
		c->vendor = 1;
		c->device = 0x227e;
		c->device2 = 0x2230;
		c->cmdset = HAL_CFI_CMDSET_AMD;
	}
	return 0;
}

bool hal_cfi_sgold_die(const struct hal_cfi_chip *c) {
	return c->device == (spansion ? 0x227e : c->base == NOR_BASE ? 0x880d : 0x881c);
}

int hal_cfi_block(const struct hal_cfi_chip *c, uint32_t addr, uint32_t *start, uint32_t *size) {
	if (c ? addr < c->base || addr - c->base >= c->size : addr < NOR_BASE || addr >= NOR_BASE + nor_size)
		return HAL_CFI_ERR_PARAM;
	bool small = (addr >= NOR_BASE + DIE_SIZE - SECTOR && addr < NOR_BASE + DIE_SIZE + SECTOR) ||
	             (spansion && (addr < NOR_BASE + SECTOR || addr >= NOR_BASE + nor_size - SECTOR));
	*size = small ? 0x8000 : SECTOR;
	*start = addr & ~(*size - 1);
	return 0;
}

int hal_cfi_partition(const struct hal_cfi_chip *c, uint32_t addr, uint32_t *start, uint32_t *size) {
	*size = c->base == NOR_BASE || spansion ? 0x200000 : DIE_SIZE;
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
	if (!spansion)
		*lock_of(addr) = 1;
	return hal_cfi_lock_state(c, addr) ? HAL_CFI_ERR_LOCKED : 0;
}

int hal_cfi_clear_stock_dyb(const struct hal_cfi_chip *c, uint32_t addr) {
	uint32_t start, size;
	CHECK(spansion && !hal_cfi_block(c, addr, &start, &size) && start == addr);
	CHECK(hal_cfi_writable(start, size));
	*lock_of(addr) = addr != ppb;
	return addr != ppb ? 0 : HAL_CFI_ERR_LOCKED;
}

int hal_cfi_lock(const struct hal_cfi_chip *c, uint32_t addr) {
	(void)c;
	if (!spansion)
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
	/* FW89's disk alone once there is one, as in hal/src/cfi/cfi.c. */
	for (unsigned s = open_count[1] ? 1 : 0; s < 2; s++)
		for (unsigned i = 0; i < open_count[s]; i++)
			if (addr >= open_runs[s][i][0] && addr < open_runs[s][i][1] &&
			    len <= open_runs[s][i][1] - addr)
				return true;
	return false;
}

int hal_cfi_program(const struct hal_cfi_chip *c, uint32_t addr, const void *src, size_t len) {
	const uint8_t *from = src;
	if (!hal_cfi_writable(addr, (uint32_t)len))
		return HAL_CFI_ERR_REFUSED;
	CHECK( !hal_cfi_lock_state(c, addr));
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

int hal_cfi_erase_start(const struct hal_cfi_chip *c, uint32_t addr) {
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

/* Called while an erase runs, as another thread. */
static void (*erasing)(uint32_t block);
static void (*during_sleep)(void);
static uint32_t elapsed_us, paused_at;
static unsigned resumes;

int hal_cfi_poll(const struct hal_cfi_chip *c, uint32_t addr) {
	(void)c;
	if (during_sleep) {
		elapsed_us += 5000;
		return 1;
	}
	if (erasing)
		erasing(addr);
	return 0;
}

int hal_cfi_suspend(const struct hal_cfi_chip *c, uint32_t addr) {
	CHECK(c->program_in_erase && !paused_at);
	paused_at = addr;
	return 1;
}

int hal_cfi_resume(const struct hal_cfi_chip *c, uint32_t addr) {
	CHECK(c->program_in_erase && paused_at == addr);
	paused_at = 0;
	resumes++;
	return 0;
}

void hal_cfi_set_min_busy(uint32_t us) {
	(void)us;
}

uint32_t hal_stm_us(void) {
	return elapsed_us;
}

void hal_msleep(uint32_t ms) {
	elapsed_us += ms * 1000;
	if (during_sleep)
		during_sleep();
}

void hal_sched_hold(bool on) {
	(void)on;
}

/* An operation that timed out may still be running (hal_cfi_settle()). */
static bool stuck;
void hal_cfi_last_status(uint8_t *phase, uint16_t *sr, uint32_t *us) {
	*phase = 0;
	*sr = 0;
	*us = 0;
}
int hal_cfi_busy(void) {
	return stuck;
}

int hal_cfi_settle(void) {
	return stuck ? HAL_CFI_ERR_BUSY : 0;
}

static uint32_t exit_armed; /* the crash log's sector, 0: none */
void hal_cfi_exit_region(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	CHECK(!size || (c && c->base <= start && size == SECTOR));
	exit_armed = size ? start : 0;
}

/* Flash that is the apps area's: code, no disk's block. */
static uint32_t cached[4][2];
static unsigned ncached;
static bool eelite_kept; /* A0FE0000 read-only: EELITE on layout A, apps area or disk on layouts B */

bool hal_sgold_generic(void) {
	return false;
}

int memprot_flash_cache(uint32_t addr, size_t size) {
	if (addr == 0xa0fe0000) {
		CHECK(size == SECTOR);
		eelite_kept = true;
		return 0;
	}
	CHECK(ncached < 4);
	cached[ncached][0] = addr;
	cached[ncached++][1] = addr + size;
	return 0;
}

int memprot_flash_uncache(uint32_t addr, size_t size) {
	for (unsigned i = 0; i < ncached; i++)
		if (addr >= cached[i][0] && addr + size == cached[i][1]) {
			cached[i][1] = addr;
			return 0;
		}
	CHECK(!"uncached what was not cached");
	return -EINVAL;
}

/* fw89_apps_area.c's, without an image. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	const struct fw89_sgold_map *map = fw89_sgold_stock_map();
	uint32_t start, end = fw89_sgold_apps_more(&start);
	unsigned n = 0;
	for (; map && n < map->apps_runs && n < max; n++)
		out[n] = (struct apps_span){map->apps[n].start, map->apps[n].end - map->apps[n].start, SECTOR};
	if (end > start && n < max)
		out[n++] = (struct apps_span){start, end - start, SECTOR};
	return n;
}

uint64_t hal_time_us(void) {
	return 0;
}

const struct hal_board_facts *hal_board_facts(void) {
	static struct hal_board_facts f;
	f.die[0].size_log2 = 25;
	f.die[1].size_log2 = nor_size > DIE_SIZE ? 25 : 0;
	return &f;
}

uint32_t storage_progress_ms(void) {
	return 0;
}
void pmb887x_start_goes_on(void) {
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
void storage_cut_check(const char *device, const char *point, const char *options, bool writable,
        unsigned blocks, bool blank) {
	(void)device, (void)point, (void)options, (void)writable, (void)blocks, (void)blank;
}
void storage_cut_block(uint32_t started_ms, bool erased) {
	(void)started_ms, (void)erased;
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
	if ((p = strstr(options, "chunk=")))
		cfg.chunk_size = (uint32_t)atoi(p + 6);
	if ((p = strstr(options, "ids=")))
		cfg.id_limit = (uint32_t)strtoul(p + 4, NULL, 0);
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

int platform_volume_pack(const char *mount, uint32_t blocks, uint32_t *live) {
	struct drive *d = at(mount);
	uint32_t dead = 0;
	CHECK(d);
	for (uint32_t i = 0; i < d->flash.nblocks; i++)
		dead += d->vol.blocks[i].dead_bytes != 0;
	int ret = blocks ? sieffs_gc(&d->vol, dead > blocks ? dead - blocks : 0) : 0;
	*live = d->vol.total_bytes;
	return ret < 0 ? -EIO : ret;
}

/* --- The phone's flash ------------------------------------------------------------------------ */

#define FILE_MAX 0x20000u

static uint8_t *pristine; /* the flash each case starts from */

static void fill(uint8_t *p, size_t n, unsigned seed) {
	for (size_t i = 0; i < n; i++)
		p[i] = (uint8_t)(seed + i * 7 + (i >> 8));
}

static bool file_is(struct drive *d, const char *path, size_t n, unsigned seed) {
	static uint8_t piece[4096], got[FILE_MAX], want[FILE_MAX];
	static sieffs_file_t f;
	if (sieffs_open(&d->vol, path, SIEFFS_O_RDONLY, piece, &f))
		return false;
	int len = sieffs_read(&f, got, sizeof(got));
	sieffs_close(&f);
	fill(want, n, seed);
	return len == (int)n && !memcmp(got, want, n);
}

static int put_file(struct drive *d, const char *path, size_t n, unsigned seed) {
	static uint8_t piece[4096], data[FILE_MAX];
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
	for (unsigned v = 0; v < 5; v++, entry += TABLE_ENTRY, name += 0x20) {
		struct stock s = {.vol = v < 3 ? &map->volume[v] : NULL};
		unsigned n = s.vol ? volume_blocks(s.vol) : 1;
		strcpy((char *)nor(name), s.vol ? s.vol->name : v == 3 ? "BCORE" : "EXIT");
		put32(entry, name);
		put32(entry + 0x14, n);
		put32(entry + 0x18, pairs);
		for (unsigned i = 0; i < n; i++, pairs += 8) {
			put32(pairs, s.vol ? sector(&s, i) : v == 3 ? NOR_BASE : map->exit.start);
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
	snprintf(options, sizeof(options), "layout=sgold,chunk=%u,name=%s%s", vol->chunk, name, raw_blank ? ",format" : "");
	CHECK(!driver_mount(&d, options) && !d.vol.readonly);
	return &d;
}

#define KEEP_SIZE 5000
#define SET_SIZE  2500

/* Everything of the phone but its volumes holds a pattern; each volume holds files. */
static void make_phone(const char *map_name) {
	const struct fw89_sgold_map *map = map_named(map_name);
	fill(nor(NOR_BASE), nor_size, 3);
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
	memcpy(pristine, nor(NOR_BASE), nor_size);
}

static void back_to_pristine(void) {
	memcpy(nor(NOR_BASE), pristine, nor_size);
	shared->ops = 0;
}

/* Whether the flash is as pristine outside [start, end). */
static bool same_but(uint32_t start, uint32_t end) {
	return !memcmp(nor(NOR_BASE), pristine, start - NOR_BASE) &&
	       !memcmp(nor(end), pristine + (end - NOR_BASE), NOR_BASE + nor_size - end);
}

static bool untouched(void) {
	return !memcmp(nor(NOR_BASE), pristine, nor_size);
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

static uint32_t highest_id(const struct drive *d) {
	uint32_t top = 0;
	for (uint32_t i = 0; i < d->vol.nslots; i++)
		if (d->vol.keys[i] != ID_NONE && index_id(d->vol.keys[i]) > top)
			top = index_id(d->vol.keys[i]);
	return top;
}

/* The stock stops at every start on a record past the ids its index holds. A volume that has one
 * already mounts all the same, and loses it with the file. */
static void stock_ids(const char *map_name) {
	static const struct {
		const char *point;
		uint32_t limit;
	} vols[] = {{"/data", 0xfffa}, {"/cache", 0x1000}, {"/config", 0x4000}};
	snprintf(what, sizeof(what), "ids, map %s", map_name);
	make_phone(map_name);
	for (unsigned v = 1; v < 3; v++) {
		struct drive *d = raw_drive(&map_named(map_name)->volume[v], map_named(map_name)->volume[v].name);
		d->vol.last_id = vols[v].limit + 0x100;
		CHECK(!put_file(d, "/HIGH", KEEP_SIZE, 9) && highest_id(d) > vols[v].limit);
		sieffs_unmount(&d->vol);
	}
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		for (unsigned v = 0; v < 3; v++) {
			struct drive *d = at(vols[v].point);
			CHECK(whole(d, v) && (!v || file_is(d, "/HIGH", KEEP_SIZE, 9)));
			CHECK(!v || (!sieffs_unlink(&d->vol, "/HIGH") && highest_id(d) < vols[v].limit));
			d->vol.last_id = vols[v].limit - 12;
			for (unsigned i = 0; i < 4; i++) {
				char path[16];
				snprintf(path, sizeof(path), "/NEW%u", i);
				CHECK(!put_file(d, path, KEEP_SIZE, 20 + i) && highest_id(d) < vols[v].limit);
			}
			CHECK(highest_id(d) >= vols[v].limit - 4);
		}
	});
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
	uint8_t *aged = malloc(nor_size);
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
		memcpy(aged, nor(NOR_BASE), nor_size);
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
	memcpy(pristine, aged, nor_size);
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
	uint8_t *phone = malloc(nor_size);
	memcpy(phone, pristine, nor_size);

	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++) {
		uint32_t spare = block_of(&map->volume[v], false), needed = block_of(&map->volume[v], true);
		for (enum left left = ERASED; left <= OTHER_VOLUME; left++) {
			snprintf(what, sizeof(what), "map %s %s, block %08x left %d", map_name,
			         map->volume[v].name, (unsigned)spare, left);
			memcpy(pristine, phone, nor_size);
			back_to_pristine();
			leave(spare, left);
			memcpy(pristine, nor(NOR_BASE), nor_size);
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
			memcpy(pristine, phone, nor_size);
			back_to_pristine();
			leave(needed, left);
			memcpy(pristine, nor(NOR_BASE), nor_size);
			START(check_refused(FW89_STORAGE_DAMAGED));
			CHECK(untouched());
		}
		snprintf(what, sizeof(what), "map %s %s, two blocks", map_name, map->volume[v].name);
		memcpy(pristine, phone, nor_size);
		back_to_pristine();
		leave(spare, ERASED);
		leave(needed, ERASED);
		memcpy(pristine, nor(NOR_BASE), nor_size);
		START(check_refused(FW89_STORAGE_DAMAGED));
		CHECK(untouched());
	}
	memcpy(pristine, phone, nor_size);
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
	memcpy(pristine, nor(NOR_BASE), nor_size);
	snprintf(what, sizeof(what), "table b72, blocks b88 but one");
	START({
		fw89_sgold_storage();
		CHECK(fw89_sgold_stock_map() == b72);
		CHECK(fw89_storage_state() == FW89_STORAGE_DAMAGED || fw89_storage_state() == FW89_STORAGE_STOCK);
	});
	CHECK(!memcmp(nor(b88->volume[0].run[2].start), pristine + (b88->volume[0].run[2].start - NOR_BASE),
	              b88->volume[0].run[2].end - b88->volume[0].run[2].start));
	memset(nor(0xa021c000), 0, 0x2000);
	memcpy(pristine, nor(NOR_BASE), nor_size);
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
	memcpy(pristine, nor(NOR_BASE), nor_size);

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
		CHECK(fw89_storage_reset(0) < 0 && shared->ops == 1);
	});
	CHECK(untouched());

	back_to_pristine();
	snprintf(what, sizeof(what), "an operation timed out");
	START({
		CHECK(fw89_sgold_storage() == 0);
		shared->ops = 0;
		CHECK(flashmap_apps_hold(true) && flashmap_apps_hold(false));
		stuck = true;
		CHECK(stock_change(&volumes[1], 0, SECTOR, NULL) < 0 && !shared->ops);
		CHECK(!flashmap_apps_hold(true));
	});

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

static unsigned beside_reads;

/* The volumes while one of them erases: what is in another partition is read, and right. */
static void read_volumes(uint32_t block) {
	static uint8_t got[SECTOR];
	for (unsigned v = 0; v < STOCK_COUNT; v++)
		for (unsigned i = 0; i < volumes[v].count; i++) {
			uint32_t at = (uint32_t)sector(&volumes[v], i);
			if (at >> 21 == block >> 21)
				continue;
			CHECK(stock_read(&volumes[v].mtd, i * SECTOR + 5, SECTOR - 9, got) == SECTOR - 9);
			CHECK(!memcmp(got, nor(at + 5), SECTOR - 9));
			beside_reads++;
		}
}

/* Exercise the actual MTD entry point while the erase owner holds bus_lock. */
static void write_during_erase(void) {
	/* Layout A puts the start of FFS_C in the same partition as FFS_B. */
	struct stock *s = &volumes[2];
	uint32_t addr = sector(s, 0);
	uint8_t bytes[UNIT] = {0x5a};
	during_sleep = NULL;
	CHECK(bus_seq & 1);
	CHECK((addr >> 21) == (sector(&volumes[1], 0) >> 21));
	memset(nor(addr), 0xff, UNIT);
	CHECK(stock_write(&s->mtd, 0, 1, bytes) == 1);
	CHECK(!memcmp(nor(addr), bytes, UNIT) && hal_cfi_lock_state(&chips[0], addr));
	CHECK((bus_seq & 1) && !paused_at && resumes == 1);
}

static void reads_beside_erase(void) {
	struct flashmap_refusal r[32];
	make_phone("a");
	snprintf(what, sizeof(what), "MTD program during erase");
	START({
		CHECK(fw89_sgold_storage() == 0);
		chips[0].features |= HAL_CFI_FEAT_ERASE_SUSPEND;
		chips[0].program_in_erase = true;
		chips[0].buffer_size = 64;
		flashmap_set_erase_suspend(true);
		during_sleep = write_during_erase;
		CHECK(!stock_change(&volumes[1], 0, SECTOR, NULL));
		CHECK(!during_sleep && resumes == 1 && !(bus_seq & 1));
	});
	make_phone("a");
	snprintf(what, sizeof(what), "reads beside an erase");
	START({
		CHECK(fw89_sgold_storage() == 0);
		erasing = read_volumes;
		CHECK(!stock_change(&volumes[1], 0, SECTOR, NULL) && beside_reads > 60);
	});
	make_phone("a");
	snprintf(what, sizeof(what), "refusals");
	START({
		CHECK(fw89_sgold_storage() == 0);
		unsigned n = flashmap_refusals(r, 32);
		/* Eight places no volume may have, and the volumes' three outer ends: inside they touch. */
		CHECK(n == 11);
		for (unsigned i = 0; i < n; i++)
			CHECK(r[i].err == FLASHMAP_ERR_REFUSED);
	});
}

/* FW89's own disk with one untagged block. */
static void own_disk_blocks(void) {
	const struct fw89_sgold_map *map = map_named("a");
	make_phone("a");
	snprintf(what, sizeof(what), "erase drives");
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(0) == 0);
	});
	uint32_t spare = 0, needed = 0;
	static struct drive d;
	memset(&d, 0, sizeof(d));
	/* The setup's drive takes the pool's sectors. */
	use_disk(map, shared_run(map)->start);
	pool.mtd = (struct mtd_dev_s){.read = stock_read, .bread = stock_blocks, .ioctl = stock_ioctl,
	        .erase = stock_erase, .bwrite = stock_write};
	pooled = mounts_ready = true;
	hal_cfi_sgold_layout_a(true);
	hal_cfi_sgold_disk((const uint32_t (*)[2])disk_runs, disk_nruns);
	CHECK(!hal_cfi_probe(NOR_BASE, &chips[0]));
	chip_count = 1;
	d.mtd = &pool.mtd;
	CHECK(!driver_mount(&d, "layout=sgold,name=FW89,format,trustblank"));
	CHECK(!put_file(&d, "/KEEP", KEEP_SIZE, 0));
	CHECK(!sieffs_mkdir(&d.vol, "/DIR") && !put_file(&d, "/DIR/F", 300, 7));
	for (unsigned i = 0; i < pool.count; i++) {
		uint32_t addr = (uint32_t)sector(&pool, i);
		if (d.block[i].valid)
			needed = addr;
		else if (!spare)
			spare = addr;
	}
	pooled = mounts_ready = false;
	chip_count = 0;
	unsigned count = pool.count;
	CHECK(spare && needed);
	memcpy(pristine, nor(NOR_BASE), nor_size);

	snprintf(what, sizeof(what), "disk, block %08x", (unsigned)spare);
	leave(spare, ERASED);
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_POOLED);
		CHECK(pool.count == count && whole(at("/data"), 0));
	});
	CHECK(same_but(spare, spare + SECTOR) && disk_tag(spare));

	snprintf(what, sizeof(what), "disk, needed block %08x", (unsigned)needed);
	back_to_pristine();
	leave(needed, ERASED);
	memcpy(pristine, nor(NOR_BASE), nor_size);
	START(check_refused(FW89_STORAGE_DAMAGED));
	CHECK(untouched());
}

/* The border between the apps area and FW89's disk (D154). Below it, INSTALLED stands for the last
 * thing of the apps area: it stays, and no start may take its sector for the disk. */
#define INSTALLED 0x5eed0001u

static void install_below(uint32_t at) {
	fill(nor(at - SECTOR), SECTOR, 9);
	put32(at - SECTOR, INSTALLED);
}

static void check_border(uint32_t want, enum fw89_storage_state state_now) {
	CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == state_now);
	CHECK(eelite_kept == !strcmp(stock_map->name, "a") && exit_armed == stock_map->exit.start);
	CHECK(!hal_cfi_writable(exit_armed, SECTOR) &&
	      !memcmp(nor(exit_armed), pristine + (exit_armed - NOR_BASE), SECTOR));
	const struct fw89_sgold_run *run = shared_run(stock_map);
	uint32_t start, end = fw89_sgold_apps_more(&start);
	if (end != want)
		printf("border %08x, not %08x\n", (unsigned)end, (unsigned)want);
	CHECK(end == want && start == run->start);
	/* All of the apps area's part is code, and none of it the disk's. */
	CHECK(want == start || (cached[ncached - 1][0] == start && cached[ncached - 1][1] == want));
	for (unsigned i = 0; pooled && i < pool.count; i++)
		CHECK(sector(&pool, i) < start || sector(&pool, i) >= want);
	for (uint32_t a = start; a < want; a += SECTOR)
		CHECK(!hal_cfi_writable(a, SECTOR));
	struct fw89_storage_split s[FW89_STORAGE_SPLITS];
	unsigned n = fw89_storage_splits(s, FW89_STORAGE_SPLITS), current = 0, preset = 0;
	CHECK(n > 1 && s[0].border == start && s[n - 1].border == border_max(stock_map));
	for (unsigned i = 0; i < n; i++) {
		CHECK(s[i].apps + s[i].disk == s[0].apps + s[0].disk);
		CHECK(!i || (s[i].apps == s[i - 1].apps + PARTITION && s[i].border == s[i - 1].border + PARTITION));
		CHECK(!s[i].current || (pooled && s[i].border == want && s[i].disk == pool.count * SECTOR));
		current += s[i].current;
		preset += s[i].preset;
	}
	CHECK(current == pooled && preset == 1);
}

/* Erase drives from the border WAS (0: a stock phone) to TO, and a cut at operations spread over
 * all of it. What is installed ends at the lower one: the store packed it. */
static void erase_to(const char *map_name, uint32_t was, uint32_t to) {
	uint32_t low = 0;
	make_phone(map_name);
	if (was)
		START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(was) == 0));
	START({
		CHECK(fw89_sgold_storage() == 0);
		CHECK(fw89_storage_reset(border + SECTOR) == -EINVAL && fw89_storage_reset(1) == -EINVAL);
		CHECK(fw89_storage_reset(border_max(stock_map) + PARTITION) == -EINVAL);
		shared->ops = border;
	});
	low = (uint32_t)shared->ops;
	CHECK(!was || low == was);
	if (to < low)
		low = to;
	const struct fw89_sgold_map *map = map_named(map_name);
	bool apps = low > shared_run(map)->start;
	if (apps)
		install_below(low);
	for (uint32_t a = low; was && a < was; a += SECTOR)
		memset(nor(a), 0, SECTOR); /* the store leaves its dead records there */
	memcpy(pristine, nor(NOR_BASE), nor_size);
	snprintf(what, sizeof(what), "%s: border %08x to %08x", map_name, (unsigned)was, (unsigned)to);
	shared->ops = 0;
	START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(to) == 0));
	long ops = shared->ops;
	START({
		check_border(to, FW89_STORAGE_POOLED);
		CHECK(!put_file(at("/data"), "/KEEP", KEEP_SIZE, 0));
	});
	START(check_border(to, FW89_STORAGE_POOLED); CHECK(file_is(at("/data"), "/KEEP", KEEP_SIZE, 0)));
	CHECK(!apps || !memcmp(nor(low - SECTOR), pristine + (low - SECTOR - NOR_BASE), SECTOR));

	unsigned cuts = 0;
	for (long n = 0; n < ops; n += ops / 24 ? ops / 24 : 1, cuts++) {
		back_to_pristine();
		cut_kind = (enum cut)(cuts % CUT_KINDS);
		snprintf(what, sizeof(what), "%s: border %08x to %08x, cut %d at %ld of %ld", map_name,
		         (unsigned)was, (unsigned)to, cut_kind, n, ops);
		cut_at = n;
		START(CHECK(fw89_sgold_storage() == 0); fw89_storage_reset(to));
		cut_at = -1;
		START({
			fw89_sgold_storage();
			CHECK(stock_map && border >= low && fw89_storage_state() != FW89_STORAGE_IO);
			CHECK(fw89_storage_state() != FW89_STORAGE_RAM && fw89_storage_reset(to) == 0);
		});
		START(check_border(to, FW89_STORAGE_POOLED));
		CHECK(!apps || !memcmp(nor(low - SECTOR), pristine + (low - SECTOR - NOR_BASE), SECTOR));
	}
}

/* The power went in the erase of the disk's lowest sector, which is the last one: nothing of it has
 * a label, and what is installed stays below the border. */
static void last_erase_cut(const char *map_name) {
	static const uint8_t left[] = {0xff, 0x00, 0x5b};
	const struct fw89_sgold_map *map = map_named(map_name);
	const struct fw89_sgold_run *run = shared_run(map);
	for (uint32_t was = run->start; was <= border_max(map); was += PARTITION)
		for (unsigned i = 0; i < sizeof(left); i++) {
			make_phone(map_name);
			START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(was) == 0));
			START({
				CHECK(fw89_sgold_storage() == 0 && border == was);
				for (unsigned s = 0; s < pool.count; s++)
					memset(nor(sector(&pool, s)), 0xff, SECTOR);
			});
			for (uint32_t a = run->start; a < was; a += SECTOR)
				install_below(a + SECTOR);
			memset(nor(was), left[i], SECTOR);
			snprintf(what, sizeof(what), "%s: border %08x, its sector at %02x", map_name, (unsigned)was,
			         left[i]);
			START({
				fw89_sgold_storage();
				CHECK(border == (left[i] == 0xff || was == border_max(map) ? was : was + PARTITION));
				CHECK(fw89_storage_reset(border) == 0);
			});
			START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_POOLED));
			CHECK(was == run->start || *(const uint32_t *)nor(was - SECTOR) == INSTALLED);
		}
}

/* With the stock's volumes the apps area has what is free below them, and nothing is written. */
static void stock_border(const char *map_name, uint32_t want) {
	make_phone(map_name);
	memcpy(pristine, nor(NOR_BASE), nor_size);
	snprintf(what, sizeof(what), "%s: stock border", map_name);
	START(check_border(want, FW89_STORAGE_STOCK));
	CHECK(untouched());
}

static void borders(void) {
	stock_border("a", 0xa1800000);
	stock_border("b88", 0xa1200000);
	stock_border("b72", 0xa1400000);
	stock_border("b56", 0xa1600000);
	erase_to("a", 0, 0xa1c00000);
	erase_to("a", 0xa1800000, 0xa1e00000);
	erase_to("a", 0xa1e00000, 0xa1a00000);
	erase_to("b88", 0, 0xa1800000);
	erase_to("b88", 0, 0xa1200000);
	erase_to("b72", 0xa1600000, 0xa1400000);
	last_erase_cut("a");
	last_erase_cut("b88");
}

/* --- D155: another size without losing a file ---------------------------------------------- */

#define FILES 100
#define FILE_SIZE(i) (60000u + 700u * (i))

/* Enough files for a full first part of the disk, some of them deleted again. */
static void fill_disk(struct drive *d) {
	char name[16];
	int ret = sieffs_mkdir(&d->vol, "/DIR");
	CHECK(!ret || ret == SIEFFS_ERR_EXIST);
	for (unsigned i = 0; i < FILES; i++) {
		snprintf(name, sizeof(name), "/DIR/F%u", i);
		CHECK(!put_file(d, name, FILE_SIZE(i), (uint8_t)i));
	}
	for (unsigned i = 1; i < FILES; i += 3) {
		snprintf(name, sizeof(name), "/DIR/F%u", i);
		CHECK(!sieffs_unlink(&d->vol, name));
	}
}

static void check_files(struct drive *d) {
	char name[16];
	CHECK(!d->vol.readonly);
	for (unsigned i = 0; i < FILES; i++) {
		snprintf(name, sizeof(name), "/DIR/F%u", i);
		CHECK(file_is(d, name, FILE_SIZE(i), (uint8_t)i) == (i % 3 != 1));
	}
}

static void change_size(const char *map_name, uint32_t was, uint32_t to) {
	make_phone(map_name);
	START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(was) == 0));
	START(CHECK(fw89_sgold_storage() == 0); fill_disk(at("/data")));
	uint32_t low = was < to ? was : to;
	bool apps = low > shared_run(map_named(map_name))->start;
	if (apps)
		install_below(low);
	memcpy(pristine, nor(NOR_BASE), nor_size);
	snprintf(what, sizeof(what), "%s: resize %08x to %08x", map_name, (unsigned)was, (unsigned)to);
	shared->ops = 0;
	START({
		CHECK(fw89_sgold_storage() == 0);
		CHECK(fw89_storage_resize(was) == -EINVAL && fw89_storage_resize(to + SECTOR) == -EINVAL);
		shared->ops = 0;
		CHECK(fw89_storage_pack(to) == 0 && fw89_storage_resize(to) == 0);
	});
	long ops = shared->ops;
	START(check_border(to, FW89_STORAGE_POOLED); check_files(at("/data")));
	START(CHECK(fw89_sgold_storage() == 0 && !put_file(at("/data"), "/NEW", KEEP_SIZE, 3)));
	printf("%s: %ld operations\n", what, ops);

	unsigned cuts = 0;
	for (long n = 0; n < ops; n += ops / 60 ? ops / 60 : 1, cuts++) {
		back_to_pristine();
		cut_kind = (enum cut)(cuts % CUT_KINDS);
		snprintf(what, sizeof(what), "%s: resize %08x to %08x, cut %d at %ld of %ld", map_name,
		         (unsigned)was, (unsigned)to, cut_kind, n, ops);
		START({
			CHECK(fw89_sgold_storage() == 0);
			shared->ops = 0;
			cut_at = n;
			fw89_storage_pack(to);
			fw89_storage_resize(to);
		});
		cut_at = -1;
		/* Every file is there, whatever the border, and what is installed stays. */
		START({
			CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_POOLED);
			CHECK(border >= low && border <= (was > to ? was : to));
			check_files(at("/data"));
			uint32_t start = shared_run(stock_map)->start;
			for (uint32_t a = start; a < border; a += SECTOR)
				CHECK(!partition_released(a) || !disk_tag(a));
		});
		CHECK(!apps || !memcmp(nor(low - SECTOR), pristine + (low - SECTOR - NOR_BASE), SECTOR));
		/* And the same choice again ends it. */
		START({
			CHECK(fw89_sgold_storage() == 0);
			if (border != to)
				CHECK(fw89_storage_pack(to) == 0 && fw89_storage_resize(to) == 0);
		});
		START(check_border(to, FW89_STORAGE_POOLED); check_files(at("/data")));
	}
}

/* A disk too full for the size: refused, and nothing is lost. */
static void too_full(void) {
	make_phone("a");
	snprintf(what, sizeof(what), "too full");
	START(CHECK(fw89_sgold_storage() == 0 && fw89_storage_reset(0xa1800000) == 0));
	START({
		char name[16];
		CHECK(fw89_sgold_storage() == 0);
		fill_disk(at("/data"));
		for (unsigned i = 0; i < 200; i++) {
			snprintf(name, sizeof(name), "/G%u", i);
			if (put_file(at("/data"), name, 60000, 1))
				break;
		}
	});
	START({
		CHECK(fw89_sgold_storage() == 0);
		CHECK(fw89_storage_pack(0xa1e00000) == -ENOSPC);
		CHECK(fw89_storage_resize(0xa1e00000) == -ENOSPC);
		CHECK(fw89_storage_state() == FW89_STORAGE_POOLED);
		check_files(at("/data"));
	});
	START(check_border(0xa1800000, FW89_STORAGE_POOLED); check_files(at("/data")));
}

static void sizes(void) {
	change_size("a", 0xa1800000, 0xa1a00000);
	change_size("a", 0xa1e00000, 0xa1a00000);
	change_size("b88", 0xa1200000, 0xa1600000);
	change_size("b72", 0xa1600000, 0xa1200000);
	too_full();
}

/* Flash FW89 can't write, for WHY: the stock's volumes are there to be read. */
static void check_read_only(const char *why) {
	back_to_pristine();
	snprintf(what, sizeof(what), "%s", why);
	START({
		if (*why == 's')
			device_id2 = 0x1234;
		else
			ppb = map_named("b88")->volume[2].run[0].start;
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(at("/data")->vol.readonly && file_is(at("/data"), "/KEEP", KEEP_SIZE, 0));
		for (unsigned v = 0; v < STOCK_COUNT; v++)
			CHECK(stock_change(&volumes[v], 0, SECTOR, NULL) < 0);
		CHECK(!fw89_sgold_update_map() && fw89_storage_reset(0xa1800000) < 0);
	});
	CHECK(untouched() && !shared->ops);
}

/* The SK65: FFS on both dies. */
static void two_dies(void) {
	const struct fw89_sgold_map *map = map_named("sk65");
	nor_size = 2 * DIE_SIZE;
	make_phone("sk65");
	check_read_only("second die unknown");
	back_to_pristine();
	snprintf(what, sizeof(what), "a full FFS over both dies");
	START({
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(fw89_sgold_stock_map() == map && fw89_sgold_update_map() == map);
		fill_disk(at("/data"));
		for (unsigned i = 0; i < 160; i++) {
			char name[16];
			snprintf(name, sizeof(name), "/G%u", i);
			CHECK(!put_file(at("/data"), name, FILE_MAX, 1));
		}
	});
	const uint32_t die1 = NOR_BASE + DIE_SIZE;
	CHECK(memcmp(nor(die1 + SECTOR), pristine + DIE_SIZE + SECTOR, DIE_SIZE - SECTOR));
	CHECK(!memcmp(nor(die1), pristine + DIE_SIZE, SECTOR));
	START(CHECK(fw89_sgold_storage() == 0); check_files(at("/data")));
	stock_border("sk65", 0xa1600000);
	erase_to("sk65", 0, 0xa1800000);
	erase_to("sk65", 0xa1800000, 0xa1200000);
	change_size("sk65", 0xa1400000, 0xa1200000);
	CHECK(!memcmp(nor(die1), pristine + DIE_SIZE, SECTOR));

	make_phone("sk65");
	snprintf(what, sizeof(what), "replacement Spansion pair");
	START({
		spansion = true;
		CHECK(fw89_sgold_storage() == 0 && fw89_storage_state() == FW89_STORAGE_STOCK);
		CHECK(fw89_sgold_update_map() == map);
		const struct stock *s = &volumes[0];
		unsigned j = 0;
		while (j < s->count && sector(s, j) < die1)
			j++;
		CHECK(j < s->count && sector(s, j) == die1 + SECTOR);
		CHECK(!*lock_of(die1) && *lock_of(die1 + SECTOR));
		uint8_t zeros[UNIT] = {0};
		CHECK(!stock_change(s, j * SECTOR, SECTOR, NULL));
		CHECK(!stock_change(s, j * SECTOR, UNIT, zeros));
		CHECK(!memcmp(nor(die1 + SECTOR), zeros, UNIT));
	});
	CHECK(same_but(die1 + SECTOR, die1 + 2 * SECTOR));
}

/* The CF75 with a Spansion part that starts with every sector protected. */
static void spansion_die(void) {
	spansion = true;
	make_phone("b88");
	check_read_only("a sector's PPB");
	untagged_blocks("b88");
	stock_border("b88", 0xa1200000);
	erase_to("b88", 0, 0xa1800000);
	change_size("b88", 0xa1200000, 0xa1600000);
}

int main(int argc, char **argv) {
	void *flash = mmap((void *)(uintptr_t)NOR_BASE, 2 * DIE_SIZE, PROT_READ | PROT_WRITE,
	                   MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	if (flash != (void *)(uintptr_t)NOR_BASE) {
		perror("mmap");
		return 1;
	}
	shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	pristine = malloc(2 * DIE_SIZE);
	assert(shared != MAP_FAILED && pristine);
	setlogmask(LOG_UPTO(LOG_EMERG));
	if (argc > 1 && !strcmp(argv[1], "borders")) {
		borders();
		puts("PASS");
		return 0;
	}
	if (argc > 1 && (!strcmp(argv[1], "sk65") || !strcmp(argv[1], "cf75"))) {
		if (argv[1][0] == 's')
			two_dies();
		else
			spansion_die();
		puts("PASS");
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "resize")) {
		sizes();
		puts("PASS");
		return 0;
	}
	cut_updates();
	stock_ids("a");
	stock_ids("b88");
	untagged_blocks("a");
	untagged_blocks("b88");
	nested_maps();
	gate();
	reads_beside_erase();
	own_disk_blocks();
	puts("PASS");
	return 0;
}
