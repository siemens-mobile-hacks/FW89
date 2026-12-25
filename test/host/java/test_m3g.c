/* SPDX-License-Identifier: MIT */
/*
 * FW89's M3G renderer (services/java/src/m3g.c) against a reference written here in doubles:
 * every pixel of a scene is solved with 2D homogeneous rasterisation (no clipping, no fixed
 * point, perspective-correct by construction), and the fixed-point renderer must agree but
 * for a few pixels at the edges. Then the lighting, fog, blending, sprites, backgrounds,
 * morphing and skinning against their formulas. With an argument, the scenes are written
 * there as PPM pictures.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m3g.h"
#include "m3g_fixed.h"

#define W 96
#define H 128

static int failures;
static const char *outdir;

#define CHECK(cond, ...)                                \
	do {                                                \
		if (!(cond)) {                                  \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);                        \
			printf("\n");                               \
			failures++;                                 \
		}                                               \
	} while (0)

static uint32_t px[W * H], ref[W * H];
static uint16_t zb[W * H];
static double rz[W * H];
static int32_t st[S_SIZE];
static float fl[L_SIZE];
static int32_t scratch[256 * M3G_VERTEX_INTS];

static void perspective(float *m, float fovy, float aspect, float n, float f) {
	memset(m, 0, 16 * sizeof(float));
	float h = tanf(fovy * 3.14159265f / 360.0f);
	m[0] = 1 / (aspect * h);
	m[5] = 1 / h;
	m[10] = -(f + n) / (f - n);
	m[11] = -2 * f * n / (f - n);
	m[14] = -1;
}

static void scene(void) {
	memset(st, 0, sizeof(st));
	memset(fl, 0, sizeof(fl));
	st[S_FLAGS] = F_COLOR_WRITE | F_ALPHA_WRITE | F_DEPTH_TEST | F_DEPTH_WRITE | F_DEPTH_BUFFER |
	              F_PERSPECTIVE;
	st[S_VP_W] = W;
	st[S_VP_H] = H;
	st[S_CLIP_X1] = W;
	st[S_CLIP_Y1] = H;
	st[S_DEFAULT_COLOR] = (int32_t)0xffffffff;
	st[S_ALPHA_FACTOR] = 65536;
	fl[L_MV] = fl[L_MV + 5] = fl[L_MV + 10] = 1;
	perspective(&fl[L_PROJ], 60, (float)W / H, 1, 100);
	fl[L_POS_SCALE] = 1;
	fl[L_DEPTH_FAR] = 1;
	for (int i = 0; i < W * H; i++) {
		px[i] = ref[i] = 0xff000000;
		zb[i] = 0xffff;
		rz[i] = 1.0;
	}
}

static void save(const char *name, const uint32_t *p) {
	if (!outdir)
		return;
	char path[512];
	snprintf(path, sizeof(path), "%s/%s.ppm", outdir, name);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (int i = 0; i < W * H; i++) {
		unsigned char c[3] = {p[i] >> 16 & 255, p[i] >> 8 & 255, p[i] & 255};
		fwrite(c, 1, 3, f);
	}
	fclose(f);
}

/* --- the reference ------------------------------------------------------------------------ */

struct rvx {
	double c[4]; /* clip */
	double a[8]; /* r g b a, s t (texels) */
};

/* The modelview and projection of st/fl in doubles. */
static void ref_transform(const float *p, struct rvx *o) {
	double e[4];
	for (int r = 0; r < 3; r++)
		e[r] = fl[L_MV + r * 4] * p[0] + fl[L_MV + r * 4 + 1] * p[1] + fl[L_MV + r * 4 + 2] * p[2] +
		       fl[L_MV + r * 4 + 3];
	e[3] = 1;
	for (int r = 0; r < 4; r++) {
		o->c[r] = 0;
		for (int k = 0; k < 4; k++)
			o->c[r] += (double)fl[L_PROJ + r * 4 + k] * e[k];
	}
}

