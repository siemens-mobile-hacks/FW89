/* SPDX-License-Identifier: MIT */
/*
 * The natives of fw89.m3g.Render (doc/java.md "M3G"): every array is checked against its
 * type and the counts it will be read with, then m3g.c draws. A call that does not fit does
 * nothing (the class is public, so a MIDlet could call it with anything).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <kni.h>
#include <sni.h>

#include "lodepng.h"

#include "m3g.h"

#ifdef LODEPNG_COMPILE_ALLOCATORS
#define lodepng_free free
#else
void lodepng_free(void *ptr);
#endif

#define FW89_M3G_NATIVES(X) \
	X(draw, void)           \
	X(clear, void) X(background, void) X(sprite, void) X(morph, void) X(skin, void) X(inflate, jint)

#define DECLARE(n, t) t Java_fw89_m3g_Render_##n(void);
FW89_M3G_NATIVES(DECLARE)
#undef DECLARE

void *fw89_m3g_lookup_native(const char *name) {
	static const struct {
		const char *name;
		void *fn;
	} table[] = {
#define ENTRY(n, t) {"Java_fw89_m3g_Render_" #n, (void *)Java_fw89_m3g_Render_##n},
	        FW89_M3G_NATIVES(ENTRY)
#undef ENTRY
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (strcmp(table[i].name, name) == 0)
			return table[i].fn;
	}
	return NULL;
}

/*
 * The classes of the arrays. KNI_FindClass allocates on the Java heap, and a collection moves the
 * arrays: a native finds the classes before it takes the first address, and nothing it calls
 * after that allocates.
 */
struct types {
	jclass b, s, i, f;
};

#define TYPE_HANDLES 4

