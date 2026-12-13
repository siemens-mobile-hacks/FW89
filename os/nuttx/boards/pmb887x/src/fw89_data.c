/* SPDX-License-Identifier: MIT */
/*
 * /data: the phones' own file system, sieffs (doc/decisions.md D67, D68), on a NuttX MTD device
 * over the flash map's data region (doc/architecture.md section 6, "Storage"). The MTD's program
 * unit is DATA_PROG bytes and its erase block the board's flash block (256 KiB on the EL71 and
 * S68, 128 KiB on the S75), through platform/flashmap.
 *
 * Installed images recognize either the stock runs below or a single FW89 volume.
 * Only an entirely erased region may be formatted automatically.
 *
 * A RAM-boot image (CONFIG_FW89_RAMBOOT) mounts the phone's own partitions where the stock
 * firmware keeps them, read-write on the phone's flash (D38 amended 2026-12-11): the board file's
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
 *   data: FAIL <step> <error>
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/mtd/mtd.h>
#include <nuttx/mutex.h>

#include <board.h>
#include <hal/cfi.h>
#include <platform/flashmap.h>

#include "fw89_data.h"

#define DATA_DEV "/dev/data"
#define DATA_PROG 16u

struct data_mtd {
	struct mtd_dev_s mtd;
	mutex_t lock;
};

static struct data_mtd g_data_mtd;
#ifndef CONFIG_FW89_RAMBOOT
static enum flashmap_layout g_layout;
#endif
/* The flash isn't one FW89 can write. The volumes mount read-only. */
static bool g_readonly;

static int to_errno(int err) {
	switch (err) {
		case 0:
			return 0;
		case HAL_CFI_ERR_PARAM:
			return -EINVAL;
		case HAL_CFI_ERR_LOCKED:
		case HAL_CFI_ERR_REFUSED:
			return -EACCES;
		case HAL_CFI_ERR_TIMEOUT:
			return -ETIMEDOUT;
		default:
			return -EIO;
	}
}

/* Deny bulk access to the gaps and tail outside the stock partition table. */
static bool writable(uint32_t off, size_t len) {
#ifndef CONFIG_FW89_RAMBOOT
	if (g_layout == FLASHMAP_UNKNOWN)
		return false;
	if (g_layout == FLASHMAP_STOCK) {
		const struct fw89_board *b = fw89_board();
		for (unsigned i = 0; i < b->stock_ffs_count; i++) {
			const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
			uint32_t start = v->start - b->data_start;
			if (off >= start && len <= v->size && off - start <= v->size - len)
				return true;
		}
		return false;
	}
#endif
	return !g_readonly;
}

static int data_erase(struct mtd_dev_s *dev, off_t startblock, size_t nblocks) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();
	int err = 0;

	if (startblock < 0 || startblock > (off_t)map->blocks || nblocks > map->blocks - startblock)
		return -EINVAL;
	if (!writable(startblock * map->block, nblocks * map->block))
		return -EROFS;
	nxmutex_lock(&d->lock);
	for (size_t i = 0; i < nblocks && !err; i++)
		err = flashmap_erase((uint32_t)(startblock + i) * map->block);
	nxmutex_unlock(&d->lock);
	if (err)
		syslog(LOG_ERR, "data: erase of block %ld: %s\n", (long)startblock, hal_cfi_strerror(err));
	return err ? to_errno(err) : (int)nblocks;
}

static ssize_t data_bread(struct mtd_dev_s *dev, off_t startblock, size_t nblocks, uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;

	nxmutex_lock(&d->lock);
	int err = flashmap_read((uint32_t)startblock * DATA_PROG, buf, nblocks * DATA_PROG);
	nxmutex_unlock(&d->lock);
	return err ? to_errno(err) : (ssize_t)nblocks;
}

static ssize_t data_bwrite(
        struct mtd_dev_s *dev, off_t startblock, size_t nblocks, const uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();
	uint32_t off = (uint32_t)startblock * DATA_PROG;
	size_t len = nblocks * DATA_PROG;
	int err = 0;

	size_t units = map->size / DATA_PROG;
	if (startblock < 0 || startblock > (off_t)units || nblocks > units - startblock)
		return -EINVAL;
	if (!writable(off, len))
		return -EROFS;
	nxmutex_lock(&d->lock);
	while (len && !err) {
		uint32_t room = map->block - off % map->block;
		uint32_t n = len < room ? (uint32_t)len : room;
		err = flashmap_program(off, buf, n);
		off += n;
		buf += n;
		len -= n;
	}
	nxmutex_unlock(&d->lock);
	if (err)
		syslog(LOG_ERR, "data: program at 0x%lx: %s\n", (unsigned long)off, hal_cfi_strerror(err));
	return err ? to_errno(err) : (ssize_t)nblocks;
}