/* tex: w x h ARGB or NULL; colours modulated by the texture's (repeat, nearest). */
static void ref_triangle(const struct rvx *v, const uint32_t *tex, int tw, int th) {
	double m[9] = {v[0].c[0], v[1].c[0], v[2].c[0], v[0].c[1], v[1].c[1], v[2].c[1], v[0].c[3],
	        v[1].c[3], v[2].c[3]};
	double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
	             m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (fabs(det) < 1e-12)
		return;
	double inv[9] = {(m[4] * m[8] - m[5] * m[7]) / det, (m[2] * m[7] - m[1] * m[8]) / det,
	        (m[1] * m[5] - m[2] * m[4]) / det, (m[5] * m[6] - m[3] * m[8]) / det,
	        (m[0] * m[8] - m[2] * m[6]) / det, (m[2] * m[3] - m[0] * m[5]) / det,
	        (m[3] * m[7] - m[4] * m[6]) / det, (m[1] * m[6] - m[0] * m[7]) / det,
	        (m[0] * m[4] - m[1] * m[3]) / det};
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			double X = (x + 0.5) / (W / 2.0) - 1, Y = 1 - (y + 0.5) / (H / 2.0);
			double b[3];
			for (int i = 0; i < 3; i++)
				b[i] = inv[i * 3] * X + inv[i * 3 + 1] * Y + inv[i * 3 + 2];
			double s = b[0] + b[1] + b[2];
			if (s <= 0 || b[0] < 0 || b[1] < 0 || b[2] < 0)
				continue;
			double l[3] = {b[0] / s, b[1] / s, b[2] / s};
			double z = 0, w = 0;
			for (int i = 0; i < 3; i++) {
				z += l[i] * v[i].c[2];
				w += l[i] * v[i].c[3];
			}
			double d = z / w;
			if (d < -1 || d > 1)
				continue;
			d = (d + 1) / 2;
			if (d > rz[y * W + x])
				continue;
			rz[y * W + x] = d;
			/* colours linear on the screen, texture coordinates perspective-correct */
			double a[6] = {0}, q[3] = {b[0] * v[0].c[3], b[1] * v[1].c[3], b[2] * v[2].c[3]};
			double qs = q[0] + q[1] + q[2];
			for (int k = 0; k < 6; k++) {
				for (int i = 0; i < 3; i++)
					a[k] += (k < 4 ? q[i] / qs : l[i]) * v[i].a[k];
			}
			int r = (int)(a[0] + 0.5), g = (int)(a[1] + 0.5), bl = (int)(a[2] + 0.5);
			if (tex) {
				int iu = (int)floor(a[4]) & (tw - 1), iv = (int)floor(a[5]) & (th - 1);
				uint32_t t = tex[iv * tw + iu];
				r = r * (int)(t >> 16 & 255) / 255;
				g = g * (int)(t >> 8 & 255) / 255;
				bl = bl * (int)(t & 255) / 255;
			}
			ref[y * W + x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
		}
	}
}

/* Pixels where the two pictures differ by more than tol in a channel. */
static int differ(int tol) {
	int n = 0;
	for (int i = 0; i < W * H; i++) {
		for (int s = 0; s < 24; s += 8) {
			int a = px[i] >> s & 255, b = ref[i] >> s & 255;
			if (abs(a - b) > tol) {
				n++;
				break;
			}
		}
	}
	return n;
}

static int covered(const uint32_t *p) {
	int n = 0;
	for (int i = 0; i < W * H; i++)
		n += (p[i] & 0xffffff) != 0;
	return n;
}

static void draw(
        int16_t *pos, int nv, int8_t *col, int ncomps, int32_t *idx, int32_t *lens, int nl) {
	struct m3g_target t = {px, W, zb};
	struct m3g_draw d;
	memset(&d, 0, sizeof(d));
	st[S_COUNT] = nv;
	st[S_POS_TYPE] = 2;
	d.st = st;
	d.fl = fl;
	d.pos = (struct m3g_array){pos, 2, 3};
	if (col) {
		st[S_COL_TYPE] = 1;
		st[S_COL_COMPS] = ncomps;
		d.col = (struct m3g_array){col, 17, ncomps};
	}
	d.indices = idx;
	d.lengths = lens;
	d.nlengths = nl;
	d.scratch = scratch;
	m3g_draw(&t, &d);
}

/* --- the scenes ---------------------------------------------------------------------------- */

static void test_gouraud(void) {
	scene();
	int16_t pos[] = {-3, -4, -10, 4, -2, -12, 0, 5, -8};
	uint8_t col[] = {255, 0, 0, 0, 255, 0, 0, 0, 255};
	int32_t idx[] = {0, 1, 2}, len[] = {3};
	draw(pos, 3, (int8_t *)col, 3, idx, len, 1);
	struct rvx v[3];
	for (int i = 0; i < 3; i++) {
		float p[3] = {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]};
		ref_transform(p, &v[i]);
		v[i].a[0] = col[i * 3];
		v[i].a[1] = col[i * 3 + 1];
		v[i].a[2] = col[i * 3 + 2];
	}
	ref_triangle(v, NULL, 0, 0);
	save("gouraud", px);
	save("gouraud-ref", ref);
	int c = covered(ref), d = differ(6);
	printf("gouraud: %d pixels, %d differ\n", c, d);
	CHECK(c > 1000, "triangle too small (%d)", c);
	CHECK(d * 100 <= c * 2, "%d of %d pixels differ", d, c);
}

/* The last vertex supplies the colour even when the near plane clips
   that vertex away and the remaining polygon is split into triangles. */
static void test_flat(void) {
	scene();
	int16_t pos[] = {-3, -4, -10, 4, -2, -12, 0, 1, 0};
	uint8_t col[] = {255, 0, 0, 0, 255, 0, 31, 73, 129};
	int32_t idx[] = {0, 1, 2}, len[] = {3};
	st[S_FLAGS] |= F_FLAT;
	draw(pos, 3, (int8_t *)col, 3, idx, len, 1);
	static uint32_t flat[W * H];
	memcpy(flat, px, sizeof(px));
	scene();
	memcpy(col, col + 6, 3);
	memcpy(col + 3, col + 6, 3);
	draw(pos, 3, (int8_t *)col, 3, idx, len, 1);
	CHECK(covered(px) > 1000 && !memcmp(flat, px, sizeof(px)), "clipped flat colour");
}

