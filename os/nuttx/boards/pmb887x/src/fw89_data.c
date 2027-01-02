/* SPDX-License-Identifier: MIT */
/*
 * /data: the phones' own file system, sieffs (doc/decisions.md D67, D68), on a NuttX MTD device
 * over the flash map's data region (doc/architecture.md section 6, "Storage"). The MTD's program
 * unit is DATA_PROG bytes and its erase block the board's flash block (256 KiB on the EL71 and
 * S68, 128 KiB on the S75), through platform/flashmap.
 *
 * Installed images recognize either the stock runs below or a single FW89 volume, which starts
 * where the user put the border to the apps area (D154); what lies below it is made cached code.
 * Only an entirely erased region may be formatted automatically: by the UI at the first start, or at
 * the mount in an image without one.
 *
 * A RAM-boot image (CONFIG_FW89_RAMBOOT) mounts the phone's own partitions where the stock
 * firmware keeps them, read-write on the phone's flash (D38): the board file's
 * [[stock_ffs]], /data FFS_0, /cache FFS_1 and /config FFS_2. Nothing is formatted; a partition
 * that is not there mounts empty and read-only. The NOR driver programs and erases those volumes'
 * blocks and nothing else (hal/cfi.h); a volume that shares a read-while-write partition with
 * what FW89 reads of the stock firmware while it runs, or holds a sector the chip protects (an AMD
 * chip's DYB or PPB), is mounted read-only.
 *
 * Console lines:
 *   data: /data sieffs, <n> blocks of <k> KiB at 0x<addr>
 *   data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes the phone's flash
 *   data: <name> shares a flash partition with <region>: read-only
 *   data: <name> has <n> sectors the flash protects: read-only
 *   data: block <n> erased in <n> ms, suspended <n> times
 *   data: erase suspend failed: off until the next start
 *   data: FAIL <step> <error>
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/mtd/mtd.h>
#include <nuttx/mutex.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <platform/apps_area.h>
#include <platform/disk_release.h>
#include <platform/flashmap.h>
#include <platform/memprot.h>

#include <platform/sgold_storage.h>

#include "fw89_cfi.h"
#include "fw89_data.h"
#include "fw89_disk_resize.h"
#include "fw89_storage_cut.h"
#include "board_init.h"
#include "fw89_storage_progress.h"

#define DATA_DEV "/dev/data"
/* statfs() of a sieffs volume (os/nuttx/patches): f_fsid is {not formatted, takes no writes}. */
#define SIEFFS_MAGIC 0x53494546
#define DATA_PROG 16u
#define LOOK_MS 10u
#define FORMAT_POINT "/fw89format"
/* os/nuttx/patches/0005-sieffs.patch: the chip's blank check of one erase block. */
#define SIEFFS_MTDIOC_BLANKCHECK _MTDIOC(0x0080)

struct data_mtd {
	struct mtd_dev_s mtd;
	mutex_t lock;
};

static struct data_mtd g_data_mtd;
/* Odd while a thread holds the lock: every program and erase of the data region and the EXIT
 * erase (fw89_data_hold()) happen under it. A read copies without the lock when the count is
 * even before its copy and the same after: nothing could then have taken a partition out of
 * read-array mode under it. The crash writer masks interrupts for each operation and leaves
 * every partition in read-array mode, so a copy it interrupts reads array data on resuming. */
static volatile uint32_t g_seq;
#ifndef CONFIG_FW89_RAMBOOT
static enum flashmap_layout g_layout;
#endif
/* The flash isn't one FW89 can write. The volumes mount read-only. */
static bool g_readonly;

/* Deny bulk access to the gaps and tail outside the stock partition table. */
static bool writable(uint32_t off, size_t len) {
#ifndef CONFIG_FW89_RAMBOOT
	if (g_layout == FLASHMAP_UNKNOWN)
		return false;
	if (g_layout == FLASHMAP_STOCK) {
		const struct fw89_board *b = fw89_board();
		for (unsigned i = 0; i < b->stock_ffs_count; i++) {
			const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
			uint32_t start = v->start - flashmap_data()->start;
			if (off >= start && len <= v->size && off - start <= v->size - len)
				return true;
		}
		return false;
	}
#endif
	return !g_readonly;
}

static void take(struct data_mtd *d) {
	nxmutex_lock(&d->lock);
	g_seq++;
}

static void give(struct data_mtd *d) {
	pmb887x_start_goes_on();
	g_seq++;
	nxmutex_unlock(&d->lock);
}

