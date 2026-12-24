/* SPDX-License-Identifier: MIT */
/*
 * The drawing natives of fw89.midp.Native (doc/java.md, "Speed"): the arguments are checked
 * against the arrays, then services/java/src/gfx.c draws. The Java side has cut every
 * rectangle to the clip; what is checked here is only that nothing outside an array is touched.
 */
#include <stdint.h>
#include <stdlib.h>

#include <kni.h>
#include <sni.h>

#include "array.h"
#include "gfx.h"
#include "inflate.h"

/* Whether the rectangle [x0, x1) x [y0, y1) of an array of len pixels, scan per line, is in it.
   An empty one is not: its width may wrap to a positive one in what draws it. */
static bool rect_inside(int x0, int y0, int x1, int y1, int scan, jint len) {
	return x1 > x0 && y1 > y0 && x0 >= 0 && y0 >= 0 && x1 <= scan && (int64_t)(y1 - 1) * scan + x1 <= len;
}

/* The clip of parameters first..first + 3, when it lies in the array; false when it is empty
   or doesn't. */
static bool clip_param(int first, int scan, jint len, struct gfx_clip *c) {
	c->x0 = KNI_GetParameterAsInt(first);
	c->y0 = KNI_GetParameterAsInt(first + 1);
	c->x1 = KNI_GetParameterAsInt(first + 2);
	c->y1 = KNI_GetParameterAsInt(first + 3);
	return rect_inside(c->x0, c->y0, c->x1, c->y1, scan, len);
}

