/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>

#include "fw89_sgold_storage.h"
#include "fw89_storage_cut.h"
#include "fw89_disk_resize.h"
#include "board_init.h"
#include "fw89_storage_progress.h"

#ifdef CONFIG_FS_SIEFFS
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/mount.h>

#include <nuttx/mtd/mtd.h>

#include <board.h>
#include <hal/board.h>
#include <hal/sgold.h>

/* The stocks' volume maps are board data (fw89_sgold_maps, doc/hw/sgold-ffs.md): a phone's
 * volumes are the largest map whose every block carries its volume's name (find_map(): but for one
 * a cut of power left without), and whose blocks the stock's own partition table lists in the same
 * order (table_agrees()). Mounted and written through the map's fixed addresses; the table's
 * pointers are only compared, bounds-checked. */
#define SECTOR 0x20000u
#define PARTITION 0x200000u
#define UNIT 16u
#ifdef CONFIG_PMB887X_SGOLD_FULL
#include <hal/cfi.h>
#include <hal/os.h>
#include <nuttx/mutex.h>
#include <platform/apps_area.h>
#include <platform/disk_release.h>
#include <platform/sgold_storage.h>
#include <platform/flash_ops.h>
#include <platform/flashmap.h>
#include <platform/memprot.h>
#include <time.h>
#include <unistd.h>

#define STOCK_WRITE
#define STOCK(name) "layout=sgold,chunk=1024,name=" name
#define TARGET(ro, rw) rw
#define STOCK_FLAGS 0
#else
#define TARGET(ro, rw) ro
#define STOCK_FLAGS MS_RDONLY
#endif

struct stock {
	struct mtd_dev_s mtd;
	const struct fw89_sgold_volume *vol;
	unsigned count;
	const char *name, *device, *mount;
	/* The last mount's: a drive whose format was cut is mounted with them again (D125). */
	char options[64];
};

/* In fw89_sgold_maps' volume order. */
static struct stock volumes[] = {
	{.name = "FFS", .device = "/dev/stock", .mount = TARGET("/stock", "/data")},
	{.name = "FFS_B", .device = "/dev/stock-cache", .mount = TARGET("/stock-cache", "/cache")},
	{.name = "FFS_C", .device = "/dev/stock-config", .mount = TARGET("/stock-config", "/config")},
};
static bool read_only;
static const struct fw89_sgold_map *stock_map;

#define STOCK_COUNT (sizeof(volumes) / sizeof(volumes[0]))
#ifdef STOCK_WRITE
/* FW89's own disk (D116): the map's disk runs in address order. */
static uint32_t disk_runs[FW89_SGOLD_MAP_DISK][2];
static unsigned disk_nruns;
#define POOL_OPTIONS STOCK("FW89")
#define FORMAT_POINT "/fw89format"
static struct stock pool = {.name = "FW89", .device = "/dev/fw89pool", .mount = "/data"};
static enum fw89_storage_state state = FW89_STORAGE_IO;
/* own_disk: Erase drives can make the map's disk (the map is known, the flash writable). */
static bool pooled, own_disk;
/* The border (D154): the disk's last run on the first die starts there on this phone, and what is
 * left of the run below it is apps area. */
static uint32_t border;
static pid_t formatting;
static mutex_t reset_lock = NXMUTEX_INITIALIZER;
#endif

static uintptr_t sector(const struct stock *s, unsigned i) {
#ifdef STOCK_WRITE
	if (s == &pool) {
		for (unsigned r = 0; r < disk_nruns; r++) {
			unsigned count = (disk_runs[r][1] - disk_runs[r][0]) / SECTOR;
			if (i < count)
				return disk_runs[r][0] + i * SECTOR;
			i -= count;
		}
		return 0;
	}
#endif
	for (unsigned r = 0; s->vol && r < s->vol->runs; r++) {
		unsigned count = (s->vol->run[r].end - s->vol->run[r].start) / SECTOR;
		if (i < count)
			return s->vol->run[r].start + i * SECTOR;
		i -= count;
	}
	return 0;
}

static unsigned volume_blocks(const struct fw89_sgold_volume *v) {
	unsigned n = 0;
	for (unsigned r = 0; r < v->runs; r++)
		n += (v->run[r].end - v->run[r].start) / SECTOR;
	return n;
}

static unsigned map_blocks(const struct fw89_sgold_map *m) {
	unsigned n = 0;
	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++)
		n += volume_blocks(&m->volume[v]);
	return n;
}

/* The stock's partition table (sgold-ffs.md fact 1): 2C-byte entries, +00 the name's address,
 * +14 the block count, +18 the address of the (NOR address, length) pairs. Every stock keeps it
 * in one of these windows (fact 9), below FW89's image window, so it survives the install. */
#define TABLE_ENTRY 0x2cu
static const struct {
	uint32_t start, end;
} table_windows[] = {{0xa083a000, 0xa083c000}, {0xa021c000, 0xa021e000}};

static uint32_t flash_end(void) {
	const struct hal_board_facts *f = hal_board_facts();
	uint32_t end = FW89_FLASH_BASE;
	for (unsigned cs = 0; cs < 2 && f->die[cs].size_log2; cs++)
		end += 1u << f->die[cs].size_log2;
	return end;
}

/* Blocks that don't start with their volume's name (doc/hw/sgold-ffs.md fact 2). An erase or a
 * format a cut of power stopped leaves one, which sieffs formats when the volume is whole without
 * it (third_party/sieffs/doc/sgold.md). */
#define CUT_BLOCKS 1u

/* The most such blocks in any one volume of the map; UINT_MAX with a block outside the probed
 * dies. */
static unsigned map_untagged(const struct fw89_sgold_map *m) {
	uint32_t end = flash_end();
	unsigned most = 0;
	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++) {
		char tag[8] = {0};
		unsigned n = 0;
		memcpy(tag, m->volume[v].name, strlen(m->volume[v].name));
		for (unsigned r = 0; r < m->volume[v].runs; r++)
			for (uint32_t a = m->volume[v].run[r].start; a < m->volume[v].run[r].end; a += SECTOR) {
				if (a + SECTOR > end)
					return UINT_MAX;
				n += memcmp((const void *)a, tag, sizeof(tag)) != 0;
			}
		if (n > most)
			most = n;
	}
	return most;
}

static uint32_t word_at(uint32_t addr) {
	return *(const volatile uint32_t *)addr;
}

static bool in_flash(uint32_t addr, uint32_t len) {
	uint32_t end = flash_end();
	return addr >= FW89_FLASH_BASE && addr < end && len <= end - addr;
}

/* The entry at ADDR with its name copied to NAME, if it is one. */
static bool table_entry(uint32_t addr, char name[17], uint32_t *count, uint32_t *pairs) {
	if (!in_flash(addr, TABLE_ENTRY))
		return false;
	uint32_t label = word_at(addr);
	*count = word_at(addr + 0x14);
	*pairs = word_at(addr + 0x18);
	if (!in_flash(label, 17) || !*count || *count >= 4096 || (*pairs & 3) ||
	        !in_flash(*pairs, *count * 8))
		return false;
	unsigned n = 0;
	for (; n < 16; n++) {
		char c = *(const volatile char *)(label + n);
		if (!c)
			break;
		if (c <= ' ' || c >= 0x7f)
			return false;
		name[n] = c;
	}
	name[n] = 0;
	return n && n < 16;
}

