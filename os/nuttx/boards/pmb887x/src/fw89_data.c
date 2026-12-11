/* SPDX-License-Identifier: MIT */
/*
 * /data: the phones' own file system, sieffs (doc/decisions.md D67, D68), on a NuttX MTD device
 * over the flash map's data region (doc/architecture.md section 6, "Storage").
 *
 * A flash image mounts one volume, "FFS_0", over the whole region in the board's layout (ELKA on
 * the EL71 and S68, SGOLD2 on the S75), formatted when the region holds no volume. The MTD's program
 * unit is DATA_PROG bytes and its erase block the board's flash block (256 KiB on the EL71,
 * 128 KiB on the S75), through platform/flashmap.
 *
 * A RAM-boot image (CONFIG_FW89_RAMBOOT) never writes the flash (D38) and sends it no command:
 * its MTD reads the region where the flash is mapped, and an erase block it changes is copied
 * into RAM first and changed there. A copy is taken from the heap when its block first changes,
 * while the heap keeps CONFIG_FW89_RAMBOOT_DATA_KEEP free beside it, so what no copy uses stays
 * free for the rest of FW89 and a MIDlet's heap; past that it is one of the
 * CONFIG_FW89_RAMBOOT_DATA_RESERVE set aside at mount, for a running MIDlet's saves. Past those
 * a program or erase fails with ENOSPC, which sieffs reports to the writer as ENOMEM
 * (fw89/fs.h). Mounted
 * on it are the phone's own three partitions, where the stock firmware keeps them: /data is
 * FFS_0, /cache FFS_1 and /config FFS_2. Nothing is formatted; a partition that is not there
 * mounts empty and read only. The changes last until the next start.
 *
 * Console lines:
 *   data: /data sieffs, <n> blocks of <k> KiB at 0x<addr>
 *   data: /data /cache /config the phone's FFS, up to <k> KiB of RAM for changes
 *   data: RAM for changes full (<n> blocks), block <b> refused
 *   data: FAIL <step> <error>
 */
#include <nuttx/config.h>

#include <errno.h>
#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/kmalloc.h>
#include <nuttx/mtd/mtd.h>
#include <nuttx/mutex.h>

#include "fw89_data.h"

#define DATA_DEV "/dev/data"
#define DATA_PROG 16u

#ifdef CONFIG_FW89_RAMBOOT
#include <board.h>

#define COW_BLOCKS (FW89_FLASH_DATA_SIZE / FW89_FLASH_BLOCK)
/* What a new file may still take, for statfs's f_bavail: SIEFFS_MTDIOC_ROOM of
 * os/nuttx/patches/0005-sieffs.patch. A file costs more copies than its size (an EL71's 3.4 MiB
 * file took more than 4 MiB on the stock volume), so three quarters of the copies still to be
 * had: an estimate, a nearly full volume costs far more. */
#define COW_MTDIOC_ROOM _MTDIOC(0x00f0)

struct cow_mtd {
	struct mtd_dev_s mtd;
	mutex_t lock;
	uint16_t used, spares;
	uint8_t *copy[COW_BLOCKS]; /* NULL: the flash's own */
	uint8_t *spare[CONFIG_FW89_RAMBOOT_DATA_RESERVE / FW89_FLASH_BLOCK + 1];
};

static struct cow_mtd g_cow;

static const uint8_t *cow_flash(uint32_t off) {
	return (const uint8_t *)(uintptr_t)(FW89_FLASH_DATA_START + off);
}

/* The heap a new copy may take: its largest free block less what it must keep free. */
static size_t cow_room(void) {
	struct mallinfo mi = kmm_mallinfo();
	return (size_t)mi.mxordblk > CONFIG_FW89_RAMBOOT_DATA_KEEP
	        ? (size_t)mi.mxordblk - CONFIG_FW89_RAMBOOT_DATA_KEEP
	        : 0;
}

/* The RAM copy of erase block BLOCK, made on first use: the flash's bytes, or erased. */
static uint8_t *cow_block(struct cow_mtd *c, uint32_t block, bool copy) {
	if (c->copy[block])
		return c->copy[block];
	uint8_t *b = cow_room() >= FW89_FLASH_BLOCK ? kmm_malloc(FW89_FLASH_BLOCK) : NULL;
	if (!b && c->spares)
		b = c->spare[--c->spares];
	if (!b) {
		syslog(LOG_WARNING, "data: RAM for changes full (%u blocks), block %lu refused\n",
		        (unsigned int)c->used, (unsigned long)block);
		return NULL;
	}
	c->copy[block] = b;
	c->used++;
	if (copy)
		memcpy(b, cow_flash(block * FW89_FLASH_BLOCK), FW89_FLASH_BLOCK);
	else
		memset(b, 0xFF, FW89_FLASH_BLOCK);
	return b;
}

