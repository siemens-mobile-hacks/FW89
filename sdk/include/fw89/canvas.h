/* SPDX-License-Identifier: MIT */
/*
 * Drawing surfaces (doc/architecture.md section 6, "Display": canvases are SDRAM surfaces).
 *
 * A surface is RGB565 pixels in RAM that the app draws into (the equalizer's curve, a game
 * later). A panel shows it with fw89_el_image(s, parent, flags, surf->px, surf->w, surf->h,
 * surf->stride); after drawing, fw89_el_refresh() puts the change on the screen (present). A
 * surface may cover the panel's whole body (FW89_SIZE_SCREEN_W wide); screens without the status
 * and softkey bars wait for J2ME (sdk/README.md).
 *
 * The drawing calls clip to the surface. Colours are RGB565 values: fw89_rgb() for any colour,
 * fw89_rgb565() for the theme's.
 */
#pragma once

#include <stdint.h>

#define FW89_STRUCT_V_SURFACE 1
struct fw89_surface {
	uint16_t *px;
	int w, h;
	int stride; /* pixels per line */
};

static inline uint16_t fw89_rgb(uint8_t r, uint8_t g, uint8_t b) {
	return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

/* A theme colour (enum fw89_color in fw89/ui.h) as RGB565, in the current theme. */
uint16_t fw89_rgb565(int color);

/* A new surface of w x h pixels, filled with 0 (black); NULL without memory. */
struct fw89_surface *fw89_surface_new(int w, int h);
void fw89_surface_free(struct fw89_surface *surf);

void fw89_surface_fill(struct fw89_surface *surf, int x, int y, int w, int h, uint16_t color);
/* Copies w x h pixels of src (stride pixels per line) to x, y. */
void fw89_surface_blit(
        struct fw89_surface *surf, int x, int y, const uint16_t *src, int w, int h, int stride);
/* A one-pixel line from x0, y0 to x1, y1, both ends included. */
void fw89_surface_line(struct fw89_surface *surf, int x0, int y0, int x1, int y1, uint16_t color);
