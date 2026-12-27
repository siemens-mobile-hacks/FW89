/* SPDX-License-Identifier: MIT */
#include "gfx.h"

#include <float.h>
#include <math.h>

static inline uint32_t blend(uint32_t src, uint32_t dst) {
	uint32_t a = src >> 24, na = 255 - a;
	/* Each weighted sum is <= 65025, so red and blue fit in independent
	 * 16-bit lanes. For this range floor(x/255) = (x + 1 + (x >> 8)) >> 8. */
	const uint32_t mask = 0x00ff00ffu;
	uint32_t rb = (src & mask) * a + (dst & mask) * na;
	uint32_t g = (src >> 8 & 255) * a + (dst >> 8 & 255) * na;
	rb = (rb + 0x00010001u + ((rb >> 8) & mask)) >> 8;
	g = (g + 1 + (g >> 8)) & 0xff00u;
	return 0xff000000u | (rb & mask) | g;
}

void gfx_fill(int32_t *px, int scan, int x0, int y0, int x1, int y1, uint32_t argb) {
	if (x1 <= x0 || y1 <= y0)
		return;
	int n = x1 - x0;
	if (argb >> 24 == 255) {
		/* A four-word block lets ARM GCC issue one STM per group of pixels. */
		typedef uint32_t pixels4 __attribute__((vector_size(16), aligned(4)));
		const pixels4 block = {argb, argb, argb, argb};
		for (int y = y0; y < y1; y++) {
			uint32_t *d = (uint32_t *)px + (size_t)y * scan + x0;
			/* End exactly at the right edge. Overlap is harmless for a solid
			   opaque colour and avoids a separate tail loop on every row. */
			if (n >= 4) {
				for (int i = 0; i < n - 4; i += 4)
					__builtin_memcpy(__builtin_assume_aligned(d + i, 4), &block, sizeof(block));
				__builtin_memcpy(__builtin_assume_aligned(d + n - 4, 4), &block, sizeof(block));
			} else {
				for (int i = 0; i < n; i++)
					d[i] = argb;
			}
		}
		return;
	}
	for (int y = y0; y < y1; y++) {
		uint32_t *d = (uint32_t *)px + (size_t)y * scan + x0;
		for (int i = 0; i < n; i++)
			d[i] = blend(argb, d[i]);
	}
}

bool gfx_blit_inside(int x0, int y0, int x1, int y1, int sp, int du, int dv, int len) {
	if (x1 <= x0 || y1 <= y0)
		return false;
	int64_t ex = (int64_t)(x1 - 1 - x0) * du, ey = (int64_t)(y1 - 1 - y0) * dv;
	int64_t lo = sp + (ex < 0 ? ex : 0) + (ey < 0 ? ey : 0);
	int64_t hi = sp + (ex > 0 ? ex : 0) + (ey > 0 ? ey : 0);
	return lo >= 0 && hi < len;
}

bool gfx_collide(const int32_t *p, int a, int au, int av, const int32_t *q, int b,
        int bu, int bv, int w, int h) {
	for (int y = 0; y < h; y++, a += av, b += bv) {
		for (int x = 0; x < w; x++) {
			if (((uint32_t)p[a + x * au] >> 24) && ((uint32_t)q[b + x * bu] >> 24))
				return true;
		}
	}
	return false;
}

int gfx_image_copy(int32_t *dst, int w, int h, const int32_t *src,
        int sp, int du, int dv) {
	int flags = 0;
	for (int y = 0; y < h; y++, sp += dv) {
		for (int x = 0; x < w; x++) {
			int32_t p = src[sp + x * du];
			*dst++ = p;
			uint32_t a = (uint32_t)p >> 24;
			if (a != 255)
				flags |= a ? 2 : 1;
		}
	}
	return flags;
}

/* Keeping the row loop separate lets ARM GCC store four corrected pixels
   together. Only distinct arrays take this path, preserving Java's
   left-to-right order for overlapping self copies. */
