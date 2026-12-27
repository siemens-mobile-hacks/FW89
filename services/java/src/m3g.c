/* SPDX-License-Identifier: MIT */
/*
 * FW89's M3G renderer (doc/java.md "M3G"), written from the JSR-184 specification: the vertex
 * pipeline (transform, lighting, fog, texture coordinates), clipping in homogeneous
 * coordinates, and a scanline rasteriser with a 16-bit depth buffer, Gouraud colours,
 * perspective-correct textures and M3G's compositing, into ARGB pixels.
 *
 * No FPU: the Java side hands over floats, which are turned into fixed point once per draw.
 * A matrix is kept as ints with one shift for all its elements (the largest just under 2^28),
 * products are summed in 64 bits and shifted to 32. Clip coordinates share one scale per draw
 * (they are homogeneous, so any common scale is right). Colours are 0..255 << 16 while they
 * are interpolated, the depth is 16 bits << 12, texture coordinates are texels << 8.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "m3g.h"
#include "m3g_fixed.h"

#define GUARD 4  /* the guard band: x and y up to 4 viewports from the centre need no clipping */
#define SPAN  16 /* pixels between exact perspective divisions */

/* --- fixed point ---------------------------------------------------------------------------- */

static inline int clz32(uint32_t v) {
	return v ? __builtin_clz(v) : 32;
}

static inline int bits64(uint64_t v) {
	uint32_t hi = (uint32_t)(v >> 32);
	return hi ? 64 - __builtin_clz(hi) : v ? 32 - __builtin_clz((uint32_t)v) : 0;
}

static inline uint64_t abs64(int64_t v) {
	return v < 0 ? (uint64_t)-v : (uint64_t)v;
}

static inline int32_t sat32(int64_t v) {
	return v > INT32_MAX ? INT32_MAX : v < -INT32_MAX ? -INT32_MAX : (int32_t)v;
}

static inline int64_t shr64(int64_t v, int s) {
	if (s >= 63)
		return v < 0 ? -1 : 0;
	if (s >= 0)
		return v >> s;
	if (s < -30)
		s = -30;
	return v * ((int64_t)1 << -s);
}

/* f = m * 2^e with m in [0.5, 1): e. */
static int fexp(float f) {
	union {
		float f;
		uint32_t u;
	} v = {f};
	return (int)((v.u >> 23) & 0xff) - 126;
}

static float pow2f(int s) {
	union {
		float f;
		uint32_t u;
	} v;
	if (s > 127)
		s = 127;
	if (s < -126)
		s = -126;
	v.u = (uint32_t)(s + 127) << 23;
	return v.f;
}

static inline float fabsf_(float f) {
	return f < 0 ? -f : f;
}

/* Rows of a matrix (4 floats each) in fixed point, the largest element just under 2^28. */
struct fxm {
	int32_t m[4][4];
	int s; /* value = m * 2^-s */
};

static void fxm_make(struct fxm *x, const float *f, int rows) {
	/* Positive binary32 bit patterns sort by magnitude. Scaling by a power
	   of two and truncating needs only a shift of the significand, saving
	   software float operations for every coefficient of every draw. */
	uint32_t mx = 0;
	for (int i = 0; i < rows * 4; i++) {
		union {
			float f;
			uint32_t u;
		} v = {f[i]};
		uint32_t a = v.u & 0x7fffffff;
		if (a > mx && a <= 0x7f800000)
			mx = a;
	}
	x->s = mx ? 28 + 126 - (int)(mx >> 23) : 0;
	if (x->s > 120)
		x->s = 120;
	if (x->s < -100)
		x->s = -100;
	for (int i = 0; i < rows; i++) {
		for (int j = 0; j < 4; j++) {
			union {
				float f;
				uint32_t u;
			} v = {f[i * 4 + j]};
			int exp = (int)(v.u >> 23 & 255);
			int shift = exp - 127 - 23 + x->s;
			/* Subnormals also truncate to zero at the maximum scale. */
			uint32_t m = (v.u & 0x7fffff) | 0x800000;
			int32_t q = exp == 255 || shift <= -24
			                    ? 0
			                    : (int32_t)(shift < 0 ? m >> -shift : m << shift);
			x->m[i][j] = v.u >> 31 ? -q : q;
		}
	}
	for (int i = rows; i < 4; i++)
		memset(x->m[i], 0, sizeof(x->m[i]));
}

static inline int64_t fxm_row(const struct fxm *x, int r, int32_t a, int32_t b, int32_t c) {
	const int32_t *m = x->m[r];
	return (int64_t)m[0] * a + (int64_t)m[1] * b + (int64_t)m[2] * c + m[3];
}

/* The largest |row . (p, 1)| for |p| <= pmax. */
static uint64_t fxm_bound(const struct fxm *x, int rows, uint32_t pmax, uint64_t *radius) {
	uint64_t b = 0;
	for (int r = 0; r < rows; r++) {
		const int32_t *m = x->m[r];
		uint64_t span = (abs64(m[0]) + abs64(m[1]) + abs64(m[2])) * pmax;
		if (radius)
			radius[r] = span;
		uint64_t s = span + abs64(m[3]);
		if (s > b)
			b = s;
	}
	return b;
}

/* The same row bounds enclose every vertex in clip space. Compare after
   shifting, exactly like outcode, to keep vertices on a clip plane. */
static bool outside(const struct fxm *x, int shift, const uint64_t *radius) {
	int64_t w = ((int64_t)x->m[3][3] + (int64_t)radius[3]) >> shift;
	for (int r = 0; r < 3; r++) {
		int64_t center = x->m[r][3], span = (int64_t)radius[r];
		if (((center - span) >> shift) > w || ((center + span) >> shift) < -w)
			return true;
	}
	return false;
}

/* A scalar as m * 2^-s. */
struct fxs {
	int32_t m;
	int s;
};

static struct fxs fxs_make(float v) {
	struct fxs r;
	r.s = v != 0 ? 28 - fexp(fabsf_(v)) : 0;
	if (r.s > 120)
		r.s = 120;
	if (r.s < -100)
		r.s = -100;
	r.m = (int32_t)(v * pow2f(r.s > 126 ? 126 : r.s));
	return r;
}

static inline int32_t fxs_mul(int32_t x, struct fxs f) {
	return sat32(shr64((int64_t)x * f.m, f.s));
}

/* (x, y, z) as a unit vector in Q14; (0, 0, 1) for the zero vector. Returns the length in the
   units of the input shifted right by *sh (sh may be negative). */
static uint32_t norm14(int64_t x, int64_t y, int64_t z, int32_t out[3], int *sh) {
	uint64_t m = abs64(x);
	if (abs64(y) > m)
		m = abs64(y);
	if (abs64(z) > m)
		m = abs64(z);
	if (m == 0) {
		out[0] = out[1] = 0;
		out[2] = 1 << 14;
		if (sh)
			*sh = 0;
		return 0;
	}
	int s = bits64(m) - 30;
	x = shr64(x, s);
	y = shr64(y, s);
	z = shr64(z, s);
	uint64_t ss = (uint64_t)(x * x) + (uint64_t)(y * y) + (uint64_t)(z * z);
	uint32_t len = normal_length(ss);
	/* Scaling the largest component into [2^29, 2^30] keeps the
	   length between 2^29 and sqrt(3) * 2^30. */
	uint32_t r = len < (1u << 30) ? reciprocal61(len << 1) : reciprocal61(len) >> 1;
	out[0] = (int32_t)((x * (int64_t)r) >> 46);
	out[1] = (int32_t)((y * (int64_t)r) >> 46);
	out[2] = (int32_t)((z * (int64_t)r) >> 46);
	if (sh)
		*sh = s;
	return len;
}

/* log2 and exp2 in Q16, from tables made once. */
static int32_t log2_tab[257]; /* log2(1 + i / 256) */
static int32_t exp2_tab[257]; /* 2^(i / 256) */
static bool tabs_made;

static void make_tabs(void) {
	double e = 1.0, step = 1.0027112750502025; /* 2^(1/256) */
	for (int i = 0; i <= 256; i++) {
		exp2_tab[i] = (int32_t)(e * 65536.0 + 0.5);
		e *= step;
		/* ln(1 + x) = 2 atanh(x / (2 + x)) */
		double x = i / 256.0, y = x / (2.0 + x), y2 = y * y, t = y, s = 0;
		for (int k = 1; k < 40; k += 2) {
			s += t / k;
			t *= y2;
		}
		log2_tab[i] = (int32_t)(2.0 * s / 0.6931471805599453 * 65536.0 + 0.5);
	}
	tabs_made = true;
}

/* log2 of x in Q16 (x > 0, Q16). */
static int32_t fx_log2(uint32_t x) {
	int n = 31 - clz32(x);
	uint32_t m = n >= 16 ? x >> (n - 16) : x << (16 - n);
	uint32_t frac = m - 65536, i = frac >> 8, t = frac & 255;
	int32_t l = log2_tab[i] + (((log2_tab[i + 1] - log2_tab[i]) * (int32_t)t) >> 8);
	return (n - 16) * 65536 + l;
}

/* 2^y, y in Q16, the result in Q16. */
static int32_t fx_exp2(int32_t y) {
	int k = y >> 16;
	uint32_t frac = (uint32_t)y & 0xffff, i = frac >> 8, t = frac & 255;
	int32_t v = exp2_tab[i] + (((exp2_tab[i + 1] - exp2_tab[i]) * (int32_t)t) >> 8);
	if (k >= 15)
		return INT32_MAX;
	if (k >= 0)
		return v << k;
	if (k <= -31)
		return 0;
	return v >> -k;
}

/* x^p for x in [0, 1] (Q16), p >= 0 in 256ths; Q16. */
static int32_t fx_pow(int32_t x, int32_t p256) {
	if (p256 == 0)
		return 65536;
	if (x <= 0)
		return 0;
	if (x >= 65536)
		return 65536;
	int64_t l = (int64_t)fx_log2((uint32_t)x) * p256 >> 8;
	if (l < -(31 << 16))
		return 0;
	return fx_exp2((int32_t)l);
}

static inline int mul255(int a, int b) {
	int t = a * b + 128;
	return (t + (t >> 8)) >> 8;
}

/* --- attribute reading ---------------------------------------------------------------------- */

static inline int32_t rd(const void *p, int type, int i) {
	switch (type & 15) {
		case 1:
			return (type & 16) ? ((const uint8_t *)p)[i] : ((const int8_t *)p)[i];
		case 2:
			return ((const int16_t *)p)[i];
		default:
			return ((const int32_t *)p)[i];
	}
}

/* --- the vertex pipeline -------------------------------------------------------------------- */