void fw89_data_hold(bool on) {
	if (on)
		take(&g_data_mtd);
	else
		give(&g_data_mtd);
}

static int copy(struct data_mtd *d, uint32_t off, uint8_t *buf, size_t len) {
	do {
		uint32_t seq = g_seq;

		if (!(seq & 1) && !hal_cfi_busy()) {
			/* The copy stays between the two reads of g_seq (one core, in order). */
			__asm__ volatile("" ::: "memory");
			int err = flashmap_read(off, buf, len);
			__asm__ volatile("" ::: "memory");
			if (g_seq == seq)
				return err;
		}
		if (flashmap_read_beside(off, buf, len))
			return 0;
		/* The next look may find a confirmed program or erase. */
	} while (nxmutex_timedlock(&d->lock, LOOK_MS) < 0);
	g_seq++;
	/* Under the lock only an operation that timed out can leave the chip busy. */
	int err = hal_cfi_settle();
	if (!err)
		err = flashmap_read(off, buf, len);
	give(d);
	return err;
}

static int data_erase(struct mtd_dev_s *dev, off_t startblock, size_t nblocks) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();
	int err = 0;

	if (startblock < 0 || startblock > (off_t)map->blocks || nblocks > map->blocks - startblock)
		return -EINVAL;
	if (!writable(startblock * map->block, nblocks * map->block))
		return -EROFS;
	static bool told;
	for (size_t i = 0; i < nblocks && !err; i++) {
		struct flashmap_erase_stats stats;
		uint32_t block = (uint32_t)(startblock + i), started = storage_progress_ms();
		take(d);
		err = flashmap_erase(block * map->block);
		flashmap_get_erase_stats(&stats);
		give(d);
		if (!err && stats.suspends)
			syslog(LOG_INFO, "data: block %lu erased in %lu ms, suspended %u times\n",
			        (unsigned long)block, (unsigned long)stats.ms, stats.suspends);
		if (stats.suspend_failed && !told)
			syslog(LOG_ERR, "data: erase suspend failed: off until the next start\n");
		told = stats.suspend_failed;
		if (!err)
			storage_cut_block(started, true);
	}
	if (err)
		syslog(LOG_ERR, "data: erase of block %ld: %s\n", (long)startblock, hal_cfi_strerror(err));
	return err ? fw89_cfi_errno(err) : (int)nblocks;
}

/* An erase block that reads all FF and that the chip's blank check finds completely erased: 1;
 * 0 otherwise, also on a chip without the check (doc/hw/nor-flash.md, "Skipping erased blocks"). */
static int data_blank(struct mtd_dev_s *dev, off_t block) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();

	if (block < 0 || block >= (off_t)map->blocks)
		return -EINVAL;
	uint32_t off = (uint32_t)block * map->block;
	if (!writable(off, map->block))
		return -EROFS;
	take(d);
	int r = flashmap_block_erased(off) ? flashmap_blank_check(off) : 0;
	give(d);
	if (r == 1)
		storage_cut_block(0, false);
	return r == 1;
}

/* Check in blocks before converting either operand to a byte offset. */
static bool valid_blocks(const struct flashmap_data *map, off_t start, size_t count) {
	size_t units = map->size / DATA_PROG;
	return start >= 0 && start <= (off_t)units && count <= units - (size_t)start;
}

static ssize_t data_bread(struct mtd_dev_s *dev, off_t startblock, size_t nblocks, uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;

	if (!valid_blocks(flashmap_data(), startblock, nblocks))
		return -EINVAL;
	int err = copy(d, (uint32_t)startblock * DATA_PROG, buf, nblocks * DATA_PROG);
	return err ? fw89_cfi_errno(err) : (ssize_t)nblocks;
}