static ssize_t cow_read(struct mtd_dev_s *dev, off_t offset, size_t nbytes, uint8_t *buf) {
	struct cow_mtd *c = (struct cow_mtd *)dev;
	uint32_t off = (uint32_t)offset;
	size_t left = nbytes;

	if (offset < 0 || nbytes > FW89_FLASH_DATA_SIZE || off > FW89_FLASH_DATA_SIZE - nbytes)
		return -EINVAL;
	nxmutex_lock(&c->lock);
	while (left) {
		uint32_t block = off / FW89_FLASH_BLOCK, in = off % FW89_FLASH_BLOCK;
		size_t n = FW89_FLASH_BLOCK - in < left ? FW89_FLASH_BLOCK - in : left;
		const uint8_t *src = c->copy[block] ? c->copy[block] + in : cow_flash(off);
		memcpy(buf, src, n);
		buf += n;
		off += n;
		left -= n;
	}
	nxmutex_unlock(&c->lock);
	return (ssize_t)nbytes;
}

static ssize_t cow_bread(struct mtd_dev_s *dev, off_t startblock, size_t nblocks, uint8_t *buf) {
	ssize_t ret = cow_read(dev, startblock * DATA_PROG, nblocks * DATA_PROG, buf);
	return ret < 0 ? ret : (ssize_t)nblocks;
}

/* A program clears bits only, as the NOR's does. */
static ssize_t cow_bwrite(
        struct mtd_dev_s *dev, off_t startblock, size_t nblocks, const uint8_t *buf) {
	struct cow_mtd *c = (struct cow_mtd *)dev;
	uint32_t off = (uint32_t)startblock * DATA_PROG;
	size_t left = nblocks * DATA_PROG;
	ssize_t ret = (ssize_t)nblocks;

	if (startblock < 0 || left > FW89_FLASH_DATA_SIZE || off > FW89_FLASH_DATA_SIZE - left)
		return -EINVAL;
	nxmutex_lock(&c->lock);
	while (left) {
		uint32_t block = off / FW89_FLASH_BLOCK, in = off % FW89_FLASH_BLOCK;
		size_t n = FW89_FLASH_BLOCK - in < left ? FW89_FLASH_BLOCK - in : left;
		uint8_t *dst = cow_block(c, block, true);
		if (!dst) {
			ret = -ENOSPC;
			break;
		}
		for (size_t i = 0; i < n; i++)
			dst[in + i] &= buf[i];
		buf += n;
		off += n;
		left -= n;
	}
	nxmutex_unlock(&c->lock);
	return ret;
}

static int cow_erase(struct mtd_dev_s *dev, off_t startblock, size_t nblocks) {
	struct cow_mtd *c = (struct cow_mtd *)dev;
	int ret = (int)nblocks;

	if (startblock < 0 || nblocks > COW_BLOCKS || (size_t)startblock > COW_BLOCKS - nblocks)
		return -EINVAL;
	nxmutex_lock(&c->lock);
	for (size_t i = 0; i < nblocks; i++) {
		uint8_t *b = cow_block(c, (uint32_t)(startblock + i), false);
		if (!b) {
			ret = -ENOSPC;
			break;
		}
		memset(b, 0xFF, FW89_FLASH_BLOCK);
	}
	nxmutex_unlock(&c->lock);
	return ret;
}

static int cow_ioctl(struct mtd_dev_s *dev, int cmd, unsigned long arg) {
	switch (cmd) {
		case MTDIOC_GEOMETRY: {
			struct mtd_geometry_s *geo = (struct mtd_geometry_s *)arg;
			if (!geo)
				return -EINVAL;
			memset(geo, 0, sizeof(*geo));
			geo->blocksize = DATA_PROG;
			geo->erasesize = FW89_FLASH_BLOCK;
			geo->neraseblocks = COW_BLOCKS;
			strlcpy(geo->model, "fw89-data-ram", sizeof(geo->model));
			return OK;
		}
		case MTDIOC_ERASESTATE:
			*(uint8_t *)arg = 0xFF;
			return OK;
		case COW_MTDIOC_ROOM: {
			struct cow_mtd *c = (struct cow_mtd *)dev;
			nxmutex_lock(&c->lock);
			*(uint32_t *)arg =
			        (uint32_t)(cow_room() / FW89_FLASH_BLOCK + c->spares) * FW89_FLASH_BLOCK / 4 * 3;
			nxmutex_unlock(&c->lock);
			return OK;
		}
		default:
			return -ENOTTY;
	}
}

static struct mtd_dev_s *data_mtd(void) {
	struct cow_mtd *c = &g_cow;