/* A vertex: clip coordinates, colour, fog, texture coordinates and, once projected, its
   screen position, depth and 1/w. The size is Render.VERTEX_INTS ints. */
struct rv {
	int32_t c[4];
	int32_t col[4]; /* 0..255 << 16 */
	int32_t fog;    /* 0..65536: 1 = no fog */
	int32_t tex[4]; /* u0, v0, u1, v1: texels << 8 */
	uint32_t back;  /* the back face's colour, ARGB (two-sided lighting) */
	uint32_t code;  /* outcodes and vertex processing flags */
	int32_t sx, sy; /* 16ths of a pixel */
	int32_t sz;     /* depth << 12 */
	uint32_t inv;   /* 1/w = inv * 2^-(31 + e) */
	int32_t e;
};

_Static_assert(sizeof(struct rv) == M3G_VERTEX_INTS * 4, "struct rv is Render.VERTEX_INTS");

enum {
	OC_L = 1,
	OC_R = 2,
	OC_B = 4,
	OC_T = 8,
	OC_N = 16,
	OC_F = 32,
	OC_GL = 64,
	OC_GR = 128,
	OC_GB = 256,
	OC_GT = 512,
	OC_CLIP = OC_N | OC_F | OC_GL | OC_GR | OC_GB | OC_GT,
	OC_SHADED = 1u << 30,
	OC_PROJECTED = 1u << 31,
};

struct light {
	int mode;
	int32_t col[3];  /* Q16, times the intensity */
	int32_t pos[3];  /* eye coordinates, in the units of the eye positions */
	int32_t dir[3];  /* Q14 unit */
	int32_t cos_cut; /* Q14 */
	int32_t exp256;
	bool attenuate;
	float c, l, q;
};

struct tex {
	const uint32_t *px;
	int w, h, wshift, wmask, hmask;
	bool rs, rt, linear, alpha_only, has_alpha;
	int func;
	int br, bg, bb;
	struct fxm m; /* rows s, t (and q) applied to the raw coordinates */
	bool proj;
	int type, comps;
	const void *src;
};

struct ctx {
	const struct m3g_target *t;
	const struct m3g_draw *d;
	unsigned flags;
	int vx0, vy0, vx1, vy1; /* where to draw: viewport and clip */
	int32_t cx16, cy16, hx16, hy16;
	int32_t d0, d1; /* depth = d0 + d1 * z/w */
	struct fxm clip;
	int clip_shift;
	struct fxm eye;
	int eye_shift, E; /* eye = int * 2^-E */
	struct fxm nm;
	bool need_eye;
	/* lighting */
	int nlights;
	struct light lights[M3G_MAX_LIGHTS];
	int32_t amb_light[3];
	int32_t mamb[3], mdif[4], memi[3], mspe[3];
	bool specular;
	int32_t shin256;
	int32_t alpha_factor; /* Q16 */
	uint32_t default_color;
	/* fog */
	int fog_mode;
	int32_t fog_a;
	struct fxs fog_b;
	int fog_r, fog_g, fog_b_;
	/* textures */
	int ntex;
	struct tex tx[2];
	/* pixels */
	int blend, alpha_ref;
	int32_t zoff_units;
	float zoff_factor;
};

static inline uint32_t outcode(const int32_t c[4]) {
	int64_t w = c[3], gw = w * GUARD;
	uint32_t o = 0;
	if (c[0] < -w)
		o |= OC_L;
	if (c[0] > w)
		o |= OC_R;
	if (c[1] < -w)
		o |= OC_B;
	if (c[1] > w)
		o |= OC_T;
	if (c[2] < -w)
		o |= OC_N;
	if (c[2] > w)
		o |= OC_F;
	if (c[0] < -gw)
		o |= OC_GL;
	if (c[0] > gw)
		o |= OC_GR;
	if (c[1] < -gw)
		o |= OC_GB;
	if (c[1] > gw)
		o |= OC_GT;
	return o;
}

/* Screen position, depth and 1/w of a vertex inside the near, far and guard planes. */
static void project(const struct ctx *c, struct rv *v) {
	int32_t w = v->c[3];
	if (w <= 0)
		w = 1;
	int e = 31 - clz32((uint32_t)w);
	uint32_t wn = (uint32_t)w << (30 - e);
	uint32_t inv = reciprocal61(wn);
	int sh = 15 + e;
	int32_t xr = (int32_t)(((int64_t)v->c[0] * inv) >> sh);
	int32_t yr = (int32_t)(((int64_t)v->c[1] * inv) >> sh);
	int32_t zr = (int32_t)(((int64_t)v->c[2] * inv) >> sh);
	if (zr < -65536)
		zr = -65536;
	if (zr > 65536)
		zr = 65536;
	v->sx = c->cx16 + (int32_t)(((int64_t)c->hx16 * xr) >> 16);
	v->sy = c->cy16 - (int32_t)(((int64_t)c->hy16 * yr) >> 16);
	int64_t z = c->d0 + (((int64_t)c->d1 * zr) >> 16);
	v->sz = z<0 ? 0 : z>(65535 << 12) ? (65535 << 12) : (int32_t)z;
	v->inv = inv;
	v->e = e;
	v->code |= OC_PROJECTED;
}

static void unpack_rgba(uint32_t argb, int32_t q16[4]) {
	q16[0] = (int32_t)((argb >> 16 & 255) * 257);
	q16[1] = (int32_t)((argb >> 8 & 255) * 257);
	q16[2] = (int32_t)((argb & 255) * 257);
	q16[3] = (int32_t)((argb >> 24) * 257);
}

/* The lit colour (Q16) of a vertex with eye position p and unit normal n (Q14). */
static void light(const struct ctx *c, const int32_t p[3], const int32_t n[3], const int32_t vc[4],
        int32_t out[4]) {
	const int32_t *amb = c->flags & F_TRACKING ? vc : c->mamb;
	const int32_t *dif = c->flags & F_TRACKING ? vc : c->mdif;
	int64_t acc[3];
	for (int i = 0; i < 3; i++)
		acc[i] = ((int64_t)c->memi[i] << 16) + (int64_t)amb[i] * c->amb_light[i];
	for (int k = 0; k < c->nlights; k++) {
		const struct light *l = &c->lights[k];
		int32_t L[3];
		int32_t att = 65536;
		if (l->mode == M3G_LIGHT_DIRECTIONAL) {
			L[0] = l->dir[0];
			L[1] = l->dir[1];
			L[2] = l->dir[2];
		} else {
			int sh;
			uint32_t len = norm14((int64_t)l->pos[0] - p[0], (int64_t)l->pos[1] - p[1],
			        (int64_t)l->pos[2] - p[2], L, &sh);
			if (l->attenuate) {
				float dist = (float)len * pow2f(sh - c->E);
				float a = l->c + l->l * dist + l->q * dist * dist;
				att = a > 0 ? (int32_t)(65536.0f / a) : 65536;
				if (att > 65536 * 64)
					att = 65536 * 64;
			}
			if (l->mode == M3G_LIGHT_SPOT) {
				int32_t sd = -(L[0] * l->dir[0] + L[1] * l->dir[1] + L[2] * l->dir[2]) >> 14;
				if (sd < l->cos_cut)
					continue;
				att = (int32_t)(((int64_t)att * fx_pow(sd << 2, l->exp256)) >> 16);
			}
		}
		int32_t ndl = (n[0] * L[0] + n[1] * L[1] + n[2] * L[2]) >> 14;
		if (ndl <= 0)
			continue;
		/* diffuse: material * light * N.L * attenuation */
		int64_t k2 = ((int64_t)ndl << 2) * att >> 16; /* Q16 */
		for (int i = 0; i < 3; i++)
			acc[i] += ((int64_t)dif[i] * l->col[i] >> 16) * k2;
		if (c->specular) {
			int32_t H[3];
			if (c->flags & F_LOCAL_VIEWER) {
				int32_t V[3];
				norm14(-(int64_t)p[0], -(int64_t)p[1], -(int64_t)p[2], V, NULL);
				norm14((int64_t)L[0] + V[0], (int64_t)L[1] + V[1], (int64_t)L[2] + V[2], H, NULL);
			} else {
				norm14(L[0], L[1], (int64_t)L[2] + (1 << 14), H, NULL);
			}
			int32_t ndh = (n[0] * H[0] + n[1] * H[1] + n[2] * H[2]) >> 14;
			if (ndh > 0) {
				int64_t s = (int64_t)fx_pow(ndh << 2, c->shin256) * att >> 16;
				for (int i = 0; i < 3; i++)
					acc[i] += ((int64_t)c->mspe[i] * l->col[i] >> 16) * s;
			}
		}
	}
	for (int i = 0; i < 3; i++) {
		int64_t v = acc[i] >> 16;
		out[i] = v < 0 ? 0 : v > 65535 ? 65535 : (int32_t)v;
	}
	out[3] = dif[3];
}

static uint32_t pack_q16(const int32_t q[4], int32_t alpha_factor) {
	uint32_t a = (uint32_t)(((int64_t)q[3] * alpha_factor) >> 16) >> 8;
	return (a > 255 ? 255 : a) << 24 | (uint32_t)(q[0] >> 8) << 16 | (uint32_t)(q[1] >> 8) << 8 |
	       (uint32_t)(q[2] >> 8);
}

static void set_color(struct rv *v, const int32_t q[4], int32_t alpha_factor) {
	v->col[0] = q[0] << 8;
	v->col[1] = q[1] << 8;
	v->col[2] = q[2] << 8;
	int64_t a = ((int64_t)q[3] * alpha_factor) >> 16;
	v->col[3] = (int32_t)((a > 65535 ? 65535 : a) << 8);
}

static void position(const struct ctx *c, int i, struct rv *v) {
	const struct m3g_draw *d = c->d;
	int32_t p[3];
	for (int k = 0; k < 3; k++)
		p[k] = rd(d->pos.p, d->pos.type, i * 3 + k);
	for (int r = 0; r < 4; r++)
		v->c[r] = (int32_t)(fxm_row(&c->clip, r, p[0], p[1], p[2]) >> c->clip_shift);
	v->code = outcode(v->c);
}

/* Defer attributes and projection until a triangle survives trivial rejection.
   A vertex shared by several strips is still shaded only once per draw. */
