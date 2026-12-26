/* SPDX-License-Identifier: MIT */
/* Where an update file lies on the card or in /data (platform/updater.h). */
#include <nuttx/config.h>

#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <nuttx/fs/fat.h>
#include <nuttx/fs/ioctl.h>

#include <board.h>
#include <hal/board.h>
#include <platform/flashmap.h>
#include <platform/updater.h>
#ifdef CONFIG_PMB887X_SGOLD_FULL
#include <platform/updater_runs.h>

#include "fw89_sgold_storage.h"
#endif

#define SECTOR 512u
#define SAMPLE 64u

static_assert(sizeof(struct updater_run) == sizeof(uint32_t[2]), "a run is a pair");
static_assert(sizeof(struct updater_run) == sizeof(struct fat_extent_s), "a run is an extent");

static int on_card(int fd, struct updater_run *runs, uint32_t max, struct updater_where *where) {
	struct fat_extents_s req = {.max = max, .extent = (struct fat_extent_s *)runs};

	if (ioctl(fd, FIOC_FATEXTENTS, (unsigned long)(uintptr_t)&req) < 0) {
		where->nruns = req.count;
		return -errno;
	}
	if (req.sectorsize != SECTOR)
		return -ENOTSUP;
	for (uint32_t i = 0; i < req.count; i++)
		runs[i] = (struct updater_run){req.extent[i].sector, req.extent[i].nsectors * SECTOR};
	where->source = UPDATER_SOURCE_CARD;
	where->nruns = req.count;
	return 0;
}

#ifdef CONFIG_PMB887X_SGOLD_FULL
int updater_phone(struct updater_phone *out) {
	const struct fw89_sgold_map *map = fw89_sgold_update_map();

	if (!map)
		return -ENOTSUP;
	updater_sgold_phone(map, out);
	return 0;
}

#define PARTS (FW89_SGOLD_MAP_DISK > FW89_SGOLD_MAP_RUNS ? FW89_SGOLD_MAP_DISK : FW89_SGOLD_MAP_RUNS)
/* A run that crosses from part to part of /data becomes two. */
#define MORE_RUNS PARTS

static int to_addresses(struct updater_run *runs, uint32_t max, struct updater_where *where) {
	uint32_t parts[PARTS][2];
	unsigned n = fw89_sgold_data_parts(parts, PARTS);

	return updater_place_runs(runs, &where->nruns, max, (const uint32_t(*)[2])parts, n) ? 0 : -EIO;
}
#else
#define MORE_RUNS 0u

static int to_addresses(struct updater_run *runs, uint32_t max, struct updater_where *where) {
	(void)max;
	for (uint32_t i = 0; i < where->nruns; i++)
		runs[i].at += flashmap_data()->start;
	return 0;
}
#endif

static int in_flash(int fd, struct updater_run *runs, uint32_t max, struct updater_where *where) {
	int ret = platform_volume_extents(fd, (uint32_t(*)[2])runs, max, &where->nruns, where->tail,
	        sizeof(where->tail), &where->tail_len);
	off_t at = 0;

	if (ret == -E2BIG)
		where->nruns += MORE_RUNS;
	if (ret == 0)
		ret = to_addresses(runs, max, where);
	if (ret < 0)
		return ret;
	where->source = UPDATER_SOURCE_FLASH;
	for (uint32_t i = 0; i < where->nruns; at += runs[i++].len) {
		uint8_t is[SAMPLE];
		size_t n = runs[i].len < SAMPLE ? runs[i].len : SAMPLE;
		if (pread(fd, is, n, at) != (ssize_t)n || memcmp(is, (void *)(uintptr_t)runs[i].at, n))
			return -EIO;
	}
	return 0;
}

int updater_locate(int fd, struct updater_run *runs, uint32_t max, struct updater_where *where) {
	memset(where, 0, sizeof(*where));
	int ret = in_flash(fd, runs, max, where);
	return ret == -ENOTSUP ? on_card(fd, runs, max, where) : ret;
}
