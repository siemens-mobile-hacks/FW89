/* SPDX-License-Identifier: MIT */
/*
 * /dev/mmcsd0: a NuttX block driver over platform/sd, registered at boot whether or not a card
 * is in. Without a card the geometry says "not available" and transfers fail with -ENODEV;
 * storaged (services/storaged) probes the card and mounts and unmounts /card. A new card (a
 * new sd_info generation) is reported to the file system as a media change. A write-protected
 * card is reported as not write-able, which FAT mounts read-only; with CONFIG_FW89_CARD_READONLY
 * every card is, and writes are refused.
 *
 * Also fat_zone, the time zone of the card's file times, and fat_dma_alloc and fat_dma_free for CONFIG_FAT_DMAMEMORY: the FAT sector buffers are
 * cache-line aligned, so platform/sd moves them by DMA without its bounce buffer.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/fs/fat.h>
#include <nuttx/fs/fs.h>
#include <nuttx/fs/ioctl.h>
#include <nuttx/kmalloc.h>

#include <board.h>
#include <hal/os.h>
#include <platform/rtc.h>
#include <platform/sd.h>

#include "fw89_card.h"

#ifdef CONFIG_FW89_CARD_READONLY
#define CARD_READONLY true
#else
#define CARD_READONLY false
#endif

static uint32_t g_generation;

static int card_open(struct inode *inode) {
	(void)inode;
	return OK;
}

static int card_close(struct inode *inode) {
	(void)inode;
	return OK;
}

static ssize_t card_read(
        struct inode *inode, unsigned char *buf, blkcnt_t start, unsigned int nsectors) {
	(void)inode;
	if ((uint64_t)start > UINT32_MAX)
		return -ERANGE;
	int ret = sd_read((uint32_t)start, buf, nsectors);
	return ret < 0 ? ret : (ssize_t)nsectors;
}

static ssize_t card_write(
        struct inode *inode, const unsigned char *buf, blkcnt_t start, unsigned int nsectors) {
	(void)inode;
	if (CARD_READONLY)
		return -EROFS;
	if ((uint64_t)start > UINT32_MAX)
		return -ERANGE;
	int ret = sd_write((uint32_t)start, buf, nsectors);
	return ret < 0 ? ret : (ssize_t)nsectors;
}

static int card_geometry(struct inode *inode, struct geometry *geo) {
	struct sd_info info;

	(void)inode;
	if (!geo)
		return -EINVAL;
	sd_get_info(&info);
	memset(geo, 0, sizeof(*geo));
	geo->geo_available = info.present;
	geo->geo_mediachanged = info.present && info.generation != g_generation;
	geo->geo_writeenabled = info.present && !info.csd.write_protected && !CARD_READONLY;
	geo->geo_nsectors = info.present ? info.csd.blocks : 0;
	geo->geo_sectorsize = SD_BLOCK;
	if (info.present)
		g_generation = info.generation;
	return OK;
}

static int card_ioctl(struct inode *inode, int cmd, unsigned long arg) {
	(void)inode;
	(void)arg;
	return cmd == BIOC_FLUSH ? OK : -ENOTTY;
}

static const struct block_operations g_card_bops = {
        .open = card_open,
        .close = card_close,
        .read = card_read,
        .write = card_write,
        .geometry = card_geometry,
        .ioctl = card_ioctl,
};

int fw89_card_initialize(void) {
#ifdef CONFIG_FW89_HAVE_CARD
	const bool slot = fw89_board()->has_card;
#else
	const bool slot = false;
#endif
	if (!slot) {
		syslog(LOG_INFO, "card: none, the phone has no slot\n");
		return -ENODEV;
	}
	int ret = sd_init();

	if (ret < 0) {
		syslog(LOG_ERR, "card: FAIL init %d\n", ret);
		return ret;
	}
	ret = register_blockdriver(FW89_CARD_DEV, &g_card_bops, 0666, NULL);
	if (ret < 0)
		syslog(LOG_ERR, "card: FAIL register %d\n", ret);
	else if (CARD_READONLY)
		syslog(LOG_INFO, "card: read-only (CONFIG_FW89_CARD_READONLY)\n");
	return ret;
}

void *fat_dma_alloc(size_t size) {
	return hal_dma_alloc(size);
}

void fat_dma_free(void *memory, size_t size) {
	(void)size;
	kmm_free(memory);
}

int fat_zone(void) {
	return rtc_zone();
}