/* The first entry of the table that names BCORE, 0 if none is found. */
static uint32_t find_table(void) {
	char name[17];
	uint32_t count, pairs;
	for (unsigned w = 0; w < sizeof(table_windows) / sizeof(table_windows[0]); w++)
		for (uint32_t a = table_windows[w].start; a < table_windows[w].end; a += 4) {
			if (!table_entry(a, name, &count, &pairs) || strcmp(name, "BCORE"))
				continue;
			while (table_entry(a - TABLE_ENTRY, name, &count, &pairs))
				a -= TABLE_ENTRY;
			return a;
		}
	return 0;
}

/* FW89's image windows (doc/hw/sgold-flash.md): no stock volume may have a block there. */
static bool in_fw89_window(uint32_t addr, uint32_t len) {
	static const uint32_t windows[][2] = {{0xa0080000, 0xa00a0000}, {0xa0840000, 0xa0e00000}};
	for (unsigned i = 0; i < 2; i++)
		if (addr < windows[i][1] && (addr >= windows[i][0] || windows[i][0] - addr < len))
			return true;
	return false;
}

/* Whether the stock's table lists exactly MAP's blocks for FFS, FFS_B and FFS_C, in order, none
 * of them in FW89's windows; logs why not. Without MAP, only the windows are checked (for the
 * log). */
static bool table_lists(const struct fw89_sgold_map *map, bool log) {
	uint32_t table = find_table();
	if (!table) {
		if (log)
			syslog(LOG_WARNING, "sgold: no stock partition table found\n");
		return false;
	}
	bool seen[FW89_SGOLD_MAP_VOLUMES] = {false};
	char name[17];
	uint32_t count, pairs;
	for (uint32_t e = table; table_entry(e, name, &count, &pairs); e += TABLE_ENTRY) {
		unsigned v = 0;
		while (v < STOCK_COUNT && strcmp(name, volumes[v].name))
			v++;
		if (v == STOCK_COUNT)
			continue;
		for (unsigned i = 0; i < count; i++) {
			uint32_t addr = word_at(pairs + 8 * i), len = word_at(pairs + 8 * i + 4);
			if (in_fw89_window(addr, len)) {
				if (log)
					syslog(LOG_WARNING, "sgold: stock %s has a block at %08" PRIx32
				        " in FW89's image, not mounted\n", name, addr);
				return false;
			}
		}
		if (!map)
			continue;
		struct stock probe = {.vol = &map->volume[v]};
		bool same = count == volume_blocks(probe.vol);
		for (unsigned i = 0; same && i < count; i++)
			same = word_at(pairs + 8 * i) == sector(&probe, i) && word_at(pairs + 8 * i + 4) == SECTOR;
		if (!same) {
			if (log)
				syslog(LOG_WARNING, "sgold: stock %s (%" PRIu32 " blocks) is not map %s's\n",
				        name, count, map->name);
			return false;
		}
		seen[v] = true;
	}
	for (unsigned v = 0; map && v < STOCK_COUNT; v++)
		if (!seen[v]) {
			if (log)
				syslog(LOG_WARNING, "sgold: stock table has no %s\n", volumes[v].name);
			return false;
		}
	return true;
}

static bool table_agrees(const struct fw89_sgold_map *map) {
	return table_lists(map, true);
}

/* The nested maps (b56 within b72 within b88) need the largest. One with an untagged block counts
 * only if the stock's table lists exactly its blocks: the table then says that the block is the
 * volume's, and that a smaller map whose blocks are all tagged is not this phone's. */
static const struct fw89_sgold_map *find_map(void) {
	const struct fw89_sgold_map *best = NULL;
	for (unsigned i = 0; i < FW89_SGOLD_MAPS; i++) {
		const struct fw89_sgold_map *m = &fw89_sgold_maps[i];
		if (best && map_blocks(m) <= map_blocks(best))
			continue;
		unsigned untagged = map_untagged(m);
		if (!untagged || (untagged <= CUT_BLOCKS && table_lists(m, false)))
			best = m;
	}
	return best;
}

#ifdef STOCK_WRITE
/* The SK65 has a second die, with the stock's FFS alone on it. */
static struct hal_cfi_chip chips[2];
static unsigned chip_count;
/* Writes to every volume, once all are mounted. */
static bool mounts_ready;
/* Before that, only what sieffs repairs in its mount (third_party/sieffs/doc/sgold.md): the
 * one volume being mounted, from the thread that mounts it (mount_repaired()). */
static const struct stock *repairing;
static pid_t repairer;
/* A CFI error: no write until a restart. */
static bool quarantined;
static mutex_t bus_lock = NXMUTEX_INITIALIZER;
/* Odd while a thread holds bus_lock: stock_read() copies without the lock when the count is even
 * and the same after its copy, as nothing could then have taken the chip out of read mode. */
static volatile uint32_t bus_seq;

static int bus_take(void) {
	int ret = nxmutex_lock(&bus_lock);
	if (ret >= 0)
		bus_seq++;
	return ret;
}

static void bus_give(void) {
	bus_seq++;
	nxmutex_unlock(&bus_lock);
}
/* flashmap_freeze(): no erase or program after it (switch-off, restart). Also set without
 * bus_lock, when the wait for it timed out. */
static volatile bool frozen;

static const struct hal_cfi_chip *chip_at(uint32_t addr) {
	for (unsigned i = 0; i < chip_count; i++)
		if (addr >= chips[i].base && addr - chips[i].base < chips[i].size)
			return &chips[i];
	return NULL;
}

/* A protected sector of a Spansion part is unprotected here, at the mount, as by the stocks (its
 * volatile DYB, doc/hw/sgold-flash.md "CF75: Spansion"); one that a PPB protects stays so. */
static bool unlockable(const struct hal_cfi_chip *c, uint32_t addr) {
	int lock = hal_cfi_lock_state(c, addr);
	if (lock > 0 && c->cmdset == HAL_CFI_CMDSET_AMD)
		return hal_cfi_clear_stock_dyb(c, addr) == 0;
	/* An ordinary block lock can be lifted for the operation.
	 * A locked-down block could fail late in a destructive reset. */
	return lock >= 0 && !(lock & 2);
}

/* The top logical sector spans four 32 KiB erase blocks. */
static bool valid_blocks(const struct stock *s) {
	for (unsigned j = 0; j < s->count; j++) {
		uint32_t addr = sector(s, j);
		uint32_t end = addr + SECTOR;
		while (addr < end) {
			uint32_t base, len, bank, size;
			const struct hal_cfi_chip *c = chip_at(addr);
			/* Only the second die, without code, may be a single partition. */
			if (!c || hal_cfi_block(c, addr, &base, &len) || base != addr ||
			    !len || len > end - addr || !hal_cfi_writable(addr, len) ||
			    hal_cfi_partition(c, addr, &bank, &size) ||
			    (size != PARTITION && (c->base == FW89_FLASH_BASE || size != c->size)) ||
			    bank != (addr & ~(size - 1)) ||
			    (bank >= 0xa0800000 && bank < 0xa0e00000) || !unlockable(c, addr))
				return false;
			addr += len;
		}
	}
	return true;
}

