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
#define STOCK(name) "layout=sgold,ro,chunk=1024,records=256,name=" name

struct stock {
	struct mtd_dev_s mtd;
	uintptr_t entry, pairs, label, start;
	unsigned count;
	const char *name, *device, *mount, *options;
};

static struct stock volumes[] = {
	{{0}, 0xa083a864, 0xa083a468, 0xa083a99f, 0xa04e0000, 89,
	 "FFS", "/dev/stock", "/stock", STOCK("FFS")},
	{{0}, 0xa083a890, 0xa083a730, 0xa083a9a3, 0xa0260000, 4,
	 "FFS_B", "/dev/stock-cache", "/stock-cache", STOCK("FFS_B")},
	{{0}, 0xa083a8bc, 0xa083a750, 0xa083a9a9, 0xa02e0000, 16,
	 "FFS_C", "/dev/stock-config", "/stock-config", STOCK("FFS_C")},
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

static int stock_erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	return -EROFS;
}

static ssize_t stock_write(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf) {
	return -EROFS;
}

static ssize_t stock_read(struct mtd_dev_s *dev, off_t off, size_t len, uint8_t *buf) {
	const struct stock *s = (const struct stock *)dev;
	size_t size = s->count * SECTOR;
	if (off < 0 || off > (off_t)size || len > size - off || (!buf && len))
		return -EINVAL;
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

static void stock_mount(void) {
	if (!fw89_board_is(FW89_PHONE_S66))
		return;
	for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {
		if (!stock_matches(&volumes[i])) {
			syslog(LOG_WARNING, "sgold: unknown S66 table, no stock mounts\n");
			return;
		}
	}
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
			ret = nx_mount(s->device, s->mount, "sieffs", MS_RDONLY, s->options);
		if (ret < 0)
			syslog(LOG_WARNING, "sgold: %s unavailable %d\n", s->mount, ret);
		else
			syslog(LOG_INFO, "sgold: %s read-only\n", s->mount);
	}
}
#endif

int fw89_sgold_storage(void) {
	static const char *const dirs[] = {"/tmp", "/data", "/cache", "/config"};

	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		int ret = nx_mount(NULL, dirs[i], "tmpfs", 0, NULL);
		if (ret < 0) {
			syslog(LOG_ERR, "sgold: tmpfs %s failed %d\n", dirs[i], ret);
			return ret;
		}
	}
	syslog(LOG_INFO, "sgold: /tmp /data /cache /config in RAM\n");
#ifdef CONFIG_FS_SIEFFS
	stock_mount();
#endif
	return 0;
}