static ssize_t data_bwrite(
        struct mtd_dev_s *dev, off_t startblock, size_t nblocks, const uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();
	if (!valid_blocks(map, startblock, nblocks))
		return -EINVAL;
	uint32_t off = (uint32_t)startblock * DATA_PROG;
	size_t len = nblocks * DATA_PROG;
	int err = 0;

	if (!writable(off, len))
		return -EROFS;
	if ((g_seq & 1) && flashmap_program_beside(off, buf, len, &err))
		return err ? fw89_cfi_errno(err) : (ssize_t)nblocks;
	take(d);
	while (len && !err) {
		uint32_t room = map->block - off % map->block;
		uint32_t n = len < room ? (uint32_t)len : room;
		err = flashmap_program(off, buf, n);
		off += n;
		buf += n;
		len -= n;
	}
	give(d);
	if (err) {
		uint8_t phase;
		uint16_t sr;
		uint32_t us;
		hal_cfi_last_status(&phase, &sr, &us);
		syslog(LOG_ERR, "data: program before 0x%lx: %s (phase %u, SR 0x%04x after %lu us)\n",
		        (unsigned long)off, hal_cfi_strerror(err), phase, sr, (unsigned long)us);
	}
	return err ? fw89_cfi_errno(err) : (ssize_t)nblocks;
}

static ssize_t data_read(struct mtd_dev_s *dev, off_t offset, size_t nbytes, uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;

	int err = copy(d, (uint32_t)offset, buf, nbytes);
	return err ? fw89_cfi_errno(err) : (ssize_t)nbytes;
}

static int data_ioctl(struct mtd_dev_s *dev, int cmd, unsigned long arg) {
	const struct flashmap_data *map = flashmap_data();

	switch (cmd) {
		case MTDIOC_GEOMETRY: {
			struct mtd_geometry_s *geo = (struct mtd_geometry_s *)arg;
			if (!geo)
				return -EINVAL;
			memset(geo, 0, sizeof(*geo));
			geo->blocksize = DATA_PROG;
			geo->erasesize = map->block;
			geo->neraseblocks = map->blocks;
			strlcpy(geo->model, "fw89-data", sizeof(geo->model));
			return OK;
		}
#ifndef CONFIG_FW89_RAMBOOT
		case MTDIOC_BULKERASE: {
			int ret = data_erase(dev, 0, map->blocks);
			return ret < 0 ? ret : OK;
		}
#endif
		case MTDIOC_ERASESTATE:
			*(uint8_t *)arg = 0xFF;
			return OK;
		case SIEFFS_MTDIOC_BLANKCHECK:
			return data_blank(dev, (off_t)arg);
		default:
			return -ENOTTY;
	}
}

static struct mtd_dev_s *data_mtd(void) {
	int err = flashmap_init();

	if (err) {
#ifdef CONFIG_FW89_RAMBOOT
		if (err == HAL_CFI_ERR_NOCHIP && flashmap_init_readonly() == 0) {
			syslog(LOG_ERR, "data: probe %s: the FFS mounts READ-ONLY (FW89 writes Intel's and "
			        "AMD's command sets only)\n", hal_cfi_strerror(err));
			g_readonly = true;
		} else
#endif
		{
			syslog(LOG_ERR, "data: FAIL probe %s\n", hal_cfi_strerror(err));
			return NULL;
		}
	}
	struct data_mtd *d = &g_data_mtd;

	nxmutex_init(&d->lock);
	if (!g_readonly)
		flashmap_set_hold(fw89_data_hold);
	d->mtd.erase = data_erase;
	d->mtd.bread = data_bread;
	d->mtd.bwrite = data_bwrite;
	d->mtd.read = data_read;
	d->mtd.ioctl = data_ioctl;
	d->mtd.name = "data";
	return &d->mtd;
}

/* The stock firmware's partitions as runs of the data region's blocks (doc/hw/nor-flash.md, "The
 * stock file system"; boards/<board>.toml [[stock_ffs]]): ids= is what each volume's index holds
 * in the phone's drive table (F14), first= orders the mount's scan as the firmware's (W4), chunk=
 * is its piece size (a volume of larger pieces than chunk= does not mount). */