static void test_clear(void) {
	uint32_t pixels[13 * 5];
	uint16_t depth[13 * 5];
	struct m3g_target t = {pixels, 13, depth};
	for (int n = 1; n <= 13; n++) {
		int x0 = n < 13 ? 1 : 0;
		for (unsigned mode = 1; mode < 8; mode++) {
			for (int i = 0; i < 65; i++) {
				pixels[i] = (uint32_t)i << 24 | 0x435261;
				depth[i] = 37;
			}
			m3g_clear(&t, x0, 1, x0 + n, 4, 0x87654321, mode & 1, mode & 2, mode & 4);
			for (int i = 0; i < 65; i++) {
				bool in = i >= 13 && i < 52 && i % 13 >= x0 && i % 13 < x0 + n;
				uint32_t old = (uint32_t)i << 24 | 0x435261;
				uint32_t want = (mode & 4) ? 0x87654321 : (old & 0xff000000) | 0x654321;
				CHECK(pixels[i] == ((in && (mode & 1)) ? want : old) &&
				        depth[i] == ((in && (mode & 2)) ? 0xffff : 37),
				        "clear width %d mode %u pixel %d", n, mode, i);
			}
		}
	}
}

/* Two triangles through each other: the depth test decides every pixel. */
static void test_depth(void) {
	scene();
	int16_t pos[] = {-6, -6, -6, 6, -6, -6, 0, 6, -14, -6, 6, -6, 6, 6, -6, 0, -6, -14};
	uint8_t col[] = {255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0};
	int32_t idx[] = {0, 1, 2, 3, 5, 4}, len[] = {3, 3};
	draw(pos, 6, (int8_t *)col, 3, idx, len, 2);
	for (int t = 0; t < 2; t++) {
		struct rvx v[3];
		for (int i = 0; i < 3; i++) {
			int k = idx[t * 3 + i];
			float p[3] = {pos[k * 3], pos[k * 3 + 1], pos[k * 3 + 2]};
			ref_transform(p, &v[i]);
			for (int j = 0; j < 3; j++)
				v[i].a[j] = col[k * 3 + j];
		}
		ref_triangle(v, NULL, 0, 0);
	}
	save("depth", px);
	save("depth-ref", ref);
	int c = covered(ref), d = differ(6);
	printf("depth: %d pixels, %d differ\n", c, d);
	CHECK(d * 100 <= c * 2, "%d of %d pixels differ", d, c);
}

/* A floor to the horizon, crossing the near plane, with a repeated checkerboard. */
static void test_texture(void) {
	scene();
	static uint32_t tex[16 * 16];
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++)
			tex[y * 16 + x] = ((x / 4 + y / 4) & 1) ? 0xffffffff : 0xff202020;
	}
	int16_t pos[] = {-20, -2, 5, 20, -2, 5, -20, -2, -80, 20, -2, -80};
	int16_t tc[] = {0, 0, 40, 0, 0, 85, 40, 85};
	int32_t idx[] = {0, 1, 2, 3}, len[] = {4};
	st[S_TEX + TX_ON] = 1;
	st[S_TEX + TX_W] = 16;
	st[S_TEX + TX_H] = 16;
	st[S_TEX + TX_FMT] = M3G_RGB;
	st[S_TEX + TX_FUNC] = M3G_FUNC_MODULATE;
	st[S_TEX + TX_WRAP] = 3;
	st[S_TEX + TX_TYPE] = 2;
	st[S_TEX + TX_COMPS] = 2;
	float *tf = &fl[L_TEX];
	tf[0] = 0.25f; /* scale: one texture per 4 units */
	tf[4] = 1;
	tf[9] = 1;
	tf[15] = 1;
	struct m3g_target t = {px, W, zb};
	struct m3g_draw d;
	memset(&d, 0, sizeof(d));
	st[S_COUNT] = 4;
	st[S_POS_TYPE] = 2;
	d.st = st;
	d.fl = fl;
	d.pos = (struct m3g_array){pos, 2, 3};
	d.tc[0] = (struct m3g_array){tc, 2, 2};
	d.tex[0] = tex;
	d.indices = idx;
	d.lengths = len;
	d.nlengths = 1;
	d.scratch = scratch;
	m3g_draw(&t, &d);
	int tri[2][3] = {{0, 1, 2}, {2, 1, 3}};
	for (int k = 0; k < 2; k++) {
		struct rvx v[3];
		for (int i = 0; i < 3; i++) {
			int j = tri[k][i];
			float p[3] = {pos[j * 3], pos[j * 3 + 1], pos[j * 3 + 2]};
			ref_transform(p, &v[i]);
			v[i].a[0] = v[i].a[1] = v[i].a[2] = 255;
			v[i].a[4] = tc[j * 2] * 0.25 * 16;
			v[i].a[5] = tc[j * 2 + 1] * 0.25 * 16;
		}
		ref_triangle(v, tex, 16, 16);
	}
	save("texture", px);
	save("texture-ref", ref);
	int c = covered(ref), dd = differ(40);
	printf("texture: %d pixels, %d differ\n", c, dd);
	CHECK(c > 2000, "floor too small (%d)", c);
	CHECK(dd * 100 <= c * 4, "%d of %d pixels differ", dd, c);

	/* An alpha test at one passes every opaque fragment, but takes the general path.
	   Compare all channels and depth, including rejected fragments and the clip. */
	uint8_t col[] = {233, 31, 72, 52, 190, 87, 163, 23, 190, 115, 79, 13};
	st[S_COL_TYPE] = 1;
	st[S_COL_COMPS] = 3;
	d.col = (struct m3g_array){col, 17, 3};
	st[S_CLIP_X0] = 7;
	st[S_CLIP_X1] = W - 3;
	st[S_FOG_COLOR] = 0x317ba2;
	fl[L_FOG_NEAR] = 3;
	fl[L_FOG_FAR] = 60;
	static uint16_t saved[W * H];
	for (int mode = 0; mode < 8; mode++) {
		st[S_TEX + TX_FUNC] = mode & 4 ? M3G_FUNC_REPLACE : M3G_FUNC_MODULATE;
		if (mode & 2)
			st[S_FLAGS] |= F_FLAT;
		else
			st[S_FLAGS] &= ~F_FLAT;
		int linear = mode & 1;
		st[S_TEX + TX_FILTER] = linear;
		st[S_FOG_MODE] = linear;
		for (int alpha = 0; alpha <= 1; alpha++) {
			st[S_ALPHA_REF] = alpha;
			for (int i = 0; i < W * H; i++) {
				px[i] = (uint32_t)i * 0x814f2907u;
				zb[i] = i % 11 == 0 ? 0 : 0xffff;
			}
			m3g_draw(&t, &d);
			if (!alpha) {
				memcpy(ref, px, sizeof(px));
				memcpy(saved, zb, sizeof(zb));
			} else {
				CHECK(!memcmp(ref, px, sizeof(px)) && !memcmp(saved, zb, sizeof(zb)),
				        "textured spans differ with mode %d", mode);
			}
		}
	}
}