/* The disk's run the apps area can grow into. */
static const struct fw89_sgold_run *shared_run(const struct fw89_sgold_map *map) {
	const struct fw89_sgold_run *run = &map->disk[0];
	for (unsigned r = 1; r < map->disk_runs; r++)
		if (map->disk[r].start < 0xa2000000)
			run = &map->disk[r];
	return run;
}

/* A partition of layout A's run stays the disk's, and about half of the run on layouts B. */
static uint32_t border_max(const struct fw89_sgold_map *map) {
	return strcmp(map->name, "a") ? 0xa1800000u : 0xa1e00000u;
}

static void use_disk(const struct fw89_sgold_map *map, uint32_t at) {
	const struct fw89_sgold_run *shared = shared_run(map);
	disk_nruns = 0;
	pool.count = 0;
	for (unsigned r = 0; r < map->disk_runs; r++, disk_nruns++) {
		disk_runs[r][0] = &map->disk[r] == shared ? at : map->disk[r].start;
		disk_runs[r][1] = map->disk[r].end;
		pool.count += (disk_runs[r][1] - disk_runs[r][0]) / SECTOR;
	}
}

static bool disk_tag(uint32_t addr) {
	return !memcmp((const void *)addr, "FW89\0\0\0", 8) && !disk_released((const void *)addr, 0);
}

/* Whether the partition of ADDR has a sector that says it isn't the disk's (D155). */
static bool partition_released(uint32_t addr) {
	uint32_t start = addr & ~(PARTITION - 1);
	for (uint32_t a = start; a < start + PARTITION; a += SECTOR)
		if (disk_released((const void *)a, 0))
			return true;
	return false;
}

static bool blank(uint32_t addr, size_t size);

/* Where the disk starts in the shared run, a partition's start: below the lowest sector of FW89's
 * disk in it, but for partitions a change of the sizes released; without one, below the stock's volumes; and with neither (a cut of power during
 * Erase drives) where only erased flash follows, so that nothing installed is in the disk. The cut
 * can have been in the erase of the lowest sector: nothing installed is above the highest place. */
static uint32_t find_border(const struct fw89_sgold_map *map) {
	const struct fw89_sgold_run *run = shared_run(map);
	uint32_t most = border_max(map), lowest = 0;
	for (uint32_t a = run->start; a < run->end && !lowest; a += SECTOR)
		if (disk_tag(a) && !partition_released(a))
			lowest = a;
	bool stock = false;
	for (size_t i = 0; i < STOCK_COUNT && !lowest; i++)
		for (unsigned j = 0; j < volumes[i].count && !stock; j++)
			stock = !memcmp((const void *)sector(&volumes[i], j), volumes[i].name,
			        strlen(volumes[i].name) + 1);
	if (stock) {
		lowest = run->end;
		for (size_t i = 0; i < STOCK_COUNT; i++)
			for (unsigned r = 0; r < volumes[i].vol->runs; r++) {
				uint32_t a = volumes[i].vol->run[r].start;
				if (a >= run->start && a < lowest)
					lowest = a;
			}
	}
	if (lowest) {
		uint32_t at = lowest & ~(PARTITION - 1);
		return at < run->start ? run->start : at > most ? most : at;
	}
	for (uint32_t at = run->start; at <= most; at += PARTITION)
		if (blank(at, run->end - at))
			return at;
	return blank(most + SECTOR, run->end - most - SECTOR) ? most : run->start;
}

uint32_t fw89_sgold_apps_more(uint32_t *start) {
	*start = stock_map ? shared_run(stock_map)->start : 0;
	return stock_map ? border : 0;
}

/* The dies FW89's driver writes, with the stock's block geometry. The first is asked outside FW89's
 * partitions, the second at its base, as by the stock. */
static bool stock_geometry(void) {
	const uint32_t end = flash_end();
	uint32_t at = volumes[0].vol->run[0].start;
	do {
		struct hal_cfi_chip *c = &chips[chip_count];
		int err = hal_cfi_probe(at, c);
		if (err || c->base != FW89_FLASH_BASE + chip_count * 0x2000000u || !hal_cfi_sgold_die(c)) {
			syslog(LOG_WARNING, "sgold: chip at %08" PRIx32 " %d, %04x:%04x:%04x\n", at, err,
			        c->vendor, c->device, c->device2);
			chip_count = 0;
			return false;
		}
		syslog(LOG_INFO, "sgold: chip at %08" PRIx32 " %04x:%04x:%04x\n", c->base, c->vendor,
		        c->device, c->device2);
		at = c->base + c->size;
	} while (++chip_count < 2 && at < end);
	for (size_t i = 0; i < STOCK_COUNT; i++)
		if (!valid_blocks(&volumes[i]))
			return false;
	return true;
}

/* Whether a sector reads erased: checked after each erase. Not a reason to skip one: this chip
 * has no blank check, and an erase a cut stopped late can read blank (doc/hw/nor-flash.md,
 * "Skipping erased blocks"). */
static bool blank(uint32_t addr, size_t size) {
	const volatile uint32_t *p = (const volatile uint32_t *)addr;
	for (unsigned i = 0; i < size / 4; i++)
		if (p[i] != UINT32_MAX)
			return false;
	return true;
}

/* With bus_lock held. */
static bool may_change(const struct stock *s) {
	if ((s == &pool) != pooled || quarantined || hal_cfi_busy())
		return false;
	return mounts_ready || (formatting && formatting == gettid()) ||
	       (repairing == s && repairer == gettid());
}

static int stock_change(const struct stock *s, size_t off, size_t len, const uint8_t *src) {
	if (src && len && (bus_seq & 1) && mounts_ready && !quarantined && (s == &pool) == pooled &&
	        len <= SECTOR - off % SECTOR) {
		uint32_t addr = sector(s, off / SECTOR) + off % SECTOR;
		int err;
		if (flash_program_beside(chip_at(addr), addr, src, len, SECTOR, &frozen, &err)) {
			if (!err)
				return 0;
			quarantined = true;
			mounts_ready = false;
			state = FW89_STORAGE_IO;
			return -EIO;
		}
	}
	int ret = bus_take();
	if (ret < 0)
		return ret;
	if (!frozen && !may_change(s)) {
		bus_give();
		return -EROFS;
	}
	while (len) {
		if (frozen) {
			ret = HAL_CFI_ERR_REFUSED;
			break;
		}
		uint32_t addr = sector(s, off / SECTOR) + off % SECTOR;
		uint32_t base, size;
		const struct hal_cfi_chip *c = chip_at(addr);
		if (!c || hal_cfi_block(c, addr, &base, &size)) {
			ret = -EIO;
			break;
		}
		size_t n = size - (addr - base);
		if (n > len)
			n = len;
		if (!src && (base != addr || n != size)) {
			ret = -EINVAL;
			break;
		}
		int err = hal_cfi_unlock(c, base);
		if (!err && hal_cfi_lock_state(c, base) != 0)
			err = HAL_CFI_ERR_LOCKED;
		uint64_t t0 = hal_time_us();
		if (!err)
			err = src ? flash_program_range(c, addr, src, n) : flash_erase_block(c, base, size);
		flash_count(addr, n, t0);
		int lock = hal_cfi_busy() ? HAL_CFI_ERR_TIMEOUT : hal_cfi_lock(c, base);
		/* A Spansion sector has no block lock: it stays as the mount left it. */
		if (!lock && hal_cfi_lock_state(c, base) != (c->cmdset != HAL_CFI_CMDSET_AMD))
			lock = HAL_CFI_ERR_VERIFY;
		if (!err && !lock && !src && !blank(base, size))
			err = HAL_CFI_ERR_VERIFY;
		if (err || lock) {
			quarantined = true;
			mounts_ready = false;
			formatting = 0;
			state = FW89_STORAGE_IO;
			uint8_t phase;
			uint16_t status;
			uint32_t us;
			hal_cfi_last_status(&phase, &status, &us);
			syslog(LOG_ERR, "sgold: CFI %08lx %s error %d lock %d status %04x phase %u %lu us\n",
			       (unsigned long)addr, src ? "program" : "erase", err, lock, status, phase, (unsigned long)us);
			ret = -EIO;
			break;
		}
		pmb887x_start_goes_on();
		if (src)
			src += n;
		off += n;
		len -= n;
	}
	bus_give();
	return ret;
}