static void shade(const struct ctx *c, int i, struct rv *v) {
	const struct m3g_draw *d = c->d;
	v->code |= OC_SHADED;
	int32_t eye[3] = {0, 0, 0};
	if (c->need_eye) {
		int32_t p[3];
		for (int k = 0; k < 3; k++)
			p[k] = rd(d->pos.p, d->pos.type, i * 3 + k);
		for (int r = 0; r < 3; r++)
			eye[r] = sat32(shr64(fxm_row(&c->eye, r, p[0], p[1], p[2]), c->eye_shift));
	}
	int32_t vc[4];
	if (d->col.p) {
		int n = d->col.comps;
		if ((d->col.type & 15) == 4) {
			for (int k = 0; k < 4; k++) {
				int32_t x = k < n ? rd(d->col.p, 4, i * n + k) >> 8 : 255;
				x = x < 0 ? 0 : x > 255 ? 255 : x;
				vc[k] = x * 257;
			}
		} else {
			const uint8_t *b = (const uint8_t *)d->col.p + i * n;
			vc[0] = b[0] * 257;
			vc[1] = b[1] * 257;
			vc[2] = b[2] * 257;
			vc[3] = n > 3 ? b[3] * 257 : 65535;
		}
	} else {
		unpack_rgba(c->default_color, vc);
	}
	if (c->flags & F_LIGHTING) {
		int64_t n64[3];
		int32_t nr[3], n[3];
		for (int k = 0; k < 3; k++)
			nr[k] = rd(d->nrm.p, d->nrm.type, i * 3 + k);
		for (int r = 0; r < 3; r++)
			n64[r] = fxm_row(&c->nm, r, nr[0], nr[1], nr[2]);
		norm14(n64[0], n64[1], n64[2], n, NULL);
		int32_t q[4];
		light(c, eye, n, vc, q);
		set_color(v, q, c->alpha_factor);
		if (c->flags & F_TWO_SIDED) {
			int32_t nb[3] = {-n[0], -n[1], -n[2]};
			light(c, eye, nb, vc, q);
			v->back = pack_q16(q, c->alpha_factor);
		}
	} else {
		set_color(v, vc, c->alpha_factor);
	}
	if (c->fog_mode) {
		int32_t f;
		if (c->fog_mode == 1) {
			f = c->fog_a + fxs_mul(eye[2], c->fog_b);
		} else {
			int32_t y = fxs_mul(eye[2], c->fog_b);
			f = y >= 0 ? 65536 : fx_exp2(y);
		}
		v->fog = f < 0 ? 0 : f > 65536 ? 65536 : f;
	} else {
		v->fog = 65536;
	}
	for (int u = 0; u < c->ntex; u++) {
		const struct tex *t = &c->tx[u];
		int32_t a = rd(t->src, t->type, i * t->comps);
		int32_t b = rd(t->src, t->type, i * t->comps + 1);
		int32_t cc = t->comps > 2 ? rd(t->src, t->type, i * t->comps + 2) : 0;
		int64_t s = fxm_row(&t->m, 0, a, b, cc), tt = fxm_row(&t->m, 1, a, b, cc);
		if (t->proj) {
			/* s, t and q share the matrix's scale: s / q is in texels << 8 */
			int64_t q = fxm_row(&t->m, 2, a, b, cc);
			if (q == 0)
				q = 1;
			v->tex[u * 2] = sat32(s / q);
			v->tex[u * 2 + 1] = sat32(tt / q);
		} else {
			v->tex[u * 2] = sat32(shr64(s, t->m.s));
			v->tex[u * 2 + 1] = sat32(shr64(tt, t->m.s));
		}
	}
	if (!(v->code & OC_CLIP))
		project(c, v);
}

/* --- the per-draw setup --------------------------------------------------------------------- */

static void mul44(float *o, const float *a, const float *b) {
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++)
			o[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] +
			               a[i * 4 + 3] * b[12 + j];
	}
}

static uint32_t q16_of_byte(uint32_t argb, int shift) {
	return (argb >> shift & 255) * 257;
}

/* The largest |component| of the positions of vertices first..last. */
static uint32_t max_component(const struct m3g_array *a, int first, int last) {
	uint32_t m = 1;
	if (a->type == 2) {
		const int16_t *pos = a->p;
		for (int i = first * 3; i < last * 3 + 3; i++) {
			uint32_t x = (uint32_t)abs(pos[i]);
			if (x > m)
				m = x;
		}
		return m;
	}
	for (int i = first * 3; i < last * 3 + 3; i++) {
		int32_t v = rd(a->p, a->type, i);
		uint32_t x = v < 0 ? (uint32_t)-(int64_t)v : (uint32_t)v;
		if (x > m)
			m = x;
	}
	return m;
}

static bool setup(
        struct ctx *c, const struct m3g_target *t, const struct m3g_draw *d, int vmin, int vmax) {
	const int32_t *st = d->st;
	const float *fl = d->fl;
	if (!tabs_made)
		make_tabs();
	c->ntex = 0;
	c->nlights = 0;
	memset(c->amb_light, 0, sizeof(c->amb_light));
	c->t = t;
	c->d = d;
	c->flags = (unsigned)st[S_FLAGS];
	if (!t->depth)
		c->flags &= ~(unsigned)(F_DEPTH_TEST | F_DEPTH_WRITE | F_DEPTH_BUFFER);
	int vx = st[S_VP_X], vy = st[S_VP_Y], vw = st[S_VP_W], vh = st[S_VP_H];
	c->vx0 = vx > st[S_CLIP_X0] ? vx : st[S_CLIP_X0];
	c->vy0 = vy > st[S_CLIP_Y0] ? vy : st[S_CLIP_Y0];
	c->vx1 = vx + vw < st[S_CLIP_X1] ? vx + vw : st[S_CLIP_X1];
	c->vy1 = vy + vh < st[S_CLIP_Y1] ? vy + vh : st[S_CLIP_Y1];
	if (c->vx0 >= c->vx1 || c->vy0 >= c->vy1)
		return false;
	/* object -> eye: the modelview times the positions' scale and bias */
	float sc = fl[L_POS_SCALE];
	const float *b = &fl[L_POS_BIAS];
	float a[16], pa[16];
	for (int i = 0; i < 12; i += 4) {
		const float *row = &fl[L_MV + i];
		a[i] = row[0] * sc;
		a[i + 1] = row[1] * sc;
		a[i + 2] = row[2] * sc;
		a[i + 3] = row[0] * b[0] + row[1] * b[1] + row[2] * b[2] + row[3];
	}
	a[12] = a[13] = a[14] = 0;
	a[15] = 1;
	/* Camera.PERSPECTIVE has just five nonzero entries. A generic
	   projection may contain anything, including an off-axis frustum. */
	const float *pr = &fl[L_PROJ];
	if (pr[14] == -1 && pr[15] == 0 && pr[1] == 0 && pr[2] == 0 && pr[3] == 0 && pr[4] == 0 &&
	        pr[6] == 0 && pr[7] == 0 && pr[8] == 0 && pr[9] == 0 && pr[12] == 0 && pr[13] == 0) {
		for (int i = 0; i < 4; i++) {
			pa[i] = pr[0] * a[i];
			pa[i + 4] = pr[5] * a[i + 4];
			pa[i + 8] = pr[10] * a[i + 8];
			pa[i + 12] = -a[i + 8];
		}
		pa[11] += pr[11];
	} else {
		mul44(pa, pr, a);
	}
	uint32_t pmax = max_component(&d->pos, vmin, vmax);
	fxm_make(&c->clip, pa, 4);
	uint64_t radius[4];
	int bb = bits64(fxm_bound(&c->clip, 4, pmax, radius));
	/* Every shifted position fits in 30 magnitude bits. */
	c->clip_shift = bb > 30 ? bb - 30 : 0;
	if (outside(&c->clip, c->clip_shift, radius))
		return false;

	/* Reject a whole draw before setting up lighting, fog and textures
	   if every vertex lies outside the same frustum plane. */
	struct rv *verts = (struct rv *)d->scratch;
	uint32_t common = OC_L | OC_R | OC_B | OC_T | OC_N | OC_F;
	for (int i = vmin; i <= vmax; i++) {
		position(c, i, &verts[i]);
		common &= verts[i].code;
	}
	if (common)
		return false;

	c->cx16 = vx * 16 + vw * 8;
	c->cy16 = vy * 16 + vh * 8;
	c->hx16 = vw * 8;
	c->hy16 = vh * 8;
	float dn = fl[L_DEPTH_NEAR], df = fl[L_DEPTH_FAR];
	c->d0 = (int32_t)((dn + df) * 0.5f * 65535.0f * 4096.0f);
	c->d1 = (int32_t)((df - dn) * 0.5f * 65535.0f * 4096.0f);
	c->default_color = (uint32_t)st[S_DEFAULT_COLOR];
	c->alpha_factor = st[S_ALPHA_FACTOR];
	c->blend = st[S_BLEND];
	c->alpha_ref = st[S_ALPHA_REF];
	c->zoff_factor = fl[L_OFFSET_FACTOR];
	c->zoff_units = (int32_t)(fl[L_OFFSET_UNITS] * 4096.0f);

	c->fog_mode = st[S_FOG_MODE];
	c->fog_r = c->fog_g = c->fog_b_ = 0;
	c->need_eye = (c->flags & F_LIGHTING) || c->fog_mode;
	if (c->need_eye) {
		fxm_make(&c->eye, a, 3);
		bb = bits64(fxm_bound(&c->eye, 3, pmax, NULL));
		c->eye_shift = bb - 29;
		c->E = c->eye.s - c->eye_shift;
	}
	if (c->fog_mode) {
		uint32_t fc = (uint32_t)st[S_FOG_COLOR];
		c->fog_r = fc >> 16 & 255;
		c->fog_g = fc >> 8 & 255;
		c->fog_b_ = fc & 255;
		float k = pow2f(-c->E);
		if (c->fog_mode == 1) {
			/* f = (far - d) / (far - near), d = -z */
			float fn = fl[L_FOG_NEAR], ff = fl[L_FOG_FAR];
			float r = ff != fn ? 65536.0f / (ff - fn) : 0;
			float fa = ff * r;
			c->fog_a = fa > 2e9f ? 2000000000 : fa < -2e9f ? -2000000000 : (int32_t)fa;
			c->fog_b = fxs_make(r * k);
		} else {
			/* f = e^(-density d) = 2^(density log2(e) z) */
			c->fog_b = fxs_make(fl[L_FOG_DENSITY] * 1.442695041f * 65536.0f * k);
		}
	}

	if (c->flags & F_LIGHTING) {
		float nm[16] = {0};
		for (int r = 0; r < 3; r++) {
			for (int k = 0; k < 3; k++)
				nm[r * 4 + k] = fl[L_NM + r * 3 + k];
		}
		fxm_make(&c->nm, nm, 3);
		/* normals of ints (morphed, skinned) can be large: bring the products into range */
		uint32_t amb = (uint32_t)st[S_MAT_AMBIENT], dif = (uint32_t)st[S_MAT_DIFFUSE];
		uint32_t emi = (uint32_t)st[S_MAT_EMISSIVE], spe = (uint32_t)st[S_MAT_SPECULAR];
		for (int i = 0; i < 3; i++) {
			c->mamb[i] = (int32_t)q16_of_byte(amb, 16 - 8 * i);
			c->mdif[i] = (int32_t)q16_of_byte(dif, 16 - 8 * i);
			c->memi[i] = (int32_t)q16_of_byte(emi, 16 - 8 * i);
			c->mspe[i] = (int32_t)q16_of_byte(spe, 16 - 8 * i);
		}
		c->mdif[3] = (int32_t)q16_of_byte(dif, 24);
		c->specular = (spe & 0xffffff) != 0;
		c->shin256 = (int32_t)(fl[L_SHININESS] * 256.0f);
		int n = st[S_NLIGHTS];
		float ke = pow2f(c->E);
		for (int i = 0; i < n && i < M3G_MAX_LIGHTS; i++) {
			const float *lf = &fl[L_LIGHTS + i * L_LIGHT_SIZE];
			int mode = (int)lf[0];
			int32_t col[3];
			for (int k = 0; k < 3; k++) {
				float v = lf[1 + k] * 65536.0f;
				col[k] = v > 2e9f ? 2000000000 : v < 0 ? 0 : (int32_t)v;
			}
			if (mode == M3G_LIGHT_AMBIENT) {
				for (int k = 0; k < 3; k++)
					c->amb_light[k] += col[k];
				continue;
			}
			struct light *l = &c->lights[c->nlights++];
			l->mode = mode;
			memcpy(l->col, col, sizeof(col));
			for (int k = 0; k < 3; k++) {
				float v = lf[4 + k] * ke;
				l->pos[k] = v > 1e9f ? 1000000000 : v < -1e9f ? -1000000000 : (int32_t)v;
				l->dir[k] = (int32_t)(lf[7 + k] * 16384.0f);
			}
			l->cos_cut = (int32_t)(lf[10] * 16384.0f);
			l->exp256 = (int32_t)(lf[11] * 256.0f);
			l->c = lf[12];
			l->l = lf[13];
			l->q = lf[14];
			l->attenuate = !(l->c == 1.0f && l->l == 0 && l->q == 0);
		}
		if (!c->nlights)
			c->specular = false;
	}

	for (int u = 0; u < 2; u++) {
		const int32_t *ts = &st[S_TEX + u * S_TEX_SIZE];
		if (!ts[TX_ON] || !d->tex[u] || !d->tc[u].p)
			continue;
		struct tex *t = &c->tx[c->ntex];
		const float *tf = &fl[L_TEX + u * L_TEX_SIZE];
		t->px = d->tex[u];
		t->w = ts[TX_W];
		t->h = ts[TX_H];
		t->wshift = 31 - clz32((uint32_t)t->w);
		t->wmask = t->w - 1;
		t->hmask = t->h - 1;
		t->rs = ts[TX_WRAP] & 1;
		t->rt = ts[TX_WRAP] & 2;
		t->linear = ts[TX_FILTER] != 0;
		int fmt = ts[TX_FMT];
		t->alpha_only = fmt == M3G_ALPHA;
		t->has_alpha = fmt == M3G_ALPHA || fmt == M3G_LUMINANCE_ALPHA || fmt == M3G_RGBA;
		t->func = ts[TX_FUNC];
		uint32_t bc = (uint32_t)ts[TX_BLEND_COLOR];
		t->br = bc >> 16 & 255;
		t->bg = bc >> 8 & 255;
		t->bb = bc & 255;
		t->type = ts[TX_TYPE];
		t->comps = ts[TX_COMPS];
		t->src = d->tc[u].p;
		/* rows s, t, q of the texture matrix times the coordinates' scale and bias; s and t
		   then times the size in texels << 8 */
		float tsc = tf[0];
		const float *tb = &tf[1];
		const float *rows[3] = {&tf[4], &tf[8], &tf[12]};
		float m[12];
		float kw[3] = {(float)t->w * 256.0f, (float)t->h * 256.0f, 1.0f};
		t->proj = !(rows[2][0] == 0 && rows[2][1] == 0 && rows[2][2] == 0 && rows[2][3] == 1);
		int nr = t->proj ? 3 : 2;
		for (int r = 0; r < nr; r++) {
			const float *R = rows[r];
			for (int j = 0; j < 3; j++)
				m[r * 4 + j] = R[j] * tsc * kw[r];
			m[r * 4 + 3] = (R[0] * tb[0] + R[1] * tb[1] + R[2] * tb[2] + R[3]) * kw[r];
		}
		fxm_make(&t->m, m, nr);
		c->ntex++;
	}
	return true;
}

