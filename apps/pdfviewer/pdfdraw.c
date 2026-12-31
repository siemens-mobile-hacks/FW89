/* SPDX-License-Identifier: MIT */
#include <string.h>
#include <fw89/canvas.h>
#include <fw89/ui.h>
#include "pdfdraw.h"

struct matrix compose(struct matrix a, struct matrix b) {
	return (struct matrix){a.a * b.a + a.c * b.b, a.b * b.a + a.d * b.b, a.a * b.c + a.c * b.d,
	        a.b * b.c + a.d * b.d, a.x + a.a * b.x + a.c * b.y, a.y + a.b * b.x + a.d * b.y};
}

static int clip(float x, int lo, int hi) {
	return !(x > lo) ? lo : x >= hi ? hi : (int)x;
}

/* Average adjacent coverage samples to keep thin stems visible at page scale. */
static unsigned coverage(const uint8_t *data, unsigned i, int bits) {
	unsigned at = i * bits;
	unsigned sample = data[at / 8] >> (8 - bits - at % 8);
	return bits == 1 ? (sample & 1) * 15 : sample & 15;
}

static uint16_t blend(uint16_t bg, uint16_t fg, unsigned alpha) {
	unsigned rb = ((fg & 0xf81f) * alpha + (bg & 0xf81f) * (32 - alpha)) >> 5;
	unsigned g = ((fg & 0x07e0) * alpha + (bg & 0x07e0) * (32 - alpha)) >> 5;
	return (rb & 0xf81f) | (g & 0x07e0);
}

/* Sample a unit square at destination pixel centres. Keep the inner loop integer
 * even on rotated pages. Source rows run down from the top. */
static void paint(struct drawing *d, struct matrix m, const void *data, int w, int h,
        enum samples format, int bits, bool invert) {
	struct bitmap *p = d->page;
	float det = m.a * m.d - m.b * m.c;
	if (!data || !w || !h || !(det > 0.0001f || det < -0.0001f))
		return;
	int x0 = clip(m.x + (m.a < 0 ? m.a : 0) + (m.c < 0 ? m.c : 0), 0, p->w);
	int x1 = clip(m.x + (m.a > 0 ? m.a : 0) + (m.c > 0 ? m.c : 0) + 1, 0, p->w);
	int y0 = clip(m.y + (m.b < 0 ? m.b : 0) + (m.d < 0 ? m.d : 0), 0, p->h);
	int y1 = clip(m.y + (m.b > 0 ? m.b : 0) + (m.d > 0 ? m.d : 0) + 1, 0, p->h);
	if (x1 <= x0 || y1 <= y0 || (unsigned)((x1 - x0) * (y1 - y0)) > d->budget)
		return;
	d->budget -= (unsigned)((x1 - x0) * (y1 - y0));
	const uint8_t *bytes = data;
	int du = clip(65536 * m.d / det, -1000000, 1000000);
	int dv = clip(65536 * m.b / det, -1000000, 1000000);
	for (int y = y0; y < y1; y++) {
		float dx = x0 + 0.5f - m.x, dy = y + 0.5f - m.y;
		int u = clip(65536 * (dx * m.d - dy * m.c) / det, -1000000000, 1000000000);
		int v = clip(65536 * (1 + (dx * m.b - dy * m.a) / det), -1000000000, 1000000000);
		for (int x = x0; x < x1; x++, u += du, v += dv) {
			if ((unsigned)u >= 65536 || (unsigned)v >= 65536)
				continue;
			unsigned sx = ((unsigned)u * w) >> 16, sy = ((unsigned)v * h) >> 16, i = sy * w + sx;
			uint16_t col;
			if (format == GLYPH) {
				unsigned right = sx + 1 < (unsigned)w ? 1 : 0;
				unsigned below = sy + 1 < (unsigned)h ? (unsigned)w : 0;
				unsigned sum = coverage(bytes, i, bits) + coverage(bytes, i + right, bits) +
				               coverage(bytes, i + below, bits) +
				               coverage(bytes, i + below + right, bits);
				if (!sum)
					continue;
				col = blend(p->px[y * p->w + x], d->g.fill, sum >= 40 ? 32 : sum * 4 / 5);
			} else if (format == RGB565)
				col = ((const uint16_t *)data)[i];
			else if (format == RGB)
				col = fw89_color_rgb565(bytes[3 * i], bytes[3 * i + 1], bytes[3 * i + 2]);
			else {
				unsigned at = sx * bits, mask = (1u << bits) - 1;
				uint8_t gray = ((bytes[sy * ((w * bits + 7) / 8) + at / 8] >> (8 - bits - at % 8)) &
				                       mask) *
				               255 / mask;
				if (invert)
					gray = 255 - gray;
				if (format == STENCIL && gray)
					continue;
				col = format == STENCIL ? d->g.fill : fw89_color_rgb565(gray, gray, gray);
			}
			p->px[y * p->w + x] = col;
		}
	}
}
void draw_image(struct drawing *d, const void *data, int w, int h, enum samples format, int bits,
        bool invert) {
	paint(d, d->g.ctm, data, w, h, format, bits, invert);
}
static void move(struct matrix *m, float x, float y) {
	m->x += m->a * x + m->c * y;
	m->y += m->b * x + m->d * y;
}
void draw_glyph(struct drawing *d, unsigned c) {
	struct graphics *g = &d->g;
	struct fw89_glyph f;
	if (!fw89_text_get_glyph(FW89_TEXT_BODY, c, &f) && !fw89_text_get_glyph(FW89_TEXT_BODY, '?', &f))
		return;
	float k = g->size / (f.ascent ? f.ascent : 1);
	if (g->mode != 3 && g->mode != 7 && f.width && f.height) {
		struct matrix box = {
		        f.width * k * g->scale, 0, 0, f.height * k, f.x * k * g->scale, g->rise - (f.y + f.height) * k};
		paint(d, compose(compose(g->ctm, g->pen), box), f.pixels, f.width, f.height, GLYPH, f.bits_per_pixel, false);
	}
	move(&g->pen, (f.advance * k + g->spacing + (c == ' ' ? g->word : 0)) * g->scale, 0);
}

