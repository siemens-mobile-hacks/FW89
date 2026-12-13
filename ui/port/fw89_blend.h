/* SPDX-License-Identifier: MIT */
/*
 * LVGL's software blend hooks on the phones (lv_conf.h LV_DRAW_SW_ASM_CUSTOM; ui/port/blend.c):
 * opaque RGB565 image copies and fills into the RGB565 draw buffer, timed for gfx-stats and, with
 * the spike's prototype "dma2d", done by the PL080 above a size. LVGL's descriptor types are
 * opaque here; each hook returns 1 (LV_RESULT_OK) when it did the work, 0 to let LVGL do it.
 */
#pragma once

struct _lv_draw_sw_blend_image_dsc_t;
struct _lv_draw_sw_blend_fill_dsc_t;

int fw89_blend_rgb565_image(struct _lv_draw_sw_blend_image_dsc_t *dsc);
int fw89_blend_rgb565_fill(struct _lv_draw_sw_blend_fill_dsc_t *dsc);
/* An opaque XRGB8888 image (the MIDlet's frame, D88) converted into the RGB565 buffer, timed;
   src_px_size 3 (RGB888) is left to LVGL. */
int fw89_blend_xrgb8888_image(struct _lv_draw_sw_blend_image_dsc_t *dsc, int src_px_size);

#define LV_DRAW_SW_RGB565_BLEND_NORMAL_TO_RGB565(dsc) fw89_blend_rgb565_image(dsc)
#define LV_DRAW_SW_COLOR_BLEND_TO_RGB565(dsc)         fw89_blend_rgb565_fill(dsc)
#define LV_DRAW_SW_RGB888_BLEND_NORMAL_TO_RGB565(dsc, src_px_size) \
	fw89_blend_xrgb8888_image(dsc, src_px_size)