/* platform/flashmap.h's contract on SGOLD, where the stock volumes' writes go through here: waits
   for the erase or program under bus_lock, then refuses the rest. */
int flashmap_freeze(uint32_t timeout_ms) {
	struct timespec a, b;

	clock_gettime(CLOCK_MONOTONIC, &a);
	if (nxmutex_timedlock(&bus_lock, timeout_ms) < 0) {
		/* The operation running keeps the lock; no other starts. */
		frozen = true;
		return -1;
	}
	bus_seq++;
	frozen = true;
	bus_give();
	clock_gettime(CLOCK_MONOTONIC, &b);
	return (int)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
}

static int stock_erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	const struct stock *s = (const struct stock *)dev;
	if (block < 0 || block > (off_t)s->count || n > s->count - block)
		return -EINVAL;
	uint32_t started = storage_progress_ms();
	int ret = stock_change(s, block * SECTOR, n * SECTOR, NULL);
	if (ret >= 0)
		storage_cut_block(started, true);
	return ret < 0 ? ret : (int)n;
}

static ssize_t stock_write(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf) {
	const struct stock *s = (const struct stock *)dev;
	size_t count = s->count * (SECTOR / UNIT);
	if (block < 0 || block > (off_t)count || n > count - block || !buf)
		return -EINVAL;
	int ret = stock_change(s, block * UNIT, n * UNIT, buf);
	return ret < 0 ? ret : (ssize_t)n;
}
#else
static int stock_erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	return -EROFS;
}

static ssize_t stock_write(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf) {
	return -EROFS;
}

#endif

static void copy_out(const struct stock *s, off_t off, size_t len, uint8_t *buf) {
	while (len) {
		size_t within = off % SECTOR;
		size_t take = SECTOR - within;
		if (take > len)
			take = len;
		memcpy(buf, (const void *)(sector(s, off / SECTOR) + within), take);
		len -= take;
		off += take;
		buf += take;
	}
}

#ifdef STOCK_WRITE
/* How long a read waits before checking for another program or erase, as in fw89_data.c. */
#define LOOK_MS 10

static bool read_beside(const struct stock *s, off_t off, size_t len, uint8_t *buf) {
	while (len) {
		size_t within = off % SECTOR;
		size_t take = SECTOR - within;
		if (take > len)
			take = len;
		if (!flash_read_beside(sector(s, off / SECTOR) + within, buf, take))
			return false;
		len -= take;
		off += take;
		buf += take;
	}
	return true;
}
#endif

static ssize_t stock_read(struct mtd_dev_s *dev, off_t off, size_t len, uint8_t *buf) {
	const struct stock *s = (const struct stock *)dev;
	size_t size = s->count * SECTOR;
	if (off < 0 || off > (off_t)size || len > size - off || (!buf && len))
		return -EINVAL;
#ifdef STOCK_WRITE
	uint32_t seq = bus_seq;
	if (!(seq & 1) && !hal_cfi_busy()) {
		/* The copy stays between the two reads of bus_seq (one core, in order). */
		__asm__ volatile("" ::: "memory");
		copy_out(s, off, len, buf);
		__asm__ volatile("" ::: "memory");
		if (bus_seq == seq)
			return len;
	}
	/* Programs and erases publish their safe read ranges while the holder polls. */
	int ret;
	do {
		if (read_beside(s, off, len, buf))
			return len;
		ret = nxmutex_timedlock(&bus_lock, LOOK_MS);
	} while (ret == -ETIMEDOUT);
	if (ret < 0)
		return ret;
	bus_seq++;
	if (hal_cfi_busy()) {
		bus_give();
		return -EIO;
	}
	copy_out(s, off, len, buf);
	bus_give();
#else
	copy_out(s, off, len, buf);
#endif
	return len;
}

static ssize_t stock_blocks(struct mtd_dev_s *dev, off_t block, size_t n, uint8_t *buf) {
	const struct stock *s = (const struct stock *)dev;
	size_t count = s->count * (SECTOR / UNIT);
	if (block < 0 || block > (off_t)count || n > count - block)
		return -EINVAL;
	ssize_t ret = stock_read(dev, block * UNIT, n * UNIT, buf);
	return ret < 0 ? ret : (ssize_t)n;
}

static int stock_ioctl(struct mtd_dev_s *dev, int cmd, unsigned long arg) {
	const struct stock *s = (const struct stock *)dev;
	if (cmd == MTDIOC_BULKERASE)
		return -EROFS;
	if (cmd == MTDIOC_GEOMETRY && arg) {
		struct mtd_geometry_s *geo = (struct mtd_geometry_s *)arg;
		memset(geo, 0, sizeof(*geo));
		geo->blocksize = UNIT;
		geo->erasesize = SECTOR;
		geo->neraseblocks = s->count;
		return 0;
	}
	return -ENOTTY;
}

static int register_volume(struct stock *s) {
	s->mtd.erase = stock_erase;
	s->mtd.bwrite = stock_write;
	s->mtd.read = stock_read;
	s->mtd.bread = stock_blocks;
	s->mtd.ioctl = stock_ioctl;
	s->mtd.name = s->name;
	return register_mtddriver(s->device, &s->mtd, 0444, NULL);
}

