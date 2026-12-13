/* SPDX-License-Identifier: MIT */
/* LVGL's RGB565 blend hooks on the phones (fw89_blend.h). */
#include <stdint.h>
#include <string.h>

#include <platform/blit.h>
#include <platform/gfxstats.h>

#include "fw89_blend.h"
#include "lvgl.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"

/* Below this many pixels the DMA's set-up and wake-up cost more than the CPU's copy. */
#define DMA_MIN_PX 2048

int fw89_blend_rgb565_image(struct _lv_draw_sw_blend_image_dsc_t *dsc) {
	int32_t w = dsc->dest_w, h = dsc->dest_h;
	uint32_t px = (uint32_t)(w * h);
	uint32_t t0 = GFX_NOW();

#ifndef FW89_SGOLD_FULL
	if (GFX_PROTO(GFX_P_DMA2D) && px >= DMA_MIN_PX && (dsc->dest_stride & 1) == 0 &&
	        (dsc->src_stride & 1) == 0 &&
	        blit_copy16(dsc->dest_buf, dsc->dest_stride / 2, dsc->src_buf, dsc->src_stride / 2,
	                (int)w, (int)h) == 0) {
		GFX_ADD(GFX_IMG_DMA, t0, px);
		return LV_RESULT_OK;
	}
#endif
	uint8_t *d = dsc->dest_buf;
	const uint8_t *s = dsc->src_buf;
	for (int32_t y = 0; y < h; y++) {
		memcpy(d, s, (size_t)w * 2u);
		d += dsc->dest_stride;
		s += dsc->src_stride;
	}
	GFX_ADD(GFX_IMG_COPY, t0, px);
	return LV_RESULT_OK;
}

int fw89_blend_xrgb8888_image(struct _lv_draw_sw_blend_image_dsc_t *dsc, int src_px_size) {
	if (src_px_size != 4 || (dsc->src_stride & 3) != 0 || ((uintptr_t)dsc->src_buf & 3) != 0)
		return LV_RESULT_INVALID;
	int32_t w = dsc->dest_w, h = dsc->dest_h;
	uint32_t t0 = GFX_NOW();
	uint8_t *d = dsc->dest_buf;
	const uint8_t *s = dsc->src_buf;
	for (int32_t y = 0; y < h; y++) {
		const uint32_t *src = (const uint32_t *)s;
		uint16_t *dst = (uint16_t *)d;
		for (int32_t x = 0; x < w; x++) {
			uint32_t p = src[x];
			dst[x] = (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 0x1f));
		}
		d += dsc->dest_stride;
		s += dsc->src_stride;
	}
	GFX_ADD(GFX_IMG_ARGB, t0, (uint32_t)(w * h));
	return LV_RESULT_OK;
}

int fw89_blend_rgb565_fill(struct _lv_draw_sw_blend_fill_dsc_t *dsc) {
#ifdef FW89_SGOLD_FULL
	(void)dsc;
	return LV_RESULT_INVALID;
#else
	uint32_t px = (uint32_t)(dsc->dest_w * dsc->dest_h);
	if (!GFX_PROTO(GFX_P_DMA2D) || px < DMA_MIN_PX || (dsc->dest_stride & 1) != 0)
		return LV_RESULT_INVALID;
	uint32_t t0 = GFX_NOW();
	if (blit_fill16(dsc->dest_buf, dsc->dest_stride / 2, lv_color_to_u16(dsc->color),
	            (int)dsc->dest_w, (int)dsc->dest_h) != 0)
		return LV_RESULT_INVALID;
	GFX_ADD(GFX_FILL_DMA, t0, px);
	return LV_RESULT_OK;
#endif
}
