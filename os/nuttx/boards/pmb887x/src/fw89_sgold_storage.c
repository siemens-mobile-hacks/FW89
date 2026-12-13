/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>

#include <stddef.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>

#include "fw89_sgold_storage.h"

#ifdef CONFIG_FS_SIEFFS
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/mount.h>

#include <nuttx/mtd/mtd.h>

#include <board.h>

/* The Cingular S66 table and the two runs making up FFS are documented in
 * doc/hw/sgold-ffs.md. Read through fixed addresses, never a pointer from flash. */
#define SECTOR 0x20000u
#define UNIT 16u
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
#include <hal/cfi.h>
#include <nuttx/mutex.h>

#define STOCK_WRITE
#define STOCK(name) "layout=sgold,chunk=1024,records=256,name=" name
#define TARGET(ro, rw) rw
#define STOCK_FLAGS 0
#else
#define STOCK(name) "layout=sgold,ro,chunk=1024,records=256,name=" name
#define TARGET(ro, rw) ro
#define STOCK_FLAGS MS_RDONLY
#endif

struct stock {
	struct mtd_dev_s mtd;
	uintptr_t entry, pairs, label, start;
	unsigned count;
	const char *name, *device, *mount, *options;
};

static struct stock volumes[] = {
	{{0}, 0xa083a864, 0xa083a468, 0xa083a99f, 0xa04e0000, 89,
	 "FFS", "/dev/stock", TARGET("/stock", "/data"), STOCK("FFS")},
	{{0}, 0xa083a890, 0xa083a730, 0xa083a9a3, 0xa0260000, 4,
	 "FFS_B", "/dev/stock-cache", TARGET("/stock-cache", "/cache"), STOCK("FFS_B")},
	{{0}, 0xa083a8bc, 0xa083a750, 0xa083a9a9, 0xa02e0000, 16,
	 "FFS_C", "/dev/stock-config", TARGET("/stock-config", "/config"), STOCK("FFS_C")},
};

static uintptr_t sector(const struct stock *s, unsigned i) {
	if (s == &volumes[0] && i >= 25)
		return 0xa1800000u + (i - 25) * SECTOR;
	return s->start + i * SECTOR;
}

static bool stock_matches(const struct stock *s) {
	const uint32_t *entry = (const uint32_t *)s->entry;
	const uint32_t *pairs = (const uint32_t *)s->pairs;

	if (entry[0] != s->label || entry[5] != s->count || entry[6] != s->pairs ||
	    memcmp((const void *)s->label, s->name, strlen(s->name) + 1))
		return false;
	for (unsigned i = 0; i < s->count; i++) {
		if (pairs[2 * i] != sector(s, i) || pairs[2 * i + 1] != SECTOR)
			return false;
	}
	return true;
}

#ifdef STOCK_WRITE
static struct hal_cfi_chip chip;
/* SGOLD never repairs on mount. Enable writes only once every MTD is bound. */
static bool mounts_ready;
static mutex_t bus_lock = NXMUTEX_INITIALIZER;

/* The top logical sector spans four 32 KiB erase blocks. Check every block
 * against the table, including separation from both executable banks. */
static bool stock_geometry(void) {
	if (hal_cfi_probe(0xa1800000, &chip) || chip.base != 0xa0000000 ||
	    chip.size != 0x2000000 || chip.vendor != 0x89 || chip.device != 0x880d ||
	    chip.cmdset != HAL_CFI_CMDSET_INTEL_EXT)
		return false;
	for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {
		for (unsigned j = 0; j < volumes[i].count; j++) {
			uint32_t addr = sector(&volumes[i], j);
			uint32_t end = addr + SECTOR;
			while (addr < end) {
				uint32_t base, len, bank, size;
				if (hal_cfi_block(&chip, addr, &base, &len) || base != addr ||
				    !len || len > end - addr || !hal_cfi_writable(addr, len) ||
				    hal_cfi_partition(&chip, addr, &bank, &size) ||
				    size != 0x200000 || bank != (addr & ~0x1fffffu))
					return false;
				addr += len;
			}
		}
	}
	return true;
}