static int mount_volume(struct stock *s) {
	bool ro = STOCK_FLAGS || read_only;
	/* The piece size is the stock's (the SK65's two-die FFS cuts 2048-byte pieces), and so are the ids:
	 * the stock stops at every start on a record past them (doc/hw/sgold-ffs.md fact 11). */
	int n = snprintf(s->options, sizeof(s->options), "layout=sgold,%schunk=%u,name=%s",
	        ro ? "ro," : "", s->vol ? s->vol->chunk : 1024u, s->name);
	if (s->vol)
		snprintf(s->options + n, sizeof(s->options) - (size_t)n, ",ids=0x%x", s->vol->ids);
	uint64_t t0 = hal_time_us();
	int ret = nx_mount(s->device, s->mount, "sieffs", ro ? MS_RDONLY : 0, s->options);
	unsigned ms = (unsigned)((hal_time_us() - t0) / 1000);
	if (ret < 0)
		syslog(LOG_WARNING, "sgold: %s unavailable %d\n", s->mount, ret);
	else
		syslog(LOG_INFO, "sgold: %s %s\n", s->mount, ro ? "read-only" : "mounted");
	syslog(LOG_INFO, "sgold: %s mount took %u ms, at %lu ms\n", s->mount, ms,
	        (unsigned long)(hal_time_us() / 1000));
	if (ret == 0)
		storage_cut_check(s->device, s->mount, s->options, !ro, s->count, false);
	return ret;
}

#ifdef STOCK_WRITE
/* mount_volume() at the start, where sieffs writes what one interrupted operation left to repair,
 * and nothing on a whole volume. Only after the map was found in the stock's table, its geometry
 * checked and the NOR guard opened for its volumes. What sieffs can't repair stays as it is and
 * fails the mount (-EROFS, NuttX patch 0010). */
static int mount_repaired(struct stock *s) {
	int ret = bus_take();
	if (ret < 0)
		return ret;
	repairing = read_only ? NULL : s;
	repairer = gettid();
	bus_give();
	ret = mount_volume(s);
	(void)bus_take();
	repairing = NULL;
	bool failed = quarantined;
	bus_give();
	if (!ret && failed) {
		nx_umount2(s->mount, 0);
		ret = -EIO;
	}
	return ret;
}

enum fw89_storage_state fw89_storage_state(void) {
	if (bus_take() < 0)
		return FW89_STORAGE_IO;
	enum fw89_storage_state current = state;
	bus_give();
	return current;
}

/* Any matching header rules out an absent filesystem. Require a set complete but for CUT_BLOCKS a
 * volume and a SieFFS mount that finds or makes it whole before enabling normal writes. */
static enum fw89_storage_state detect(const struct fw89_sgold_map *map) {
	unsigned fresh = 0, stock = 0;
	bool whole = true;
	use_disk(map, border);
	for (unsigned i = 0; i < pool.count; i++)
		fresh += disk_tag(sector(&pool, i));
	if (fresh)
		return fresh + CUT_BLOCKS >= pool.count ? FW89_STORAGE_POOLED : FW89_STORAGE_DAMAGED;
	for (size_t i = 0; i < STOCK_COUNT; i++) {
		struct stock *s = &volumes[i];
		char tag[8] = {0};
		memcpy(tag, s->name, strlen(s->name));
		unsigned tagged = 0;
		for (unsigned j = 0; j < s->count; j++)
			tagged += !memcmp((const void *)sector(s, j), tag, 8);
		stock += tagged;
		whole &= tagged + CUT_BLOCKS >= s->count;
	}
	if (!stock)
		return FW89_STORAGE_MISSING;
	return whole ? FW89_STORAGE_STOCK : FW89_STORAGE_DAMAGED;
}

unsigned fw89_storage_splits(struct fw89_storage_split *out, unsigned max) {
	unsigned n = 0;
	if (!own_disk || read_only || !stock_map)
		return 0;
	const struct fw89_sgold_run *run = shared_run(stock_map);
	struct apps_span spans[APPS_AREA_MAX_SPANS];
	uint32_t apps = 0, disk = 0;
	for (unsigned i = apps_area_spans(spans, APPS_AREA_MAX_SPANS); i--;)
		if (spans[i].start != run->start)
			apps += spans[i].size;
	for (unsigned r = 0; r < stock_map->disk_runs; r++)
		disk += stock_map->disk[r].end - stock_map->disk[r].start;
	for (uint32_t at = run->start; at <= border_max(stock_map) && n < max; at += PARTITION)
		out[n++] = (struct fw89_storage_split){.border = at,
		        .apps = apps + (at - run->start),
		        .disk = disk - (at - run->start),
		        .current = pooled && at == border,
		        .preset = at == (pooled ? border : run->start)};
	return n;
}

/* The disk from AT on in the shared run, and the guard opened for it. With bus_lock held. */
static void open_disk(uint32_t at) {
	use_disk(stock_map, at);
	hal_cfi_sgold_disk((const uint32_t (*)[2])disk_runs, disk_nruns);
}

static int reset(uint32_t to) {
#ifdef CONFIG_FW89_RAMBOOT
	/* Erasing the drives reuses the OS sectors, which a RAM boot runs from. */
	return -EPERM;
#endif
	if (!own_disk || read_only)
		return -ENOTSUP;
	enum fw89_storage_state initial = fw89_storage_state();
	if (initial == FW89_STORAGE_IO)
		return -EIO;
	const uint32_t first = shared_run(stock_map)->start;
	if (!to)
		to = border;
	if (to < first || to > border_max(stock_map) || (to - first) % PARTITION)
		return -EINVAL;
	struct stock *drives = pooled ? &pool : volumes;
	unsigned count = pooled ? 1 : STOCK_COUNT;
	if (initial == FW89_STORAGE_STOCK || initial == FW89_STORAGE_POOLED) {
		for (unsigned i = 0; i < count; i++) {
			int ret = nx_umount2(drives[i].mount, 0);
			if (ret < 0) {
				while (i) {
					if (mount_volume(&drives[--i]) < 0) {
						mounts_ready = false;
						state = FW89_STORAGE_IO;
						return -EIO;
					}
				}
				return ret;
			}
		}
	}

	/* No old volume remains bound. Only the formatting thread can write. */
	int ret = bus_take();
	if (ret < 0)
		return ret;
	/* An operation finishing during unmount may have quarantined the chip. */
	if (state != initial || hal_cfi_busy()) {
		bus_give();
		return -EIO;
	}
	state = FW89_STORAGE_IO;
	mounts_ready = false;
	pooled = true;
	/* The old disk and, with a smaller apps area, its former end, which was evacuated. */
	uint32_t low = to < border ? to : border;
	if (low < border && memprot_flash_uncache(low, border - low)) {
		bus_give();
		return -EIO;
	}
	open_disk(low);
	if (hal_cfi_busy() || !valid_blocks(&pool)) {
		bus_give();
		return -EIO;
	}
	formatting = gettid();
	bus_give();

	syslog(LOG_INFO, "sgold: resetting %u sectors\n", pool.count);
	storage_progress_begin(pool.count, SECTOR >> 10);
	/* From the top down: until a sector of the shared run is left, a start after a cut of power
	 * finds the old border by it (find_border()). */
	for (unsigned i = pool.count; i-- && !ret;) {
		uint32_t started = storage_progress_ms();
		ret = stock_change(&pool, i * SECTOR, SECTOR, NULL);
		if (!ret)
			storage_progress_block(started, true);
	}
	if (!ret && (ret = bus_take()) >= 0) {
		border = to;
		open_disk(to);
		bus_give();
		ret = 0;
	}
	storage_progress_phase(FW89_STORAGE_PHASE_FORMAT);
	if (!ret)
		/* Every sector was just erased to completion: the format erases none again. */
		ret = nx_mount(pool.device, FORMAT_POINT, "sieffs", 0, POOL_OPTIONS ",format,trustblank");
	if (!ret)
		ret = nx_umount2(FORMAT_POINT, 0);
	if (bus_take() < 0) {
		storage_progress_end(-EIO);
		return -EIO;
	}
	formatting = 0;
	bus_give();
	/* Verify on-flash journal, tree and headers in an independent mount. */
	storage_progress_phase(FW89_STORAGE_PHASE_CHECK);
	if (!ret)
		ret = nx_mount(pool.device, FORMAT_POINT, "sieffs", 0, POOL_OPTIONS);
	if (!ret)
		ret = nx_umount2(FORMAT_POINT, 0);
	storage_progress_end(ret);
	if (ret < 0) {
		syslog(LOG_ERR, "sgold: format failed %d\n", ret);
		return -EIO;
	}
	syslog(LOG_INFO, "sgold: format verified %u sectors, apps area up to %08" PRIx32 "\n", pool.count,
	       border);
	return 0;
}