/* --- clipping ------------------------------------------------------------------------------- */

static int64_t plane_dist(const struct rv *v, int p) {
	int64_t w = v->c[3];
	switch (p) {
		case 0:
			return (int64_t)v->c[2] + w;
		case 1:
			return w - v->c[2];
		case 2:
			return (int64_t)v->c[0] + w * GUARD;
		case 3:
			return w * GUARD - v->c[0];
		case 4:
			return (int64_t)v->c[1] + w * GUARD;
		default:
			return w * GUARD - v->c[1];
	}
}

static const uint32_t PLANE_BIT[6] = {OC_N, OC_F, OC_GL, OC_GR, OC_GB, OC_GT};

static inline int32_t lerp32(int32_t a, int32_t b, int32_t t) {
	return a + (int32_t)(((int64_t)(b - a) * t) >> 16);
}

static uint32_t lerp_argb(uint32_t a, uint32_t b, int32_t t) {
	uint32_t r = 0;
	for (int s = 0; s < 32; s += 8)
		r |= (uint32_t)lerp32((int32_t)(a >> s & 255), (int32_t)(b >> s & 255), t) << s;
	return r;
}

static void intersect(const struct ctx *c, const struct rv *a, const struct rv *b, int64_t da,
        int64_t db, struct rv *o) {
	int32_t t = (int32_t)(da * 65536 / (da - db));
	for (int i = 0; i < 4; i++)
		o->c[i] = lerp32(a->c[i], b->c[i], t);
	for (int i = 0; i < 4; i++)
		o->col[i] = lerp32(a->col[i], b->col[i], t);
	o->fog = lerp32(a->fog, b->fog, t);
	for (int i = 0; i < 4; i++)
		o->tex[i] = lerp32(a->tex[i], b->tex[i], t);
	o->back = lerp_argb(a->back, b->back, t);
	o->code = outcode(o->c);
	(void)c;
}

#define MAX_POLY 16

/* The polygon in[0..n) cut by the planes in mask; the vertices left. */
static int clip_poly(
        const struct ctx *c, struct rv *in, int n, struct rv *tmp, uint32_t mask, struct rv **out) {
	struct rv *src = in, *dst = tmp;
	for (int p = 0; p < 6 && n >= 3; p++) {
		if (!(mask & PLANE_BIT[p]))
			continue;
		int m = 0;
		for (int i = 0; i < n && m < MAX_POLY - 1; i++) {
			const struct rv *a = &src[i], *b = &src[(i + 1) % n];
			int64_t da = plane_dist(a, p), db = plane_dist(b, p);
			if (da >= 0)
				dst[m++] = *a;
			if ((da >= 0) != (db >= 0) && m < MAX_POLY)
				intersect(c, a, b, da, db, &dst[m++]);
		}
		n = m;
		struct rv *x = src;
		src = dst;
		dst = x;
	}
	*out = src;
	return n;
}

/* --- rasterising ---------------------------------------------------------------------------- */

enum {
	A_Z,
	A_R,
	A_G,
	A_B,
	A_A,
	A_F,
	A_W,
	A_U0,
	A_V0,
	A_U1,
	A_V1,
	A_N
};

/* 1/a as m * 2^-s, m in (2^29, 2^30]. */
struct rcp {
	int64_t m;
	int s;
};

static struct rcp rcp_make(uint64_t a) {
	int b = bits64(a) - 1;
	uint32_t an = b >= 30 ? (uint32_t)(a >> (b - 30)) : (uint32_t)(a << (30 - b));
	struct rcp r = {reciprocal61(an) >> 1, 30 + b};
	return r;
}

static int32_t rcp_mul(int64_t num, struct rcp r) {
	int sh = 0;
	uint64_t an = abs64(num);
	if (an >= ((uint64_t)1 << 31)) {
		sh = bits64(an) - 31;
		num >>= sh;
	}
	return sat32(shr64(num * r.m, r.s - sh));
}

struct pix {
	uint32_t *px;
	uint16_t *zb;
	int scan;
	unsigned flags;
	int blend, alpha_ref;
	bool fog, persp;
	int fog_r, fog_g, fog_b;
	const struct tex *tx;
	int tsh;   /* the shift of u/w and v/w */
	bool fast; /* REPLACE into the colour only: no put() */
};

static inline uint32_t texel(const struct tex *t, int32_t u, int32_t v) {
	int iu = u >> 8, iv = v >> 8;
	if (t->rs)
		iu &= t->wmask;
	else
		iu = iu < 0 ? 0 : iu > t->wmask ? t->wmask : iu;
	if (t->rt)
		iv &= t->hmask;
	else
		iv = iv < 0 ? 0 : iv > t->hmask ? t->hmask : iv;
	return t->px[(iv << t->wshift) + iu];
}

static inline uint32_t lerp_px(uint32_t a, uint32_t b, int f) {
	/* a * (256 - f) + b * f = (a << 8) + (b - a) * f. Keep
	   the packed arithmetic unsigned. Each weighted sum fits 16 bits. */
	const uint32_t mask = 0xff00ff;
	uint32_t rb = a & mask, ag = a >> 8 & mask;
	rb = (rb << 8) + ((b & mask) - rb) * f;
	ag = (ag << 8) + ((b >> 8 & mask) - ag) * f;
	return (rb >> 8 & mask) | (ag & ~mask);
}

/* Inline only in the frequently used modulated loop. The general
   texture loops and sprites share the out-of-line wrapper below. */
static inline __attribute__((always_inline)) uint32_t sample_linear(const struct tex *t,
        int32_t u, int32_t v) {
	u -= 128;
	v -= 128;
	int fu = u & 255, fv = v & 255;
	int u0 = u >> 8, v0 = v >> 8, u1 = u0 + 1, v1 = v0 + 1;
	if (t->rs) {
		u0 &= t->wmask;
		u1 &= t->wmask;
	} else {
		u0 = u0 < 0 ? 0 : u0 > t->wmask ? t->wmask : u0;
		u1 = u1 < 0 ? 0 : u1 > t->wmask ? t->wmask : u1;
	}
	if (t->rt) {
		v0 &= t->hmask;
		v1 &= t->hmask;
	} else {
		v0 = v0 < 0 ? 0 : v0 > t->hmask ? t->hmask : v0;
		v1 = v1 < 0 ? 0 : v1 > t->hmask ? t->hmask : v1;
	}
	const uint32_t *r0 = t->px + (v0 << t->wshift), *r1 = t->px + (v1 << t->wshift);
	return lerp_px(lerp_px(r0[u0], r0[u1], fu), lerp_px(r1[u0], r1[u1], fu), fv);
}

