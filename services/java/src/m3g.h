/* SPDX-License-Identifier: MIT */
/*
 * FW89's M3G renderer (doc/java.md "M3G"): the vertex pipeline and the rasteriser behind
 * javax.microedition.m3g, in fixed point (the ARM926 has no FPU). m3g_kni.c checks the Java
 * arrays and calls these; the host tests (test/host/java/test_m3g.c) call them directly.
 * The state layout is fw89.m3g.Render's (services/java/midp/src/fw89/m3g/Render.java).
 */
#ifndef FW89_JAVA_M3G_H
#define FW89_JAVA_M3G_H

#include <stdbool.h>
#include <stdint.h>

enum {
	S_FLAGS = 0,
	S_VP_X = 1,
	S_VP_Y = 2,
	S_VP_W = 3,
	S_VP_H = 4,
	S_CLIP_X0 = 5,
	S_CLIP_Y0 = 6,
	S_CLIP_X1 = 7,
	S_CLIP_Y1 = 8,
	S_COUNT = 9,
	S_POS_TYPE = 10,
	S_NRM_TYPE = 11,
	S_COL_TYPE = 12,
	S_COL_COMPS = 13,
	S_DEFAULT_COLOR = 14,
	S_BLEND = 15,
	S_ALPHA_REF = 16,
	S_CULL = 17,
	S_FOG_MODE = 18,
	S_FOG_COLOR = 19,
	S_MAT_AMBIENT = 20,
	S_MAT_DIFFUSE = 21,
	S_MAT_EMISSIVE = 22,
	S_MAT_SPECULAR = 23,
	S_NLIGHTS = 24,
	S_ALPHA_FACTOR = 25,
	S_TEX = 26,
	S_TEX_SIZE = 10,
	TX_ON = 0,
	TX_W = 1,
	TX_H = 2,
	TX_FMT = 3,
	TX_FUNC = 4,
	TX_BLEND_COLOR = 5,
	TX_WRAP = 6,
	TX_FILTER = 7,
	TX_TYPE = 8,
	TX_COMPS = 9,
	S_SIZE = S_TEX + 2 * S_TEX_SIZE,
};

enum {
	L_MV = 0,
	L_NM = 12,
	L_PROJ = 21,
	L_POS_SCALE = 37,
	L_POS_BIAS = 38,
	L_DEPTH_NEAR = 41,
	L_DEPTH_FAR = 42,
	L_SHININESS = 43,
	L_FOG_NEAR = 44,
	L_FOG_FAR = 45,
	L_FOG_DENSITY = 46,
	L_OFFSET_FACTOR = 47,
	L_OFFSET_UNITS = 48,
	L_TEX = 49,
	L_TEX_SIZE = 16,
	L_LIGHTS = L_TEX + 2 * L_TEX_SIZE,
	L_LIGHT_SIZE = 16,
	M3G_MAX_LIGHTS = 8,
	L_SIZE = L_LIGHTS + M3G_MAX_LIGHTS * L_LIGHT_SIZE,
};

enum {
	F_DEPTH_TEST = 1,
	F_DEPTH_WRITE = 2,
	F_COLOR_WRITE = 4,
	F_ALPHA_WRITE = 8,
	F_LIGHTING = 16,
	F_TWO_SIDED = 32,
	F_LOCAL_VIEWER = 64,
	F_PERSPECTIVE = 128,
	F_FLAT = 256,
	F_CW = 512,
	F_TRACKING = 1024,
	F_TARGET_ALPHA = 2048,
	F_DEPTH_BUFFER = 4096,
};

enum {
	B_REPLACE = 0,
	B_ALPHA = 1,
	B_ALPHA_ADD = 2,
	B_MODULATE = 3,
	B_MODULATE_X2 = 4
};

/* JSR-184's constants the renderer reads. */
enum {
	M3G_ALPHA = 96,
	M3G_LUMINANCE = 97,
	M3G_LUMINANCE_ALPHA = 98,
	M3G_RGB = 99,
	M3G_RGBA = 100,
	M3G_FUNC_ADD = 224,
	M3G_FUNC_BLEND = 225,
	M3G_FUNC_DECAL = 226,
	M3G_FUNC_MODULATE = 227,
	M3G_FUNC_REPLACE = 228,
	M3G_LIGHT_AMBIENT = 128,
	M3G_LIGHT_DIRECTIONAL = 129,
	M3G_LIGHT_OMNI = 130,
	M3G_LIGHT_SPOT = 131,
};

enum {
	BG_VX = 0,
	BG_VY,
	BG_VW,
	BG_VH,
	BG_CX0,
	BG_CY0,
	BG_CX1,
	BG_CY1,
	BG_IW,
	BG_IH,
	BG_CROP_X,
	BG_CROP_Y,
	BG_CROP_W,
	BG_CROP_H,
	BG_REPEAT_X,
	BG_REPEAT_Y,
	BG_COLOR,
	BG_COLOR_CLEAR,
	BG_TARGET_ALPHA,
	BG_SIZE,
};

enum {
	SP_X0 = 0,
	SP_Y0,
	SP_X1,
	SP_Y1,
	SP_CX0,
	SP_CY0,
	SP_CX1,
	SP_CY1,
	SP_IW,
	SP_IH,
	SP_CROP_X,
	SP_CROP_Y,
	SP_CROP_W,
	SP_CROP_H,
	SP_DEPTH,
	SP_FLAGS,
	SP_BLEND,
	SP_ALPHA_REF,
	SP_FOG,
	SP_FOG_COLOR,
	SP_ALPHA,
	SP_FORMAT_ALPHA,
	SP_SIZE,
};

/* The ints of scratch per vertex (Render.VERTEX_INTS). */
#define M3G_VERTEX_INTS 20

/* An attribute array: bytes (type 1), shorts (2) or ints (4), |16 for unsigned bytes. */
struct m3g_array {
	const void *p;
	int type;
	int comps;
};

struct m3g_target {
	uint32_t *px;
	int scan;
	uint16_t *depth; /* scan pixels per line too, or NULL */
};

struct m3g_draw {
	const int32_t *st;
	const float *fl;
	struct m3g_array pos, nrm, col, tc[2];
	const uint32_t *tex[2];
	const int32_t *indices, *lengths;
	int nlengths;
	int32_t *scratch;
};

/* The caller checks array lengths against st and strip lengths against the
   index array (m3g_kni.c). m3g_draw checks the indices against S_COUNT. */
void m3g_draw(const struct m3g_target *t, const struct m3g_draw *d);
void m3g_clear(const struct m3g_target *t, int x0, int y0, int x1, int y1, uint32_t argb,
        bool color, bool depth, bool target_alpha);
void m3g_background(const struct m3g_target *t, const int32_t *st, const uint32_t *img);
void m3g_sprite(const struct m3g_target *t, const uint32_t *img, const int32_t *st);
void m3g_morph(int32_t *out, const void *src, int type, int n, int32_t w, bool first);
/* wsum holds two int32_t words per vertex. */
void m3g_skin(int32_t *pos, int32_t *nrm, const void *src_pos, int pos_type, const void *src_nrm,
        int nrm_type, int n, const float *mats, const int32_t *ranges, int bones, int32_t *wsum);

#endif