/* The sectors between two borders in the disk as it is from LOW on (open_disk()). */
static struct disk_resize sectors_between(uint32_t low, uint32_t high) {
	unsigned first = 0;
	while (first < pool.count && sector(&pool, first) != low)
		first++;
	return (struct disk_resize){.mtd = &pool.mtd, .block = SECTOR, .count = pool.count,
	        .first = first, .n = (high - low) / SECTOR, .per = PARTITION / SECTOR};
}

static int may_resize(uint32_t to) {
#ifdef CONFIG_FW89_RAMBOOT
	return -EPERM;
#endif
	if (!own_disk || read_only || !pooled || fw89_storage_state() != FW89_STORAGE_POOLED)
		return -ENOTSUP;
	const uint32_t first = shared_run(stock_map)->start;
	return to == border || to < first || to > border_max(stock_map) || (to - first) % PARTITION
	               ? -EINVAL : 0;
}

int fw89_storage_pack(uint32_t to) {
	int ret = may_resize(to);
	if (ret || to < border)
		return ret;
	struct disk_resize d = sectors_between(border, to);
	return storage_pack(&d, pool.mount);
}

static int resize(uint32_t to) {
	int ret = may_resize(to);
	if (ret)
		return ret;
	if (nx_umount2(pool.mount, 0) < 0)
		return -EBUSY;
	if ((ret = bus_take()) < 0)
		return ret;
	const uint32_t was = border, low = to < was ? to : was, high = to < was ? was : to;
	bool ready = state == FW89_STORAGE_POOLED && !hal_cfi_busy() &&
	             !(low < was && memprot_flash_uncache(low, was - low));
	if (ready) {
		open_disk(low);
		ready = valid_blocks(&pool);
	}
	state = FW89_STORAGE_IO;
	mounts_ready = false;
	formatting = ready ? gettid() : 0;
	bus_give();
	if (!ready)
		return -EIO;
	struct disk_resize d = sectors_between(low, high);
	ret = to > was ? disk_shrink(&d) : disk_grow(&d);
	if (ret == -ENOSPC) {
		/* Files were written since fw89_storage_pack(). Nothing was moved. */
		(void)bus_take();
		formatting = 0;
		state = FW89_STORAGE_POOLED;
		bus_give();
		if (mount_volume(&pool) < 0)
			return -EIO;
		mounts_ready = true;
		return ret;
	}
	if (!ret && (ret = bus_take()) >= 0) {
		border = to;
		open_disk(to);
		bus_give();
		ret = 0;
	}
	storage_progress_phase(FW89_STORAGE_PHASE_CHECK);
	if (!ret)
		ret = nx_mount(pool.device, FORMAT_POINT, "sieffs", 0, POOL_OPTIONS);
	if (!ret)
		ret = nx_umount2(FORMAT_POINT, 0);
	(void)bus_take();
	formatting = 0;
	bus_give();
	storage_progress_end(ret);
	syslog(ret ? LOG_ERR : LOG_INFO, "sgold: resized from %08" PRIx32 " to %08" PRIx32 ", %u sectors: %d\n",
	       was, to, pool.count, ret);
	return ret ? -EIO : 0;
}

/* At the start, before the apps area is made read-only code. With the guard as open_disk() leaves
 * it for the border. */
static void finish_release(void) {
	const uint32_t first = shared_run(stock_map)->start, at = border;
	bool marked = false;
	for (uint32_t a = first; a < at; a += SECTOR)
		marked |= disk_released((const void *)a, 0);
	if (!marked || bus_take() < 0)
		return;
	bool was = pooled;
	open_disk(first);
	pooled = true;
	formatting = gettid();
	bool ready = valid_blocks(&pool);
	bus_give();
	struct disk_resize d = sectors_between(first, at);
	if (ready)
		disk_finish_release(&d);
	(void)bus_take();
	formatting = 0;
	pooled = was;
	open_disk(at);
	bus_give();
}

int fw89_storage_reset(uint32_t to) {
	int ret = nxmutex_trylock(&reset_lock);
	if (ret < 0)
		return ret;
	ret = reset(to);
	nxmutex_unlock(&reset_lock);
	return ret;
}

int fw89_storage_resize(uint32_t to) {
	int ret = nxmutex_trylock(&reset_lock);
	if (ret < 0)
		return ret;
	ret = resize(to);
	nxmutex_unlock(&reset_lock);
	return ret;
}
#endif

#if defined(STOCK_WRITE) && !defined(CONFIG_FW89_RAMBOOT)
/* Whether the stock's table lists EXIT as the one sector the map says. */
static bool table_lists_exit(const struct fw89_sgold_map *map) {
	uint32_t table = find_table(), count, pairs;
	char name[17];
	bool found = false;
	if (!table)
		return false;
	for (uint32_t e = table; table_entry(e, name, &count, &pairs); e += TABLE_ENTRY) {
		if (strcmp(name, "EXIT"))
			continue;
		if (found || count != 1 || word_at(pairs) != map->exit.start || word_at(pairs + 4) != SECTOR)
			return false;
		found = true;
	}
	return found && map->exit.end - map->exit.start == SECTOR;
}

/* The crash log goes into the stock's EXIT (D101, doc/hw/exit-crashlog.md): a sector that no disk has,
 * in a partition FW89 runs no code from. */
static void crashlog_arm(const struct fw89_sgold_map *map) {
	const uint32_t at = map->exit.start;
	uint32_t base, len, bank, size;
	const struct hal_cfi_chip *chip = &chips[0];
	const char *why = NULL;

	hal_cfi_exit_region(NULL, 0, 0);
	if (!table_lists_exit(map))
		why = "the stock's table has another EXIT";
	else if (hal_cfi_block(chip, at, &base, &len) || base != at || len != SECTOR ||
	         hal_cfi_partition(chip, at, &bank, &size) || in_fw89_window(bank, size))
		why = "the sector is not one block outside FW89's partitions";
	else if (hal_cfi_lock_state(chip, at) < 0 || (hal_cfi_lock_state(chip, at) & 2))
		why = "the sector is locked down";
	if (why) {
		syslog(LOG_WARNING, "sgold: no crash log at %08" PRIx32 ": %s\n", at, why);
		return;
	}
	hal_cfi_exit_region(chip, at, SECTOR);
	syslog(LOG_INFO, "sgold: crash log in EXIT at %08" PRIx32 "\n", at);
}