/* Each pixel of a quad split in two drawn exactly once (top-left rule): ALPHA_ADD of half
   white over black gives one level everywhere. */
static void test_edges(void) {
	scene();
	st[S_FLAGS] &= ~(F_DEPTH_TEST | F_DEPTH_WRITE);
	st[S_BLEND] = B_ALPHA_ADD;
	st[S_DEFAULT_COLOR] = (int32_t)0x80ffffff;
	memset(fl + L_PROJ, 0, 16 * sizeof(float));
	fl[L_PROJ] = 1.0f / 50;
	fl[L_PROJ + 5] = 1.0f / 50;
	fl[L_PROJ + 10] = -0.01f;
	fl[L_PROJ + 15] = 1;
	int16_t pos[] = {-37, -41, 0, 33, -47, 0, -29, 45, 0, 41, 39, 0};
	int32_t idx[] = {0, 1, 2, 3}, len[] = {4};
	draw(pos, 4, NULL, 0, idx, len, 1);
	int levels[256] = {0};
	for (int i = 0; i < W * H; i++)
		levels[px[i] & 255]++;
	int twice = 0;
	for (int l = 129; l < 256; l++)
		twice += levels[l];
	printf("edges: %d pixels at one level, %d above\n", levels[128], twice);
	CHECK(levels[128] > 3000 && twice == 0, "pixels drawn twice: %d", twice);
}

/* One directional light, ambient, specular: a quad facing it has the formula's colour. */
static void test_lighting(void) {
	scene();
	st[S_FLAGS] |= F_LIGHTING;
	int16_t pos[] = {-10, -10, -20, 10, -10, -20, -10, 10, -20, 10, 10, -20};
	int8_t nrm[] = {0, 0, 127, 0, 0, 127, 0, 0, 127, 0, 0, 127};
	int32_t idx[] = {0, 1, 2, 3}, len[] = {4};
	st[S_MAT_AMBIENT] = 0x404040;
	st[S_MAT_DIFFUSE] = (int32_t)0xff8040c0;
	st[S_MAT_EMISSIVE] = 0x100000;
	st[S_MAT_SPECULAR] = 0x808080;
	fl[L_SHININESS] = 16;
	fl[L_NM] = fl[L_NM + 4] = fl[L_NM + 8] = 1;
	st[S_NLIGHTS] = 2;
	float *l = &fl[L_LIGHTS];
	l[0] = M3G_LIGHT_AMBIENT;
	l[1] = l[2] = l[3] = 0.5f;
	l += L_LIGHT_SIZE;
	l[0] = M3G_LIGHT_DIRECTIONAL;
	l[1] = 1;
	l[2] = 0.8f;
	l[3] = 0.6f;
	/* towards the light: 30 degrees off the normal */
	l[7] = 0.5f;
	l[9] = 0.8660254f;
	l[12] = 1;
	struct m3g_target t = {px, W, zb};
	struct m3g_draw d;
	memset(&d, 0, sizeof(d));
	st[S_COUNT] = 4;
	st[S_POS_TYPE] = 2;
	st[S_NRM_TYPE] = 1;
	d.st = st;
	d.fl = fl;
	d.pos = (struct m3g_array){pos, 2, 3};
	d.nrm = (struct m3g_array){nrm, 1, 3};
	d.indices = idx;
	d.lengths = len;
	d.nlengths = 1;
	d.scratch = scratch;
	m3g_draw(&t, &d);
	double ndl = 0.8660254, hx = 0.5, hz = 0.8660254 + 1, hl = sqrt(hx * hx + hz * hz);
	double ndh = hz / hl, spec = pow(ndh, 16);
	double mamb[3] = {0x40 / 255.0, 0x40 / 255.0, 0x40 / 255.0};
	double mdif[3] = {0x80 / 255.0, 0x40 / 255.0, 0xc0 / 255.0};
	double memi[3] = {0x10 / 255.0, 0, 0}, lc[3] = {1, 0.8, 0.6};
	uint32_t got = px[(H / 2) * W + W / 2];
	for (int k = 0; k < 3; k++) {
		double v = memi[k] + mamb[k] * 0.5 + mdif[k] * lc[k] * ndl + (0x80 / 255.0) * lc[k] * spec;
		int want = (int)(fmin(v, 1.0) * 255 + 0.5);
		int have = got >> (16 - 8 * k) & 255;
		printf("lighting: channel %d %d (formula %d)\n", k, have, want);
		CHECK(abs(have - want) <= 3, "channel %d: %d, formula %d", k, have, want);
	}
}