/* fill(px, scan, x0, y0, x1, y1, argb) */
void Java_fw89_midp_Native_fill(void) {
	jint scan = KNI_GetParameterAsInt(2);
	jint x0 = KNI_GetParameterAsInt(3), y0 = KNI_GetParameterAsInt(4);
	jint x1 = KNI_GetParameterAsInt(5), y1 = KNI_GetParameterAsInt(6);
	jint argb = KNI_GetParameterAsInt(7), len;

	KNI_StartHandles(1);
	KNI_DeclareHandle(px);
	KNI_GetParameterAsObject(1, px);
	int32_t *p = java_array(px, 'I', &len);
	if (p && rect_inside(x0, y0, x1, y1, scan, len))
		gfx_fill(p, scan, x0, y0, x1, y1, (uint32_t)argb);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

jboolean Java_fw89_midp_Native_collide(void) {
	jint a = KNI_GetParameterAsInt(2), au = KNI_GetParameterAsInt(3), av = KNI_GetParameterAsInt(4);
	jint b = KNI_GetParameterAsInt(6), bu = KNI_GetParameterAsInt(7), bv = KNI_GetParameterAsInt(8);
	jint w = KNI_GetParameterAsInt(9), h = KNI_GetParameterAsInt(10), plen, qlen;
	bool hit = false;

	KNI_StartHandles(2);
	KNI_DeclareHandle(first);
	KNI_DeclareHandle(second);
	KNI_GetParameterAsObject(1, first);
	KNI_GetParameterAsObject(5, second);
	const int32_t *p = java_array(first, 'I', &plen);
	const int32_t *q = java_array(second, 'I', &qlen);
	if (p && q && w > 0 && h > 0 && gfx_blit_inside(0, 0, w, h, a, au, av, plen) &&
	        gfx_blit_inside(0, 0, w, h, b, bu, bv, qlen))
		hit = gfx_collide(p, a, au, av, q, b, bu, bv, w, h);
	KNI_EndHandles();
	KNI_ReturnBoolean(hit);
}

jint Java_fw89_midp_Native_imageCopy(void) {
	jint w = KNI_GetParameterAsInt(2), h = KNI_GetParameterAsInt(3);
	jint sp = KNI_GetParameterAsInt(5), du = KNI_GetParameterAsInt(6);
	jint dv = KNI_GetParameterAsInt(7), dlen, slen, flags = -1;

	KNI_StartHandles(2);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(src);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(4, src);
	int32_t *d = java_array(dst, 'I', &dlen);
	const int32_t *s = java_array(src, 'I', &slen);
	if (d && s && w > 0 && h > 0 && (int64_t)w * h <= dlen &&
	        gfx_blit_inside(0, 0, w, h, sp, du, dv, slen))
		flags = gfx_image_copy(d, w, h, s, sp, du, dv);
	KNI_EndHandles();
	KNI_ReturnInt(flags);
}

/* blit and blit16 share the same rectangle and strides. The final
 * parameter is the alpha mode for ints or the Nokia format for shorts. */
static jboolean blit(bool packed) {
	jint scan = KNI_GetParameterAsInt(2);
	jint x0 = KNI_GetParameterAsInt(3), y0 = KNI_GetParameterAsInt(4);
	jint x1 = KNI_GetParameterAsInt(5), y1 = KNI_GetParameterAsInt(6);
	jint sp = KNI_GetParameterAsInt(8), du = KNI_GetParameterAsInt(9);
	jint dv = KNI_GetParameterAsInt(10);
	jint mode = KNI_GetParameterAsInt(11);
	jint dlen, slen;
	bool ok = false;

	KNI_StartHandles(2);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(src);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(7, src);
	int32_t *d = java_array(dst, 'I', &dlen);
	const void *s = java_array(src, packed ? 'S' : 'I', &slen);
	if (x1 <= x0 || y1 <= y0) {
		ok = true;
	} else if (d && s && rect_inside(x0, y0, x1, y1, scan, dlen) &&
	           gfx_blit_inside(x0, y0, x1, y1, sp, du, dv, slen)) {
		if (packed)
			ok = gfx_blit16(d, scan, x0, y0, x1, y1, s, sp, du, dv, mode);
		else {
			gfx_blit(d, scan, x0, y0, x1, y1, s, sp, du, dv, mode);
			ok = true;
		}
	}
	KNI_EndHandles();
	KNI_ReturnBoolean(ok);
}

jboolean Java_fw89_midp_Native_blit(void) {
	return blit(false);
}

jboolean Java_fw89_midp_Native_blit16(void) {
	return blit(true);
}

jint Java_fw89_midp_Native_tiles(void) {
	jint scan = KNI_GetParameterAsInt(2), len, slen, count, entries;
	struct gfx_clip c;
	bool ok;
	KNI_StartHandles(4);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(src);
	KNI_DeclareHandle(cells);
	KNI_DeclareHandle(tiles);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(7, src);
	KNI_GetParameterAsObject(12, cells);
	KNI_GetParameterAsObject(15, tiles);
	int32_t *d = java_array(dst, 'I', &len), *s = java_array(src, 'I', &slen);
	int32_t *a = java_array(cells, 'I', &count), *t = java_array(tiles, 'I', &entries);
	ok = d && s && a && t && clip_param(3, scan, len, &c) &&
	        gfx_tiles(d, scan, &c, s, slen, KNI_GetParameterAsInt(8), KNI_GetParameterAsInt(9),
	                KNI_GetParameterAsInt(10), KNI_GetParameterAsInt(11), a, count,
	                KNI_GetParameterAsInt(13), KNI_GetParameterAsInt(14), t, entries,
	                KNI_GetParameterAsInt(16), KNI_GetParameterAsInt(17));
	KNI_EndHandles();
	KNI_ReturnInt(ok ? 1 : -1);
}

/* line(px, scan, cx0, cy0, cx1, cy1, x0, y0, x1, y1, argb, dotted) */
void Java_fw89_midp_Native_line(void) {
	jint scan = KNI_GetParameterAsInt(2), len;
	struct gfx_clip c;

	KNI_StartHandles(1);
	KNI_DeclareHandle(px);
	KNI_GetParameterAsObject(1, px);
	int32_t *p = java_array(px, 'I', &len);
	if (p && clip_param(3, scan, len, &c))
		gfx_line(p, scan, &c, KNI_GetParameterAsInt(7), KNI_GetParameterAsInt(8),
		        KNI_GetParameterAsInt(9), KNI_GetParameterAsInt(10),
		        (uint32_t)KNI_GetParameterAsInt(11), KNI_GetParameterAsBoolean(12));
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* BitmapFont uses eight bytes per glyph. Read String regions through a bounded buffer
 * and use contiguous char[] data directly, with one KNI transition per run. */
static bool text_run(jobject str, jobject data, int at, int n, int first,
        const uint8_t *metrics, int tlen, int style, int *x, int32_t *px, int scan,
        const struct gfx_clip *clip, const uint8_t *rows, int plen, int baseline, uint32_t argb) {
	if (!metrics || first < 0 || first > '?' || '?' - first >= tlen / 8 || at < 0 || n < 0)
		return false;
	if (!KNI_IsNullHandle(data)) {
		jint len;
		const jchar *c = java_array(data, 'C', &len);
		if (!c || at > len - n)
			return false;
		*x = gfx_text(px, scan, clip, metrics, tlen / 8, rows, plen, first, c + at,
		        n, *x, baseline, style, argb);
		return true;
	}
	if (jvm_fw89_kind(str) != 'T' || at > KNI_GetStringLength(str) - n)
		return false;
	while (n > 0) {
		jchar chars[32];
		int count = n < 32 ? n : 32;
		KNI_GetStringRegion(str, at, count, chars);
		*x = gfx_text(px, scan, clip, metrics, tlen / 8, rows, plen, first, chars,
		        count, *x, baseline, style, argb);
		at += count;
		n -= count;
	}
	return true;
}

jint Java_fw89_midp_Native_textWidth(void) {
	jint tlen, width = 0;
	KNI_StartHandles(3);
	KNI_DeclareHandle(table);
	KNI_DeclareHandle(str);
	KNI_DeclareHandle(data);
	KNI_GetParameterAsObject(1, table);
	KNI_GetParameterAsObject(4, str);
	KNI_GetParameterAsObject(5, data);
	const uint8_t *metrics = java_array(table, 'B', &tlen);
	if (!text_run(str, data, KNI_GetParameterAsInt(6), KNI_GetParameterAsInt(7),
	        KNI_GetParameterAsInt(2), metrics, tlen, KNI_GetParameterAsInt(3), &width,
	        NULL, 0, NULL, NULL, 0, 0, 0))
		width = -1;
	KNI_EndHandles();
	KNI_ReturnInt(width);
}

jboolean Java_fw89_midp_Native_text(void) {
	jint scan = KNI_GetParameterAsInt(2), first = KNI_GetParameterAsInt(9);
	int x = KNI_GetParameterAsInt(11), baseline = KNI_GetParameterAsInt(12);
	int style = KNI_GetParameterAsInt(13);
	uint32_t argb = (uint32_t)KNI_GetParameterAsInt(14);
	struct gfx_clip clip;
	jint len, tlen, plen;
	bool ok = false;

	KNI_StartHandles(5);
	KNI_DeclareHandle(px);
	KNI_DeclareHandle(table);
	KNI_DeclareHandle(pool);
	KNI_DeclareHandle(str);
	KNI_DeclareHandle(data);
	KNI_GetParameterAsObject(15, data);
	KNI_GetParameterAsObject(1, px);
	KNI_GetParameterAsObject(7, table);
	KNI_GetParameterAsObject(8, pool);
	KNI_GetParameterAsObject(10, str);
	int32_t *p = java_array(px, 'I', &len);
	const uint8_t *metrics = java_array(table, 'B', &tlen);
	const uint8_t *rows = java_array(pool, 'B', &plen);
	if (p && rows && clip_param(3, scan, len, &clip))
		ok = text_run(str, data, KNI_GetParameterAsInt(16), KNI_GetParameterAsInt(17),
		        first, metrics, tlen, style, &x, p, scan, &clip, rows, plen, baseline, argb);
	KNI_EndHandles();
	KNI_ReturnBoolean(ok);
}

/* glyph(px, scan, cx0, cy0, cx1, cy1, rows, off, w, h, left, top, italic, bold, argb) */
void Java_fw89_midp_Native_glyph(void) {
	jint scan = KNI_GetParameterAsInt(2), off = KNI_GetParameterAsInt(8);
	jint w = KNI_GetParameterAsInt(9), h = KNI_GetParameterAsInt(10);
	jint len, rlen;
	struct gfx_clip c;

	KNI_StartHandles(2);
	KNI_DeclareHandle(px);
	KNI_DeclareHandle(rows);
	KNI_GetParameterAsObject(1, px);
	KNI_GetParameterAsObject(7, rows);
	int32_t *p = java_array(px, 'I', &len);
	const uint8_t *r = java_array(rows, 'B', &rlen);
	if (p && r && w >= 0 && h >= 0 && w <= 4096 && h <= 4096 && off >= 0 &&
	    (int64_t)off + (int64_t)h * ((w + 7) >> 3) <= rlen && clip_param(3, scan, len, &c))
		gfx_glyph(p, scan, &c, r + off, w, h, KNI_GetParameterAsInt(11),
		        KNI_GetParameterAsInt(12), KNI_GetParameterAsBoolean(13),
		        KNI_GetParameterAsBoolean(14), (uint32_t)KNI_GetParameterAsInt(15));
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* triangle(px, scan, cx0, cy0, cx1, cy1, x1, y1, x2, y2, x3, y3, argb) */
void Java_fw89_midp_Native_triangle(void) {
	jint scan = KNI_GetParameterAsInt(2), len;
	struct gfx_clip c;

	KNI_StartHandles(1);
	KNI_DeclareHandle(px);
	KNI_GetParameterAsObject(1, px);
	int32_t *p = java_array(px, 'I', &len);
	if (p && clip_param(3, scan, len, &c))
		gfx_triangle(p, scan, &c, KNI_GetParameterAsInt(7), KNI_GetParameterAsInt(8),
		        KNI_GetParameterAsInt(9), KNI_GetParameterAsInt(10), KNI_GetParameterAsInt(11),
		        KNI_GetParameterAsInt(12), (uint32_t)KNI_GetParameterAsInt(13));
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* arc(px, scan, cx0, cy0, cx1, cy1, x, y, w, h, start, arc, fill, argb) */
void Java_fw89_midp_Native_arc(void) {
	jint scan = KNI_GetParameterAsInt(2), len;
	jint w = KNI_GetParameterAsInt(9), h = KNI_GetParameterAsInt(10);
	struct gfx_clip c;

	KNI_StartHandles(1);
	KNI_DeclareHandle(px);
	KNI_GetParameterAsObject(1, px);
	int32_t *p = java_array(px, 'I', &len);
	if (p && w >= 0 && h >= 0 && clip_param(3, scan, len, &c))
		gfx_arc(p, scan, &c, KNI_GetParameterAsInt(7), KNI_GetParameterAsInt(8), w, h,
		        KNI_GetParameterAsInt(11), KNI_GetParameterAsInt(12),
		        KNI_GetParameterAsBoolean(13), (uint32_t)KNI_GetParameterAsInt(14));
	KNI_EndHandles();
	KNI_ReturnVoid();
}

static const int PASS_X[7] = {0, 4, 0, 2, 0, 1, 0}, PASS_Y[7] = {0, 0, 4, 0, 2, 0, 1};
static const int PASS_DX[7] = {8, 8, 4, 4, 2, 2, 1}, PASS_DY[7] = {8, 8, 8, 4, 4, 2, 2};

/* pngDecode(zdata, zlen, w, h, depth, color, interlace, palette, trns, hasTrans, transColor,
   px, zoff): alpha flags from gfx_png_pass, -1 when it can't. */
jint Java_fw89_midp_Native_pngDecode(void) {
	jint zlen = KNI_GetParameterAsInt(2), w = KNI_GetParameterAsInt(3);
	jint h = KNI_GetParameterAsInt(4), depth = KNI_GetParameterAsInt(5);
	jint color = KNI_GetParameterAsInt(6), interlace = KNI_GetParameterAsInt(7);
	jboolean has_trans = KNI_GetParameterAsBoolean(10);
	jint trans_color = KNI_GetParameterAsInt(11), zoff = KNI_GetParameterAsInt(13);
	jint dlen, plen, tlen, xlen;
	int ret = -1;

	int channels = color == 0 ? 1 : color == 2 ? 3 : color == 3 ? 1 : color == 4 ? 2 :
	               color == 6 ? 4 : 0;
	bool depth_ok = depth == 8 || (depth == 16 && color != 3) ||
	                ((depth == 1 || depth == 2 || depth == 4) && (color == 0 || color == 3));
	if (!channels || !depth_ok || interlace < 0 || interlace > 1 || w <= 0 || h <= 0 || w > 4096 ||
	    h > 4096)
		KNI_ReturnInt(-1);
	/* The size of the inflated data: every pass's rows, a filter byte each. */
	size_t need = 0;
	for (int pass = interlace ? 0 : 6; pass < 7; pass++) {
		int x0 = interlace ? PASS_X[pass] : 0, y0 = interlace ? PASS_Y[pass] : 0;
		int dx = interlace ? PASS_DX[pass] : 1, dy = interlace ? PASS_DY[pass] : 1;
		size_t pw = w > x0 ? (size_t)(w - x0 + dx - 1) / dx : 0;
		size_t ph = h > y0 ? (size_t)(h - y0 + dy - 1) / dy : 0;
		if (pw && ph)
			need += ph * (1 + ((pw * channels * depth + 7) >> 3));
	}

	KNI_StartHandles(4);
	KNI_DeclareHandle(zdata);
	KNI_DeclareHandle(palette);
	KNI_DeclareHandle(trns);
	KNI_DeclareHandle(px);
	KNI_GetParameterAsObject(1, zdata);
	KNI_GetParameterAsObject(8, palette);
	KNI_GetParameterAsObject(9, trns);
	KNI_GetParameterAsObject(12, px);
	const uint8_t *z = java_array(zdata, 'B', &dlen);
	const int32_t *pal = java_array(palette, 'I', &plen);
	const uint8_t *t = java_array(trns, 'B', &tlen);
	int32_t *out = java_array(px, 'I', &xlen);
	uint8_t *raw = NULL;
	if (z && out && zoff >= 0 && zlen > 0 && zoff <= dlen - zlen && (int64_t)w * h <= xlen)
		raw = java_inflate(z + zoff, (size_t)zlen, need, JAVA_IDAT);
	if (raw) {
		size_t pos = 0;
		ret = 0;
		for (int pass = interlace ? 0 : 6; pass < 7 && ret >= 0; pass++) {
			int x0 = interlace ? PASS_X[pass] : 0, y0 = interlace ? PASS_Y[pass] : 0;
			int dx = interlace ? PASS_DX[pass] : 1, dy = interlace ? PASS_DY[pass] : 1;
			int pw = w > x0 ? (w - x0 + dx - 1) / dx : 0;
			if (pw <= 0 || h <= y0)
				continue;
			int r = gfx_png_pass(raw, need, &pos, out, w, h, pw, x0, y0, dx, dy, depth, color,
			        pal, pal ? plen : 0, t, t ? tlen : 0, has_trans, trans_color);
			ret = r < 0 ? -1 : ret | r;
		}
	}
	free(raw);
	KNI_EndHandles();
	KNI_ReturnInt(ret);
}
