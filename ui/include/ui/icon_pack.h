/* SPDX-License-Identifier: MIT */
/*
 * Reading .7cicons files without the UI (ui/theme/icon_pack.c). The format is 7cmOS's
 * (doc/ui/icon-packs.md): a ZIP file with manifest.json and square PNGs. The file is opened for
 * each picture only, so that a pack in use keeps no volume busy.
 */
#pragma once

#include <stdint.h>

#include <fw89/system/icon_packs.h>

#define UI_PACK_FILE_MAX   (16u * 1024 * 1024)
#define UI_PACK_FRAMES_MAX 12

struct ui_pack_item {
	uint16_t key;        /* in ui_pack.keys */
	uint8_t size;        /* pixels a side */
	uint8_t frame;       /* 0 for the still picture, else from 1 */
	uint8_t fps, frames; /* of a frame's animation */
	uint8_t method;
	uint32_t offset, packed, length, crc;
};

struct ui_pack {
	struct fw89_icon_pack_info info;
	bool mono; /* the pictures are masks for the theme's colour */
	char *path;
	int fd; /* the file, after ui_pack_hold(); else -1 */
	char *keys;
	struct ui_pack_item *items; /* the stills, then the animations' frames in order */
	unsigned n;
};

/* Checks the file and its manifest, not the pictures: 0, or an error of
   fw89_icon_pack_file_info(). */
int ui_pack_open(const char *path, struct ui_pack **out);
void ui_pack_close(struct ui_pack *p);
/* Keeps the file open until ui_pack_close(), for reading many pictures. */
int ui_pack_hold(struct ui_pack *p);

/* The bytes of a picture: alpha for a mono pack, else RGB565 and then alpha. */
size_t ui_pack_bytes(const struct ui_pack *p, const struct ui_pack_item *it);
int ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out);

/* The largest still picture of the key, or of its other name, up to max pixels; or NULL. */
const struct ui_pack_item *ui_pack_find(const struct ui_pack *p, const char *key, unsigned max);
/* The first frame of the largest animation up to max; its others follow it. */
const struct ui_pack_item *ui_pack_find_frames(
        const struct ui_pack *p, const char *key, unsigned max);

/* Whether id is one of 7cmOS's own packs, which a file may fall back on: FW89's icons here. */
bool ui_pack_builtin(const char *id);