static int mount_one(const struct fw89_board_stock_ffs *v, bool *readonly) {
	const char *shared = g_readonly ? NULL : flashmap_shares_partition(v->start, v->size);
	unsigned cleared = 0;
	unsigned protected = 0;
	if (!g_readonly && !shared) {
		fw89_data_hold(true);
		protected = flashmap_prepare_stock(v->start, v->size, &cleared);
		fw89_data_hold(false);
	}
	/* Kept: a drive whose format was cut is mounted with them again to format it (D125). */
	static char all_options[FW89_STORAGE_CUT_MAX][160];
	unsigned index = (unsigned)(v - fw89_board()->stock_ffs);
	char scratch[160], *options = index < FW89_STORAGE_CUT_MAX ? all_options[index] : scratch;
	int n;

	if (cleared)
		syslog(LOG_INFO, "data: %s cleared and verified %u DYBs\n", v->name, cleared);
	if (shared)
		syslog(LOG_ERR, "data: %s shares a flash partition with %s: read-only\n", v->name,
		        shared);
	if (protected)
		syslog(LOG_ERR, "data: %s has %u sectors the flash protects: read-only\n", v->name,
		        protected);
	n = snprintf(options, sizeof(scratch),
	        "layout=%s,name=%s,base=0x%lx,blocks=%lu,ids=0x%lx,chunk=%u",
	        v->sgold2 ? "sgold2" : "elka", v->name,
	        (unsigned long)(v->start - flashmap_data()->start),
	        (unsigned long)(v->size / fw89_board()->flash_block), (unsigned long)v->ids, v->chunk);
	if (v->records)
		n += snprintf(options + n, sizeof(scratch) - n, ",records=%u", v->records);
	if (v->first)
		n += snprintf(options + n, sizeof(scratch) - n, ",first=%u", v->first);
	if (shared || protected || g_readonly)
		snprintf(options + n, sizeof(scratch) - n, ",ro");
	if (readonly)
		*readonly = shared || protected || g_readonly;
	uint64_t t0 = hal_time_us();
	int ret = nx_mount(DATA_DEV, v->mount, "sieffs", 0, options);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount %s as %s %d\n", v->name, v->mount, ret);
		return ret;
	}
	syslog(LOG_INFO, "data: %s mount took %lu ms, at %lu ms\n", v->mount,
	        (unsigned long)((hal_time_us() - t0) / 1000), (unsigned long)(hal_time_us() / 1000));
	if (options != scratch)
		storage_cut_check(DATA_DEV, v->mount, options, !(shared || protected || g_readonly),
		        v->size / fw89_board()->flash_block, false);
	return ret;
}

/* A formatted volume that takes no writes. */
static bool refuses_writes(const char *point) {
	struct statfs st;
	return statfs(point, &st) == 0 && st.f_type == SIEFFS_MAGIC && st.f_fsid.val[1] &&
	       !st.f_fsid.val[0];
}

static int mount_stock(void) {
	int failed = 0;
	unsigned ro = 0, rw = 0;

	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &fw89_board()->stock_ffs[i];
		bool readonly;
		int ret = mount_one(v, &readonly);
		if (ret < 0) {
			if (!strcmp(v->mount, "/data"))
				failed = ret;
		} else if (readonly || refuses_writes(v->mount))
			ro++;
		else
			rw++;
	}
	if (ro + rw != fw89_board()->stock_ffs_count || (ro && rw))
		syslog(LOG_WARNING, "data: stock FFS: %u read-only, %u writable, %u failed\n", ro, rw,
		        fw89_board()->stock_ffs_count - ro - rw);
	else if (ro)
		syslog(LOG_WARNING, "data: /data /cache /config the phone's FFS, read-only\n");
	else if (!failed)
		syslog(LOG_WARNING, "data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes "
		        "the phone's flash\n");
	return failed;
}

#ifndef CONFIG_FW89_RAMBOOT
/* Set once /data mounted; the stock layout or one FW89 volume. */
static bool g_mounted;
/* /dev/data exists: also with an unknown layout, which only an erase may write. */
static bool g_registered;

/* A sector of FW89's disk that the flash keeps protected: the disk takes no writes. */
static bool g_held;

/* Before FW89's disk in [addr, addr + size) is written: its protected sectors are unprotected, all
 * or none. */
static int unprotect(uint32_t addr, uint32_t size) {
	unsigned cleared;
	fw89_data_hold(true);
	const unsigned held = flashmap_prepare_disk(addr, size, &cleared);
	fw89_data_hold(false);
	if (held)
		syslog(LOG_ERR, "data: the flash protects %u sectors of the disk at 0x%08lx\n", held,
		        (unsigned long)addr);
	else if (cleared)
		syslog(LOG_INFO, "data: disk at 0x%08lx cleared and verified %u DYBs\n",
		        (unsigned long)addr, cleared);
	return held ? -EACCES : 0;
}

/* What the disk loses to the apps area, before the border moves. */
static void protect_again(uint32_t addr, uint32_t size) {
	fw89_data_hold(true);
	const unsigned left = flashmap_protect_again(addr, size);
	fw89_data_hold(false);
	if (left)
		syslog(LOG_ERR, "data: %u sectors at 0x%08lx left unprotected\n", left,
		        (unsigned long)addr);
}