void fw89_sgold_storage_hold(bool on) {
	if (on)
		bus_take();
	else
		bus_give();
}
#endif

#ifdef STOCK_WRITE
/* The NOR guard's writable sectors: the map's volumes, nothing else of the stock. */
static void allow_writes(const struct fw89_sgold_map *map, bool on) {
	if (!strcmp(map->name, "a")) {
		hal_cfi_sgold_layout_a(on);
		return;
	}
	uint32_t runs[FW89_SGOLD_MAP_VOLUMES * FW89_SGOLD_MAP_RUNS][2];
	unsigned n = 0;
	for (unsigned v = 0; on && v < FW89_SGOLD_MAP_VOLUMES; v++)
		for (unsigned r = 0; r < map->volume[v].runs; r++, n++) {
			runs[n][0] = map->volume[v].run[r].start;
			runs[n][1] = map->volume[v].run[r].end;
		}
	hal_cfi_sgold_volumes(runs, n);
}

#ifdef CONFIG_FW89_RAMBOOT
/* A RAM boot maps the whole first die read-only until here; a second die is a data bank already. */
static int open_volumes(const struct fw89_sgold_map *map) {
	for (unsigned v = 0; v < FW89_SGOLD_MAP_VOLUMES; v++)
		for (unsigned r = 0; r < map->volume[v].runs; r++) {
			const uint32_t at = map->volume[v].run[r].start, end = map->volume[v].run[r].end;
			int ret = at < 0xa2000000u ? memprot_flash_data(at, end - at) : 0;
			if (ret < 0) {
				syslog(LOG_ERR, "sgold: volume at %08" PRIx32 " not writable: %d\n", at, ret);
				return ret;
			}
		}
	return 0;
}
#endif
#endif

/* No stock volume FW89 may use (an FFS a user moved into FW89's image window, a stock without a
 * known map): nothing of the flash is mounted and the NOR guard stays closed; the UI starts on
 * tmpfs, like /tmp, and nothing persists. */
static int no_stock(void) {
#ifdef STOCK_WRITE
	static const char *const dirs[] = {"/data", "/cache", "/config"};
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		int ret = nx_mount(NULL, dirs[i], "tmpfs", 0, NULL);
		if (ret < 0) {
			syslog(LOG_ERR, "sgold: tmpfs %s failed %d\n", dirs[i], ret);
			return ret;
		}
	}
	state = FW89_STORAGE_RAM;
	own_disk = false;
	syslog(LOG_WARNING, "sgold: stock FFS not used, /data /cache /config in RAM\n");
#endif
	return 0;
}

#ifdef STOCK_WRITE
#ifndef CONFIG_FW89_RAMBOOT
/* The apps area runs cached, as on the NewSGold (D114): it is mapped
 * uncached and writable until the layout is known (the same addresses are a disk's on another
 * layout); the installer's writes then open one block at a time uncached (memprot_flash_open). */
static void cache_apps(const struct fw89_sgold_map *map) {
	for (unsigned i = 0; i < map->apps_runs; i++) {
		uint32_t start = map->apps[i].start, end = map->apps[i].end;
		int ret = start ? memprot_flash_cache(start, end - start) : -EINVAL;
		syslog(ret ? LOG_ERR : LOG_INFO, "sgold: apps %08" PRIx32 "-%08" PRIx32 " cached %d\n",
		        start, end, ret);
	}
	uint32_t start, end = fw89_sgold_apps_more(&start);
	if (end > start) {
		int ret = memprot_flash_cache(start, end - start);
		syslog(ret ? LOG_ERR : LOG_INFO, "sgold: apps %08" PRIx32 "-%08" PRIx32 " cached %d\n",
		        start, end, ret);
	}
}
#endif

#ifndef CONFIG_FW89_RAMBOOT
/* A0FE0000 is EELITE on layout A, where a stray store must fault; on layouts B it is a sector of
 * the apps area or the disk. Any phone not known to have a layout B gets the protection. */
static void protect_eelite(void) {
	const uint32_t at = 0xa0fe0000u;
	if (stock_map && strcmp(stock_map->name, "a"))
		return;
	int ret = memprot_flash_cache(at, SECTOR);
	if (ret)
		syslog(LOG_ERR, "sgold: EELITE not protected: %d\n", ret);
}
#endif

/* The map of a phone whose volumes FW89's disk replaced, or whose volumes are partly or wholly
 * gone (detect() then says damaged or missing): the one its stock's table lists. */
static const struct fw89_sgold_map *disk_map(void) {
	for (int tagged = 1; tagged >= 0; tagged--)
		for (unsigned i = 0; i < FW89_SGOLD_MAPS; i++) {
			const struct fw89_sgold_map *m = &fw89_sgold_maps[i];
			uint32_t last = m->disk[m->disk_runs - 1].end - SECTOR;
			if ((!tagged || (in_flash(last, SECTOR) && disk_tag(last))) && table_lists(m, false))
				return m;
		}
	return NULL;
}
#endif