static uint32_t texel_linear(const struct tex *t, int32_t u, int32_t v) {
	return sample_linear(t, u, v);
}

/* The texture function of unit t on the fragment colour (JSR-184, Texture2D). */
static inline void tex_apply(const struct tex *t, uint32_t x, int *r, int *g, int *b, int *a) {
	int tr = x >> 16 & 255, tg = x >> 8 & 255, tb = x & 255, ta = x >> 24;
	switch (t->func) {
		case M3G_FUNC_REPLACE:
			if (!t->alpha_only) {
				*r = tr;
				*g = tg;
				*b = tb;
			}
			if (t->has_alpha)
				*a = ta;
			break;
		case M3G_FUNC_DECAL:
			if (!t->alpha_only) {
				*r += mul255(tr - *r, ta);
				*g += mul255(tg - *g, ta);
				*b += mul255(tb - *b, ta);
			}
			break;
		case M3G_FUNC_BLEND:
			if (!t->alpha_only) {
				*r += mul255(t->br - *r, tr);
				*g += mul255(t->bg - *g, tg);
				*b += mul255(t->bb - *b, tb);
			}
			*a = mul255(*a, ta);
			break;
		case M3G_FUNC_ADD:
			if (!t->alpha_only) {
				*r = *r + tr > 255 ? 255 : *r + tr;
				*g = *g + tg > 255 ? 255 : *g + tg;
				*b = *b + tb > 255 ? 255 : *b + tb;
			}
			*a = mul255(*a, ta);
			break;
		default: /* MODULATE */
			if (!t->alpha_only) {
				*r = mul255(*r, tr);
				*g = mul255(*g, tg);
				*b = mul255(*b, tb);
			}
			*a = mul255(*a, ta);
			break;
	}
}

static inline void put(const struct pix *P, uint32_t *dst, int r, int g, int b, int a) {
	uint32_t d = *dst;
	int dr = d >> 16 & 255, dg = d >> 8 & 255, db = d & 255, da = d >> 24;
	switch (P->blend) {
		case B_ALPHA:
			/* This skips colour work only. The caller still writes depth. */
			if (a == 0)
				return;
			if (a == 255 && (unsigned)(r | g | b) <= 255)
				break;
			r = dr + mul255(r - dr, a);
			g = dg + mul255(g - dg, a);
			b = db + mul255(b - db, a);
			a = da + mul255(a - da, a);
			break;
		case B_ALPHA_ADD:
			r = dr + mul255(r, a);
			g = dg + mul255(g, a);
			b = db + mul255(b, a);
			r = r > 255 ? 255 : r;
			g = g > 255 ? 255 : g;
			b = b > 255 ? 255 : b;
			a = da;
			break;
		case B_MODULATE:
			r = mul255(r, dr);
			g = mul255(g, dg);
			b = mul255(b, db);
			a = mul255(a, da);
			break;
		case B_MODULATE_X2:
			r = 2 * mul255(r, dr);
			g = 2 * mul255(g, dg);
			b = 2 * mul255(b, db);
			a = 2 * mul255(a, da);
			r = r > 255 ? 255 : r;
			g = g > 255 ? 255 : g;
			b = b > 255 ? 255 : b;
			a = a > 255 ? 255 : a;
			break;
		default:
			break;
	}
	uint32_t o = d;
	if (P->flags & F_COLOR_WRITE)
		o = (o & 0xff000000) | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
	if ((P->flags & (F_ALPHA_WRITE | F_TARGET_ALPHA)) == (F_ALPHA_WRITE | F_TARGET_ALPHA))
		o = (o & 0xffffff) | (uint32_t)a << 24;
	*dst = o;
}

/* 1/oow as r * 2^-sh: one 16-bit reciprocal for all the coordinates. */
struct prcp {
	uint32_t r;
	int sh;
};

static inline struct prcp prcp_make(uint32_t oow, int tsh) {
	struct prcp p = {0, 0};
	if (oow == 0)
		return p;
	int n = clz32(oow);
	p.r = span_reciprocal((oow << n) >> 16);
	p.sh = 48 - n - tsh;
	return p;
}

/* u = uw / oow, uw carrying the triangle's shift. */
static inline int32_t pdiv(int32_t uw, struct prcp p) {
	return sat32(shr64((int64_t)uw * p.r, p.sh));
}

static inline bool nearest_repeat_no_fog(const struct pix *P) {
	const struct tex *t = P->tx;
	return !P->fog && !t->linear && t->rs && t->rt;
}

/* A constant tint can be loaded once per segment. REPLACE and white
   (all three eight-bit channels set) can copy the texel RGB directly. */
static inline __attribute__((always_inline)) void tint_pixels(bool tint,
        const struct tex *t, uint32_t *row,
        uint16_t *zrow, int x, int end, const int32_t *a, int32_t z, int32_t dz,
        int32_t u, int32_t v, int32_t du, int32_t dv) {
	unsigned r = a[A_R] >> 16, g = a[A_G] >> 16, b = a[A_B] >> 16;
	for (; x < end; x++, u += du, v += dv, z += dz) {
		if ((uint32_t)(z >> 12) > zrow[x])
			continue;
		int iu = (u >> 8) & t->wmask, iv = (v >> 8) & t->hmask;
		uint32_t tx = t->px[(iv << t->wshift) + iu];
		uint32_t rgb = tx & 0xffffff;
		if (tint) {
			rgb = (uint32_t)mul255(r, tx >> 16 & 255) << 16 |
			      (uint32_t)mul255(g, tx >> 8 & 255) << 8 |
			      (uint32_t)mul255(b, tx & 255);
		}
		row[x] = (row[x] & 0xff000000) | rgb;
		zrow[x] = (uint16_t)(z >> 12);
	}
}

static __attribute__((noinline)) void tinted_span(const struct tex *t, uint32_t *row,
        uint16_t *zrow, int x, int end, const int32_t *a, int32_t z, int32_t dz,
        int32_t u, int32_t v, int32_t du, int32_t dv) {
	unsigned r = a[A_R] >> 16, g = a[A_G] >> 16, b = a[A_B] >> 16;
	/* Decide once per segment. Otherwise ARM GCC can perform all
	   three multiplies even when the texel is copied unchanged. */
	if (t->func == M3G_FUNC_REPLACE || (r & g & b) == 255)
		tint_pixels(false, t, row, zrow, x, end, a, z, dz, u, v, du, dv);
	else
		tint_pixels(true, t, row, zrow, x, end, a, z, dz, u, v, du, dv);
}

/* A single texture with depth test and colour writes independent of
   alpha. REPLACE always takes the nearest repeat path here.
   Keeping this loop separate avoids spilling the general span's state
   into the inner loop on ARM. Perspective has been resolved at both ends.
   Gradients start at x0 even when x begins a later perspective segment. */
static __attribute__((noinline)) void modulated_span(const struct pix *P, uint32_t *row,
        uint16_t *zrow, int x0, int x, int end, const int32_t *a, const int32_t *dx,
        int32_t u, int32_t v, int32_t du, int32_t dv) {
	const struct tex *t = P->tx;
	if (nearest_repeat_no_fog(P) &&
	        (t->func == M3G_FUNC_REPLACE || !(dx[A_R] | dx[A_G] | dx[A_B]))) {
		tinted_span(t, row, zrow, x, end, a, a[A_Z] + dx[A_Z] * (x - x0), dx[A_Z], u, v, du, dv);
		return;
	}
	for (; x < end; x++, u += du, v += dv) {
		int i = x - x0;
		uint32_t z = (uint32_t)((a[A_Z] + dx[A_Z] * i) >> 12);
		if (z > zrow[x])
			continue;
		uint32_t tx = t->linear ? sample_linear(t, u, v) : texel(t, u, v);
		int cr = mul255((a[A_R] + dx[A_R] * i) >> 16, tx >> 16 & 255);
		int cg = mul255((a[A_G] + dx[A_G] * i) >> 16, tx >> 8 & 255);
		int cb = mul255((a[A_B] + dx[A_B] * i) >> 16, tx & 255);
		if (P->fog) {
			int ff = (a[A_F] + dx[A_F] * i) >> 16;
			cr = P->fog_r + (((cr - P->fog_r) * ff) >> 8);
			cg = P->fog_g + (((cg - P->fog_g) * ff) >> 8);
			cb = P->fog_b + (((cb - P->fog_b) * ff) >> 8);
		}
		row[x] = (row[x] & 0xff000000) | (uint32_t)cr << 16 | (uint32_t)cg << 8 |
		         (uint32_t)cb;
		zrow[x] = (uint16_t)z;
	}
}