/* trust_blank: every block was just erased to completion here, or found so by the chip's blank
 * check (reset()), so the format need not erase them again; never for a region found erased at
 * boot, which a cut erase may have left (there the chip's blank check alone may spare an erase,
 * data_blank()). */
static int mount_single(const char *point, bool format, bool trust_blank) {
	static char base[40];
	char options[64];
	snprintf(base, sizeof(base), "layout=%s,name=%s%s",
	        fw89_board_is(FW89_PHONE_S75) ? "sgold2" : "elka",
	        g_layout == FLASHMAP_LEGACY_FFS ? "FFS" : "FFS_0", g_held ? ",ro" : "");
	snprintf(options, sizeof(options), "%s%s%s", base, format ? ",format" : "",
	        trust_blank ? ",trustblank" : "");
	int ret = nx_mount(DATA_DEV, point, "sieffs", 0, options);
	/* An FW89 drive whose format a cut stopped, or that has none yet (D125). */
	if (ret == 0 && !format && !strcmp(point, "/data"))
		storage_cut_check(DATA_DEV, point, base, !g_readonly && !g_held, flashmap_data()->blocks,
		        g_layout == FLASHMAP_ERASED);
	return ret;
}

static int mount_disk(void) {
	const struct flashmap_data *map = flashmap_data();
	g_held = unprotect(map->start, map->size) < 0;
	/* An erased region would be formatted. */
	if (g_held && g_layout == FLASHMAP_ERASED)
		return -EACCES;
	/* It takes minutes on a chip without a blank check: the UI does it, where there is one, and
	 * shows how far it is (ui_format_first()). */
	return mount_single("/data", g_layout == FLASHMAP_ERASED && !pmb887x_has_ui(), false);
}

enum fw89_storage_state fw89_storage_state(void) {
	if (g_readonly || !g_registered)
		return FW89_STORAGE_IO;
	if (g_layout == FLASHMAP_UNKNOWN)
		return FW89_STORAGE_DAMAGED;
	if (!g_mounted)
		return FW89_STORAGE_IO;
	return g_layout == FLASHMAP_STOCK ? FW89_STORAGE_STOCK : FW89_STORAGE_POOLED;
}

/* What the apps area of at least one whole read-while-write partition, which the installer needs,
 * and a data region of blocks FW89 may write leave of the borders. */
static bool border_works(uint32_t apps_start, uint32_t border) {
	const struct flashmap_data *map = flashmap_data();
	const struct hal_cfi_chip *c = flashmap_chip(border - 1);
	uint32_t start, size, end = map->start + map->size;
	return c && !hal_cfi_partition(c, border - 1, &start, &size) && start >= apps_start &&
	       !flashmap_shares_partition(border, end - border);
}

/* The chip answers a protection query only while no bank of it programs or erases. */
static uint32_t unprotected_from(uint32_t lowest) {
	uint32_t at = UINT32_MAX;
	fw89_data_hold(true);
	if (flashmap_apps_hold(true)) {
		at = flashmap_unprotected_from(lowest, memprot_flash_open, memprot_flash_close);
		flashmap_apps_hold(false);
	}
	fw89_data_hold(false);
	return at;
}

static bool drive_erasable(void) {
	const struct flashmap_data *map = flashmap_data();
	if (flashmap_shares_partition(map->start, map->size))
		return false;
	fw89_data_hold(true);
	const bool ok = !flashmap_held(map->start, map->size);
	fw89_data_hold(false);
	return ok;
}

unsigned fw89_storage_splits(struct fw89_storage_split *out, unsigned max) {
	const struct flashmap_data *map = flashmap_data();
	uint32_t at[FW89_STORAGE_SPLITS];
	struct apps_span apps;
	unsigned n = 0, count = g_readonly || !g_registered ? 0 : flashmap_borders(at, FW89_STORAGE_SPLITS);
	if (!count || !apps_area_spans(&apps, 1))
		return 0;
	bool own = g_layout == FLASHMAP_SINGLE || g_layout == FLASHMAP_LEGACY_FFS ||
	           g_layout == FLASHMAP_ERASED;
	/* Below the default only what the phone already has. */
	const uint32_t usual = fw89_board()->data_start;
	const uint32_t free_from = unprotected_from(map->start < usual ? map->start : usual);
	for (unsigned i = 0; i < count && n < max; i++) {
		if (at[i] < free_from || (at[i] < usual && at[i] != map->start) ||
		        !border_works(apps.start, at[i]))
			continue;
		bool current = own && at[i] == map->start;
		out[n++] = (struct fw89_storage_split){.border = at[i],
		        .apps = at[i] - apps.start,
		        .disk = map->start + map->size - at[i],
		        .current = current,
		        .preset = own ? current : at[i] == usual};
	}
	return n;
}

