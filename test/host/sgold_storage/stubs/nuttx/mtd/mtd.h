/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct mtd_dev_s {
	int (*erase)(struct mtd_dev_s *dev, off_t block, size_t n);
	ssize_t (*bread)(struct mtd_dev_s *dev, off_t block, size_t n, uint8_t *buf);
	ssize_t (*bwrite)(struct mtd_dev_s *dev, off_t block, size_t n, const uint8_t *buf);
	ssize_t (*read)(struct mtd_dev_s *dev, off_t off, size_t n, uint8_t *buf);
	int (*ioctl)(struct mtd_dev_s *dev, int cmd, unsigned long arg);
	const char *name;
};

struct mtd_geometry_s {
	uint32_t blocksize, erasesize, neraseblocks;
	char model[32];
};

#define MTDIOC_GEOMETRY  1
#define MTDIOC_BULKERASE 2
