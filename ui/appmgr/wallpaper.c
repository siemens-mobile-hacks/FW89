/* SPDX-License-Identifier: MIT */
/*
 * The wallpaper (the idle screen and screens with FW89_SCREEN_WALLPAPER): the theme's, generated
 * at build time (ui_images), or a picture of the user's from /card or /data. It is stored in one
 * scheme's colours; another's is tinted from it into the heap when first shown (tint()). The
 * picture is fitted to the screen once, when it is set (mediad's JPEG and PNG decoders,
 * mediad/image.h), and stored in UI_WALLPAPER_FILE, so that a start only reads the pixels back.
 *
 * The file: struct wall_head, then the screen's pixels, RGB565 little endian. It is replaced
 * through lib/safefile (D28); a file of another size or with a wrong checksum is ignored.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <mediad/image.h>
#include <mediad/thumbs.h>
#include <safefile/safefile.h>

#include "ui/core.h"
#include "ui_images.h"

#define WALL_MAGIC "FW89WAL"
#define WALL_PX    ((size_t)UI_SCREEN_W * UI_SCREEN_H)

struct wall_head {
	char magic[8];
	uint16_t w, h;
	uint32_t sum; /* FNV-1a of the pixels */
};

static struct {
	uint16_t *px; /* NULL: the theme's */
	lv_image_dsc_t dsc;
	uint16_t *tinted; /* the theme's wallpaper in the scheme of this serial */
	unsigned tinted_serial;
	lv_image_dsc_t tinted_dsc;
} W;