static bool may_move(uint32_t border) {
	struct fw89_storage_split s[FW89_STORAGE_SPLITS];
	unsigned n = fw89_storage_splits(s, FW89_STORAGE_SPLITS);
	for (unsigned i = 0; i < n; i++)
		if (s[i].border == border)
			return true;
	return false;
}

/* The data region from the lower one of the two borders on, every sector of it unprotected, for the
 * erase: with a smaller apps area its former end, evacuated by now, goes with the old disk. When it
 * fails, the border is where it was. */
static int take_disk(uint32_t border) {
	const struct flashmap_data *map = flashmap_data();
	const uint32_t was = map->start;
	if (border < was) {
		int ret = memprot_flash_uncache(border, was - border);
		if (!ret && flashmap_move_border(border))
			ret = -EIO;
		if (ret)
			return ret;
	}
	int ret = unprotect(map->start, map->size);
	if (ret && border < was && (flashmap_move_border(was) || memprot_flash_cache(border, was - border)))
		syslog(LOG_ERR, "data: the border is not back at 0x%08lx\n", (unsigned long)was);
	return ret;
}

/* The end of a change of the border: the new apps area is as protected as it was. */
static int set_border(uint32_t border) {
	const uint32_t was = flashmap_data()->start;
	if (border == was)
		return 0;
	if (border > was)
		protect_again(was, border - was);
	return fw89_cfi_errno(flashmap_move_border(border));
}

/* The first COUNT volumes back, after nothing was changed. */
static void mount_back(unsigned count) {
	g_mounted = true;
	for (unsigned i = 0; i < count; i++)
		if ((g_layout == FLASHMAP_STOCK ? mount_one(&fw89_board()->stock_ffs[i], NULL)
		                                : mount_disk()) < 0)
			g_mounted = false;
}

/* Settings > Storage > Erase drives (ui/port/sgold_format.c): the whole data region becomes one
 * empty FW89 volume, from BORDER on. Nothing is erased unless every volume unmounted. From the top
 * down: until the last block is gone a start after a cut of power finds the old border by it, and
 * then by what is installed below (flashmap_init()). */
static int reset(uint32_t border) {
	const struct fw89_board *b = fw89_board();
	const struct flashmap_data *map = flashmap_data();
	enum fw89_storage_state initial = fw89_storage_state();
	unsigned count = g_layout == FLASHMAP_STOCK ? b->stock_ffs_count : 1;

	if (initial == FW89_STORAGE_IO)
		return -EIO;
	if (!border)
		border = map->start;
	if (border != map->start && !may_move(border))
		return -EINVAL;
	if (!drive_erasable()) {
		syslog(LOG_ERR, "data: erase: the region shares or protects blocks, nothing erased\n");
		return -EACCES;
	}
	if (initial != FW89_STORAGE_DAMAGED) {
		for (unsigned i = 0; i < count; i++) {
			const char *point = g_layout == FLASHMAP_STOCK ? b->stock_ffs[i].mount : "/data";
			int ret = nx_umount2(point, 0);
			if (ret < 0 && ret != -EINVAL && ret != -ENOENT) {
				syslog(LOG_ERR, "data: erase: %s busy %d, nothing erased\n", point, ret);
				mount_back(i);
				return ret;
			}
		}
	}
	g_mounted = false;
	int ret = take_disk(border);
	if (ret < 0) {
		syslog(LOG_ERR, "data: erase: border 0x%08lx %d, nothing erased\n", (unsigned long)border,
		        ret);
		if (ret == -EACCES && initial != FW89_STORAGE_DAMAGED)
			mount_back(count);
		return ret == -EACCES ? ret : -EIO;
	}
	/* From here the whole region is FW89's single volume (writable()). */
	g_layout = FLASHMAP_ERASED;
	g_held = false;
	syslog(LOG_WARNING, "data: erasing %lu blocks at 0x%08lx\n", (unsigned long)map->blocks,
	        (unsigned long)map->start);
	storage_progress_begin(map->blocks, map->block >> 10);
	for (size_t i = map->blocks; i-- && ret >= 0;) {
		uint32_t started = storage_progress_ms();
		bool erase = data_blank(&g_data_mtd.mtd, (off_t)i) != 1;
		if (erase)
			ret = data_erase(&g_data_mtd.mtd, (off_t)i, 1);
		if (ret >= 0)
			storage_progress_block(started, erase);
	}
	if (ret >= 0)
		ret = set_border(border);
	if (ret < 0)
		goto fail;
	storage_progress_phase(FW89_STORAGE_PHASE_FORMAT);
	ret = mount_single(FORMAT_POINT, true, true);
	if (!ret)
		ret = nx_umount2(FORMAT_POINT, 0);
	g_layout = FLASHMAP_SINGLE;
	/* Check the new volume in an independent mount. */
	storage_progress_phase(FW89_STORAGE_PHASE_CHECK);
	if (!ret)
		ret = mount_single(FORMAT_POINT, false, false);
	if (!ret)
		ret = nx_umount2(FORMAT_POINT, 0);
	if (ret < 0)
		goto fail;
	storage_progress_end(0);
	syslog(LOG_WARNING, "data: erased, one empty volume of %lu blocks at 0x%08lx\n",
	        (unsigned long)map->blocks, (unsigned long)map->start);
	return 0;
fail:
	storage_progress_end(ret);
	syslog(LOG_ERR, "data: erase FAIL %d\n", ret);
	return -EIO;
}