/* One row of pixels [x0, x1) of row y, the attributes at x0 in a[], their steps in dx[]. */
static inline __attribute__((always_inline)) void draw_span_body(int ntex, bool modulated,
        const struct pix *P, int y, int x0, int x1, int32_t *a, const int32_t *dx) {
	uint32_t *row = P->px + y * P->scan;
	uint16_t *zrow = P->zb ? P->zb + y * P->scan : NULL;
	unsigned fl = P->flags;
	int32_t z = a[A_Z], dz = dx[A_Z];
	int32_t r = a[A_R], g = a[A_G], b = a[A_B], al = a[A_A];
	int32_t dr = dx[A_R], dg = dx[A_G], db = dx[A_B], da = dx[A_A];
	int32_t f = a[A_F], df = dx[A_F];
	int32_t u[2] = {0, 0}, v[2] = {0, 0}, du[2] = {0, 0}, dv[2] = {0, 0};
	int32_t uw[2] = {a[A_U0], a[A_U1]}, vw[2] = {a[A_V0], a[A_V1]};
	int32_t duw[2] = {dx[A_U0], dx[A_U1]}, dvw[2] = {dx[A_V0], dx[A_V1]};
	int32_t oow = a[A_W], doow = dx[A_W];
	int32_t eu[2] = {0, 0}, ev[2] = {0, 0};
	if (ntex && P->persp) {
		struct prcp p = prcp_make((uint32_t)oow, P->tsh);
		for (int k = 0; k < ntex; k++) {
			u[k] = pdiv(uw[k], p);
			v[k] = pdiv(vw[k], p);
		}
	}
	int x = x0;
	while (x < x1) {
		int end = x1;
		if (ntex) {
			if (P->persp) {
				/* exact at both ends of each SPAN pixels, linear between */
				end = x + SPAN < x1 ? x + SPAN : x1;
				int len = end - x;
				if (modulated && len == 1) {
					modulated_span(P, row, zrow, x0, x, end, a, dx, u[0], v[0], 0, 0);
					return;
				}
				oow += doow * len;
				struct prcp p = prcp_make((uint32_t)oow, P->tsh);
				for (int k = 0; k < ntex; k++) {
					uw[k] += duw[k] * len;
					vw[k] += dvw[k] * len;
					int32_t ue = eu[k] = pdiv(uw[k], p), ve = ev[k] = pdiv(vw[k], p);
					du[k] = len == SPAN ? (ue - u[k]) >> 4 : (ue - u[k]) / len;
					dv[k] = len == SPAN ? (ve - v[k]) >> 4 : (ve - v[k]) / len;
				}
			} else {
				for (int k = 0; k < ntex; k++) {
					u[k] = uw[k];
					v[k] = vw[k];
					du[k] = duw[k];
					dv[k] = dvw[k];
				}
			}
		}
		if (modulated) {
			modulated_span(P, row, zrow, x0, x, end, a, dx, u[0], v[0], du[0], dv[0]);
			x = end;
		}
		for (; x < end; x++) {
			if (fl & F_DEPTH_TEST) {
				if ((uint32_t)(z >> 12) > zrow[x])
					goto next;
			}
			int cr = r >> 16, cg = g >> 16, cb = b >> 16, ca = al >> 16;
			for (int k = 0; k < ntex; k++) {
				const struct tex *t = &P->tx[k];
				uint32_t tx = t->linear ? texel_linear(t, u[k], v[k]) : texel(t, u[k], v[k]);
				tex_apply(t, tx, &cr, &cg, &cb, &ca);
			}
			if (P->fog) {
				int ff = f >> 16;
				cr = P->fog_r + (((cr - P->fog_r) * ff) >> 8);
				cg = P->fog_g + (((cg - P->fog_g) * ff) >> 8);
				cb = P->fog_b + (((cb - P->fog_b) * ff) >> 8);
			}
			if (P->alpha_ref && ca + (ca >> 7) < P->alpha_ref)
				goto next;
			if (P->fast)
				row[x] = (row[x] & 0xff000000) | (uint32_t)cr << 16 | (uint32_t)cg << 8 |
				         (uint32_t)cb;
			else
				put(P, &row[x], cr, cg, cb, ca);
			if (fl & F_DEPTH_WRITE)
				zrow[x] = (uint16_t)(z >> 12);
		next:
			z += dz;
			r += dr;
			g += dg;
			b += db;
			al += da;
			f += df;
			for (int k = 0; k < ntex; k++) {
				u[k] += du[k];
				v[k] += dv[k];
			}
		}
		if (ntex && !P->persp) {
			for (int k = 0; k < ntex; k++) {
				uw[k] = u[k];
				vw[k] = v[k];
			}
		}
		if (ntex && P->persp) {
			for (int k = 0; k < ntex; k++) {
				u[k] = eu[k];
				v[k] = ev[k];
			}
		}
	}
}

/* Two active units are uncommon. Keep them out of the single-unit loop. */
static __attribute__((noinline)) void paired_textures(const struct pix *P, int y, int x0, int x1,
        int32_t *a, const int32_t *dx) {
	draw_span_body(2, false, P, y, x0, x1, a, dx);
}

static __attribute__((noinline)) void single_texture(const struct pix *P, int y, int x0, int x1,
        int32_t *a, const int32_t *dx) {
	draw_span_body(1, false, P, y, x0, x1, a, dx);
}

/* Textured triangles reach here with one or two active units. Keep
   the unit count constant inside each loop so the compiler can remove
   indexed coordinate arrays from the common single-unit path. */
static inline __attribute__((always_inline)) void draw_span(int ntex, const struct pix *P, int y,
        int x0, int x1, int32_t *a, const int32_t *dx) {
	const struct tex *t = P->tx;
	if (ntex == 1 && !t->alpha_only && P->fast && !P->alpha_ref &&
	        (P->flags & (F_DEPTH_TEST | F_DEPTH_WRITE)) == (F_DEPTH_TEST | F_DEPTH_WRITE) &&
	        (t->func == M3G_FUNC_MODULATE ||
	         (t->func == M3G_FUNC_REPLACE && nearest_repeat_no_fog(P))))
		draw_span_body(1, true, P, y, x0, x1, a, dx);
	else if (ntex == 1)
		single_texture(P, y, x0, x1, a, dx);
	else
		paired_textures(P, y, x0, x1, a, dx);
}

/* A constant unit count removes the coordinate arrays and texture loops entirely
   for untextured triangles. Keep that loop separate from the textured one. */
static __attribute__((noinline)) void untextured(const struct pix *P, int y, int x0, int x1,
        int32_t *a, const int32_t *dx) {
	draw_span_body(0, false, P, y, x0, x1, a, dx);
}

/* An edge from (xa, ya) to (xb, yb) (16ths): x at the centre of row y, and its step per row,
   in 65536ths of a pixel. */
static void edge_start(
        int32_t xa, int32_t ya, int32_t xb, int32_t yb, int y, int64_t *x, int64_t *dx) {
	int32_t dy = yb - ya;
	if (dy <= 0) {
		*x = (int64_t)xb * 4096;
		*dx = 0;
		return;
	}
	*dx = (int64_t)(xb - xa) * 65536 / dy;
	*x = (int64_t)xa * 4096 + ((int64_t)(y * 16 + 8 - ya) * *dx >> 4);
}

/* v at a row's first pixel, moved so that it stays in 0..max to the last one, step * n further on:
   the steps are rounded and leave the range of the vertices by a little on a long row. */
static inline int32_t row_start(int32_t v, int32_t step, int n, int32_t max) {
	v = v < 0 ? 0 : v > max ? max : v;
	int64_t end = v + (int64_t)step * n;
	return end < 0 ? (int32_t)(v - end) : end > max ? (int32_t)(v - (end - max)) : v;
}