static __attribute__((noinline)) void copy_opaque(uint32_t *d, const uint32_t *s, int n) {
	typedef uint32_t pixels4 __attribute__((vector_size(16), aligned(4)));
	/* End at the right edge as in gfx_fill. Repeating up to three
	   pixels avoids a scalar tail on every clipped row. */
	if (n >= 4) {
		int i = 0;
		for (;;) {
			pixels4 v;
			__builtin_memcpy(&v, __builtin_assume_aligned(s + i, 4), sizeof(v));
			v |= (uint32_t)0xff000000u;
			__builtin_memcpy(__builtin_assume_aligned(d + i, 4), &v, sizeof(v));
			if (i == n - 4)
				return;
			i = i + 4 < n - 4 ? i + 4 : n - 4;
		}
	}
	for (int i = 0; i < n; i++)
		d[i] = 0xff000000u | s[i];
}

static inline void put_alpha(uint32_t *d, uint32_t p) {
	if (p >= 0xff000000u)
		*d = p;
	else if (p >= 0x01000000u)
		*d = blend(p, *d);
}

void gfx_blit(int32_t *dst, int scan, int x0, int y0, int x1, int y1, const int32_t *src,
        int sp, int du, int dv, int alpha) {
	int n = x1 - x0;
	if (n <= 0)
		return;
	/* A one-pixel column needs only the vertical stride. */
	if (n == 1 && alpha == GFX_BLEND) {
		for (int y = y0; y < y1; y++, sp += dv)
			put_alpha((uint32_t *)dst + (size_t)y * scan + x0, (uint32_t)src[sp]);
		return;
	}
	/* If both rectangles have tightly packed rows, process the whole
	   span in order, paying the row setup and tail cost only once. */
	if (du == 1 && dv == n && scan == n && y1 > y0) {
		n *= y1 - y0;
		y1 = y0 + 1;
	}
	for (int y = y0; y < y1; y++, sp += dv) {
		uint32_t *d = (uint32_t *)dst + (size_t)y * scan + x0;
		const uint32_t *s = (const uint32_t *)src + sp;
		if (alpha == GFX_MASKED) {
			for (int i = 0; i < n; i++) {
				int32_t p = (int32_t)s[i * du];
				if (p < 0)
					d[i] = (uint32_t)p;
			}
			continue;
		}
		if (!alpha) {
			if (du == 1) {
				if (src != dst)
					copy_opaque(d, s, n);
				else
					for (int i = 0; i < n; i++)
						d[i] = 0xff000000u | s[i];
			} else {
				for (int i = 0; i < n; i++, s += du)
					d[i] = 0xff000000u | *s;
			}
			continue;
		}
		for (int i = 0; i < n; i++)
			put_alpha(d + i, s[i * du]);
	}
}

bool gfx_tiles(int32_t *dst, int scan, const struct gfx_clip *c, const int32_t *src, int slen,
        int sw, int mode, int tw, int th, const int32_t *cells, int count, int cols, int first,
        const int32_t *tiles, int entries, int ox, int oy) {
	if (sw <= 0 || tw <= 0 || th <= 0 || sw < tw || sw > slen || first < 0 ||
	        ox < 0 || oy < 0 || ox >= tw || oy >= th || cols <= 0 || src == dst ||
	        dst == cells || dst == tiles)
		return false;
	int stride = sw / tw;
	int limit = stride * ((slen / sw) / th);
	for (int y = c->y0; y < c->y1; oy = 0) {
		int h = th - oy < c->y1 - y ? th - oy : c->y1 - y;
		int index = first;
		for (int x = c->x0, u = ox; x < c->x1; u = 0) {
			if (index >= count || index - first >= cols)
				return false;
			int tile = cells[index++];
			if (tile < 0) {
				if (tile <= -entries)
					return false;
				tile = tiles[-tile];
			}
			if (tile < 0 || tile > limit)
				return false;
			int w = tw - u < c->x1 - x ? tw - u : c->x1 - x;
			if (tile) {
				int row = (tile - 1) / stride;
				int col = tile - 1 - row * stride;
				int sp = (row * th + oy) * sw + col * tw + u;
				gfx_blit(dst, scan, x, y, x + w, y + h, src, sp, 1, sw, mode);
			}
			x += w;
		}
		y += h;
		if (y < c->y1) {
			if (first > count - cols)
				return false;
			first += cols;
		}
	}
	return true;
}