	while (c->spares < CONFIG_FW89_RAMBOOT_DATA_RESERVE / FW89_FLASH_BLOCK) {
		uint8_t *b = kmm_malloc(FW89_FLASH_BLOCK);
		if (!b) {
			syslog(LOG_ERR, "data: FAIL ram %d\n", -ENOMEM);
			return NULL;
		}
		c->spare[c->spares++] = b;
	}
	nxmutex_init(&c->lock);
	c->mtd.erase = cow_erase;
	c->mtd.bread = cow_bread;
	c->mtd.bwrite = cow_bwrite;
	c->mtd.read = cow_read;
	c->mtd.ioctl = cow_ioctl;
	c->mtd.name = "data";
	return &c->mtd;
}
#else
#include <hal/cfi.h>
#include <platform/flashmap.h>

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

static struct mtd_dev_s *data_mtd(void) {
	int err = flashmap_init();

	if (err) {
		syslog(LOG_ERR, "data: FAIL probe %s\n", hal_cfi_strerror(err));
		return NULL;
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
#endif /* CONFIG_FW89_RAMBOOT */

int fw89_data_mount(void) {
	struct mtd_dev_s *mtd = data_mtd();

	if (!mtd)
		return -ENODEV;
	int ret = register_mtddriver(DATA_DEV, mtd, 0755, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "data: FAIL register %d\n", ret);
		return ret;
	}
#ifdef CONFIG_FW89_RAMBOOT
	/* The stock firmware's partitions where the phone keeps them, as runs of the data region's
	 * blocks (doc/hw/nor-flash.md, "The stock file system"). The S75's FFS_0 is its two runs as
	 * one from 0xA1C00000; its table lists 0xA2000000 first (first=32), which orders the mount's
	 * scan as the firmware's (sieffs stock-ffs.md, W4). ids= is what each volume's index holds in
	 * the phone's drive table (F14): a record past it stops the phone. The EL71's FFS_0 holds
	 * 11,042 records of the stock firmware (EL71v45) and writes files in 1 KiB records: with
	 * data.defconfig's 128 slots a block its index holds 12,288 and filled up after 1.2 MB of
	 * new files. 256 a block: 32,768 slots (256 KiB of RAM), room for its 6 MB free. FFS_2 cuts
	 * files in 4096-byte pieces on all three phones, FFS_0 and FFS_1 in data.defconfig's 2048: a
	 * volume of larger pieces than chunk= does not mount (sieffs 455ba90). */
	static const struct {
		const char *at, *name, *options;
	} vols[] = {
#ifdef CONFIG_FW89_BOARD_EL71
		{"/data", "FFS_0", "layout=elka,name=FFS_0,base=0x1040000,blocks=71,ids=0xC400,records=256"},
		{"/cache", "FFS_1", "layout=elka,name=FFS_1,base=0x2200000,blocks=20,ids=0x3000"},
		{"/config", "FFS_2", "layout=elka,name=FFS_2,base=0x840000,blocks=32,ids=0x2000,chunk=4096"},
#elif defined(CONFIG_FW89_BOARD_S68)
		/* ELKA volumes with the S75's drive table (doc/hw/board-s68.md fact 3); FFS_0 holds
		 * 12,094 stock records (S68v52), so 256 slots a block as on the EL71. */
		{"/data", "FFS_0", "layout=elka,name=FFS_0,base=0x9C0000,blocks=107,ids=0xFFFA,records=256"},
		{"/cache", "FFS_1", "layout=elka,name=FFS_1,base=0x2480000,blocks=10,ids=0xC00"},
		{"/config", "FFS_2", "layout=elka,name=FFS_2,base=0x400000,blocks=23,ids=0x1800,chunk=4096"},
#else
		{"/data", "FFS_0", "layout=sgold2,name=FFS_0,base=0x400000,blocks=222,first=32,ids=0xFFFA"},
		{"/cache", "FFS_1", "layout=sgold2,name=FFS_1,base=0x1FC0000,blocks=16,ids=0xC00"},
		{"/config", "FFS_2", "layout=sgold2,name=FFS_2,base=0x21C0000,blocks=46,ids=0x1800,chunk=4096"},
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
	if (!failed)
		syslog(LOG_INFO, "data: /data /cache /config the phone's FFS, up to %u KiB of RAM for changes\n",
		        (unsigned int)((cow_room() + (g_cow.used + g_cow.spares) * FW89_FLASH_BLOCK) >> 10));
	return failed;
#else
	/* One volume over the whole region, in the phone's layout; a region without a volume is
	 * formatted (os/nuttx/patches/0005-sieffs.patch lists the options). */
	const struct flashmap_data *map = flashmap_data();
	ret = nx_mount(DATA_DEV, "/data", "sieffs", 0,
#if defined(CONFIG_FW89_BOARD_EL71) || defined(CONFIG_FW89_BOARD_S68)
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
	return OK;
#endif
}