/* The change between two borders as seen from the lower one, where the data region then starts. */
static struct disk_resize blocks_between(uint32_t low, uint32_t high) {
	const struct flashmap_data *map = flashmap_data();
	uint32_t start = low, size = high - low;
	const struct hal_cfi_chip *c = flashmap_chip(low);
	if (c)
		hal_cfi_partition(c, low, &start, &size);
	return (struct disk_resize){.mtd = &g_data_mtd.mtd, .block = map->block,
	        .header = fw89_board_is(FW89_PHONE_S75) ? 0 : map->block - 32,
	        .count = map->blocks, .n = (high - low) / map->block, .per = size / map->block};
}

static bool may_resize(uint32_t border) {
	return fw89_storage_state() == FW89_STORAGE_POOLED && border != flashmap_data()->start &&
	       may_move(border);
}

int fw89_storage_pack(uint32_t border) {
	const struct flashmap_data *map = flashmap_data();
	if (!may_resize(border))
		return -EINVAL;
	if (border < map->start)
		return 0;
	struct disk_resize d = blocks_between(map->start, border);
	return storage_pack(&d, "/data");
}

static int resize(uint32_t border) {
	const struct flashmap_data *map = flashmap_data();
	uint32_t was = map->start;
	if (!may_resize(border))
		return -EINVAL;
	if (!drive_erasable())
		return -EACCES;
	int ret = nx_umount2("/data", 0);
	if (ret < 0) {
		syslog(LOG_ERR, "data: resize: /data busy %d, nothing changed\n", ret);
		return -EBUSY;
	}
	g_mounted = false;
	if (border > was) {
		struct disk_resize d = blocks_between(was, border);
		ret = disk_shrink(&d);
		if (ret == -ENOSPC) {
			g_mounted = mount_single("/data", false, false) >= 0;
			return ret;
		}
	} else {
		ret = take_disk(border);
		if (ret == -EACCES) {
			mount_back(1);
			return ret;
		}
		if (!ret) {
			struct disk_resize d = blocks_between(border, was);
			ret = disk_grow(&d);
		}
	}
	if (!ret)
		ret = set_border(border);
	storage_progress_phase(FW89_STORAGE_PHASE_CHECK);
	if (!ret)
		ret = mount_single(FORMAT_POINT, false, false);
	if (!ret) {
		if (refuses_writes(FORMAT_POINT))
			ret = -EROFS;
		int err = nx_umount2(FORMAT_POINT, 0);
		ret = ret ? ret : err;
	}
	storage_progress_end(ret);
	syslog(ret ? LOG_ERR : LOG_WARNING, "data: resized from 0x%08lx to 0x%08lx, %lu blocks: %d\n",
	        (unsigned long)was, (unsigned long)border, (unsigned long)map->blocks, ret);
	return ret ? -EIO : 0;
}

static mutex_t g_reset_lock = NXMUTEX_INITIALIZER;

int fw89_storage_reset(uint32_t border) {
	int ret = nxmutex_trylock(&g_reset_lock);
	if (ret < 0)
		return ret;
	ret = reset(border);
	nxmutex_unlock(&g_reset_lock);
	return ret;
}

