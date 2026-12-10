/* SPDX-License-Identifier: MIT */
/*
 * /data: a NuttX MTD device over the flash map's data region (platform/flashmap, which is the
 * partition: it hands out nothing else), with littlefs mounted on it (doc/architecture.md
 * section 6, "Storage"), or, with --data-fs sieffs, the phone's own file system (doc/decisions.md
 * D57): one volume "FFS_0" over the whole region in the phone's layout, formatted when the region
 * holds no volume, or with --data-stock the phone's own three partitions where they are (/data,
 * /cache from FFS_1 and /config from FFS_2), never formatted. A mount of littlefs that fails formats the region and mounts
 * again.
 *
 * The MTD's program unit is DATA_PROG bytes and its erase block the board's flash block
 * (256 KiB on the EL71, 128 KiB on the S75). littlefs's read, program and cache sizes follow
 * from the CONFIG_FS_LITTLEFS_*_FACTOR options (configs/common/fw89.defconfig); tools/mklfs
 * uses the same values.
 *
 * RAM-boot images (CONFIG_FW89_RAMBOOT) never touch the flash: /data is littlefs on a NuttX RAM
 * MTD of CONFIG_FW89_RAMBOOT_DATA_SIZE bytes from the heap, formatted at every start
 * (configs/common/ram.defconfig).
 *
 * Console lines:
 *   data: /data littlefs, <n> blocks of <k> KiB at 0x<addr>
 *   data: /data sieffs, <n> blocks of <k> KiB at 0x<addr>
 *   data: /data littlefs in RAM, <n> KiB
 *   data: mount failed (<errno>), formatting
 *   data: FAIL <step> <error>
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/kmalloc.h>
#include <nuttx/mtd/mtd.h>
#include <nuttx/mutex.h>

#include "fw89_data.h"

#define DATA_DEV "/dev/data"

#ifdef CONFIG_FW89_RAMBOOT
int fw89_data_mount(void) {
	uint8_t *ram = kmm_malloc(CONFIG_FW89_RAMBOOT_DATA_SIZE);
	struct mtd_dev_s *mtd = ram ? rammtd_initialize(ram, CONFIG_FW89_RAMBOOT_DATA_SIZE) : NULL;

	if (!mtd) {
		syslog(LOG_ERR, "data: FAIL ram %d\n", -ENOMEM);
		kmm_free(ram);
		return -ENOMEM;
	}
	int ret = register_mtddriver(DATA_DEV, mtd, 0755, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL register %d\n", ret);
		return ret;
	}
	ret = nx_mount(DATA_DEV, "/data", "littlefs", 0, "forceformat");
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "data: /data littlefs in RAM, %u KiB\n",
	        (unsigned int)(CONFIG_FW89_RAMBOOT_DATA_SIZE >> 10));
	return OK;
}
#else
#include <hal/cfi.h>
#include <platform/flashmap.h>

#define DATA_PROG 16u

struct data_mtd {
	struct mtd_dev_s mtd;
	mutex_t lock;
};

static struct data_mtd g_data_mtd;

static int to_errno(int err) {
	switch (err) {
		case 0:
			return 0;
		case HAL_CFI_ERR_PARAM:
			return -EINVAL;
		case HAL_CFI_ERR_LOCKED:
			return -EACCES;
		case HAL_CFI_ERR_TIMEOUT:
			return -ETIMEDOUT;
		default:
			return -EIO;
	}
}

static int data_erase(struct mtd_dev_s *dev, off_t startblock, size_t nblocks) {
	struct data_mtd *d = (struct data_mtd *)dev;
	const struct flashmap_data *map = flashmap_data();
	int err = 0;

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
		case MTDIOC_BULKERASE: {
			int ret = data_erase(dev, 0, map->blocks);
			return ret < 0 ? ret : OK;
		}
		case MTDIOC_ERASESTATE:
			*(uint8_t *)arg = 0xFF;
			return OK;
		default:
			return -ENOTTY;
	}
}

int fw89_data_mount(void) {
	int err = flashmap_init();

	if (err) {
		syslog(LOG_ERR, "data: FAIL probe %s\n", hal_cfi_strerror(err));
		return to_errno(err);
	}
	const struct flashmap_data *map = flashmap_data();
	struct data_mtd *d = &g_data_mtd;

	nxmutex_init(&d->lock);
	d->mtd.erase = data_erase;
	d->mtd.bread = data_bread;
	d->mtd.bwrite = data_bwrite;
	d->mtd.read = data_read;
	d->mtd.ioctl = data_ioctl;
	d->mtd.name = "data";
	int ret = register_mtddriver(DATA_DEV, &d->mtd, 0755, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL register %d\n", ret);
		return ret;
	}
#ifdef CONFIG_FS_SIEFFS
#ifdef CONFIG_FW89_DATA_SIEFFS_STOCK
	/* The stock firmware's partitions where the phone keeps them, as runs of the data region's
	 * blocks (doc/hw/nor-flash.md, "The stock file system"). Nothing is formatted: what is not
	 * there mounts empty and read only, so that a flash without them is left alone. The S75's
	 * FFS_0 is its two runs as one from 0xA1C00000; its table lists 0xA2000000 first (first=32),
	 * which orders the mount's scan as the firmware's (sieffs stock-ffs.md, W4). ids= is what each
	 * volume's index holds in the phone's drive table (F14): a record past it stops the phone. */
	const struct { const char *at, *name, *options; } vols[] = {
#ifdef CONFIG_FW89_BOARD_EL71
		{ "/data", "FFS_0", "layout=elka,name=FFS_0,base=0x1040000,blocks=71,ids=0xC400" },
		{ "/cache", "FFS_1", "layout=elka,name=FFS_1,base=0x2200000,blocks=20,ids=0x3000" },
		{ "/config", "FFS_2", "layout=elka,name=FFS_2,base=0x840000,blocks=32,ids=0x2000" },
#else
		{ "/data", "FFS_0", "layout=sgold2,name=FFS_0,base=0x400000,blocks=222,first=32,ids=0xFFFA" },
		{ "/cache", "FFS_1", "layout=sgold2,name=FFS_1,base=0x1FC0000,blocks=16,ids=0xC00" },
		{ "/config", "FFS_2", "layout=sgold2,name=FFS_2,base=0x21C0000,blocks=46,ids=0x1800" },
#endif
	};
	int failed = 0;
	for (size_t i = 0; i < sizeof(vols) / sizeof(vols[0]); i++) {
		ret = nx_mount(DATA_DEV, vols[i].at, "sieffs", 0, vols[i].options);
		if (ret < 0) {
			syslog(LOG_ERR, "data: FAIL mount %s as %s %d\n", vols[i].name, vols[i].at, ret);
			if (i == 0)
				failed = ret;
		}
	}
	return failed;
#else
	/* One volume over the whole region, in the phone's layout; a region without a volume is
	 * formatted (os/nuttx/patches/0005-sieffs.patch lists the options). */
	ret = nx_mount(DATA_DEV, "/data", "sieffs", 0,
#ifdef CONFIG_FW89_BOARD_EL71
	               "layout=elka,format");
#else
	               "layout=sgold2,format");
#endif
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount sieffs %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "data: /data sieffs, %lu blocks of %lu KiB at 0x%08lx\n",
	        (unsigned long)map->blocks, (unsigned long)(map->block >> 10),
	        (unsigned long)map->start);
#endif
#else
	ret = nx_mount(DATA_DEV, "/data", "littlefs", 0, NULL);
	if (ret < 0) {
		syslog(LOG_WARNING, "data: mount failed (%d), formatting\n", ret);
		ret = nx_mount(DATA_DEV, "/data", "littlefs", 0, "forceformat");
	}
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL mount %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "data: /data littlefs, %lu blocks of %lu KiB at 0x%08lx\n",
	        (unsigned long)map->blocks, (unsigned long)(map->block >> 10),
	        (unsigned long)map->start);
#endif
	return OK;
}
#endif /* CONFIG_FW89_RAMBOOT */