static inline uint32_t expand5(uint32_t v) {
	return v << 3 | v >> 2;
}

bool gfx_blit16(int32_t *dst, int scan, int x0, int y0, int x1, int y1, const uint16_t *src,
        int sp, int du, int dv, int format) {
	if (format != 444 && format != 4444 && format != 555 && format != 1555 && format != 565)
		return false;
	for (int y = y0; y < y1; y++) {
		uint32_t *d = (uint32_t *)dst + (size_t)y * scan + x0;
		int start = sp + (y - y0) * dv;
		for (int i = 0; i < x1 - x0; i++) {
			uint32_t v = src[start + i * du];
			if (format == 4444 || format == 444) {
				uint32_t a = format == 4444 ? v >> 12 : 15;
				if (!a)
					continue;
				uint32_t p = (a << 24 | (v & 0xf00) << 8 | (v & 0xf0) << 4 | (v & 15)) * 17;
				d[i] = a == 15 ? p : blend(p, d[i]);
			} else {
				if (format == 1555 && !(v & 0x8000))
					continue;
				uint32_t r = expand5((v >> (format == 565 ? 11 : 10)) & 31);
				uint32_t g = format == 565 ? ((v >> 3) & 252) | ((v >> 9) & 3) :
				        expand5((v >> 5) & 31);
				d[i] = 0xff000000u | r << 16 | g << 8 | expand5(v & 31);
			}
		}
	}
	return true;
}

static inline void plot(int32_t *px, int scan, const struct gfx_clip *c, int x, int y,
        uint32_t argb) {
	if (x < c->x0 || y < c->y0 || x >= c->x1 || y >= c->y1)
		return;
	px[(size_t)y * scan + x] = (int32_t)argb;
}

static inline int iabs(int v) {
	return v < 0 ? -v : v;
}

/* Liang-Barsky: the part of the line in the clip, or false if none. */
static bool clip_line(const struct gfx_clip *c, int *x0, int *y0, int *x1, int *y1) {
	double ax = *x0, ay = *y0, dx = (double)*x1 - ax, dy = (double)*y1 - ay;
	double t0 = 0, t1 = 1;
	double p[4] = {-dx, dx, -dy, dy};
	double q[4] = {ax - c->x0, c->x1 - 1 - ax, ay - c->y0, c->y1 - 1 - ay};
	for (int i = 0; i < 4; i++) {
		if (p[i] == 0) {
			if (q[i] < 0)
				return false;
			continue;
		}
		double r = q[i] / p[i];
		if (p[i] < 0) {
			if (r > t1)
				return false;
			if (r > t0)
				t0 = r;
		} else {
			if (r < t0)
				return false;
			if (r < t1)
				t1 = r;
		}
	}
	*x0 = (int)lround(ax + t0 * dx);
	*y0 = (int)lround(ay + t0 * dy);
	*x1 = (int)lround(ax + t1 * dx);
	*y1 = (int)lround(ay + t1 * dy);
	return true;
}

#define LINE_SANE 0x4000

