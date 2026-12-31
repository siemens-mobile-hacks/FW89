/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <fw89/input.h>
#include <stdint.h>

/* Private to the preinstalled recorder. All calls are on the UI thread. */
#define FW89_STRUCT_V_SCREENREC_CONFIG 1
struct fw89_screenrec_config {
	unsigned width, height, quality, audio;
	bool avi, half;
};
#define FW89_STRUCT_V_SCREENREC_STATS 1
struct fw89_screenrec_stats {
	uint32_t ms, pictures;
	uint64_t bytes;
};
/* -EBUSY: the microphone is in use; -EALREADY: the camera films. */
int fw89_screenrec_start(const struct fw89_screenrec_config *config, int fd);
int fw89_screenrec_update(const uint16_t *pixels, bool paused, struct fw89_screenrec_stats *stats,
        const struct fw89_key *key);
int fw89_screenrec_stop(struct fw89_screenrec_stats *stats);
int fw89_screenrec_poll(
        bool paused, unsigned indicator, bool keys, struct fw89_screenrec_stats *stats);
void fw89_screenrec_hide(void);
bool fw89_screenrec_shortcut(void);