int fw89_storage_resize(uint32_t border) {
	int ret = nxmutex_trylock(&g_reset_lock);
	if (ret < 0)
		return ret;
	ret = resize(border);
	nxmutex_unlock(&g_reset_lock);
	return ret;
}

/* Before the apps area is made read-only code. */
static void finish_release(void) {
	uint32_t border = flashmap_data()->start, low = FW89_FLASH_APPS_MIN;
	if (border == low || flashmap_move_border(low))
		return;
	struct disk_resize d = blocks_between(low, border);
	const unsigned blocks = d.n;
	/* The partitions with a mark alone: the others are the apps area's, and stay protected. */
	for (d.first = 0, d.n = d.per; d.first < blocks; d.first += d.per) {
		const uint32_t at = low + d.first * d.block, size = d.per * d.block;
		bool marked = false;
		for (uint32_t a = at; a < at + size; a += d.block)
			marked |= disk_released((const uint8_t *)(uintptr_t)a, d.header);
		if (!marked || unprotect(at, size))
			continue;
		g_layout = FLASHMAP_ERASED; /* writable() */
		disk_finish_release(&d);
		g_layout = FLASHMAP_UNKNOWN;
		protect_again(at, size);
	}
	if (flashmap_move_border(border))
		syslog(LOG_ERR, "data: the border is not back at 0x%08lx\n", (unsigned long)border);
}
#endif

#ifndef CONFIG_FW89_RAMBOOT
/* What lies below this phone's border is the apps area's: code. */
static void cache_apps(void) {
	uint32_t start = FW89_FLASH_APPS_MIN, end = flashmap_data()->start;
	int ret = end > start ? memprot_flash_cache(start, end - start) : 0;
	syslog(ret ? LOG_ERR : LOG_INFO, "data: apps area up to 0x%08lx, cached %d\n",
	        (unsigned long)end, ret);
}
#endif

static int data_mount(void) {
#ifdef CONFIG_FS_TMPFS
	if (nx_mount(NULL, "/tmp", "tmpfs", 0, NULL) < 0)
		syslog(LOG_ERR, "data: FAIL mount /tmp\n");
#endif
	struct mtd_dev_s *mtd = data_mtd();

	if (!mtd)
		return -ENODEV;
#ifndef CONFIG_FW89_RAMBOOT
	finish_release();
	cache_apps();
	g_layout = flashmap_identify();
#endif
	int ret = register_mtddriver(DATA_DEV, mtd, 0755, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL register %d\n", ret);
		return ret;
	}
#ifdef CONFIG_FW89_RAMBOOT
	return mount_stock();
#else
	g_registered = true;
	if (g_layout == FLASHMAP_UNKNOWN) {
		const struct flashmap_verdict *v = flashmap_identify_verdict();
		syslog(LOG_ERR, "data: unknown or damaged layout, no writes\n");
		if (v->volume)
			syslog(LOG_ERR, "data: not stock: %s at 0x%08lx (%s): \"%s\" state %08lx\n",
			        v->check, (unsigned long)v->addr, v->volume, v->name,
			        (unsigned long)v->state);
		else if (v->check)
			syslog(LOG_ERR, "data: not stock: %s\n", v->check);
		syslog(LOG_ERR, "data: not FW89's: %lu FFS_0 and %lu FFS labels of %lu blocks; not blank "
		        "at 0x%08lx\n", (unsigned long)v->single, (unsigned long)v->legacy,
		        (unsigned long)v->blocks, (unsigned long)v->not_blank);
		return -EINVAL;
	}
	if (g_layout == FLASHMAP_STOCK) {
		ret = mount_stock();
		g_mounted = ret == 0;
		return ret;
	}
	const struct flashmap_data *map = flashmap_data();
	ret = mount_disk();
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount sieffs %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "data: /data sieffs, %lu blocks of %lu KiB at 0x%08lx\n",
	        (unsigned long)map->blocks, (unsigned long)(map->block >> 10),
	        (unsigned long)map->start);
	g_mounted = true;
	return OK;
#endif
}

static bool g_failed;

int fw89_data_mount(void) {
	int ret = data_mount();
	g_failed = ret < 0;
	return ret;
}

bool fw89_storage_failed(void) {
	return g_failed;
}

bool fw89_storage_readonly(void) {
	return refuses_writes("/data");
}
