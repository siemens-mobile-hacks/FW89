/* SPDX-License-Identifier: MIT */
/*
 * The wallpaper (the idle screen and screens with FW89_SCREEN_WALLPAPER): the theme's, generated
 * at build time (ui_images), or a picture of the user's from /card or /data. The theme's is stored
 * compressed and in one scheme's colours: it is unpacked into the heap when first shown, and
 * tinted there to another scheme's (theme_wall()). The user's picture is fitted to the screen once, when it is set (mediad's JPEG and PNG decoders,
 * mediad/image.h), and stored in UI_WALLPAPER_FILE, so that a start only reads the pixels back.
 *
 * The file: struct wall_head, then the screen's pixels, RGB565 little endian. It is replaced
 * through lib/safefile (D28); a file of another size or with a wrong checksum is ignored.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/app.h>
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
	uint16_t *px; /* the user's picture, the theme's (custom false) or NULL */
	bool custom;
	unsigned serial; /* the theme's: the scheme it is in */
	lv_image_dsc_t dsc;
} W;

static uint32_t fnv1a(const void *data, size_t n) {
	const uint8_t *p = data;
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

static void describe(void) {
	memset(&W.dsc, 0, sizeof(W.dsc));
	W.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	W.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	W.dsc.header.w = UI_SCREEN_W;
	W.dsc.header.h = UI_SCREEN_H;
	W.dsc.header.stride = UI_SCREEN_W * 2;
	W.dsc.data_size = (uint32_t)(WALL_PX * 2);
	W.dsc.data = (const uint8_t *)W.px;
}

/* The user's picture, or with NULL back to the theme's. */
static void use(uint16_t *px) {
	free(W.px);
	W.px = px;
	W.custom = px != NULL;
	describe();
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
static void tint(uint16_t *px) {
	static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
	static const int32_t max[3] = {31, 63, 31};
	int32_t m[3][4];
	tint_matrix(m);
	for (uint32_t y = 0; y < UI_SCREEN_H; y++) {
		for (uint32_t x = 0; x < UI_SCREEN_W; x++, px++) {
			int32_t c[3] = {*px >> 11, *px >> 5 & 63, *px & 31};
			int32_t d = (2 * bayer[y & 3][x & 3] + 1) << (UI_IMG_TINT_SHIFT - 5);
			uint16_t out = 0;
			for (int k = 0; k < 3; k++) {
				int32_t v = (m[k][0] * c[0] + m[k][1] * c[1] + m[k][2] * c[2] + m[k][3] + d) >>
				            UI_IMG_TINT_SHIFT;
				v = v < 0 ? 0 : v > max[k] ? max[k] : v;
				out = (uint16_t)(out << (k == 1 ? 6 : 5) | v);
			}
			*px = out;
		}
	}
}

/* The theme's wallpaper in the scheme's colours; NULL without the memory: a plain background. */
static const lv_image_dsc_t *theme_wall(void) {
	if (W.px && W.serial == ui_theme_serial())
		return &W.dsc;
	uint32_t t0 = ui_port_us();
	const size_t bytes = UI_MAX_W * UI_MAX_H * 2;
	if (!W.px && !(W.px = malloc(bytes)))
		return NULL;
	if (fw89_inflate(W.px, bytes, ui_img_wall, sizeof(ui_img_wall)) != (long)bytes) {
		use(NULL);
		return NULL;
	}
	/* Centre the density's background and pack its rows at the panel stride. */
	if (UI_SCREEN_W != UI_MAX_W || UI_SCREEN_H != UI_MAX_H) {
		int start = (UI_MAX_H - UI_SCREEN_H) / 2 * UI_MAX_W + (UI_MAX_W - UI_SCREEN_W) / 2;
		for (int y = 0; y < UI_SCREEN_H; y++)
			memmove(W.px + y * UI_SCREEN_W, W.px + start + y * UI_MAX_W, UI_SCREEN_W * 2);
	}
	uint32_t t1 = ui_port_us();
	for (int k = 0; k < 4; k++)
		if ((ui_color_argb((enum ui_color)wall_colors[k]) & 0xFFFFFF) != ui_img_wall_colors[k]) {
			tint(W.px);
			break;
		}
	W.serial = ui_theme_serial();
	describe();
	printf("ui: wallpaper: inflated in %lu us, tinted in %lu us\n", (unsigned long)(t1 - t0),
	        (unsigned long)(ui_port_us() - t1));
	return &W.dsc;
}

const lv_image_dsc_t *ui_wallpaper(void) {
	return W.custom ? &W.dsc : theme_wall();
}

bool ui_wallpaper_custom(void) {
	return W.custom;
}

static void outline(lv_event_t *e) {
	lv_obj_t *label = lv_event_get_current_target_obj(e);
	if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
		lv_event_set_ext_draw_size(e, 1);
		return;
	}
	static const int8_t around[][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
	lv_draw_label_dsc_t text;
	lv_draw_label_dsc_init(&text);
	lv_obj_init_draw_label_dsc(label, LV_PART_MAIN, &text);
	text.text = lv_label_get_text(label);
	text.color = ui_color(UI_C_BG);
	for (unsigned i = 0; i < sizeof(around) / sizeof(around[0]); i++) {
		lv_area_t at;
		lv_obj_get_content_coords(label, &at);
		lv_area_move(&at, around[i][0], around[i][1]);
		lv_draw_label(lv_event_get_layer(e), &text, &at);
	}
}

void ui_wallpaper_outline(lv_obj_t *o) {
	for (uint32_t i = 0; W.custom && i < lv_obj_get_child_count(o); i++) {
		lv_obj_t *child = lv_obj_get_child(o, (int32_t)i);
		if (lv_obj_check_type(child, &lv_label_class)) {
			lv_obj_add_event_cb(child, outline, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
			lv_obj_add_event_cb(child, outline, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
			lv_obj_refresh_ext_draw_size(child);
		} else if (!lv_obj_get_style_bg_opa(child, LV_PART_MAIN)) {
			ui_wallpaper_outline(child);
		}
	}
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