static ssize_t data_read(struct mtd_dev_s *dev, off_t offset, size_t nbytes, uint8_t *buf) {
	struct data_mtd *d = (struct data_mtd *)dev;

	nxmutex_lock(&d->lock);
	int err = flashmap_read((uint32_t)offset, buf, nbytes);
	nxmutex_unlock(&d->lock);
	return err ? to_errno(err) : (ssize_t)nbytes;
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
static int mount_stock(void) {
	int failed = 0;

	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &fw89_board()->stock_ffs[i];
		const char *shared = g_readonly ? NULL : flashmap_shares_partition(v->start, v->size);
		unsigned protected = g_readonly ? 0 : flashmap_protected(v->start, v->size);
		char options[160];
		int n;

		if (shared)
			syslog(LOG_ERR, "data: %s shares a flash partition with %s: read-only\n", v->name,
			        shared);
		if (protected)
			syslog(LOG_ERR, "data: %s has %u sectors the flash protects: read-only\n", v->name,
			        protected);
		n = snprintf(options, sizeof(options),
		        "layout=%s,name=%s,base=0x%lx,blocks=%lu,ids=0x%lx,chunk=%u",
		        v->sgold2 ? "sgold2" : "elka", v->name,
		        (unsigned long)(v->start - fw89_board()->data_start),
		        (unsigned long)(v->size / fw89_board()->flash_block), (unsigned long)v->ids, v->chunk);
		if (v->records)
			n += snprintf(options + n, sizeof(options) - n, ",records=%u", v->records);
		if (v->first)
			n += snprintf(options + n, sizeof(options) - n, ",first=%u", v->first);
		if (shared || protected || g_readonly)
			snprintf(options + n, sizeof(options) - n, ",ro");
		int ret = nx_mount(DATA_DEV, v->mount, "sieffs", 0, options);
		if (ret < 0) {
			syslog(LOG_ERR, "data: FAIL mount %s as %s %d\n", v->name, v->mount, ret);
			if (!strcmp(v->mount, "/data"))
				failed = ret;
		}
	}
	if (!failed && g_readonly)
		syslog(LOG_WARNING, "data: /data /cache /config the phone's FFS, read-only\n");
	else if (!failed)
		syslog(LOG_WARNING, "data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes "
		        "the phone's flash\n");
	return failed;
}

int fw89_data_mount(void) {
#ifdef CONFIG_FS_TMPFS
	if (nx_mount(NULL, "/tmp", "tmpfs", 0, NULL) < 0)
		syslog(LOG_ERR, "data: FAIL mount /tmp\n");
#endif
	struct mtd_dev_s *mtd = data_mtd();

	if (!mtd)
		return -ENODEV;
#ifndef CONFIG_FW89_RAMBOOT
	g_layout = flashmap_identify();
	if (g_layout == FLASHMAP_UNKNOWN) {
		syslog(LOG_ERR, "data: unknown or damaged layout, no writes\n");
		return -EINVAL;
	}
#endif
	int ret = register_mtddriver(DATA_DEV, mtd, 0755, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL register %d\n", ret);
		return ret;
	}
#ifdef CONFIG_FW89_RAMBOOT
	return mount_stock();
#else
	if (g_layout == FLASHMAP_STOCK)
		return mount_stock();
	const struct flashmap_data *map = flashmap_data();
	char options[48];
	snprintf(options, sizeof(options), "layout=%s,name=%s%s",
	        fw89_board_is(FW89_PHONE_S75) ? "sgold2" : "elka",
	        g_layout == FLASHMAP_LEGACY_FFS ? "FFS" : "FFS_0",
	        g_layout == FLASHMAP_ERASED ? ",format" : "");
	ret = nx_mount(DATA_DEV, "/data", "sieffs", 0, options);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount sieffs %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "data: /data sieffs, %lu blocks of %lu KiB at 0x%08lx\n",
	        (unsigned long)map->blocks, (unsigned long)(map->block >> 10),
	        (unsigned long)map->start);
	return OK;
#endif
}