/* Linear fog from z = -10 to -30 on a quad at -20: half the fog colour. */
static void test_fog(void) {
	scene();
	st[S_FOG_MODE] = 1;
	st[S_FOG_COLOR] = 0x0000ff;
	st[S_DEFAULT_COLOR] = (int32_t)0xffff0000;
	fl[L_FOG_NEAR] = 10;
	fl[L_FOG_FAR] = 30;
	int16_t pos[] = {-10, -10, -20, 10, -10, -20, -10, 10, -20, 10, 10, -20};
	int32_t idx[] = {0, 1, 2, 3}, len[] = {4};
	draw(pos, 4, NULL, 0, idx, len, 1);
	uint32_t got = px[(H / 2) * W + W / 2];
	printf("fog: %06x\n", got & 0xffffff);
	CHECK(abs((int)(got >> 16 & 255) - 128) <= 3 && abs((int)(got & 255) - 128) <= 3,
	        "fog colour %06x", got & 0xffffff);
	/* exponential: e^(-0.05 * 20) = 0.368 of the colour */
	scene();
	st[S_FOG_MODE] = 2;
	st[S_FOG_COLOR] = 0x0000ff;
	st[S_DEFAULT_COLOR] = (int32_t)0xffff0000;
	fl[L_FOG_DENSITY] = 0.05f;
	draw(pos, 4, NULL, 0, idx, len, 1);
	got = px[(H / 2) * W + W / 2];
	printf("fog exp: %06x\n", got & 0xffffff);
	CHECK(abs((int)(got >> 16 & 255) - 94) <= 3, "fog colour %06x", got & 0xffffff);
}

static void test_blend(void) {
	static const struct {
		int mode;
		uint32_t dst, src, want;
	} cases[] = {
	        {B_REPLACE, 0xff102030, 0x80ff8040, 0xffff8040},
	        {B_ALPHA, 0xff000000, 0x80ff8040, 0xff804020},
	        {B_ALPHA, 0xff4080ff, 0x00ff8040, 0xff4080ff},
	        {B_ALPHA, 0xff4080ff, 0xffff8040, 0xffff8040},
	        {B_ALPHA_ADD, 0xff404040, 0x80ff8040, 0xffc08060},
	        {B_MODULATE, 0xff808080, 0xffff8040, 0xff804020},
	        {B_MODULATE_X2, 0xff808080, 0xffff8040, 0xffff8040},
	};
	int16_t pos[] = {-10, -10, -20, 10, -10, -20, -10, 10, -20, 10, 10, -20};
	int32_t idx[] = {0, 1, 2, 3}, len[] = {4};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		scene();
		for (int k = 0; k < W * H; k++)
			px[k] = cases[i].dst;
		st[S_BLEND] = cases[i].mode;
		st[S_DEFAULT_COLOR] = (int32_t)cases[i].src;
		draw(pos, 4, NULL, 0, idx, len, 1);
		CHECK(zb[H / 2 * W + W / 2] != 0xffff, "missing depth write for blend case %u",
		        (unsigned)i);
		uint32_t got = px[(H / 2) * W + W / 2];
		bool ok = true;
		for (int s = 0; s < 24; s += 8)
			ok &= abs((int)(got >> s & 255) - (int)(cases[i].want >> s & 255)) <= 2;
		CHECK(ok, "blend %d: %08x, want %08x", cases[i].mode, got, cases[i].want);
	}
	/* alpha test: a threshold above the alpha draws nothing */
	scene();
	st[S_ALPHA_REF] = 200;
	st[S_DEFAULT_COLOR] = (int32_t)0x80ffffff;
	draw(pos, 4, NULL, 0, idx, len, 1);
	CHECK(covered(px) == 0, "alpha test let %d pixels through", covered(px));
	/* culling: the quad's back face */
	scene();
	st[S_CULL] = 1;
	int32_t back[] = {1, 0, 3, 2};
	draw(pos, 4, NULL, 0, back, len, 1);
	CHECK(covered(px) == 0, "a culled back face drew %d pixels", covered(px));
	st[S_CULL] = 2;
	draw(pos, 4, NULL, 0, back, len, 1);
	CHECK(covered(px) > 1000, "front culling drew %d pixels of the back face", covered(px));
}