/* Declares and fills the struct types ty in the native's handle block. */
#define FIND_TYPES(ty)                             \
	KNI_DeclareHandle(ty##_b);                     \
	KNI_DeclareHandle(ty##_s);                     \
	KNI_DeclareHandle(ty##_i);                     \
	KNI_DeclareHandle(ty##_f);                     \
	KNI_FindClass("[B", ty##_b);                   \
	KNI_FindClass("[S", ty##_s);                   \
	KNI_FindClass("[I", ty##_i);                   \
	KNI_FindClass("[F", ty##_f);                   \
	const struct types ty = {ty##_b, ty##_s, ty##_i, ty##_f}

/* The array of handle arr when it is of the class cls: its elements in *len. */
static void *typed(jobject arr, jclass cls, jint *len) {
	*len = 0;
	if (KNI_IsNullHandle(arr) || KNI_IsNullHandle(cls) || !KNI_IsInstanceOf(arr, cls))
		return NULL;
	*len = KNI_GetArrayLength(arr);
	return *len > 0 ? SNI_GetRawArrayPointer(arr) : NULL;
}

/* Whether a native would write to an array (out) that it also reads its bounds from (in): they
   were checked once, before the first write. */
static bool aliased(jobject out, jobject in) {
	return !KNI_IsNullHandle(out) && KNI_IsSameObject(out, in);
}

static jclass class_of(const struct types *ty, int type) {
	switch (type & 15) {
		case 1:
			return ty->b;
		case 2:
			return ty->s;
		case 4:
			return ty->i;
	}
	return NULL;
}

/* An attribute array of type and comps per vertex for count vertices, or false. */
static bool attr(const struct types *ty, jobject h, int type, int comps, int count,
        struct m3g_array *a) {
	jclass cls = class_of(ty, type);
	jint len;
	if (!cls || ((type & 16) && (type & 15) != 1) || (type & ~31))
		return false;
	a->p = typed(h, cls, &len);
	a->type = type;
	a->comps = comps;
	return a->p && (int64_t)count * comps <= len;
}

static bool pow2(int v) {
	return v > 0 && v <= 1024 && (v & (v - 1)) == 0;
}

/* draw(dst, scan, depth, st, fl, pos, nrm, col, tc0, tc1, tex0, tex1, indices, lengths,
   scratch) */
void Java_fw89_m3g_Render_draw(void) {
	jint scan = KNI_GetParameterAsInt(2);
	jint dlen, zlen, slen, flen, t0len, t1len, ilen, llen, xlen;

	KNI_StartHandles(14 + TYPE_HANDLES);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(depth);
	KNI_DeclareHandle(sth);
	KNI_DeclareHandle(flh);
	KNI_DeclareHandle(pos);
	KNI_DeclareHandle(nrm);
	KNI_DeclareHandle(col);
	KNI_DeclareHandle(tc0);
	KNI_DeclareHandle(tc1);
	KNI_DeclareHandle(tex0);
	KNI_DeclareHandle(tex1);
	KNI_DeclareHandle(ind);
	KNI_DeclareHandle(lens);
	KNI_DeclareHandle(scr);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(3, depth);
	KNI_GetParameterAsObject(4, sth);
	KNI_GetParameterAsObject(5, flh);
	KNI_GetParameterAsObject(6, pos);
	KNI_GetParameterAsObject(7, nrm);
	KNI_GetParameterAsObject(8, col);
	KNI_GetParameterAsObject(9, tc0);
	KNI_GetParameterAsObject(10, tc1);
	KNI_GetParameterAsObject(11, tex0);
	KNI_GetParameterAsObject(12, tex1);
	KNI_GetParameterAsObject(13, ind);
	KNI_GetParameterAsObject(14, lens);
	KNI_GetParameterAsObject(15, scr);
	FIND_TYPES(ty);

	struct m3g_target t;
	struct m3g_draw d;
	memset(&d, 0, sizeof(d));
	t.px = typed(dst, ty.i, &dlen);
	t.scan = scan;
	t.depth = typed(depth, ty.s, &zlen);
	const int32_t *st = typed(sth, ty.i, &slen);
	const float *fl = typed(flh, ty.f, &flen);
	const int32_t *indices = typed(ind, ty.i, &ilen);
	const int32_t *lengths = typed(lens, ty.i, &llen);
	int32_t *scratch = typed(scr, ty.i, &xlen);
	bool ok = t.px && scan > 0 && st && slen >= S_SIZE && fl && flen >= L_SIZE && indices &&
	          lengths && scratch && !aliased(dst, sth) && !aliased(dst, ind) &&
	          !aliased(dst, lens) && !aliased(dst, scr) && !aliased(scr, sth) &&
	          !aliased(scr, ind) && !aliased(scr, lens);
	if (ok && t.depth && zlen < dlen)
		t.depth = NULL;
	int count = ok ? st[S_COUNT] : 0;
	if (ok) {
		int rows = dlen / scan;
		ok = count > 0 && count <= 65536 && (int64_t)count * M3G_VERTEX_INTS <= xlen &&
		     st[S_CLIP_X0] >= 0 && st[S_CLIP_Y0] >= 0 && st[S_CLIP_X1] <= scan &&
		     st[S_CLIP_Y1] <= rows && st[S_VP_W] > 0 && st[S_VP_H] > 0 && st[S_VP_W] <= 4096 &&
		     st[S_VP_H] <= 4096;
	}
	if (ok)
		ok = attr(&ty, pos, st[S_POS_TYPE], 3, count, &d.pos) && (st[S_POS_TYPE] & 16) == 0;
	if (ok && (st[S_FLAGS] & F_LIGHTING))
		ok = attr(&ty, nrm, st[S_NRM_TYPE], 3, count, &d.nrm) && (st[S_NRM_TYPE] & 16) == 0;
	if (ok && st[S_COL_TYPE]) {
		int ct = st[S_COL_TYPE], cc = st[S_COL_COMPS];
		ok = (ct == 1 || ct == 4) && (cc == 3 || cc == 4) &&
		     attr(&ty, col, ct == 1 ? 17 : 4, cc, count, &d.col);
	}
	if (ok && st[S_NLIGHTS] > M3G_MAX_LIGHTS)
		ok = false;
	jobject tch[2] = {tc0, tc1}, texh[2] = {tex0, tex1};
	jint *tl[2] = {&t0len, &t1len};
	for (int u = 0; ok && u < 2; u++) {
		const int32_t *ts = &st[S_TEX + u * S_TEX_SIZE];
		if (!ts[TX_ON])
			continue;
		int w = ts[TX_W], h = ts[TX_H], comps = ts[TX_COMPS];
		d.tex[u] = typed(texh[u], ty.i, tl[u]);
		ok = pow2(w) && pow2(h) && d.tex[u] && (int64_t)w * h <= *tl[u] &&
		     (comps == 2 || comps == 3) &&
		     attr(&ty, tch[u], ts[TX_TYPE], comps, count, &d.tc[u]) &&
		     (ts[TX_TYPE] & 16) == 0;
	}
	if (ok) {
		int64_t total = 0;
		for (int i = 0; i < llen && ok; i++) {
			ok = lengths[i] >= 0;
			total += lengths[i];
		}
		ok = ok && total <= ilen;
		for (int64_t i = 0; ok && i < total; i++)
			ok = indices[i] >= 0 && indices[i] < count;
	}
	if (ok) {
		d.st = st;
		d.fl = fl;
		d.indices = indices;
		d.lengths = lengths;
		d.nlengths = llen;
		d.scratch = scratch;
		m3g_draw(&t, &d);
	}
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* An empty rectangle is not in the picture: its width may wrap to a positive one in m3g.c. */
static bool rect_in(int x0, int y0, int x1, int y1, int scan, jint len) {
	return x1 > x0 && y1 > y0 && x0 >= 0 && y0 >= 0 && x1 <= scan && (int64_t)y1 * scan <= len;
}

/* clear(dst, scan, depth, x0, y0, x1, y1, argb, color, depth, targetAlpha) */
void Java_fw89_m3g_Render_clear(void) {
	jint scan = KNI_GetParameterAsInt(2);
	jint x0 = KNI_GetParameterAsInt(4), y0 = KNI_GetParameterAsInt(5);
	jint x1 = KNI_GetParameterAsInt(6), y1 = KNI_GetParameterAsInt(7);
	jint argb = KNI_GetParameterAsInt(8);
	jboolean color = KNI_GetParameterAsBoolean(9), dz = KNI_GetParameterAsBoolean(10);
	jboolean ta = KNI_GetParameterAsBoolean(11);
	jint dlen, zlen;

	KNI_StartHandles(2 + TYPE_HANDLES);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(depth);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(3, depth);
	FIND_TYPES(ty);
	struct m3g_target t;
	t.px = typed(dst, ty.i, &dlen);
	t.scan = scan;
	t.depth = typed(depth, ty.s, &zlen);
	if (t.depth && zlen < dlen)
		t.depth = NULL;
	if (t.px && rect_in(x0, y0, x1, y1, scan, dlen))
		m3g_clear(&t, x0, y0, x1, y1, (uint32_t)argb, color, dz, ta);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* background(dst, scan, st, img) */
void Java_fw89_m3g_Render_background(void) {
	jint scan = KNI_GetParameterAsInt(2), dlen, slen, ilen;

	KNI_StartHandles(3 + TYPE_HANDLES);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(sth);
	KNI_DeclareHandle(img);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(3, sth);
	KNI_GetParameterAsObject(4, img);
	FIND_TYPES(ty);
	struct m3g_target t = {typed(dst, ty.i, &dlen), scan, NULL};
	const int32_t *st = typed(sth, ty.i, &slen);
	const uint32_t *im = typed(img, ty.i, &ilen);
	if (t.px && st && im && !aliased(dst, sth) && slen >= BG_SIZE && st[BG_IW] > 0 &&
	        st[BG_IW] <= 32767 && st[BG_IH] > 0 && (int64_t)st[BG_IW] * st[BG_IH] <= ilen && st[BG_VW] > 0 &&
	        st[BG_VH] > 0 && rect_in(st[BG_CX0], st[BG_CY0], st[BG_CX1], st[BG_CY1], scan, dlen))
		m3g_background(&t, st, im);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* sprite(dst, scan, depth, img, st) */
void Java_fw89_m3g_Render_sprite(void) {
	jint scan = KNI_GetParameterAsInt(2), dlen, zlen, ilen, slen;

	KNI_StartHandles(4 + TYPE_HANDLES);
	KNI_DeclareHandle(dst);
	KNI_DeclareHandle(depth);
	KNI_DeclareHandle(img);
	KNI_DeclareHandle(sth);
	KNI_GetParameterAsObject(1, dst);
	KNI_GetParameterAsObject(3, depth);
	KNI_GetParameterAsObject(4, img);
	KNI_GetParameterAsObject(5, sth);
	FIND_TYPES(ty);
	struct m3g_target t;
	t.px = typed(dst, ty.i, &dlen);
	t.scan = scan;
	t.depth = typed(depth, ty.s, &zlen);
	if (t.depth && zlen < dlen)
		t.depth = NULL;
	const uint32_t *im = typed(img, ty.i, &ilen);
	const int32_t *st = typed(sth, ty.i, &slen);
	if (t.px && im && st && !aliased(dst, sth) && slen >= SP_SIZE && st[SP_IW] > 0 &&
	        st[SP_IH] > 0 && (int64_t)st[SP_IW] * st[SP_IH] <= ilen &&
	        rect_in(st[SP_CX0], st[SP_CY0], st[SP_CX1], st[SP_CY1], scan, dlen))
		m3g_sprite(&t, im, st);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* morph(out, src, type, n, w, first) */
void Java_fw89_m3g_Render_morph(void) {
	jint type = KNI_GetParameterAsInt(3), n = KNI_GetParameterAsInt(4);
	jint w = KNI_GetParameterAsInt(5);
	jboolean first = KNI_GetParameterAsBoolean(6);
	jint olen;
	struct m3g_array a;

	KNI_StartHandles(2 + TYPE_HANDLES);
	KNI_DeclareHandle(out);
	KNI_DeclareHandle(src);
	KNI_GetParameterAsObject(1, out);
	KNI_GetParameterAsObject(2, src);
	FIND_TYPES(ty);
	int32_t *o = typed(out, ty.i, &olen);
	if (o && n > 0 && n <= olen && attr(&ty, src, type, 1, n, &a))
		m3g_morph(o, a.p, type, n, w, first);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* skin(pos, nrm, srcPos, posType, srcNrm, nrmType, n, mats, ranges, bones, wsum) */
void Java_fw89_m3g_Render_skin(void) {
	jint ptype = KNI_GetParameterAsInt(4), ntype = KNI_GetParameterAsInt(6);
	jint n = KNI_GetParameterAsInt(7), bones = KNI_GetParameterAsInt(10);
	jint plen, nlen, mlen, rlen, wlen;
	struct m3g_array sp, sn = {NULL, 0, 0};

	KNI_StartHandles(7 + TYPE_HANDLES);
	KNI_DeclareHandle(pos);
	KNI_DeclareHandle(nrm);
	KNI_DeclareHandle(spos);
	KNI_DeclareHandle(snrm);
	KNI_DeclareHandle(mats);
	KNI_DeclareHandle(ranges);
	KNI_DeclareHandle(wsum);
	KNI_GetParameterAsObject(1, pos);
	KNI_GetParameterAsObject(2, nrm);
	KNI_GetParameterAsObject(3, spos);
	KNI_GetParameterAsObject(5, snrm);
	KNI_GetParameterAsObject(8, mats);
	KNI_GetParameterAsObject(9, ranges);
	KNI_GetParameterAsObject(11, wsum);
	FIND_TYPES(ty);
	int32_t *p = typed(pos, ty.i, &plen);
	int32_t *q = typed(nrm, ty.i, &nlen);
	const float *m = typed(mats, ty.f, &mlen);
	const int32_t *r = typed(ranges, ty.i, &rlen);
	int32_t *w = typed(wsum, ty.i, &wlen);
	bool ok = p && m && r && w && !aliased(pos, ranges) && !aliased(nrm, ranges) &&
	          !aliased(wsum, ranges) && !aliased(wsum, pos) && !aliased(wsum, nrm) && n > 0 &&
	          n <= 65536 && bones >= 0 && bones <= 65536 &&
	          (int64_t)n * 3 <= plen && 2 * n <= wlen && (int64_t)(bones + 1) * 12 <= mlen &&
	          (int64_t)bones * 3 <= rlen && attr(&ty, spos, ptype, 3, n, &sp) && !(ptype & 16);
	if (ok && q)
		ok = (int64_t)n * 3 <= nlen && attr(&ty, snrm, ntype, 3, n, &sn) && !(ntype & 16);
	if (ok)
		m3g_skin(p, q, sp.p, ptype, q ? sn.p : NULL, ntype, n, m, r, bones, w);
	KNI_EndHandles();
	KNI_ReturnVoid();
}

/* inflate(src, off, len, dst): the bytes written, or -1 */
jint Java_fw89_m3g_Render_inflate(void) {
	jint off = KNI_GetParameterAsInt(2), len = KNI_GetParameterAsInt(3);
	jint slen, dlen;
	jint ret = -1;

	KNI_StartHandles(2 + TYPE_HANDLES);
	KNI_DeclareHandle(src);
	KNI_DeclareHandle(dst);
	KNI_GetParameterAsObject(1, src);
	KNI_GetParameterAsObject(4, dst);
	FIND_TYPES(ty);
	const uint8_t *s = typed(src, ty.b, &slen);
	uint8_t *d = typed(dst, ty.b, &dlen);
	if (s && d && off >= 0 && len > 0 && (int64_t)off + len <= slen) {
		unsigned char *out = NULL;
		size_t outlen = 0;
		LodePNGDecompressSettings set;
		lodepng_decompress_settings_init(&set);
		set.max_output_size = (size_t)dlen;
		if (lodepng_zlib_decompress(&out, &outlen, s + off, (size_t)len, &set) == 0 &&
		        outlen <= (size_t)dlen) {
			memcpy(d, out, outlen);
			ret = (jint)outlen;
		}
		lodepng_free(out);
	}
	KNI_EndHandles();
	KNI_ReturnInt(ret);
}