static int stock_change(const struct stock *s, size_t off, size_t len, const uint8_t *src) {
	int ret = nxmutex_lock(&bus_lock);
	if (ret < 0)
		return ret;
	if (!mounts_ready || hal_cfi_busy()) {
		nxmutex_unlock(&bus_lock);
		return -EROFS;
	}
	while (len) {
		uint32_t addr = sector(s, off / SECTOR) + off % SECTOR;
		uint32_t base, size;
		if (hal_cfi_block(&chip, addr, &base, &size)) {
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
		int err = hal_cfi_unlock(&chip, base);
		if (!err)
			err = src ? hal_cfi_program(&chip, addr, src, n) : hal_cfi_erase(&chip, addr);
		int lock = hal_cfi_busy() ? HAL_CFI_ERR_TIMEOUT : hal_cfi_lock(&chip, base);
		if (err || lock) {
			mounts_ready = false;
			syslog(LOG_ERR, "sgold: CFI %08lx error %d lock %d\n",
			       (unsigned long)addr, err, lock);
			ret = -EIO;
			break;
		}
		if (src)
			src += n;
		off += n;
		len -= n;
	}
	nxmutex_unlock(&bus_lock);
	return ret;
}

static int stock_erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	const struct stock *s = (const struct stock *)dev;
	if (block < 0 || block > (off_t)s->count || n > s->count - block)
		return -EINVAL;
	int ret = stock_change(s, block * SECTOR, n * SECTOR, NULL);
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

static ssize_t stock_read(struct mtd_dev_s *dev, off_t off, size_t len, uint8_t *buf) {
	const struct stock *s = (const struct stock *)dev;
	size_t size = s->count * SECTOR;
	if (off < 0 || off > (off_t)size || len > size - off || (!buf && len))
		return -EINVAL;
#ifdef STOCK_WRITE
	int ret = nxmutex_lock(&bus_lock);
	if (ret < 0)
		return ret;
	if (hal_cfi_busy()) {
		nxmutex_unlock(&bus_lock);
		return -EIO;
	}
#endif
	size_t left = len;
	while (left) {
		size_t within = off % SECTOR;
		size_t take = SECTOR - within;
		if (take > left)
			take = left;
		memcpy(buf, (const void *)(sector(s, off / SECTOR) + within), take);
		left -= take;
		off += take;
		buf += take;
	}
#ifdef STOCK_WRITE
	nxmutex_unlock(&bus_lock);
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

static int stock_mount(void) {
	int status = 0;
	if (!fw89_board_is(FW89_PHONE_S66))
		return -ENODEV;
	for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {
		if (!stock_matches(&volumes[i])) {
			syslog(LOG_WARNING, "sgold: unknown S66 table, no stock mounts\n");
			return -EINVAL;
		}
	}
#ifdef STOCK_WRITE
	if (!stock_geometry()) {
		syslog(LOG_ERR, "sgold: unknown S66 CFI geometry, no stock mounts\n");
		return -ENODEV;
	}
#endif
	for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {
		struct stock *s = &volumes[i];
		s->mtd.erase = stock_erase;
		s->mtd.bwrite = stock_write;
		s->mtd.read = stock_read;
		s->mtd.bread = stock_blocks;
		s->mtd.ioctl = stock_ioctl;
		s->mtd.name = s->name;
		int ret = register_mtddriver(s->device, &s->mtd, 0444, NULL);
		if (!ret)
			ret = nx_mount(s->device, s->mount, "sieffs", STOCK_FLAGS, s->options);
		if (ret < 0) {
			syslog(LOG_WARNING, "sgold: %s unavailable %d\n", s->mount, ret);
			status = ret;
		} else {
			syslog(LOG_INFO, "sgold: %s %s\n", s->mount, STOCK_FLAGS ? "read-only" : "mounted");
		}
	}
#ifdef STOCK_WRITE
	mounts_ready = !status;
#endif
	return status;
}
#endif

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
	return stock_mount();
#else
#ifdef CONFIG_FS_SIEFFS
	/* Optional read-only views alongside the RAM filesystems. */
	(void)stock_mount();
#endif
	return 0;
#endif
}