static int stock_mount(void) {
	const struct fw89_sgold_map *map = find_map();
#ifdef STOCK_WRITE
	/* An Erase drives cut on the SK65's second die leaves the smaller map b56 whole on the first:
	 * the stock's table then lists more than the names show. */
	const struct fw89_sgold_map *listed = map && table_lists(map, false) ? NULL : disk_map();
	bool by_table = !map || (listed && map_blocks(listed) > map_blocks(map));
	if (by_table)
		map = listed;
#endif
	if (!map) {
		syslog(LOG_WARNING, "sgold: no stock volume map matches, no stock mounts\n");
		(void)table_agrees(NULL);
		return no_stock();
	}
	if (!table_agrees(map))
		return no_stock();
	for (size_t i = 0; i < STOCK_COUNT; i++) {
		volumes[i].vol = &map->volume[i];
		volumes[i].count = volume_blocks(volumes[i].vol);
	}
	stock_map = map;
	syslog(LOG_INFO, "sgold: volume map %s\n", map->name);
#ifdef STOCK_WRITE
	allow_writes(map, true);
#ifdef CONFIG_FW89_RAMBOOT
	/* Before the chips are asked what they are: the query is a store to the first volume. */
	read_only = open_volumes(map) < 0 || !stock_geometry();
#else
	read_only = !stock_geometry();
#endif
	if (read_only)
		allow_writes(map, false);
	if (read_only && by_table) {
		syslog(LOG_ERR, "sgold: stock volumes missing on a flash FW89 can't write, no mounts\n");
		return -ENODEV;
	}
	int ret = register_volume(&pool);
	if (ret < 0)
		return ret;
	/* A flash FW89 can't write has no installer either. */
	border = read_only ? shared_run(map)->start : find_border(map);
	enum fw89_storage_state found = detect(map);
	if (read_only && found == FW89_STORAGE_POOLED) {
		syslog(LOG_ERR, "sgold: FW89 disk on a flash FW89 can't write, no mounts\n");
		return -ENODEV;
	}
	if (read_only)
		syslog(LOG_WARNING, "sgold: flash not writable by FW89 here, stock volumes read-only\n");
	own_disk = !read_only;
#ifndef CONFIG_FW89_RAMBOOT
	/* Also when no volume can be mounted. */
	if (!read_only)
		crashlog_arm(map);
	if (found == FW89_STORAGE_POOLED)
		finish_release();
	/* Also when the disk is damaged: the setup's erase expects it so. */
	cache_apps(map);
#endif
	if (found == FW89_STORAGE_MISSING || found == FW89_STORAGE_DAMAGED) {
		state = found;
		syslog(LOG_WARNING, "sgold: FFS %s\n", found == FW89_STORAGE_MISSING ? "missing" : "damaged");
		return -EINVAL;
	}
#ifdef CONFIG_FW89_RAMBOOT
	if (found == FW89_STORAGE_POOLED) {
		syslog(LOG_ERR, "sgold: FW89 disk found during a RAM boot, no mounts\n");
		return -EPERM;
	}
#endif
	pooled = found == FW89_STORAGE_POOLED;
	if (pooled) {
		hal_cfi_sgold_disk((const uint32_t (*)[2])disk_runs, disk_nruns);
		if (!valid_blocks(&pool))
			return -ENODEV;
	}
	struct stock *drives = pooled ? &pool : volumes;
	unsigned count = pooled ? 1 : STOCK_COUNT;
	for (unsigned i = 0; i < count; i++) {
		if (!pooled && (ret = register_volume(&drives[i])) < 0)
			return ret;
		ret = mount_repaired(&drives[i]);
		if (ret < 0) {
			while (i)
				if (nx_umount2(drives[--i].mount, 0) < 0)
					return -EIO;
			if (!quarantined &&
			    (ret == -EINVAL || ret == -EROFS || ret == -ENOENT || ret == -EEXIST))
				state = FW89_STORAGE_DAMAGED;
			return ret;
		}
	}
	state = found;
	mounts_ready = !read_only;
	if (pooled)
		syslog(LOG_INFO, "sgold: FW89 disk %u sectors\n", pool.count);
#else
	for (unsigned i = 0; i < STOCK_COUNT; i++) {
		if (!register_volume(&volumes[i]))
			mount_volume(&volumes[i]);
	}
#endif
	return 0;
}
#endif

const struct hal_cfi_chip *fw89_sgold_chip(void) {
#ifdef STOCK_WRITE
	return chip_count ? &chips[0] : NULL;
#else
	return NULL;
#endif
}

bool flashmap_apps_hold(bool on) {
#ifdef STOCK_WRITE
	if (on) {
		if (bus_take() < 0)
			return false;
		if (!frozen && !hal_cfi_settle())
			return true;
	}
	bus_give();
	return !on;
#else
	(void)on;
	return false;
#endif
}

const struct fw89_sgold_map *fw89_sgold_stock_map(void) {
#ifdef CONFIG_FS_SIEFFS
	return stock_map;
#else
	return NULL;
#endif
}

const struct fw89_sgold_map *fw89_sgold_update_map(void) {
#if defined(STOCK_WRITE) && !defined(CONFIG_FW89_RAMBOOT)
	return own_disk && !read_only && !quarantined && !hal_sgold_generic() ? stock_map : NULL;
#else
	return NULL;
#endif
}

#ifdef STOCK_WRITE
bool flashmap_read_beside(uint32_t off, void *buf, size_t len) {
	const struct stock *s = pooled ? &pool : &volumes[0];
	size_t size = s->count * SECTOR;
	return off <= size && len <= size - off && read_beside(s, off, len, buf);
}

uint32_t flashmap_data_address(uint32_t off) {
	return sector(pooled ? &pool : &volumes[0], off / SECTOR) + off % SECTOR;
}

/* The parts no layout's volumes or disk have, and around both ends of each run that is open. */
unsigned flashmap_refusals(struct flashmap_refusal *out, unsigned max) {
	static const uint32_t kept[] = {0xa0000000, 0xa0080000, 0xa0840000};
	static const uint32_t kept_a[] = {0xa0200000, 0xa0220000, 0xa0240000, 0xa0820000, 0xa0fe0000};
	static const uint32_t kept_b[] = {0xa0020000, 0xa0200000, 0xa1fa0000, 0xa1fc0000, 0xa1fe0000};
	const bool a = stock_map && !strcmp(stock_map->name, "a");
	const struct stock *drives = pooled ? &pool : volumes;
	unsigned n = 0;
	for (unsigned i = 0; i < 3; i++)
		n = flash_refusal(chip_at(kept[i]), out, n, max, kept[i], 2);
	for (unsigned i = 0; i < 5; i++) {
		uint32_t at = a ? kept_a[i] : kept_b[i];
		n = flash_refusal(chip_at(at), out, n, max, at, 2);
	}
	for (unsigned d = 0; stock_map && d < (pooled ? 1 : STOCK_COUNT); d++)
		for (unsigned i = 0; i < drives[d].count; i++) {
			uint32_t at = sector(&drives[d], i);
			bool first = !i || sector(&drives[d], i - 1) + SECTOR != at;
			bool last = i + 1 == drives[d].count || sector(&drives[d], i + 1) != at + SECTOR;
			if (first)
				n = flash_refusal(chip_at(at - 2), out, n, max, at - 2, 4);
			if (last && chip_at(at + SECTOR) == chip_at(at))
				n = flash_refusal(chip_at(at + SECTOR - 2), out, n, max, at + SECTOR - 2, 4);
		}
	return n;
}
#endif

unsigned fw89_sgold_data_parts(uint32_t (*parts)[2], unsigned max) {
	unsigned n = 0;
#ifdef STOCK_WRITE
	if (pooled)
		for (; n < disk_nruns && n < max; n++)
			memcpy(parts[n], disk_runs[n], sizeof(parts[n]));
	else if (state == FW89_STORAGE_STOCK)
		for (; n < volumes[0].vol->runs && n < max; n++) {
			parts[n][0] = volumes[0].vol->run[n].start;
			parts[n][1] = volumes[0].vol->run[n].end;
		}
#endif
	return n;
}

int fw89_sgold_storage(void) {
#ifdef STOCK_WRITE
	static const char *const dirs[] = {"/tmp"};
#else
	static const char *const dirs[] = {"/tmp", "/data", "/cache", "/config"};
#endif

	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		int ret = nx_mount(NULL, dirs[i], "tmpfs", 0, NULL);
		if (ret < 0) {
			syslog(LOG_ERR, "sgold: tmpfs %s failed %d\n", dirs[i], ret);
			return ret;
		}
	}
#ifndef STOCK_WRITE
	syslog(LOG_INFO, "sgold: /tmp /data /cache /config in RAM\n");
#endif
#ifdef STOCK_WRITE
	int ret = stock_mount();
#ifndef CONFIG_FW89_RAMBOOT
	protect_eelite();
#endif
	return ret;
#else
#ifdef CONFIG_FS_SIEFFS
	/* Optional read-only views alongside the RAM filesystems. */
	(void)stock_mount();
#endif
	return 0;
#endif
}