static uint32_t fnv1a(const void *data, size_t n) {
	const uint8_t *p = data;
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

static void use(uint16_t *px) {
	free(W.px);
	W.px = px;
	memset(&W.dsc, 0, sizeof(W.dsc));
	if (!px)
		return;
	W.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	W.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	W.dsc.header.w = UI_SCREEN_W;
	W.dsc.header.h = UI_SCREEN_H;
	W.dsc.header.stride = UI_SCREEN_W * 2;
	W.dsc.data_size = (uint32_t)(WALL_PX * 2);
	W.dsc.data = (const uint8_t *)px;
}

static const uint8_t wall_colors[4] = {UI_C_WALL_TOP, UI_C_WALL_BOTTOM, UI_C_TEXT, UI_C_WALL_GLOW};

/* The map from the stored pixels' levels to the scheme's: tint_of() in tools/ui/gen_images.py. */
static void tint_matrix(int32_t m[3][4]) {
	for (int c = 0; c < 3; c++) {
		for (int i = 0; i < 4; i++) {
			int64_t sum = 0;
			for (int k = 0; k < 4; k++) {
				uint32_t level = ui_color_argb((enum ui_color)wall_colors[k]) >> (16 - 8 * c) & 255;
				sum += (int64_t)ui_img_wall_fit[i][k] * (int32_t)(level * (c == 1 ? 64 : 32));
			}
			sum = sum * (1 << UI_IMG_TINT_SHIFT) >> 8;
			m[c][i] = (int32_t)((sum + (1 << (UI_IMG_FIT_SHIFT - 1))) >> UI_IMG_FIT_SHIFT);
		}
	}
}

/* The same computation as tint_apply() in tools/ui/gen_images.py. */
static const lv_image_dsc_t *tint(void) {
	static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
	static const int32_t max[3] = {31, 63, 31};
	const lv_image_dsc_t *src = ui_img_wall_stored;
	if (W.tinted && W.tinted_serial == ui_theme_serial())
		return &W.tinted_dsc;
	free(W.tinted);
	size_t n = (size_t)src->header.w * src->header.h;
	W.tinted = malloc(n * 2);
	if (!W.tinted)
		return src;
	W.tinted_serial = ui_theme_serial();
	int32_t m[3][4];
	tint_matrix(m);
	const uint16_t *in = (const uint16_t *)src->data;
	for (uint32_t y = 0; y < src->header.h; y++) {
		for (uint32_t x = 0; x < src->header.w; x++, in++) {
			int32_t c[3] = {*in >> 11, *in >> 5 & 63, *in & 31};
			int32_t d = (2 * bayer[y & 3][x & 3] + 1) << (UI_IMG_TINT_SHIFT - 5);
			uint16_t out = 0;
			for (int k = 0; k < 3; k++) {
				int32_t v = (m[k][0] * c[0] + m[k][1] * c[1] + m[k][2] * c[2] + m[k][3] + d) >>
				            UI_IMG_TINT_SHIFT;
				v = v < 0 ? 0 : v > max[k] ? max[k] : v;
				out = (uint16_t)(out << (k == 1 ? 6 : 5) | v);
			}
			W.tinted[in - (const uint16_t *)src->data] = out;
		}
	}
	W.tinted_dsc = *src;
	W.tinted_dsc.data = (const uint8_t *)W.tinted;
	return &W.tinted_dsc;
}

const lv_image_dsc_t *ui_wallpaper(void) {
	if (W.px)
		return &W.dsc;
	for (int k = 0; k < 4; k++)
		if ((ui_color_argb((enum ui_color)wall_colors[k]) & 0xFFFFFF) != ui_img_wall_colors[k])
			return tint();
	free(W.tinted);
	W.tinted = NULL;
	return ui_img_wall_stored;
}

bool ui_wallpaper_custom(void) {
	return W.px != NULL;
}

/* Reads a stored picture into a new buffer; NULL if there is none or it is not whole. */
static uint16_t *read_file(const char *path) {
	struct wall_head h;
	uint16_t *px = NULL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return NULL;
	if (read(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(h.magic, WALL_MAGIC, 8) &&
	        h.w == UI_SCREEN_W && h.h == UI_SCREEN_H && (px = malloc(WALL_PX * 2)) != NULL &&
	        (read(fd, px, WALL_PX * 2) != (ssize_t)(WALL_PX * 2) ||
	                fnv1a(px, WALL_PX * 2) != h.sum)) {
		free(px);
		px = NULL;
	}
	close(fd);
	return px;
}

static bool tmp_valid(const char *tmp, void *ctx) {
	(void)ctx;
	uint16_t *px = read_file(tmp);
	free(px);
	return px != NULL;
}

void ui_wallpaper_load(void) {
	int fd = safefile_open(UI_WALLPAPER_FILE, tmp_valid, NULL);
	if (fd < 0)
		return;
	close(fd);
	use(read_file(UI_WALLPAPER_FILE));
}

static int mdt_errno(int err) {
	switch (err) {
		case MDT_ERR_MISSING:
			return -ENOENT;
		case MDT_ERR_IO:
			return -EIO;
		case MDT_ERR_TOO_BIG:
			return -EFBIG;
		case MDT_ERR_NOMEM:
			return -ENOMEM;
		default:
			return -EINVAL;
	}
}

int ui_wallpaper_set(const char *path) {
	if (!path) {
		int ret = unlink(UI_WALLPAPER_FILE) == 0 || errno == ENOENT ? 0 : -errno;
		if (ret == 0)
			use(NULL);
		ui_rebuild_all();
		return ret;
	}
	uint16_t *px = malloc(WALL_PX * 2);
	if (!px)
		return -ENOMEM;
	lv_color_t bg = ui_color(UI_C_BG);
	int err = mdi_fit_file(path, UI_SCREEN_W, UI_SCREEN_H,
	        (uint32_t)bg.red << 16 | (uint32_t)bg.green << 8 | bg.blue, px);
	if (err < 0) {
		free(px);
		return mdt_errno(err);
	}
	struct wall_head h = {.magic = WALL_MAGIC, .w = UI_SCREEN_W, .h = UI_SCREEN_H};
	h.sum = fnv1a(px, WALL_PX * 2);
	struct safefile f;
	safefile_mkdirs(FW89_VAR_SETTINGS);
	int ret = safefile_begin(&f, UI_WALLPAPER_FILE);
	if (ret == 0) {
		safefile_write(&f, &h, sizeof(h));
		safefile_write(&f, px, WALL_PX * 2);
		ret = safefile_commit(&f);
	}
	if (ret < 0) {
		free(px);
		return ret;
	}
	use(px);
	ui_rebuild_all();
	return 0;
}

int fw89_wallpaper_set(const char *path) {
	return ui_wallpaper_set(path);
}