void gfx_line(int32_t *px, int scan, const struct gfx_clip *clip, int x0, int y0, int x1, int y1,
        uint32_t argb, bool dotted) {
	/* A line far outside the screen is clipped first: stepping along it could take minutes, and
	   past 2^31 its differences overflow. Short ones are drawn as they are, pixel for pixel. */
	if (x0 < -LINE_SANE || x0 > LINE_SANE || y0 < -LINE_SANE || y0 > LINE_SANE ||
	    x1 < -LINE_SANE || x1 > LINE_SANE || y1 < -LINE_SANE || y1 > LINE_SANE) {
		if (!clip_line(clip, &x0, &y0, &x1, &y1))
			return;
	}
	/* The line includes both endpoints. Only opaque colours can use
	 * fill, since plot stores a translucent colour without blending. */
	if (!dotted && (x0 == x1 || y0 == y1) && argb >> 24 == 255) {
		int left = x0 < x1 ? x0 : x1, right = (x0 > x1 ? x0 : x1) + 1;
		int top = y0 < y1 ? y0 : y1, bottom = (y0 > y1 ? y0 : y1) + 1;
		gfx_fill(px, scan, left < clip->x0 ? clip->x0 : left, top < clip->y0 ? clip->y0 : top,
		        right > clip->x1 ? clip->x1 : right, bottom > clip->y1 ? clip->y1 : bottom, argb);
		return;
	}
	int dx = iabs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	int dy = -iabs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	int n = 0;
	for (;;) {
		if (!dotted || (n++ & 1) == 0)
			plot(px, scan, clip, x0, y0, argb);
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += sy;
		}
	}
}

void gfx_glyph(int32_t *px, int scan, const struct gfx_clip *clip, const uint8_t *rows, int w,
        int h, int left, int top, bool italic, bool bold, uint32_t argb) {
	int rb = (w + 7) >> 3;
	for (int row = 0; row < h; row++, rows += rb) {
		int shear = italic ? (h - 1 - row) * 2 / (h > 1 ? h - 1 : 1) : 0;
		int y = top + row;
		if (y < clip->y0 || y >= clip->y1)
			continue;
		for (int col = 0; col < w; col++) {
			if (!(rows[col >> 3] & 0x80 >> (col & 7)))
				continue;
			plot(px, scan, clip, left + col + shear, y, argb);
			if (bold)
				plot(px, scan, clip, left + col + shear + 1, y, argb);
		}
	}
}

int gfx_text(int32_t *px, int scan, const struct gfx_clip *clip, const uint8_t *table,
        int glyphs, const uint8_t *pool, int bytes, int first, const uint16_t *text,
        int count, int x, int baseline, int style, uint32_t argb) {
	bool bold = (style & 1) != 0, italic = (style & 2) != 0;
	for (int i = 0; i < count; i++) {
		int index = text[i] - first;
		if (index < 0 || index >= glyphs)
			index = '?' - first;
		const uint8_t *g = table + (size_t)index * 8;
		if (!px) {
			x += g[0] + bold;
			continue;
		}
		int w = g[1], h = g[2], off = g[6] * 256 + g[7];
		int left = x + (int8_t)g[3], top = baseline - (int8_t)g[4] - h;
		if (left < clip->x1 && left + w + bold + 2 > clip->x0 &&
		        top < clip->y1 && top + h > clip->y0 && off + ((w + 7) / 8) * h <= bytes)
			gfx_glyph(px, scan, clip, pool + off, w, h, left, top, italic, bold, argb);
		x += g[0] + bold;
	}
	return x;
}

/* Widens the span where the row yc crosses the edge (a-b), if it does. */
static void cross(int ax, int ay, int bx, int by, double yc, double span[2]) {
	double lo = ay < by ? ay : by, hi = ay > by ? ay : by;
	if (yc < lo || yc >= hi || by == ay)
		return;
	double x = (double)ax + (yc - ay) * (double)(bx - ax) / (double)(by - ay);
	if (x < span[0])
		span[0] = x;
	if (x > span[1])
		span[1] = x;
}

/* At pixel centre y+1/2 represent x-1/2 as q + rem/den, with
 * 0 <= rem < den. Step by dx/dy each row, carrying the fraction.
 * For coordinates in [-8192,8192] even the first clipped row fits int32. */
struct crossing {
	int den, q, rem, step, inc;
};