static void test_background_copy(void) {
	/* Distinct source and destination strides, with a clipped crop.
	 * The seven visible columns cover both a complete block and a tail. */
	uint32_t source[11 * 6], dest[14 * 8];
	struct m3g_target target = {dest, 14, NULL};
	for (int i = 0; i < 11 * 6; i++)
		source[i] = 0x42010000u + i;
	int32_t bg[BG_SIZE] = {0};
	bg[BG_IW] = 11;
	bg[BG_IH] = 6;
	bg[BG_VX] = 1;
	bg[BG_VY] = 2;
	bg[BG_VW] = bg[BG_CROP_W] = 9;
	bg[BG_VH] = bg[BG_CROP_H] = 5;
	bg[BG_CROP_X] = 1;
	bg[BG_CROP_Y] = 1;
	bg[BG_CX0] = 3;
	bg[BG_CX1] = 10;
	bg[BG_CY0] = 3;
	bg[BG_CY1] = 7;
	bg[BG_COLOR] = 0x10234567;
	for (int alpha = 0; alpha < 2; alpha++) {
		bg[BG_TARGET_ALPHA] = alpha;
		for (int i = 0; i < 14 * 8; i++)
			dest[i] = (uint32_t)i << 24 | 0x123456u;
		m3g_background(&target, bg, source);
		for (int i = 0; i < 14 * 8; i++) {
			int x = i % 14, y = i / 14;
			uint32_t expected = (uint32_t)i << 24 | 0x123456u;
			if (x >= 3 && x < 10 && y >= 3 && y < 7) {
				uint32_t c = source[(y - 1) * 11 + x];
				expected = alpha ? c : (expected & 0xff000000u) | (c & 0xffffffu);
			}
			CHECK(dest[i] == expected, "cropped background %d at %d: %08x", alpha, i, dest[i]);
		}
	}
	/* Stretch a single source row across the clip. Repeated rows can
	 * reuse RGB, but their destination alpha bytes differ. */
	bg[BG_CROP_H] = 1;
	for (int alpha = 0; alpha < 2; alpha++) {
		bg[BG_TARGET_ALPHA] = alpha;
		for (int i = 0; i < 14 * 8; i++)
			dest[i] = (uint32_t)i << 24;
		m3g_background(&target, bg, source);
		for (int y = 3; y < 7; y++) {
			for (int x = 3; x < 10; x++) {
				int i = 14 * y + x;
				uint32_t c = source[11 + x];
				uint32_t expected = alpha ? c : (uint32_t)i << 24 | (c & 0xffffffu);
				CHECK(dest[i] == expected, "repeated row %d at %d: %08x", alpha, i, dest[i]);
			}
		}
	}
	bg[BG_CROP_H] = 5;
	bg[BG_CROP_X] = -3;
	m3g_background(&target, bg, source);
	CHECK(dest[45] == 0x10234567u && dest[46] == source[22], "cropped border: %08x", dest[45]);
	bg[BG_REPEAT_X] = 1;
	m3g_background(&target, bg, source);
	CHECK(dest[45] == source[32], "cropped repeat: %08x", dest[45]);

	/* A source identical to the target observes preceding writes. */
	bg[BG_IW] = 14;
	bg[BG_IH] = 8;
	bg[BG_CROP_X] = 0;
	bg[BG_CROP_Y] = 2;
	m3g_background(&target, bg, dest);
	CHECK(dest[45] == dest[44] && dest[51] == dest[44], "overlapping background: %08x", dest[51]);
}

static void test_sprite_background(void) {
	scene();
	uint32_t img[4] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0x00ffffff};
	int32_t sp[SP_SIZE] = {0};
	sp[SP_X0] = 10 * 16;
	sp[SP_Y0] = 20 * 16;
	sp[SP_X1] = 30 * 16;
	sp[SP_Y1] = 40 * 16;
	sp[SP_CX1] = W;
	sp[SP_CY1] = H;
	sp[SP_IW] = sp[SP_IH] = 2;
	sp[SP_CROP_W] = sp[SP_CROP_H] = 2;
	sp[SP_DEPTH] = 30000;
	sp[SP_FLAGS] = F_COLOR_WRITE | F_DEPTH_TEST | F_DEPTH_WRITE;
	sp[SP_BLEND] = B_ALPHA;
	sp[SP_FOG] = 65536;
	sp[SP_ALPHA] = 65536;
	struct m3g_target t = {px, W, zb};
	m3g_sprite(&t, img, sp);
	CHECK(px[25 * W + 15] == 0xffff0000 && px[25 * W + 25] == 0xff00ff00 &&
	                px[35 * W + 15] == 0xff0000ff && px[35 * W + 25] == 0xff000000 &&
	                px[19 * W + 15] == 0xff000000 && zb[25 * W + 15] == 30000,
	        "sprite: %08x %08x %08x %08x", px[25 * W + 15], px[25 * W + 25], px[35 * W + 15],
	        px[35 * W + 25]);
	/* mirrored */
	sp[SP_CROP_W] = -2;
	sp[SP_DEPTH] = 20000;
	m3g_sprite(&t, img, sp);
	CHECK(px[25 * W + 15] == 0xff00ff00, "mirrored sprite: %08x", px[25 * W + 15]);

	int32_t bg[BG_SIZE] = {0};
	bg[BG_VW] = W;
	bg[BG_VH] = H;
	bg[BG_CX1] = W;
	bg[BG_CY1] = H;
	bg[BG_IW] = bg[BG_IH] = 2;
	bg[BG_CROP_W] = bg[BG_CROP_H] = 4;
	bg[BG_COLOR] = (int32_t)0xff123456;
	m3g_background(&t, bg, img);
	CHECK(px[0] == 0xffff0000 && px[(H / 4) * W + W / 4 * 3] == 0xff123456,
	        "background border: %08x %08x", px[0], px[(H / 4) * W + W / 4 * 3]);
	bg[BG_REPEAT_X] = 1;
	m3g_background(&t, bg, img);
	CHECK(px[16 * W + 72] == 0xff00ff00, "background repeat: %08x", px[16 * W + 72]);
	m3g_clear(&t, 0, 0, W, H, 0x00abcdef, true, true, false);
	CHECK(px[5] == 0xffabcdef && zb[5] == 0xffff, "clear: %08x %04x", px[5], zb[5]);
}

