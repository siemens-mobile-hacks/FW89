/* SPDX-License-Identifier: MIT */
/*
 * Planar 8-bit YUV to RGB565 (or to packed VUY words for the DIF), scaled by nearest neighbour
 * and optionally turned a quarter counter-clockwise. A map is made once per source size and view, then used
 * for every frame.
 */
#ifndef FW89_VIDEO_SCALE_H
#define FW89_VIDEO_SCALE_H

#include <stdbool.h>
#include <stdint.h>

struct vscale_src {
	const uint8_t *y, *u, *v;
	int y_stride, c_stride;
	int w, h;
	int cx, cy;      /* log2 of the chroma subsampling across and down */
	bool full_range; /* JPEG levels (0-255) rather than video levels (16-235) */
};

struct vscale_map {
	int sw, sh, cx, cy, y_stride, c_stride;
	int dw, dh, turns;
	bool full_range;
	/* turns 0: source column per destination column, source row per destination row.
	   turns 1: source row per destination column, source column per destination row. */
	int32_t *along_y, *along_c; /* per destination column: luma and chroma offsets */
	int32_t *row_y, *row_c;     /* per destination row */
	int32_t *along;             /* along_y and along_c of each column in turn */
};

/* Fits sw x sh (aspect sar_num:sar_den, 0 for square pixels) into box_w x box_h with the
   aspect kept, after a quarter turn if turns is 1: the picture's size. */
void vscale_fit(
        int sw, int sh, int sar_num, int sar_den, int box_w, int box_h, int turns, int *w, int *h);
/* (Re)builds the map for this source and dw x dh; false without memory. */
bool vscale_map(struct vscale_map *m, const struct vscale_src *s, int dw, int dh, int turns);
void vscale_free(struct vscale_map *m);
/* The map must match the source's size, subsampling and strides (vscale_map again if not). */
bool vscale_matches(const struct vscale_map *m, const struct vscale_src *s);
void vscale_run(const struct vscale_map *m, const struct vscale_src *s, uint16_t *dst, int stride);
/* MS Video 1: y holds RGB555 with y_stride measured in pixels. */
void vscale_rgb555(const struct vscale_map *m, const struct vscale_src *s, uint16_t *dst, int stride);
/* One bit per 4x4 MS Video 1 block, at most 320 pixels on either axis. */
struct vscale_blocks {
	uint32_t row[80][3];
};

/* Native size, aligned pairs, complete blocks only. The destination holds
   the picture from two frames ago, so include both sets of changes. */
void vscale_blocks(const struct vscale_src *s, uint16_t *dst, int stride, int turns,
        const struct vscale_blocks *now, const struct vscale_blocks *prev);
/* The same scaling into words 0x00YYUUVV, the chroma of the nearest sample, no conversion: what
   the DIF's colour matrix takes (hal_dif_write_vuy_async). The source must have video levels. */
void vscale_run_vuy(
        const struct vscale_map *m, const struct vscale_src *s, uint32_t *dst, int stride);
/* n VUY words with a mask over them: a gray in RGB565, or 0 for the picture at a quarter of its
   brightness and colour. */
void vscale_vuy_over(uint32_t *px, const uint16_t *mask, int n);
/* n such words to RGB565 as vscale_run converts video levels. */
void vscale_vuy_to_rgb565(const uint32_t *src, int n, uint16_t *dst);

#endif