static void cross_int(struct crossing *e, int ax, int ay, int bx, int by,
        int y, int *lo, int *hi) {
	if ((y < ay) == (y < by))
		return;
	if (!e->den) {
		int dy = by - ay, dx = bx - ax;
		int num = (2 * ax - 1) * dy + (2 * (y - ay) + 1) * dx;
		if (dy < 0) {
			dy = -dy;
			num = -num;
			dx = -dx;
		}
		e->den = 2 * dy;
		e->q = num / e->den;
		e->rem = num % e->den;
		if (e->rem < 0) {
			e->rem += e->den;
			e->q--;
		}
		e->step = dx / dy;
		e->inc = 2 * (dx % dy);
		if (e->inc < 0) {
			e->inc += e->den;
			e->step--;
		}
	}
	int left = e->q + (e->rem != 0);
	if (left < *lo)
		*lo = left;
	if (e->q > *hi)
		*hi = e->q;
	e->q += e->step;
	e->rem += e->inc;
	if (e->rem >= e->den) {
		e->rem -= e->den;
		e->q++;
	}
}

static inline bool small(int n) {
	return (unsigned)n + 8192u <= 16384u;
}

void gfx_triangle(int32_t *px, int scan, const struct gfx_clip *clip, int x1, int y1, int x2,
        int y2, int x3, int y3, uint32_t argb) {
	int ymin = y1 < y2 ? y1 : y2, ymax = y1 > y2 ? y1 : y2;
	ymin = y3 < ymin ? y3 : ymin;
	ymax = y3 > ymax ? y3 : ymax;
	/* Rows and columns outside the clip draw nothing, so they are not visited. */
	if (ymin < clip->y0)
		ymin = clip->y0;
	if (ymax > clip->y1)
		ymax = clip->y1;
	struct crossing edges[3] = {0};
	bool fast = small(x1) && small(y1) && small(x2) && small(y2) && small(x3) && small(y3);
	for (int y = ymin; y < ymax; y++) {
		int lo, hi;
		if (fast) {
			lo = 8193;
			hi = -8193;
			cross_int(&edges[0], x1, y1, x2, y2, y, &lo, &hi);
			cross_int(&edges[1], x2, y2, x3, y3, y, &lo, &hi);
			cross_int(&edges[2], x3, y3, x1, y1, y, &lo, &hi);
		} else {
			double yc = y + 0.5;
			double span[2] = {DBL_MAX, -DBL_MAX};
			cross(x1, y1, x2, y2, yc, span);
			cross(x2, y2, x3, y3, yc, span);
			cross(x3, y3, x1, y1, yc, span);
			if (span[0] > clip->x1 - 0.5 || span[1] < clip->x0 + 0.5)
				continue;
			lo = span[0] <= clip->x0 ? clip->x0 : (int)ceil(span[0] - 0.5);
			hi = span[1] >= clip->x1 ? clip->x1 - 1 : (int)floor(span[1] - 0.5);
		}
		if (lo < clip->x0)
			lo = clip->x0;
		if (hi > clip->x1 - 1)
			hi = clip->x1 - 1;
		if (lo > hi)
			continue;
		uint32_t *d = (uint32_t *)px + (size_t)y * scan;
		for (int x = lo; x <= hi; x++)
			d[x] = argb;
	}
}

static inline bool in_ellipse(int ex, int ey, double a, double b, double ra, double rb) {
	double dx = (ex + 0.5 - a) / ra, dy = (ey + 0.5 - b) / rb;
	return dx * dx + dy * dy <= 1.0;
}

/* The same angular test as the Java implementation, at pixel centres. */
static bool in_sweep(double vx, double vy, double ax, double ay, double bx, double by,
        int span) {
	double from = ax * vy - ay * vx, to = vx * by - vy * bx;
	return span <= 180 ? from >= 0 && to >= 0 : from >= 0 || to >= 0;
}

/* First covered column on the left half. The horizontal span is
 * [edge, w-edge). Reuse the previous row's edge as the starting point. */
static int ellipse_edge(int edge, int w, int hh, int64_t limit) {
	int half = (w + 1) / 2;
	int dx = w - 1 - 2 * edge;
	while (edge < half && (int64_t)hh * (dx * dx) > limit) {
		edge++;
		dx -= 2;
	}
	while (edge > 0 && (int64_t)hh * ((dx + 2) * (dx + 2)) <= limit) {
		edge--;
		dx += 2;
	}
	return edge;
}

