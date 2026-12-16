/* SPDX-License-Identifier: MIT */
/*
 * The MIDP drawing loops in C (doc/java.md, "Speed"): the pixels are 0xAARRGGBB ints, a
 * Graphics' or an Image's array. Each function does exactly what the Java code it replaces did
 * (fw89.midp.Native's host twin keeps that code), pixel for pixel, with Java's int arithmetic
 * (the file builds with -fwrapv). Rectangles are half open, in device coordinates, already
 * cut to the clip unless a clip is passed.
 */
#ifndef FW89_JAVA_GFX_H
#define FW89_JAVA_GFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct gfx_clip {
	int x0, y0, x1, y1;
};

/* The colour over [x0, x1) x [y0, y1): stored when opaque, blended otherwise. */
void gfx_fill(int32_t *px, int scan, int x0, int y0, int x1, int y1, uint32_t argb);

/* Both source rectangles have passed gfx_blit_inside. */
bool gfx_collide(const int32_t *p, int a, int au, int av, const int32_t *q, int b,
        int bu, int bv, int w, int h);

/* Copy a transformed image verbatim. Return bit 0 for clear pixels, bit 1 for partial alpha. */
int gfx_image_copy(int32_t *dst, int w, int h, const int32_t *src,
        int sp, int du, int dv);

/* Native.blit modes, also used by javax.microedition.lcdui.Image. */
enum { GFX_OPAQUE = 0, GFX_BLEND = 1, GFX_MASKED = 2 };

/* Destination (x, y) of [x0, x1) x [y0, y1) takes src[sp + (x - x0) * du + (y - y0) * dv]:
   GFX_OPAQUE forces alpha to 255. GFX_MASKED accepts only alpha 0 or 255.
   GFX_BLEND also handles partial transparency. The caller has checked the indices. */
void gfx_blit(int32_t *dst, int scan, int x0, int y0, int x1, int y1, const int32_t *src,
        int sp, int du, int dv, int alpha);

/* A checked destination clip, starting at offset (ox,oy) in cells[first].
   The sheet, cells and animated tile references are checked here. */
bool gfx_tiles(int32_t *dst, int scan, const struct gfx_clip *c, const int32_t *src, int slen,
        int sw, int mode, int tw, int th, const int32_t *cells, int count, int cols, int first,
        const int32_t *tiles, int entries, int ox, int oy);

/* As gfx_blit with a Nokia TYPE_USHORT format. False for unknown formats. */
bool gfx_blit16(int32_t *dst, int scan, int x0, int y0, int x1, int y1, const uint16_t *src,
        int sp, int du, int dv, int format);

/* Whether every source index of gfx_blit's rectangle lies in [0, len). */
bool gfx_blit_inside(int x0, int y0, int x1, int y1, int sp, int du, int dv, int len);

/* Graphics.drawLine: Bresenham from (x0, y0) to (x1, y1), every other pixel when dotted. */
void gfx_line(int32_t *px, int scan, const struct gfx_clip *clip, int x0, int y0, int x1, int y1,
        uint32_t argb, bool dotted);

/* Font.draw's glyph: h rows of (w + 7) / 8 bytes from rows, top bit first, with its top left at
   (left, top); italic shears it, bold draws every pixel twice. */
void gfx_glyph(int32_t *px, int scan, const struct gfx_clip *clip, const uint8_t *rows, int w,
        int h, int left, int top, bool italic, bool bold, uint32_t argb);

/* One run of FNV1 text. The table contains '?' and has glyphs records.
   Return the next pen position. A null destination measures only. */
int gfx_text(int32_t *px, int scan, const struct gfx_clip *clip, const uint8_t *table,
        int glyphs, const uint8_t *pool, int bytes, int first, const uint16_t *text,
        int count, int x, int baseline, int style, uint32_t argb);

/* Graphics.fillTriangle: the pixels whose centres lie in the triangle's span on each row. */
void gfx_triangle(int32_t *px, int scan, const struct gfx_clip *clip, int x1, int y1, int x2,
        int y2, int x3, int y3, uint32_t argb);

/* Graphics.fillArc (fill) and drawArc of the box (x, y, w, h). */
void gfx_arc(int32_t *px, int scan, const struct gfx_clip *clip, int x, int y, int w, int h,
        int start, int arc, bool fill, uint32_t argb);

/* The scanlines of one PNG pass (fw89.midp.Png.scanlines): rows of inflated data (filter
   byte, then the row) from data[*pos], unfiltered in place, placed at (x0 + i * dx,
   y0 + j * dy). palette has npal ARGB entries, trns ntrns alpha bytes; with has_trans, pixels
   of trans_color become transparent. Returns -1 when the data ends early, else bit 0 for any completely
   transparent pixel and bit 1 for any partially transparent pixel. */
int gfx_png_pass(uint8_t *data, size_t len, size_t *pos, int32_t *px, int w, int h,
        int row_width, int x0, int y0, int dx, int dy, int depth, int color,
        const int32_t *palette, int npal, const uint8_t *trns, int ntrns, bool has_trans,
        int32_t trans_color);

#endif