/* One triangle of projected vertices; flat is the vertex whose colour a flat one takes. */
static void triangle(
        struct ctx *c, const struct rv *const in[3], const struct rv *flat, bool back) {
	const struct rv *v[3] = {in[0], in[1], in[2]};
	/* sort by y */
	if (v[1]->sy < v[0]->sy) {
		const struct rv *t = v[0];
		v[0] = v[1];
		v[1] = t;
	}
	if (v[2]->sy < v[1]->sy) {
		const struct rv *t = v[1];
		v[1] = v[2];
		v[2] = t;
	}
	if (v[1]->sy < v[0]->sy) {
		const struct rv *t = v[0];
		v[0] = v[1];
		v[1] = t;
	}
	int32_t x0 = v[0]->sx, y0 = v[0]->sy, x1 = v[1]->sx, y1 = v[1]->sy;
	int32_t x2 = v[2]->sx, y2 = v[2]->sy;
	int64_t area = (int64_t)(x1 - x0) * (y2 - y0) - (int64_t)(x2 - x0) * (y1 - y0);
	if (area == 0)
		return;
	int ys = (y0 - 8 + 15) >> 4, ye = (y2 - 8 + 15) >> 4;
	if (ys < c->vy0)
		ys = c->vy0;
	if (ye > c->vy1)
		ye = c->vy1;
	if (ys >= ye)
		return;

	struct pix P;
	P.px = c->t->px;
	P.zb = c->t->depth;
	P.scan = c->t->scan;
	P.flags = c->flags;
	P.blend = c->blend;
	P.alpha_ref = c->alpha_ref;
	P.fog = c->fog_mode != 0;
	P.fog_r = c->fog_r;
	P.fog_g = c->fog_g;
	P.fog_b = c->fog_b_;
	P.tx = c->tx;
	bool gouraud = !(c->flags & F_FLAT);
	P.persp = false;
	P.tsh = 0;
	P.fast = c->blend == B_REPLACE && (c->flags & F_COLOR_WRITE) &&
	         (c->flags & (F_ALPHA_WRITE | F_TARGET_ALPHA)) != (F_ALPHA_WRITE | F_TARGET_ALPHA);

	/* the attributes per vertex */
	int64_t at[3][A_N];
	uint32_t use = 1u << A_Z | (P.fog ? 1u << A_F : 0);
	int32_t a[A_N] = {0};
	for (int i = 0; i < 3; i++) {
		const struct rv *x = v[i];
		at[i][A_Z] = x->sz;
		at[i][A_F] = (int64_t)x->fog << 8;
		if (!gouraud)
			continue;
		if (back) {
			at[i][A_R] = (int64_t)(x->back >> 16 & 255) << 16;
			at[i][A_G] = (int64_t)(x->back >> 8 & 255) << 16;
			at[i][A_B] = (int64_t)(x->back & 255) << 16;
			at[i][A_A] = (int64_t)(x->back >> 24) << 16;
		} else {
			for (int k = 0; k < 4; k++)
				at[i][A_R + k] = x->col[k];
		}
	}
	if (gouraud) {
		use |= 1u << A_R | 1u << A_G | 1u << A_B | 1u << A_A;
	} else {
		/* Flat colours use the provoking vertex, even after clipping and
		   sorting. Their gradients stay zero, so all spans can share the
		   same interpolator and texture paths. */
		if (back) {
			a[A_R] = flat->back & 0xff0000;
			a[A_G] = (flat->back & 0xff00) << 8;
			a[A_B] = (flat->back & 255) << 16;
			a[A_A] = (flat->back >> 24) << 16;
		} else {
			memcpy(&a[A_R], flat->col, 4 * sizeof(a[0]));
		}
	}
	if (c->ntex) {
		/* Repeated textures: move the coordinates by whole textures near 0. */
		int32_t off[4];
		for (int k = 0; k < c->ntex * 2; k++) {
			const struct tex *t = &c->tx[k >> 1];
			bool rep = (k & 1) ? t->rt : t->rs;
			int32_t size = ((k & 1) ? t->h : t->w) << 8;
			int32_t m = v[0]->tex[k];
			for (int i = 1; i < 3; i++) {
				if (v[i]->tex[k] < m)
					m = v[i]->tex[k];
			}
			off[k] = rep ? (m >= 0 ? m / size : -((-m + size - 1) / size)) * size : 0;
		}
		uint32_t imax = 0, imin = UINT32_MAX;
		int emin = v[0]->e;
		for (int i = 1; i < 3; i++) {
			if (v[i]->e < emin)
				emin = v[i]->e;
		}
		uint32_t oow[3];
		for (int i = 0; i < 3; i++) {
			int s = v[i]->e - emin + 7;
			oow[i] = s >= 32 ? 0 : v[i]->inv >> s;
			if (oow[i] > imax)
				imax = oow[i];
			if (oow[i] < imin)
				imin = oow[i];
		}
		P.persp = (c->flags & F_PERSPECTIVE) && (uint64_t)(imax - imin) * 512 > imax;
		if (P.persp) {
			int64_t m = 0;
			for (int i = 0; i < 3; i++) {
				for (int k = 0; k < c->ntex * 2; k++) {
					int64_t p = (int64_t)(v[i]->tex[k] - off[k]) * oow[i];
					at[i][A_U0 + k] = p;
					if ((int64_t)abs64(p) > m)
						m = (int64_t)abs64(p);
				}
				at[i][A_W] = oow[i];
			}
			int b = bits64((uint64_t)m);
			P.tsh = b > 29 ? b - 29 : 0;
			for (int i = 0; i < 3; i++) {
				for (int k = 0; k < c->ntex * 2; k++)
					at[i][A_U0 + k] >>= P.tsh;
			}
			use |= 1u << A_W;
		} else {
			for (int i = 0; i < 3; i++) {
				for (int k = 0; k < c->ntex * 2; k++)
					at[i][A_U0 + k] = v[i]->tex[k] - off[k];
			}
		}
		for (int k = 0; k < c->ntex * 2; k++)
			use |= 1u << (A_U0 + k);
	}

	/* A constant attribute has the same starting value on every
	   scanline. Depth is reset even when constant because zoff is
	   added to it in place below. */
	int active[A_N], count = 0;
	/* gradients per pixel */
	struct rcp ra = rcp_make(abs64(area));
	int32_t gx[A_N], gy[A_N];
	memset(gx, 0, sizeof(gx));
	memset(gy, 0, sizeof(gy));
	int64_t dy1 = y1 - y0, dy2 = y2 - y0, dx1 = x1 - x0, dx2 = x2 - x0;
	for (int k = 0; k < A_N; k++) {
		if (!(use & (1u << k)))
			continue;
		int64_t d1 = at[1][k] - at[0][k], d2 = at[2][k] - at[0][k];
		if (k != A_Z && !d1 && !d2) {
			a[k] = sat32(at[0][k]);
			continue;
		}
		active[count++] = k;
		int64_t nx = (d1 * dy2 - d2 * dy1) * 16, ny = (d2 * dx1 - d1 * dx2) * 16;
		if (area < 0) {
			nx = -nx;
			ny = -ny;
		}
		gx[k] = rcp_mul(nx, ra);
		gy[k] = rcp_mul(ny, ra);
	}
	int32_t zoff = c->zoff_units;
	if (c->zoff_factor != 0) {
		int32_t gm = gx[A_Z] < 0 ? -gx[A_Z] : gx[A_Z];
		int32_t gn = gy[A_Z] < 0 ? -gy[A_Z] : gy[A_Z];
		zoff += (int32_t)(c->zoff_factor * (float)(gm > gn ? gm : gn));
	}

	/* edges: x in 65536ths of a pixel at row centres, stepped by rows */
	bool long_left = area > 0;
	int64_t xlong, dlong, xshort = 0, dshort = 0;
	edge_start(x0, y0, x2, y2, ys, &xlong, &dlong);
	int half = -1;
	for (int y = ys; y < ye; y++) {
		int32_t yc = y * 16 + 8;
		int h = yc < y1 ? 0 : 1;
		if (h != half) {
			half = h;
			if (h == 0)
				edge_start(x0, y0, x1, y1, y, &xshort, &dshort);
			else
				edge_start(x1, y1, x2, y2, y, &xshort, &dshort);
		}
		int64_t xl = xlong, xr = xshort;
		xlong += dlong;
		xshort += dshort;
		if (!long_left) {
			int64_t t = xl;
			xl = xr;
			xr = t;
		}
		int xs = (int)((xl - 32768 + 65535) >> 16), xe = (int)((xr - 32768 + 65535) >> 16);
		if (xs < c->vx0)
			xs = c->vx0;
		if (xe > c->vx1)
			xe = c->vx1;
		if (xs >= xe)
			continue;
		int64_t ox = (int64_t)xs * 16 + 8 - x0, oy = (int64_t)yc - y0;
		for (int j = 0; j < count; j++) {
			int k = active[j];
			a[k] = sat32(at[0][k] + (((int64_t)gx[k] * ox + (int64_t)gy[k] * oy) >> 4));
		}
		a[A_Z] += zoff;
		if (a[A_Z] < 0)
			a[A_Z] = 0;
		if (gouraud) {
			for (int k = A_R; k <= A_A; k++)
				a[k] = row_start(a[k], gx[k], xe - xs - 1, (255 << 16) + 0xffff);
		}
		if (P.fog)
			a[A_F] = row_start(a[A_F], gx[A_F], xe - xs - 1, (256 << 16) + 0xffff);
		if (c->ntex == 0)
			untextured(&P, y, xs, xe, a, gx);
		else
			draw_span(c->ntex, &P, y, xs, xe, a, gx);
	}
}

/* --- drawing -------------------------------------------------------------------------------- */

static void draw_poly(struct ctx *c, struct rv *const p[], int n, const struct rv *flat) {
	/* facing from the polygon's signed area (y down: a counter-clockwise face is negative) */
	int64_t area = 0;
	for (int i = 0; i < n; i++) {
		const struct rv *a = p[i], *b = p[(i + 1) % n];
		area += (int64_t)a->sx * b->sy - (int64_t)b->sx * a->sy;
	}
	if (area == 0)
		return;
	bool front = (c->flags & F_CW) ? area > 0 : area < 0;
	int cull = c->d->st[S_CULL];
	if ((cull == 1 && !front) || (cull == 2 && front))
		return;
	bool back = !front && (c->flags & F_TWO_SIDED) && (c->flags & F_LIGHTING);
	for (int i = 1; i + 1 < n; i++) {
		const struct rv *t[3] = {p[0], p[i], p[i + 1]};
		triangle(c, t, flat, back);
	}
}

static void draw_triangle(struct ctx *c, struct rv *verts, int i0, int i1, int i2) {
	struct rv *a = &verts[i0], *b = &verts[i1], *cc = &verts[i2];
	uint32_t and_ = a->code & b->code & cc->code;
	if (and_ & (OC_L | OC_R | OC_B | OC_T | OC_N | OC_F))
		return;
	if (!(a->code & OC_SHADED))
		shade(c, i0, a);
	if (!(b->code & OC_SHADED))
		shade(c, i1, b);
	if (!(cc->code & OC_SHADED))
		shade(c, i2, cc);
	uint32_t or_ = (a->code | b->code | cc->code) & OC_CLIP;
	if (!or_) {
		struct rv *p[3] = {a, b, cc};
		draw_poly(c, p, 3, cc);
		return;
	}
	struct rv in[MAX_POLY], tmp[MAX_POLY];
	in[0] = *a;
	in[1] = *b;
	in[2] = *cc;
	struct rv flat = *cc;
	struct rv *res;
	int n = clip_poly(c, in, 3, tmp, or_, &res);
	if (n < 3)
		return;
	struct rv *p[MAX_POLY];
	for (int i = 0; i < n; i++) {
		if (!(res[i].code & OC_PROJECTED))
			project(c, &res[i]);
		p[i] = &res[i];
	}
	draw_poly(c, p, n, &flat);
}

void m3g_draw(const struct m3g_target *t, const struct m3g_draw *d) {
	const int32_t *idx = d->indices;
	int total = 0, vmin = INT32_MAX, vmax = -1;
	for (int s = 0; s < d->nlengths; s++)
		total += d->lengths[s];
	for (int i = 0; i < total; i++) {
		if (idx[i] < vmin)
			vmin = idx[i];
		if (idx[i] > vmax)
			vmax = idx[i];
	}
	/* Validate every index before reading positions or writing scratch. */
	if (vmin < 0 || vmax < 0 || vmax >= d->st[S_COUNT])
		return;
	struct ctx c;
	if (!setup(&c, t, d, vmin, vmax))
		return;
	struct rv *verts = (struct rv *)d->scratch;
	int p = 0;
	for (int s = 0; s < d->nlengths; s++) {
		int n = d->lengths[s];
		for (int i = 0; i + 2 < n; i++) {
			int a = idx[p + i], b = idx[p + i + 1], cc = idx[p + i + 2];
			if (a == b || b == cc || a == cc)
				continue;
			if (i & 1)
				draw_triangle(&c, verts, b, a, cc);
			else
				draw_triangle(&c, verts, a, b, cc);
		}
		p += n;
	}
}

/* Whole words for an RGBA target. On an RGB target the caller owns the
   alpha byte, so keep it even when clearing a full screen. */
static inline __attribute__((always_inline)) void clear_colors(
        uint32_t *p, int n, uint32_t color, bool alpha) {
	typedef uint32_t pixels4 __attribute__((vector_size(16), aligned(4)));
	int i = 0;
	if (alpha) {
		pixels4 block = {color, color, color, color};
		for (; i <= n - 4; i += 4)
			__builtin_memcpy(__builtin_assume_aligned(p + i, 4), &block, sizeof(block));
		for (; i < n; i++)
			p[i] = color;
	} else {
		color &= 0xffffff;
		for (; i <= n - 4; i += 4) {
			pixels4 block;
			__builtin_memcpy(&block, __builtin_assume_aligned(p + i, 4), sizeof(block));
			block = (block & 0xff000000u) | color;
			__builtin_memcpy(__builtin_assume_aligned(p + i, 4), &block, sizeof(block));
		}
		for (; i < n; i++)
			p[i] = (p[i] & 0xff000000) | color;
	}
}

void m3g_clear(const struct m3g_target *t, int x0, int y0, int x1, int y1, uint32_t argb,
        bool color, bool depth, bool target_alpha) {
	if (x1 <= x0 || y1 <= y0)
		return;
	int n = x1 - x0;
	if (n == t->scan) {
		n *= y1 - y0;
		y1 = y0 + 1;
	}
	for (int y = y0; y < y1; y++) {
		if (color)
			clear_colors(t->px + y * t->scan + x0, n, argb, target_alpha);
		if (depth && t->depth)
			memset(t->depth + y * t->scan + x0, 0xff, n * sizeof(*t->depth));
	}
}

/* The image coordinate of pixel i of n over the crop [c, c + cw), or -1 outside a BORDER
   image. */
static int bg_coord(int i, int n, int c, int cw, int size, bool repeat) {
	int v = c + (int)(((int64_t)(2 * i + 1) * cw) / (2 * n));
	if (cw < 0)
		v--;
	if (repeat) {
		v %= size;
		return v < 0 ? v + size : v;
	}
	return v < 0 || v >= size ? -1 : v;
}