static inline void arc_span(uint32_t *row, int x, int lo, int hi, int x0, int x1, uint32_t argb) {
	if (lo < x0)
		lo = x0;
	if (hi > x1)
		hi = x1;
	for (int i = lo; i < hi; i++)
		row[x + i] = argb;
}

void gfx_arc(int32_t *px, int scan, const struct gfx_clip *clip, int x, int y, int w, int h,
        int start, int arc, bool fill, uint32_t argb) {
	bool all = arc >= 360 || arc <= -360;
	int64_t xa = clip->x0 - (int64_t)x, xb = clip->x1 - (int64_t)x;
	int64_t ya = clip->y0 - (int64_t)y, yb = clip->y1 - (int64_t)y;
	if (xa >= w || ya >= h || xb <= 0 || yb <= 0)
		return;
	int xx0 = xa > 0 ? (int)xa : 0, xx1 = xb < w ? (int)xb : w;
	int yy0 = ya > 0 ? (int)ya : 0, yy1 = yb < h ? (int)yb : h;
	int span = 0;
	double ax = 0, ay = 0, bx = 0, by = 0;
	if (!all) {
		span = arc < 0 ? -arc : arc;
		int first = arc < 0 ? start + arc : start;
		/* For an even-sized ellipse no pixel centre lies on an axis.
		   An axis-aligned quarter or half sweep is exactly a rectangle
		   intersected with the ellipse, including outlined arcs. */
		if ((span == 90 || span == 180) && w <= 1024 && h <= 1024 &&
		        !((w | h) & 1) && first >= -360 && first <= 360 && first % 90 == 0) {
			int q = (first / 90) & 3;
			if (span == 90 || (q & 1)) {
				if (q == 1 || q == 2)
					xx1 = xx1 < w / 2 ? xx1 : w / 2;
				else
					xx0 = xx0 > w / 2 ? xx0 : w / 2;
			}
			if (span == 90 || !(q & 1)) {
				if (q >= 2)
					yy1 = yy1 < h / 2 ? yy1 : h / 2;
				else
					yy0 = yy0 > h / 2 ? yy0 : h / 2;
			}
			if (xx0 >= xx1 || yy0 >= yy1)
				return;
			all = true;
		} else {
			double s0 = first * M_PI / 180.0, s1 = (first + span) * M_PI / 180.0;
			ax = cos(s0);
			ay = sin(s0);
			bx = cos(s1);
			by = sin(s1);
		}
	}
	/* In doubled coordinates the squared ellipse test needs at most
	 * 1024^4 per term. Clear the angle tests' denominators as well. */
	if (w <= 1024 && h <= 1024) {
		int axw = 0, ayh = 0, bxw = 0, byh = 0;
		if (!all) {
			const int scale = 1 << 20;
			axw = (int)(ax * w * scale);
			ayh = (int)(ay * h * scale);
			bxw = (int)(bx * w * scale);
			byh = (int)(by * h * scale);
		}
		int ww = w * w, hh = h * h;
		int iw = (w - 2) * (w - 2), ih = (h - 2) * (h - 2);
		bool hole = !fill && w > 2 && h > 2;
		/* Walking from the centre may cost more than testing a thin clipped strip. */
		bool spans = all && xx1 - xx0 >= 8 && (xx1 - xx0) * (yy1 - yy0) >= w;
		int edge = w / 2, cut = w / 2;
		for (int yy = yy0; yy < yy1; yy++) {
			int dy = 2 * yy + 1 - h;
			int64_t outer = (int64_t)ww * (hh - dy * dy);
			int64_t inner = (int64_t)iw * (ih - dy * dy);
			uint32_t *row = (uint32_t *)px + (size_t)(y + yy) * scan;
			if (spans) {
				edge = ellipse_edge(edge, w, hh, outer);
				if (hole)
					cut = ellipse_edge(cut, w, ih, inner);
				if (!hole || cut >= w - cut) {
					arc_span(row, x, edge, w - edge, xx0, xx1, argb);
				} else {
					arc_span(row, x, edge, cut, xx0, xx1, argb);
					arc_span(row, x, w - cut, w - edge, xx0, xx1, argb);
				}
				continue;
			}
			for (int xx = xx0; xx < xx1; xx++) {
				int dx = 2 * xx + 1 - w;
				int sq = dx * dx;
				if ((int64_t)hh * sq > outer || (hole && (int64_t)ih * sq <= inner))
					continue;
				if (!all) {
					int64_t from = (int64_t)axw * dy - (int64_t)ayh * dx;
					int64_t to = (int64_t)byh * dx - (int64_t)bxw * dy;
					/* Each coefficient loses less than one unit. When the
					 * sign is uncertain use the original double test. */
					int margin = w + h;
					if ((from >= -margin && from <= margin) || (to >= -margin && to <= margin)) {
						if (!in_sweep((double)dx / w, (double)dy / h, ax, ay, bx, by, span))
							continue;
					} else if (span <= 180 ? from < 0 || to < 0 : from < 0 && to < 0) {
						continue;
					}
				}
				row[x + xx] = argb;
			}
		}
		return;
	}
	double a = w / 2.0, b = h / 2.0;
	for (int yy = yy0; yy < yy1; yy++) {
		uint32_t *d = (uint32_t *)px + (size_t)(y + yy) * scan;
		for (int xx = xx0; xx < xx1; xx++) {
			if (!in_ellipse(xx, yy, a, b, a, b))
				continue;
			if (!fill && a > 1 && b > 1 && in_ellipse(xx, yy, a, b, a - 1, b - 1))
				continue;
			if (!all && !in_sweep((xx + 0.5 - a) / a, (yy + 0.5 - b) / b, ax, ay, bx, by, span))
				continue;
			d[x + xx] = argb;
		}
	}
}