static void test_morph_skin(void) {
	int16_t base[3] = {100, -200, 300}, target[3] = {200, 0, 100};
	int32_t out[3];
	m3g_morph(out, base, 2, 3, 65536 / 4, true);        /* (1 - 0.75) of the base */
	m3g_morph(out, target, 2, 3, 65536 * 3 / 4, false); /* 0.75 of the target */
	int want[3] = {175 * 256, -50 * 256, 150 * 256};
	for (int i = 0; i < 3; i++)
		CHECK(abs(out[i] - want[i]) <= 256, "morph %d: %d, want %d", i, out[i], want[i]);

	/* two bones: one moves +10 in x, the other rotates 90 degrees about z; a vertex shared
	   half and half */
	int16_t pos[6] = {10, 0, 0, 0, 5, 0};
	float mats[36] = {1, 0, 0, 10, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1,
	        0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	int32_t ranges[6] = {0, 1, 1, 0, 2, 1};
	int32_t p[6], wsum[4];
	m3g_skin(p, NULL, pos, 2, NULL, 0, 2, mats, ranges, 2, wsum);
	/* vertex 0: (20, 0, 0) / 2 + (0, 10, 0) / 2; vertex 1: rotated only, (-5, 0, 0) */
	CHECK(abs(p[0] - 10) <= 1 && abs(p[1] - 5) <= 1 && abs(p[3] + 5) <= 1 && abs(p[4]) <= 1,
	        "skin: (%d %d %d) (%d %d %d)", p[0], p[1], p[2], p[3], p[4], p[5]);

	float many[60];
	int32_t large[12];
	for (int i = 0; i < 5; i++)
		memcpy(many + 12 * i, mats + 24, 12 * sizeof(float));
	for (int i = 0; i < 4; i++) {
		large[3 * i] = 0;
		large[3 * i + 1] = 2;
		large[3 * i + 2] = 1 << 30;
	}
	m3g_skin(p, NULL, pos, 2, NULL, 0, 2, many, large, 4, wsum);
	CHECK(abs(p[0] - 10) <= 2, "large weights: %d", p[0]);
	large[0] = INT32_MIN;
	large[1] = INT32_MAX;
	large[3] = 1;
	large[4] = INT32_MAX;
	m3g_skin(p, NULL, pos, 2, NULL, 0, 2, many, large, 4, wsum);
	CHECK(abs(p[0] - 10) <= 1, "invalid ranges: %d", p[0]);
}

/* A triangle partly behind the camera and far outside the guard band: clipped, no crash,
   the same pixels as the reference. */
static void test_clip(void) {
	scene();
	int16_t pos[] = {-300, -5, 20, 300, -5, 20, 0, 3, -30};
	uint8_t col[] = {255, 255, 0, 255, 255, 0, 255, 255, 0};
	int32_t idx[] = {0, 1, 2}, len[] = {3};
	draw(pos, 3, (int8_t *)col, 3, idx, len, 1);
	struct rvx v[3];
	for (int i = 0; i < 3; i++) {
		float p[3] = {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]};
		ref_transform(p, &v[i]);
		v[i].a[0] = v[i].a[1] = 255;
	}
	ref_triangle(v, NULL, 0, 0);
	save("clip", px);
	save("clip-ref", ref);
	int c = covered(ref), d = differ(6);
	printf("clip: %d pixels, %d differ\n", c, d);
	CHECK(c > 500 && d * 100 <= c * 2, "%d of %d pixels differ", d, c);
}

/* No pixel of a shaded triangle leaves the range of its vertices, however long the row: many
   channels here are 0 or 255 at two vertices or all three. A channel below 0 filled those above it.
   With fog, white fades to black, which is full on most of the triangle. */