/* Shared by 1:1 crops and repeated rows. Keep the block stores out
 * of both coordinate loops on ARM. */
static __attribute__((noinline)) void background_row(
        uint32_t *d, const uint32_t *s, int w, bool ta) {
	if (ta) {
		memcpy(d, s, (size_t)w * sizeof(*d));
	} else {
		int x = 0;
		for (; x <= w - 4; x += 4) {
			uint32_t a = s[x], b = s[x + 1], c = s[x + 2], f = s[x + 3];
			d[x] = (d[x] & 0xff000000u) | (a & 0xffffffu);
			d[x + 1] = (d[x + 1] & 0xff000000u) | (b & 0xffffffu);
			d[x + 2] = (d[x + 2] & 0xff000000u) | (c & 0xffffffu);
			d[x + 3] = (d[x + 3] & 0xff000000u) | (f & 0xffffffu);
		}
		for (; x < w; x++)
			d[x] = (d[x] & 0xff000000u) | (s[x] & 0xffffffu);
	}
}

void m3g_background(const struct m3g_target *t, const int32_t *st, const uint32_t *img) {
	int iw = st[BG_IW], ih = st[BG_IH];
	uint32_t color = (uint32_t)st[BG_COLOR];
	bool ta = st[BG_TARGET_ALPHA];
	/* Pixel centres map one to one when crop and viewport have equal
	   dimensions. Check the clipped source rectangle before skipping
	   repeat/border handling. Leave in-place feedback to the general path. */
	int left = st[BG_CX0], top = st[BG_CY0];
	int w = st[BG_CX1] - left, h = st[BG_CY1] - top;
	if (img != t->px && w > 0 && h > 0 && st[BG_VW] == st[BG_CROP_W] &&
	        st[BG_VH] == st[BG_CROP_H] && left >= st[BG_VX] && top >= st[BG_VY]) {
		int64_t sx = (int64_t)left - st[BG_VX] + st[BG_CROP_X];
		int64_t sy = (int64_t)top - st[BG_VY] + st[BG_CROP_Y];
		if (sx >= 0 && sx <= iw - w && sy >= 0 && sy <= ih - h) {
			uint32_t *dst = t->px + top * t->scan + left;
			const uint32_t *src = img + (int)sy * iw + (int)sx;
			for (int y = 0; y < h; y++) {
				uint32_t *d = dst + y * t->scan;
				const uint32_t *s = src + y * iw;
				background_row(d, s, w, ta);
			}
			return;
		}
	}
	int16_t cols[256]; /* the image's column of each pixel of a run of the row, -1 outside */
	for (int x0 = st[BG_CX0]; x0 < st[BG_CX1]; x0 += 256) {
		int x1 = x0 + 256 < st[BG_CX1] ? x0 + 256 : st[BG_CX1];
		for (int x = x0; x < x1; x++)
			cols[x - x0] = (int16_t)bg_coord(
			        x - st[BG_VX], st[BG_VW], st[BG_CROP_X], st[BG_CROP_W], iw, st[BG_REPEAT_X]);
		int previous = -2;
		for (int y = st[BG_CY0]; y < st[BG_CY1]; y++) {
			uint32_t *row = t->px + y * t->scan;
			int iy = bg_coord(
			        y - st[BG_VY], st[BG_VH], st[BG_CROP_Y], st[BG_CROP_H], ih, st[BG_REPEAT_Y]);
			/* On vertical enlargement consecutive rows often sample
			   the same texels. Keep the new row's own alpha bytes. */
			if (iy == previous && img != t->px) {
				background_row(row + x0, row - t->scan + x0, x1 - x0, ta);
				continue;
			}
			previous = iy;
			const uint32_t *src = iy < 0 ? NULL : img + iy * iw;
			for (int x = x0; x < x1; x++) {
				int ix = cols[x - x0];
				uint32_t c = ix < 0 || !src ? color : src[ix];
				row[x] = ta ? c : (row[x] & 0xff000000) | (c & 0xffffff);
			}
		}
	}
}

void m3g_sprite(const struct m3g_target *t, const uint32_t *img, const int32_t *st) {
	int32_t X0 = st[SP_X0], Y0 = st[SP_Y0], X1 = st[SP_X1], Y1 = st[SP_Y1];
	if (X1 <= X0 || Y1 <= Y0)
		return;
	int xs = (X0 - 8 + 15) >> 4, xe = (X1 - 8 + 15) >> 4;
	int ys = (Y0 - 8 + 15) >> 4, ye = (Y1 - 8 + 15) >> 4;
	if (xs < st[SP_CX0])
		xs = st[SP_CX0];
	if (ys < st[SP_CY0])
		ys = st[SP_CY0];
	if (xe > st[SP_CX1])
		xe = st[SP_CX1];
	if (ye > st[SP_CY1])
		ye = st[SP_CY1];
	struct pix P;
	memset(&P, 0, sizeof(P));
	P.flags = (unsigned)st[SP_FLAGS];
	if (!t->depth)
		P.flags &= ~(unsigned)(F_DEPTH_TEST | F_DEPTH_WRITE);
	P.blend = st[SP_BLEND];
	int iw = st[SP_IW], ih = st[SP_IH];
	int cxs = st[SP_CROP_X], cys = st[SP_CROP_Y], cw = st[SP_CROP_W], ch = st[SP_CROP_H];
	int aw = cw < 0 ? -cw : cw, ah = ch < 0 ? -ch : ch;
	int fog = st[SP_FOG] >> 8;
	uint32_t fc = (uint32_t)st[SP_FOG_COLOR];
	int fr = fc >> 16 & 255, fg = fc >> 8 & 255, fb = fc & 255;
	int32_t alpha = st[SP_ALPHA];
	uint16_t z = (uint16_t)(st[SP_DEPTH] < 0 ? 0 : st[SP_DEPTH] > 65535 ? 65535 : st[SP_DEPTH]);
	for (int y = ys; y < ye; y++) {
		int fy = (int)(((int64_t)(y * 16 + 8 - Y0) * ah) / (Y1 - Y0));
		int iy = ch < 0 ? cys + ah - 1 - fy : cys + fy;
		if (iy < 0 || iy >= ih)
			continue;
		uint32_t *row = t->px + y * t->scan;
		uint16_t *zrow = t->depth ? t->depth + y * t->scan : NULL;
		for (int x = xs; x < xe; x++) {
			int fx = (int)(((int64_t)(x * 16 + 8 - X0) * aw) / (X1 - X0));
			int ix = cw < 0 ? cxs + aw - 1 - fx : cxs + fx;
			if (ix < 0 || ix >= iw)
				continue;
			if ((P.flags & F_DEPTH_TEST) && z > zrow[x])
				continue;
			uint32_t c = img[iy * iw + ix];
			int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
			int a = (int)(((int64_t)(c >> 24) * alpha) >> 16);
			if (a > 255)
				a = 255;
			r = fr + (((r - fr) * fog) >> 8);
			g = fg + (((g - fg) * fog) >> 8);
			b = fb + (((b - fb) * fog) >> 8);
			if (st[SP_ALPHA_REF] && a + (a >> 7) < st[SP_ALPHA_REF])
				continue;
			put(&P, &row[x], r, g, b, a);
			if (P.flags & F_DEPTH_WRITE)
				zrow[x] = z;
		}
	}
}

void m3g_morph(int32_t *out, const void *src, int type, int n, int32_t w, bool first) {
	for (int i = 0; i < n; i++) {
		int32_t v = rd(src, type, i);
		int64_t p = (type & 15) == 4 ? ((int64_t)v * w) >> 16 : ((int64_t)v * w) >> 8;
		out[i] = first ? sat32(p) : sat32((int64_t)out[i] + p);
	}
}

/* A Java int[] only guarantees word alignment. */
static int64_t weight_sum(const int32_t *wsum, int v) {
	int64_t total;
	memcpy(&total, wsum + 2 * v, sizeof(total));
	return total;
}

void m3g_skin(int32_t *pos, int32_t *nrm, const void *src_pos, int pos_type, const void *src_nrm,
        int nrm_type, int n, const float *mats, const int32_t *ranges, int bones, int32_t *wsum) {
	memset(wsum, 0, (size_t)n * sizeof(int64_t));
	memset(pos, 0, (size_t)n * 3 * sizeof(int32_t));
	if (nrm)
		memset(nrm, 0, (size_t)n * 3 * sizeof(int32_t));
	/* weights are normalised per vertex: first the totals */
	for (int b = 0; b < bones; b++) {
		int first = ranges[b * 3], cnt = ranges[b * 3 + 1];
		int32_t w = ranges[b * 3 + 2];
		if (first < 0 || first >= n || cnt <= 0 || w <= 0)
			continue;
		int end = cnt > n - first ? n : first + cnt;
		for (int v = first; v < end; v++) {
			int64_t total = weight_sum(wsum, v) + w;
			memcpy(wsum + 2 * v, &total, sizeof(total));
		}
	}
	for (int b = 0; b <= bones; b++) {
		struct fxm m;
		fxm_make(&m, &mats[b * 12], 3);
		int first, cnt;
		int32_t w;
		if (b < bones) {
			first = ranges[b * 3];
			cnt = ranges[b * 3 + 1];
			w = ranges[b * 3 + 2];
		} else {
			first = 0;
			cnt = n;
			w = 1;
		}
		if (first < 0 || first >= n || cnt <= 0 || w <= 0)
			continue;
		int end = cnt > n - first ? n : first + cnt;
		for (int v = first; v < end; v++) {
			int64_t total = weight_sum(wsum, v);
			if (b == bones) {
				if (total)
					continue;
				total = 1;
			}
			int32_t wq = (int32_t)((int64_t)w * 65536 / total);
			int32_t p[3];
			for (int k = 0; k < 3; k++)
				p[k] = rd(src_pos, pos_type, v * 3 + k);
			for (int r = 0; r < 3; r++) {
				int64_t x = shr64(fxm_row(&m, r, p[0], p[1], p[2]), m.s);
				pos[v * 3 + r] = sat32((int64_t)pos[v * 3 + r] + ((x * wq) >> 16));
			}
			if (nrm) {
				int32_t q[3];
				for (int k = 0; k < 3; k++)
					q[k] = rd(src_nrm, nrm_type, v * 3 + k);
				for (int r = 0; r < 3; r++) {
					const int32_t *mr = m.m[r];
					int64_t x =
					        (int64_t)mr[0] * q[0] + (int64_t)mr[1] * q[1] + (int64_t)mr[2] * q[2];
					x = shr64(x, m.s);
					nrm[v * 3 + r] = sat32((int64_t)nrm[v * 3 + r] + ((x * wq) >> 16));
				}
			}
		}
	}
}