/* The value of sample i of a row (the high byte of a 16-bit one). */
static inline int sample(const uint8_t *row, int i, int depth) {
	if (depth == 8)
		return row[i];
	if (depth == 16)
		return row[i * 2];
	int bit = i * depth, mask = (1 << depth) - 1;
	return row[bit >> 3] >> (8 - depth - (bit & 7)) & mask;
}

/* A sample as 0..255 (16-bit ones are already their high byte). */
static inline int level(int v, int depth) {
	return depth < 8 ? v * 255 / ((1 << depth) - 1) : v;
}

static inline int paeth(int a, int b, int c) {
	int pa = iabs(b - c), pb = iabs(a - c), pc = iabs(a + b - 2 * c);
	return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static inline int png_alpha(uint32_t pixel) {
	return pixel >> 24 == 255 ? 0 : pixel >> 24 ? 2 : 1;
}

/* Most game sprites use packed nibbles or bytes. Test two alpha channels
 * together, ignoring transparent colours that the row never uses. */
static inline int png_pair(int32_t *dst, uint32_t a, uint32_t b) {
	dst[0] = (int32_t)a;
	dst[1] = (int32_t)b;
	return (a & b) >> 24 == 255 ? 0 : png_alpha(a) | png_alpha(b);
}

static int png_indexed(int32_t *dst, const uint8_t *src, const uint32_t *colors,
        int width, int depth) {
	int alpha = 0;
	if (depth == 8) {
		for (int i = 0; i + 1 < width; i += 2)
			alpha |= png_pair(dst + i, colors[src[i]], colors[src[i + 1]]);
	} else {
		for (int i = 0; i + 1 < width; i += 2) {
			unsigned v = src[i >> 1];
			alpha |= png_pair(dst + i, colors[v >> 4], colors[v & 15]);
		}
	}
	if (width & 1) {
		uint32_t p = colors[sample(src, width - 1, depth)];
		dst[width - 1] = (int32_t)p;
		alpha |= png_alpha(p);
	}
	return alpha;
}

int gfx_png_pass(uint8_t *data, size_t len, size_t *pos, int32_t *px, int w, int h,
        int row_width, int x0, int y0, int dx, int dy, int depth, int color,
        const int32_t *palette, int npal, const uint8_t *trns, int ntrns, bool has_trans,
        int32_t trans_color) {
	int channels = color == 0 ? 1 : color == 2 ? 3 : color == 3 ? 1 : color == 4 ? 2 : 4;
	size_t row_bytes = ((size_t)row_width * channels * depth + 7) >> 3;
	int bpp = channels * depth >> 3;
	int alpha = 0;
	/* Combine PLTE and tRNS once per pass. Unspecified colours stay black,
	 * unspecified alpha values opaque. Only indices in use affect alpha. */
	uint32_t colors[256];
	if (color == 3) {
		if (depth != 1 && depth != 2 && depth != 4 && depth != 8)
			return -1;
		for (int i = 0; i < (1 << depth); i++) {
			uint32_t a = trns && i < ntrns ? trns[i] : 255;
			uint32_t rgb = palette && i < npal ? (uint32_t)palette[i] : 0;
			colors[i] = (a << 24) | (rgb & 0xffffff);
		}
	}
	const uint8_t *prev = NULL;
	if (bpp < 1)
		bpp = 1;
	for (int y = y0; y < h; y += dy) {
		if (*pos + 1 + row_bytes > len)
			return -1;
		uint8_t filter = data[*pos];
		/* The rows are unfiltered in place: each row's raw bytes are needed only once. */
		uint8_t *cur = data + *pos + 1;
		*pos += 1 + row_bytes;
		switch (filter) {
			case 1:
				for (size_t i = bpp; i < row_bytes; i++)
					cur[i] += cur[i - bpp];
				break;
			case 2:
				if (prev)
					for (size_t i = 0; i < row_bytes; i++)
						cur[i] += prev[i];
				break;
			case 3:
				for (size_t i = 0; i < row_bytes; i++) {
					int left = i >= (size_t)bpp ? cur[i - bpp] : 0;
					cur[i] += (left + (prev ? prev[i] : 0)) >> 1;
				}
				break;
			case 4:
				for (size_t i = 0; i < row_bytes; i++) {
					int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0;
					int c = i >= (size_t)bpp && prev ? prev[i - bpp] : 0;
					cur[i] += paeth(a, b, c);
				}
				break;
			default:
				break;
		}
		int32_t *out = px + (size_t)y * w;
		if (color == 3 && dx == 1 && (depth == 8 || depth == 4)) {
			alpha |= png_indexed(out + x0, cur, colors, row_width, depth);
			prev = cur;
			continue;
		}
		for (int i = 0, x = x0; x < w; i++, x += dx) {
			uint32_t p;
			int s = i * channels;
			if (color == 3) {
				p = colors[sample(cur, i, depth)];
				if (p >> 24 != 255)
					alpha |= p >> 24 ? 2 : 1;
			} else if (color == 0) {
				uint32_t g = level(sample(cur, s, depth), depth);
				p = 0xff000000u | g << 16 | g << 8 | g;
				if (has_trans && (int32_t)p == trans_color) {
					p = 0;
					alpha = 1;
				}
			} else if (color == 2) {
				p = 0xff000000u | sample(cur, s, depth) << 16 | sample(cur, s + 1, depth) << 8 |
				    sample(cur, s + 2, depth);
				if (has_trans && (int32_t)p == trans_color) {
					p = 0;
					alpha = 1;
				}
			} else if (color == 4) {
				uint32_t g = sample(cur, s, depth), a = sample(cur, s + 1, depth);
				p = a << 24 | g << 16 | g << 8 | g;
				if (a != 255)
					alpha |= a ? 2 : 1;
			} else {
				p = (uint32_t)sample(cur, s, depth) << 16 | sample(cur, s + 1, depth) << 8 |
				    sample(cur, s + 2, depth) | (uint32_t)sample(cur, s + 3, depth) << 24;
				if (p >> 24 != 255)
					alpha |= p >> 24 ? 2 : 1;
			}
			out[x] = (int32_t)p;
		}
		prev = cur;
	}
	return alpha;
}
