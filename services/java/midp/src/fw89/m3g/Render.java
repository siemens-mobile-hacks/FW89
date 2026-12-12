/* SPDX-License-Identifier: MIT */
package fw89.m3g;

/*
 * The natives of FW89's M3G (javax.microedition.m3g, doc/java.md "M3G"): the per-vertex and
 * per-pixel work, in services/java/src/m3g*.c. The layout of the state arrays below is
 * services/java/src/m3g.h's; the two change together.
 */
public final class Render {
	private Render() {
	}

	/* int state: st[] */
	public static final int S_FLAGS = 0;
	public static final int S_VP_X = 1, S_VP_Y = 2, S_VP_W = 3, S_VP_H = 4;
	public static final int S_CLIP_X0 = 5, S_CLIP_Y0 = 6, S_CLIP_X1 = 7, S_CLIP_Y1 = 8;
	public static final int S_COUNT = 9;
	public static final int S_POS_TYPE = 10, S_NRM_TYPE = 11, S_COL_TYPE = 12, S_COL_COMPS = 13;
	public static final int S_DEFAULT_COLOR = 14;
	public static final int S_BLEND = 15;
	public static final int S_ALPHA_REF = 16;
	public static final int S_CULL = 17;
	public static final int S_FOG_MODE = 18, S_FOG_COLOR = 19;
	public static final int S_MAT_AMBIENT = 20, S_MAT_DIFFUSE = 21, S_MAT_EMISSIVE = 22,
			S_MAT_SPECULAR = 23;
	public static final int S_NLIGHTS = 24;
	public static final int S_ALPHA_FACTOR = 25;
	public static final int S_TEX = 26, S_TEX_SIZE = 10;
	public static final int TX_ON = 0, TX_W = 1, TX_H = 2, TX_FMT = 3, TX_FUNC = 4,
			TX_BLEND_COLOR = 5, TX_WRAP = 6, TX_FILTER = 7, TX_TYPE = 8, TX_COMPS = 9;
	public static final int S_SIZE = S_TEX + 2 * S_TEX_SIZE;

	/* float state: fl[] */
	public static final int L_MV = 0, L_NM = 12, L_PROJ = 21;
	public static final int L_POS_SCALE = 37, L_POS_BIAS = 38;
	public static final int L_DEPTH_NEAR = 41, L_DEPTH_FAR = 42;
	public static final int L_SHININESS = 43;
	public static final int L_FOG_NEAR = 44, L_FOG_FAR = 45, L_FOG_DENSITY = 46;
	public static final int L_OFFSET_FACTOR = 47, L_OFFSET_UNITS = 48;
	/* per texture unit: scale, bias x y z, then rows s, t, q of its matrix */
	public static final int L_TEX = 49, L_TEX_SIZE = 16;
	/* per light: mode, r g b (times intensity), position, direction (to the light for a
	   directional one, the spot's axis for a spot), cos of the spot angle, spot exponent,
	   attenuation constant, linear, quadratic */
	public static final int L_LIGHTS = L_TEX + 2 * L_TEX_SIZE, L_LIGHT_SIZE = 16;
	public static final int MAX_LIGHTS = 8;
	public static final int L_SIZE = L_LIGHTS + MAX_LIGHTS * L_LIGHT_SIZE;

	public static final int F_DEPTH_TEST = 1, F_DEPTH_WRITE = 2, F_COLOR_WRITE = 4,
			F_ALPHA_WRITE = 8, F_LIGHTING = 16, F_TWO_SIDED = 32, F_LOCAL_VIEWER = 64,
			F_PERSPECTIVE = 128, F_FLAT = 256, F_CW = 512, F_TRACKING = 1024,
			F_TARGET_ALPHA = 2048, F_DEPTH_BUFFER = 4096;

	/* Blending, as S_BLEND */
	public static final int B_REPLACE = 0, B_ALPHA = 1, B_ALPHA_ADD = 2, B_MODULATE = 3,
			B_MODULATE_X2 = 4;

	/* The ints of scratch a draw of n vertices needs. */
	public static final int VERTEX_INTS = 20;

	/* Draws the triangle strips (indices, lengths) of the vertices; tex0, tex1 are the
	   textures' ARGB pixels when enabled. */
	public static native void draw(int[] dst, int scan, short[] depth, int[] st, float[] fl,
			Object pos, Object nrm, Object col, Object tc0, Object tc1, int[] tex0, int[] tex1,
			int[] indices, int[] lengths, int[] scratch);

	/* Fills [x0, x1) x [y0, y1) of the colour (when color) and of the depth buffer with its
	   far value (when depth). */
	public static native void clear(int[] dst, int scan, short[] depth, int x0, int y0, int x1,
			int y1, int argb, boolean color, boolean depthClear, boolean targetAlpha);

	/* The background image's crop rectangle scaled onto the viewport, the colour where BORDER
	   leaves it (when color is set); clipped to (cx0, cy0)-(cx1, cy1). */
	public static native void background(int[] dst, int scan, int[] st, int[] img);

	public static final int BG_VX = 0, BG_VY = 1, BG_VW = 2, BG_VH = 3, BG_CX0 = 4, BG_CY0 = 5,
			BG_CX1 = 6, BG_CY1 = 7, BG_IW = 8, BG_IH = 9, BG_CROP_X = 10, BG_CROP_Y = 11,
			BG_CROP_W = 12, BG_CROP_H = 13, BG_REPEAT_X = 14, BG_REPEAT_Y = 15, BG_COLOR = 16,
			BG_COLOR_CLEAR = 17, BG_TARGET_ALPHA = 18, BG_SIZE = 19;

	/* A sprite: the crop of img stretched over a screen rectangle at one depth. */
	public static native void sprite(int[] dst, int scan, short[] depth, int[] img, int[] st);

	public static final int SP_X0 = 0, SP_Y0 = 1, SP_X1 = 2, SP_Y1 = 3, /* 16ths of a pixel */
			SP_CX0 = 4, SP_CY0 = 5, SP_CX1 = 6, SP_CY1 = 7, SP_IW = 8, SP_IH = 9, SP_CROP_X = 10,
			SP_CROP_Y = 11, SP_CROP_W = 12, SP_CROP_H = 13, SP_DEPTH = 14, SP_FLAGS = 15,
			SP_BLEND = 16, SP_ALPHA_REF = 17, SP_FOG = 18, SP_FOG_COLOR = 19, SP_ALPHA = 20,
			SP_FORMAT_ALPHA = 21, SP_SIZE = 22;

	/* out[i] (+)= src[i] * w / 256 for i < n; src's type: 1 bytes, 2 shorts, 4 ints, |16
	   for unsigned bytes; w in 65536ths. */
	public static native void morph(int[] out, Object src, int type, int n, int w, boolean first);

	/* Skinning: every vertex the weighted mean of its bones' 3x4 matrices (mats, 12 floats
	   each, one more at the end for vertices no bone moves) times its position; ranges holds
	   first, count, weight per bone. */
	public static native void skin(int[] pos, int[] nrm, Object srcPos, int posType,
			Object srcNrm, int nrmType, int n, float[] mats, int[] ranges, int bones, int[] wsum);

	/* zlib data into dst: the bytes written, or -1. */
	public static native int inflate(byte[] src, int off, int len, byte[] dst);
}