static void vertex(struct drawing *d, float x, float y, bool start) {
	if (d->count >= 512)
		return;
	struct matrix m = d->g.ctm;
	d->path[d->count++] = (struct point){clip(m.a * x + m.c * y + m.x, -8192, 8192),
	        clip(m.b * x + m.d * y + m.y, -8192, 8192), start};
}
/* Flatten the cubic in screen coordinates. The first control point of v
 * and the second of y coincide with their respective endpoints. */
static void curve(struct drawing *d, const float *v, char op) {
	if (!d->count || d->count >= 512)
		return;
	struct point a = d->path[d->count - 1];
	struct matrix m = d->g.ctm;
	int end = op == 'c' ? 4 : 2;
	struct point p[3];
	for (int i = 0; i < 3; i++) {
		int j = i == 2 ? end : i == 0 || op == 'v' ? 0 : 2;
		float x = v[j], y = v[j + 1];
		p[i] = (struct point){clip(m.a * x + m.c * y + m.x, -8192, 8192),
		        clip(m.b * x + m.d * y + m.y, -8192, 8192), false};
	}
	if (op == 'v')
		p[0] = a;
	for (int i = 1; i <= 8 && d->count < 512; i++) {
		int j = 8 - i, w0 = j * j * j, w1 = 3 * j * j * i, w2 = 3 * j * i * i, w3 = i * i * i;
		d->path[d->count++] =
		        (struct point){(w0 * a.x + w1 * p[0].x + w2 * p[1].x + w3 * p[2].x) / 512,
		                (w0 * a.y + w1 * p[0].y + w2 * p[1].y + w3 * p[2].y) / 512, false};
	}
}
static void stroke(struct drawing *d, struct point a, struct point b) {
	int dx = b.x - a.x, dy = b.y - a.y;
	int w = dx < 0 ? -dx : dx, h = dy < 0 ? -dy : dy, n = w > h ? w : h;
	for (int i = 0; i <= n && d->budget; i++, d->budget--) {
		int x = a.x + (n ? dx * i / n : 0), y = a.y + (n ? dy * i / n : 0);
		if ((unsigned)x < (unsigned)d->page->w && (unsigned)y < (unsigned)d->page->h) {
			d->page->px[y * d->page->w + x] = d->g.stroke;
		}
	}
}
static void path(struct drawing *d, bool fill, bool line, bool close) {
	struct bitmap *p = d->page;
	int low = p->h, high = 0;
	for (unsigned i = 0, first = 0; i < d->count; i++) {
		struct point a = d->path[i];
		if (a.start)
			first = i;
		if (a.y < low)
			low = a.y;
		if (a.y > high)
			high = a.y;
		if (line && i != first)
			stroke(d, d->path[i - 1], a);
		if (line && close && (i + 1 == d->count || d->path[i + 1].start))
			stroke(d, a, d->path[first]);
	}
	for (int y = low < 0 ? 0 : low; fill && y < high && y < p->h && d->budget > d->count; y++) {
		int xs[512], n = 0;
		d->budget -= d->count;
		for (unsigned i = 0, first = 0; i < d->count; i++) {
			struct point a = d->path[i];
			if (a.start)
				first = i;
			struct point b = d->path[i + 1 == d->count || d->path[i + 1].start ? first : i + 1];
			if ((a.y > y) == (b.y > y))
				continue;
			int x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y), j = n++;
			while (j && xs[j - 1] > x) {
				xs[j] = xs[j - 1];
				j--;
			}
			xs[j] = x;
		}
		for (int i = 1; i < n; i += 2)
			for (int x = xs[i - 1] < 0 ? 0 : xs[i - 1]; x < xs[i] && x < p->w && d->budget;
			        x++, d->budget--) {
				p->px[y * p->w + x] = d->g.fill;
			}
	}
	d->count = 0;
}