static void check_range(bool fogged, int triangles) {
	enum { BW = 240, BH = 320, BLANK = 0x123456 };
	static uint32_t big[BW * BH];
	static uint16_t bigz[BW * BH];
	uint32_t seed = 7;
#define RND(n) ((int)((seed = 1664525u * seed + 1013904223u) >> 8) % (n))
	int wrong = 0, drawn = 0;
	for (int n = 0; n < triangles; n++) {
		scene();
		st[S_VP_W] = st[S_CLIP_X1] = BW;
		st[S_VP_H] = st[S_CLIP_Y1] = BH;
		memset(&fl[L_PROJ], 0, 16 * sizeof(float));
		fl[L_PROJ] = fl[L_PROJ + 5] = 0.001f;
		fl[L_PROJ + 10] = -0.001f;
		fl[L_PROJ + 15] = 1;
		for (int i = 0; i < BW * BH; i++) {
			big[i] = BLANK;
			bigz[i] = 0xffff;
		}
		int16_t pos[9];
		uint8_t col[9];
		int lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
		bool white = RND(2);
		for (int i = 0; i < 9; i++) {
			pos[i] = (int16_t)(i % 3 == 2 ? RND(900) - 450 : RND(2000) - 1000);
			int c = RND(3) ? 0 : RND(256);
			col[i] = (uint8_t)(white ? 255 - c : c);
			lo[i % 3] = col[i] < lo[i % 3] ? col[i] : lo[i % 3];
			hi[i % 3] = col[i] > hi[i % 3] ? col[i] : hi[i % 3];
		}
		if (fogged) {
			st[S_FOG_MODE] = 1;
			fl[L_FOG_NEAR] = -200;
			fl[L_FOG_FAR] = 100;
			memset(col, 255, sizeof(col));
			for (int k = 0; k < 3; k++) {
				lo[k] = 0;
				hi[k] = 255;
			}
		}
		int32_t idx[] = {0, 1, 2}, len[] = {3};
		st[S_COUNT] = 3;
		st[S_POS_TYPE] = 2;
		st[S_COL_TYPE] = 1;
		st[S_COL_COMPS] = 3;
		struct m3g_target t = {big, BW, bigz};
		struct m3g_draw d = {.st = st, .fl = fl, .pos = {pos, 2, 3}, .col = {col, 17, 3},
		        .indices = idx, .lengths = len, .nlengths = 1, .scratch = scratch};
		m3g_draw(&t, &d);
		for (int i = 0; i < BW * BH; i++) {
			if (big[i] == BLANK)
				continue;
			drawn++;
			int c[3] = {big[i] >> 16 & 255, big[i] >> 8 & 255, big[i] & 255};
			bool bad = big[i] >> 24 != 0;
			for (int k = 0; k < 3; k++)
				bad |= c[k] < lo[k] - 2 || c[k] > hi[k] + 2;
			/* All of it is one grey. */
			wrong += bad || (fogged && (c[0] != c[1] || c[1] != c[2]));
		}
	}
#undef RND
	CHECK(drawn > 1000 * triangles, "only %d pixels drawn", drawn);
	CHECK(wrong == 0, "%s: %d of %d pixels out of range", fogged ? "fog" : "colours", wrong, drawn);
}

static void test_range(void) {
	check_range(false, 400);
	check_range(true, 200);
}

static void check_length(uint64_t v) {
	uint64_t r = normal_length(v);
	CHECK(r * r <= v && v - r * r < 2 * r + 1, "normal length at %llx", (unsigned long long)v);
}

static void test_normal_length(void) {
	check_length((uint64_t)1 << 58);
	check_length(((uint64_t)1 << 60) - 1);
	check_length((uint64_t)1 << 60);
	check_length((uint64_t)3 << 60);
	uint32_t seed = 71;
	for (int i = 0; i < 65536; i++) {
		seed = 1664525u * seed + 1013904223u;
		uint64_t r = (1u << 29) + 1 + (seed >> 2);
		check_length(r * r - 1);
		check_length(r * r);
		check_length(r * r + 1);
	}
}

static void test_reciprocals(void) {
	const uint64_t n = (uint64_t)1 << 61;
	uint32_t seed = 3;
	for (uint32_t i = 32768; i <= 65535; i++) {
		CHECK(span_reciprocal(i) == UINT32_MAX / i, "perspective divisor %u", i);
		uint32_t base = i << 15;
		seed = 1664525u * seed + 1013904223u;
		uint32_t d[] = {base, base + 1, base + (seed & 32767), base + 32766, base + 32767};
		for (int j = 0; j < 5; j++)
			CHECK(reciprocal61(d[j]) == n / d[j], "normalized divisor %u", d[j]);
	}
}

int main(int argc, char **argv) {
	if (argc > 1)
		outdir = argv[1];
	test_reciprocals();
	test_normal_length();
	test_gouraud();
	test_flat();
	test_clear();
	test_depth();
	test_texture();
	test_edges();
	test_lighting();
	test_fog();
	test_blend();
	test_sprite_background();
	test_background_copy();
	test_morph_skin();
	test_clip();
	test_range();
	if (failures) {
		printf("test_m3g: %d failures\n", failures);
		return 1;
	}
	printf("test_m3g: all passed\n");
	return 0;
}
