/* SPDX-License-Identifier: MIT */
/*
 * Drawing surfaces (doc/architecture.md section 6, "Display": canvases are SDRAM surfaces).
 *
 * A surface is RGB565 pixels in RAM that the app draws into (the equalizer's curve, a game
 * later). A panel shows it with fw89_panel_add_image(s, parent, flags, surf->px, surf->w, surf->h,
 * surf->stride); after drawing, fw89_element_redraw_image() puts the change on the screen (present). A
 * surface may cover the panel's whole body (FW89_SIZE_SCREEN_W wide); screens without the status
 * and softkey bars wait for J2ME (sdk/README.md).
 *
 * The drawing calls clip to the surface. Colours are RGB565 values: fw89_color_rgb565() for any colour,
 * fw89_theme_color() for the theme's.
 */
#pragma once

#include <fw89/theme.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


#define FW89_STRUCT_V_SURFACE 1
struct fw89_surface {
	uint16_t *pixels;
	int width, height;
	int stride; /* pixels per line */
};

static inline uint16_t fw89_color_rgb565(uint8_t r, uint8_t g, uint8_t b) {
	return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

/* A theme colour (enum fw89_color in fw89/ui.h) as RGB565, in the current theme. */
uint16_t fw89_theme_color(enum fw89_color color);

/* A new surface of w x h pixels, filled with 0 (black); NULL without memory. */
struct fw89_surface *fw89_surface_create(int w, int h);
void fw89_surface_destroy(struct fw89_surface *surf);

void fw89_surface_fill_rectangle(struct fw89_surface *surf, int x, int y, int w, int h, uint16_t color);
/* Copies w x h pixels of src (stride pixels per line) to x, y. */
void fw89_surface_draw_pixels(
        struct fw89_surface *surf, int x, int y, const uint16_t *src, int w, int h, int stride);
/* A one-pixel line from x0, y0 to x1, y1, both ends included. */
void fw89_surface_draw_line(struct fw89_surface *surf, int x0, int y0, int x1, int y1, uint16_t color);

#ifdef __cplusplus
}
#endif