void draw_op(struct drawing *d, const char *op, const float *v, int n) {
	struct graphics *g = &d->g;
#define IS(s) (!strcmp(op, s))
	if (IS("q")) {
		if (d->depth < 24)
			d->stack[d->depth++] = *g;
		else
			d->overflow++;
	} else if (IS("Q")) {
		if (d->overflow)
			d->overflow--;
		else if (d->depth)
			*g = d->stack[--d->depth];
	} else if (n == 6 && (IS("cm") || IS("Tm"))) {
		struct matrix m = {v[0], v[1], v[2], v[3], v[4], v[5]};
		if (IS("cm"))
			g->ctm = compose(g->ctm, m);
		else
			g->pen = g->line = m;
	} else if (IS("BT"))
		g->pen = g->line = (struct matrix){1, 0, 0, 1, 0, 0};
	else if (n == 2 && (IS("Td") || IS("TD"))) {
		if (IS("TD"))
			g->leading = -v[1];
		move(&g->line, v[0], v[1]);
		g->pen = g->line;
	} else if (IS("T*") || IS("'") || IS("\"")) {
		if (n == 2) {
			g->word = v[0];
			g->spacing = v[1];
		}
		move(&g->line, 0, -g->leading);
		g->pen = g->line;
	} else if (n == 1 && IS("Tf"))
		g->size = v[0];
	else if (n == 1 && IS("TL"))
		g->leading = v[0];
	else if (n == 1 && IS("Tr"))
		g->mode = clip(v[0], 0, 7);
	else if (n == 1 && IS("Tc"))
		g->spacing = v[0];
	else if (n == 1 && IS("Tw"))
		g->word = v[0];
	else if (n == 1 && IS("Ts"))
		g->rise = v[0];
	else if (n == 1 && IS("Tz"))
		g->scale = v[0] / 100;
	else if (n == 1 && IS("TJ"))
		move(&g->pen, -v[0] * g->size * g->scale / 1000, 0);
	else if ((n == 3 && (IS("rg") || IS("RG"))) || (n == 1 && (IS("g") || IS("G")))) {
		int r = clip(v[0] * 255, 0, 255);
		uint16_t col = fw89_color_rgb565(
		        r, n == 1 ? r : clip(v[1] * 255, 0, 255), n == 1 ? r : clip(v[2] * 255, 0, 255));
		if (IS("rg") || IS("g"))
			g->fill = col;
		else
			g->stroke = col;
	} else if (n == 2 && (IS("m") || IS("l")))
		vertex(d, v[0], v[1], IS("m"));
	else if ((n == 6 && IS("c")) || (n == 4 && (IS("v") || IS("y"))))
		curve(d, v, *op);
	else if (IS("h") && d->count && d->count < 512) {
		unsigned i = d->count - 1;
		while (i && !d->path[i].start)
			i--;
		struct point a = d->path[i];
		a.start = false;
		d->path[d->count++] = a;
	} else if (n == 4 && IS("re")) {
		vertex(d, v[0], v[1], true);
		vertex(d, v[0] + v[2], v[1], false);
		vertex(d, v[0] + v[2], v[1] + v[3], false);
		vertex(d, v[0], v[1] + v[3], false);
		vertex(d, v[0], v[1], false);
	} else if (IS("n"))
		d->count = 0;
	else if (IS("S") || IS("s") || IS("f") || IS("F") || IS("f*") || IS("B") || IS("B*") ||
	         IS("b") || IS("b*"))
		path(d, !IS("S") && !IS("s"), !IS("f") && !IS("F") && !IS("f*"), *op == 'b' || IS("s"));
#undef IS
}
