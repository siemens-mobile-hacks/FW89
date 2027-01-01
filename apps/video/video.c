/* SPDX-License-Identifier: MIT */
/*
 * Video: the player Files opens videos in (doc/ui/README.md, "Video"; doc/video.md). One
 * screen, the picture fitted between the bars, or full screen turned for landscape video, and
 * its Info screen. fw89/video.h decodes on a thread of its own; a timer (10, 20 or 40 ms) copies
 * its newest picture into the view and draws the time over it while paused, scrubbing or just after
 * a key, and the technical overlay (*) while it is on.
 */
#include <fw89/system/app.h>
#include <fw89/system/video.h>
#include <fw89/system/ui.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <fw89/fw89.h>

#include <fw89/system/file_actions.h>

#define TICK_MS   20
#define OSD_MS    3000
#define FULL_OSD_MS 2000 /* full screen: the time only around a scrub, seek, play or pause */
#define PATH_LEN  512
#define VIEW_NONE 0xffffffffu
#define OV_LINES  4
/* The overlay's lines at most, in font pixels: the EL71's 240 at scale 2, less the padding
   (the S75's and S68's 132 at scale 1 take 128). */
#define OV_MAX_W 116

enum { SMOOTH = 1, START_FULL };
static const struct fw89_setting settings[] = {
        {SMOOTH, FW89_SETTING_BOOL, "smooth", 0, 1, 0, 0, NULL},
        {START_FULL, FW89_SETTING_BOOL, "start_full", 0, 1, 0, 0, NULL}};
static const struct fw89_settings_definition prefs = {"video", 1, settings, 2};

enum option {
	ROTATE,
	INFO,
	DETAIL,
	COMPACT,
	FULL,
	DIRECT,
	OWN_OPTIONS, /* then enum file_action's */
	OPTIONS = OWN_OPTIONS + FILE_ACTIONS
};

struct player {
	fw89_app *app;
	fw89_screen *s, *info_s;
	fw89_video *fv;
	fw89_settings *settings;
	unsigned flags;
	bool s75;
	bool compact;
	bool start_full;
	int tick;
	int reopen; /* the file suspended in the background, about to be opened again */
	unsigned tick_ms;
	char path[PATH_LEN * 2], dir[PATH_LEN];
	char **names;
	unsigned n, at;
	uint8_t offered[OPTIONS]; /* what each row of the options does */
	int err;
	struct fw89_video_info info;
	enum fw89_video_state state;

	uint16_t *box; /* the image element's pixels: box_w x box_h, black around the picture */
	int box_w, box_h, pw, ph, turns; /* the picture: pw x ph, centred in the box */
	uint32_t seq;
	fw89_element img;
	bool has_img, in_front, fullscreen;

	uint32_t osd_until, osd_drawn; /* osd_drawn: the second shown, VIEW_NONE when hidden */
	uint8_t lr_role;
	bool scrubbing, call_paused, suspended;
	uint32_t scrub_ms, resume_ms;

	/* The overlay: its lines, made each second, drawn into a mask of its box (in the box's
	   pixels: a gray, or 0 for the picture) when they change and onto each picture from there.
	   The file's name above them is drawn once a file and view, name_w x name_h box pixels. */
	struct {
		bool on, dirty, have_name;
		char line[OV_LINES][48];
		uint16_t *mask, *name;
		int name_w, name_h;
		int x, y, w, h;     /* the mask's place in the box; w 0: none */
		int dx, dy, dw, dh; /* where it was drawn last; dw 0: nowhere */
		bool direct;        /* the engine draws it over the direct pictures */
		uint32_t t, shown;  /* the last sample of the frames shown */
		int fps;            /* frames shown in the second before it; -1 unknown */
	} ov;
};

static struct player *player_of(fw89_app *app) {
	return fw89_app_data(app);
}

/* --- The time over the picture ---------------------------------------------------------------- */

/* The time's and the overlay's font: 5 pixels high with a sixth row for descenders, digits,
   Latin, Russian (capitals drawn as small letters) and the signs used. A row a byte, its
   leftmost pixel in bit w - 1; sorted by code point. */
struct glyph {
	uint16_t cp;
	uint8_t w;
	uint8_t rows[6];
};

static const struct glyph font[] = {
	{' ', 2, {0, 0, 0, 0, 0, 0}}, {'%', 3, {5, 1, 2, 4, 5, 0}}, {'(', 2, {1, 2, 2, 2, 1, 0}},
	{')', 2, {2, 1, 1, 1, 2, 0}}, {'+', 3, {0, 2, 7, 2, 0, 0}}, {',', 1, {0, 0, 0, 0, 1, 1}},
	{'-', 2, {0, 0, 3, 0, 0, 0}}, {'.', 1, {0, 0, 0, 0, 1, 0}}, {'/', 3, {1, 1, 2, 4, 4, 0}},
	{'0', 3, {7, 5, 5, 5, 7, 0}}, {'1', 3, {2, 6, 2, 2, 7, 0}}, {'2', 3, {7, 1, 7, 4, 7, 0}},
	{'3', 3, {7, 1, 7, 1, 7, 0}}, {'4', 3, {5, 5, 7, 1, 1, 0}}, {'5', 3, {7, 4, 7, 1, 7, 0}},
	{'6', 3, {7, 4, 7, 5, 7, 0}}, {'7', 3, {7, 1, 1, 1, 1, 0}}, {'8', 3, {7, 5, 7, 5, 7, 0}},
	{'9', 3, {7, 5, 7, 1, 7, 0}}, {':', 3, {0, 2, 0, 2, 0, 0}}, {'<', 2, {0, 1, 2, 1, 0, 0}},
	{'=', 3, {0, 7, 0, 7, 0, 0}}, {'>', 2, {0, 2, 1, 2, 0, 0}}, {'?', 3, {6, 1, 2, 0, 2, 0}},
	{'@', 4, {6, 9, 11, 8, 6, 0}}, {'A', 3, {2, 5, 7, 5, 5, 0}}, {'B', 3, {6, 5, 6, 5, 6, 0}},
	{'C', 3, {3, 4, 4, 4, 3, 0}}, {'D', 3, {6, 5, 5, 5, 6, 0}}, {'E', 3, {7, 4, 6, 4, 7, 0}},
	{'F', 3, {7, 4, 6, 4, 4, 0}}, {'G', 3, {3, 4, 5, 5, 3, 0}}, {'H', 3, {5, 5, 7, 5, 5, 0}},
	{'I', 3, {7, 2, 2, 2, 7, 0}}, {'J', 3, {1, 1, 1, 5, 2, 0}}, {'K', 3, {5, 5, 6, 5, 5, 0}},
	{'L', 3, {4, 4, 4, 4, 7, 0}}, {'M', 5, {17, 27, 21, 17, 17, 0}},
	{'N', 4, {9, 13, 11, 9, 9, 0}}, {'O', 3, {2, 5, 5, 5, 2, 0}},
	{'P', 3, {6, 5, 6, 4, 4, 0}}, {'Q', 3, {2, 5, 5, 6, 3, 0}}, {'R', 3, {6, 5, 6, 5, 5, 0}},
	{'S', 3, {3, 4, 2, 1, 6, 0}}, {'T', 3, {7, 2, 2, 2, 2, 0}}, {'U', 3, {5, 5, 5, 5, 7, 0}},
	{'V', 3, {5, 5, 5, 2, 2, 0}}, {'W', 5, {17, 17, 21, 27, 17, 0}},
	{'X', 3, {5, 5, 2, 5, 5, 0}}, {'Y', 3, {5, 5, 2, 2, 2, 0}}, {'Z', 3, {7, 1, 2, 4, 7, 0}},
	{'a', 3, {0, 6, 1, 3, 3, 0}}, {'b', 3, {4, 6, 5, 5, 6, 0}}, {'c', 3, {0, 3, 4, 4, 3, 0}},
	{'d', 3, {1, 3, 5, 5, 3, 0}}, {'e', 3, {0, 2, 7, 4, 3, 0}}, {'f', 3, {3, 4, 6, 4, 4, 0}},
	{'g', 3, {0, 3, 5, 3, 1, 6}}, {'h', 3, {4, 6, 5, 5, 5, 0}}, {'i', 1, {1, 0, 1, 1, 1, 0}},
	{'j', 2, {1, 0, 1, 1, 1, 2}}, {'k', 3, {4, 4, 5, 6, 5, 0}}, {'l', 2, {2, 2, 2, 2, 1, 0}},
	{'m', 5, {0, 30, 21, 21, 21, 0}}, {'n', 3, {0, 6, 5, 5, 5, 0}},
	{'o', 3, {0, 2, 5, 5, 2, 0}}, {'p', 3, {0, 6, 5, 5, 6, 4}}, {'q', 3, {0, 3, 5, 5, 3, 1}},
	{'r', 3, {0, 5, 6, 4, 4, 0}}, {'s', 3, {0, 3, 4, 3, 6, 0}}, {'t', 3, {2, 7, 2, 2, 1, 0}},
	{'u', 3, {0, 5, 5, 5, 3, 0}}, {'v', 3, {0, 5, 5, 5, 2, 0}},
	{'w', 5, {0, 17, 21, 21, 10, 0}}, {'x', 3, {0, 0, 5, 2, 5, 0}},
	{'y', 3, {0, 5, 5, 3, 1, 6}}, {'z', 3, {0, 7, 1, 4, 7, 0}},
	{0x0430, 3, {0, 6, 1, 3, 3, 0}}, {0x0431, 3, {3, 4, 6, 5, 2, 0}},
	{0x0432, 3, {0, 6, 6, 5, 6, 0}}, {0x0433, 3, {0, 7, 4, 4, 4, 0}},
	{0x0434, 4, {0, 7, 5, 5, 15, 9}}, {0x0435, 3, {0, 2, 7, 4, 3, 0}},
	{0x0436, 5, {0, 21, 14, 21, 21, 0}}, {0x0437, 3, {0, 6, 3, 1, 6, 0}},
	{0x0438, 4, {0, 9, 11, 13, 9, 0}}, {0x0439, 4, {6, 9, 11, 13, 9, 0}},
	{0x043a, 3, {0, 5, 6, 5, 5, 0}}, {0x043b, 3, {0, 3, 5, 5, 5, 0}},
	{0x043c, 5, {0, 17, 27, 21, 17, 0}}, {0x043d, 3, {0, 5, 7, 5, 5, 0}},
	{0x043e, 3, {0, 2, 5, 5, 2, 0}}, {0x043f, 3, {0, 7, 5, 5, 5, 0}},
	{0x0440, 3, {0, 6, 5, 5, 6, 4}}, {0x0441, 3, {0, 3, 4, 4, 3, 0}},
	{0x0442, 3, {0, 7, 2, 2, 2, 0}}, {0x0443, 3, {0, 5, 5, 3, 1, 6}},
	{0x0444, 5, {4, 14, 21, 14, 4, 0}}, {0x0445, 3, {0, 0, 5, 2, 5, 0}},
	{0x0446, 4, {0, 10, 10, 10, 15, 1}}, {0x0447, 3, {0, 5, 5, 3, 1, 0}},
	{0x0448, 5, {0, 21, 21, 21, 31, 0}}, {0x0449, 5, {0, 21, 21, 21, 31, 1}},
	{0x044a, 4, {0, 12, 6, 5, 6, 0}}, {0x044b, 5, {0, 17, 25, 21, 25, 0}},
	{0x044c, 3, {0, 4, 6, 5, 6, 0}}, {0x044d, 3, {0, 6, 1, 3, 6, 0}},
	{0x044e, 5, {0, 22, 29, 21, 22, 0}}, {0x044f, 3, {0, 3, 5, 3, 5, 0}},
	{0x0451, 3, {5, 2, 7, 4, 3, 0}}
};

static const struct glyph *glyph_of(uint32_t cp) {
	if (cp >= 0x410 && cp < 0x430)
		cp += 0x20;
	else if (cp == 0x401)
		cp = 0x451;
	size_t lo = 0, hi = sizeof(font) / sizeof(font[0]);
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (font[mid].cp == cp)
			return &font[mid];
		if (font[mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid;
	}
	return cp == '?' ? &font[0] : glyph_of('?');
}

/* The next character of UTF-8 text; '?' for a broken sequence. */
static uint32_t next_cp(const char **t) {
	const unsigned char *u = (const unsigned char *)*t;
	uint32_t c = *u++;
	if (c >= 0x80) {
		int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		bool ok = more > 0;
		c &= 0x3fu >> more;
		for (; more && (*u & 0xc0) == 0x80; more--)
			c = c << 6 | (*u++ & 0x3f);
		while ((*u & 0xc0) == 0x80)
			u++;
		if (!ok || more)
			c = '?';
	}
	*t = (const char *)u;
	return c;
}

/* In font pixels: each glyph and a column after it, but the last. */
static int text_w(const char *t) {
	int w = 0;
	while (*t)
		w += glyph_of(next_cp(&t))->w + 1;
	return w ? w - 1 : 0;
}

/* Drawing in the picture's own orientation: turned (counter-clockwise), its x runs up the box
   and its y from the box's left to its right. */
struct osd {
	struct player *p;
	int lw, lh, sc;
};

static uint16_t *at(const struct osd *o, int x, int y) {
	const struct player *p = o->p;
	if (p->turns)
		return &p->box[(size_t)(p->box_h - 1 - x) * p->box_w + y];
	return &p->box[(size_t)y * p->box_w + x];
}

static void fill(const struct osd *o, int x, int y, int w, int h, uint16_t c) {
	for (int j = y; j < y + h; j++)
		for (int i = x; i < x + w; i++)
			if (i >= 0 && j >= 0 && i < o->lw && j < o->lh)
				*at(o, i, j) = c;
}

static int text(const struct osd *o, int x, int y, const char *t, uint16_t c) {
	while (*t) {
		const struct glyph *g = glyph_of(next_cp(&t));
		for (int r = 0; r < 6; r++)
			for (int b = 0; b < g->w; b++)
				if (g->rows[r] >> (g->w - 1 - b) & 1)
					fill(o, x + b * o->sc, y + r * o->sc, o->sc, o->sc, c);
		x += (g->w + 1) * o->sc;
	}
	return x;
}

static void clock_text(char *buf, size_t len, uint32_t ms) {
	uint32_t s = ms / 1000;
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60),
		        (unsigned)(s % 60));
	else
		snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static struct osd osd_of(struct player *p) {
	struct osd o = {.p = p, .lw = p->turns ? p->box_h : p->box_w};
	o.lh = p->turns ? p->box_w : p->box_h;
	o.sc = o.lw >= 240 ? 3 : 2;
	return o;
}

static int band_h(const struct osd *o) {
	return 9 * o->sc;
}

static uint32_t shown_ms(struct player *p) {
	return p->scrubbing ? p->scrub_ms : fw89_video_position_ms(p->fv);
}

static void draw_osd(struct player *p) {
	struct osd o = osd_of(p);
	int y0 = o.lh - band_h(&o), sc = o.sc;
	for (int j = y0; j < o.lh; j++)
		for (int i = 0; i < o.lw; i++) {
			uint16_t *px = at(&o, i, j);
			*px = (uint16_t)((*px >> 1) & 0x7bef);
		}
	uint32_t pos = shown_ms(p), d = p->info.duration_ms;
	int bw = o.lw - 4 * sc, done = d ? (int)((uint64_t)bw * (pos < d ? pos : d) / d) : 0;
	fill(&o, 2 * sc, y0 + sc, bw, sc, fw89_color_rgb565(96, 96, 96));
	fill(&o, 2 * sc, y0 + sc, done, sc, fw89_theme_color(FW89_COLOR_ACCENT));
	char a[16], b[16], line[40];
	clock_text(a, sizeof(a), pos);
	clock_text(b, sizeof(b), d);
	snprintf(line, sizeof(line), d ? "%s/%s" : "%s", a, b);
	text(&o, 2 * sc, y0 + 3 * sc, line, fw89_color_rgb565(255, 255, 255));
	if (p->state != FW89_VIDEO_PLAYING && !p->scrubbing) {
		int x = o.lw - 2 * sc - 5 * sc;
		fill(&o, x, y0 + 3 * sc, 2 * sc, 5 * sc, fw89_color_rgb565(255, 255, 255));
		fill(&o, x + 3 * sc, y0 + 3 * sc, 2 * sc, 5 * sc, fw89_color_rgb565(255, 255, 255));
	}
}

static bool osd_visible(const struct player *p) {
	bool shown = p->scrubbing || (int32_t)(p->osd_until - fw89_uptime_ms()) > 0;
	return p->fullscreen ? shown : shown || p->state != FW89_VIDEO_PLAYING;
}

/* Where the picture goes in the box: the engine copies it there directly. */
static uint16_t *pic_at(const struct player *p) {
	return &p->box[(size_t)((p->box_h - p->ph) / 2) * p->box_w + (p->box_w - p->pw) / 2];
}

/* A rectangle of the box (in the box's pixels), black where it is outside the picture. */
static void clear_outside(struct player *p, int x, int y, int w, int h) {
	int ox = (p->box_w - p->pw) / 2, oy = (p->box_h - p->ph) / 2;
	for (int j = y; j < y + h; j++) {
		uint16_t *row = &p->box[(size_t)j * p->box_w];
		if (j < oy || j >= oy + p->ph) {
			memset(row + x, 0, (size_t)w * 2);
			continue;
		}
		for (int i = x; i < x + w && i < ox; i++)
			row[i] = 0;
		for (int i = x > ox + p->pw ? x : ox + p->pw; i < x + w; i++)
			row[i] = 0;
	}
}

/* A rectangle in the picture's orientation (struct osd), in the box's pixels: x, y, w, h. */
static void box_rect(const struct player *p, int lx, int ly, int lw, int lh, int r[4]) {
	if (p->turns) {
		r[0] = ly;
		r[1] = p->box_h - lx - lw;
		r[2] = lh;
		r[3] = lw;
	} else {
		r[0] = lx;
		r[1] = ly;
		r[2] = lw;
		r[3] = lh;
	}
}

/* The band under the time, black where it is outside the picture. */
static void clear_band(struct player *p, const struct osd *o) {
	int r[4];
	box_rect(p, 0, o->lh - band_h(o), o->lw, band_h(o), r);
	clear_outside(p, r[0], r[1], r[2], r[3]);
}

/* --- The overlay (*) ------------------------------------------------------------------------- */

static bool name_glyph(const char **t, struct fw89_glyph *g) {
	return fw89_text_get_glyph(FW89_TEXT_CAPTION, next_cp(t), g) ||
	       fw89_text_get_glyph(FW89_TEXT_CAPTION, '?', g);
}

/* Its width in the caption font, len bytes of it. */
static int name_width(const char *t, size_t len) {
	int w = 0;
	struct fw89_glyph g;
	for (const char *end = t + len; t < end;)
		w += name_glyph(&t, &g) ? g.advance : 0;
	return w;
}

/* The file's name in at most width pixels: a longer one loses its middle, not its extension. */
static void name_fit(char *out, size_t len, const char *name, int width) {
	size_t n = strlen(name);
	if (name_width(name, n) <= width) {
		snprintf(out, len, "%s", name);
		return;
	}
	const char *ext = strrchr(name, '.');
	if (!ext || ext == name || strlen(ext) > 6)
		ext = "";
	static const char dots[] = "…";
	int left = width - name_width(dots, strlen(dots)) - name_width(ext, strlen(ext));
	size_t keep = 0;
	for (const char *t = name; *t;) {
		const char *from = t;
		next_cp(&t);
		left -= name_width(from, (size_t)(t - from));
		if (left < 0)
			break;
		keep = (size_t)(t - name);
	}
	while (keep && name[keep - 1] == ' ')
		keep--;
	snprintf(out, len, "%.*s%s%s", (int)keep, name, dots, ext);
}

/* The name in the caption font, whose letters files are named with, into pixels as they go into
   the mask. None when there is no memory for it. */
static void name_render(struct player *p, int width) {
	char t[PATH_LEN];
	name_fit(t, sizeof(t), fw89_path_file_name(p->path), width);
	int w = name_width(t, strlen(t)), h = fw89_text_line_height(FW89_TEXT_CAPTION), pen = 0;
	free(p->ov.name);
	p->ov.name = w > 0 && h > 0 ? calloc((size_t)w * h, sizeof(*p->ov.name)) : NULL;
	p->ov.name_w = p->ov.name ? w : 0;
	p->ov.name_h = p->ov.name ? h : 0;
	p->ov.have_name = true;
	struct fw89_glyph g;
	for (const char *c = t; p->ov.name && *c; pen += g.advance) {
		if (!name_glyph(&c, &g))
			break;
		unsigned full = (1u << g.bits_per_pixel) - 1;
		for (int i = 0; i < g.width * g.height; i++) {
			unsigned bit = (unsigned)i * g.bits_per_pixel;
			unsigned v = (g.pixels[bit / 8] >> (8 - g.bits_per_pixel - bit % 8) & full) * 255 / full;
			int x = pen + g.x + i % g.width, y = g.ascent + g.y + i / g.width;
			/* The faint edge pixels stay the picture's. */
			if (v >= 64 && x >= 0 && x < w && y >= 0 && y < h)
				p->ov.name[p->turns ? (size_t)(w - 1 - x) * h + y : (size_t)y * w + x] =
				        fw89_color_rgb565(v, v, v);
		}
	}
}

/* Its box at the picture's top left, above the band, in the picture's orientation: padding
   around the file's name and four lines of the font at one scale below the time's. Its text
   into its mask. */
static void ov_render(struct player *p) {
	struct osd o = osd_of(p);
	int sc = o.sc - 1, pad = 2 * sc, tw = 0;
	p->ov.dirty = false;
	p->ov.w = 0;
	if (!p->ov.have_name)
		name_render(p, OV_MAX_W * sc);
	for (int i = 0; i < OV_LINES; i++) {
		int w = text_w(p->ov.line[i]);
		tw = w > tw ? w : tw;
	}
	tw *= sc;
	tw = p->ov.name_w > tw ? p->ov.name_w : tw;
	int top = pad + (p->ov.name_h ? p->ov.name_h + sc : 0);
	int lw = tw + 2 * pad, lh = top + (OV_LINES * 7 - 1) * sc + pad;
	/* Whole pairs of pixels across the box, as ov_draw takes them. */
	lw += p->turns ? 0 : lw & 1;
	lh += p->turns ? lh & 1 : 0;
	if (lw > o.lw || lh > o.lh)
		return;
	int ox = (p->box_w - p->pw) / 2, oy = (p->box_h - p->ph) / 2;
	int lx = p->turns ? p->box_h - oy - p->ph : ox, ly = p->turns ? ox : oy;
	if (lx + lw > o.lw)
		lx = o.lw - lw;
	if (ly + lh > o.lh - band_h(&o))
		ly = o.lh - band_h(&o) - lh > 0 ? o.lh - band_h(&o) - lh : 0;
	int r[4];
	box_rect(p, lx, ly, lw, lh, r);
	r[0] &= ~1;
	uint16_t *m = realloc(p->ov.mask, (size_t)lw * lh * sizeof(*m));
	if (!m)
		return;
	memset(m, 0, (size_t)lw * lh * sizeof(*m));
	p->ov.mask = m;
	int nw = p->turns ? p->ov.name_h : p->ov.name_w, nh = p->turns ? p->ov.name_w : p->ov.name_h;
	int nx = pad, ny = p->turns ? lw - pad - nh : pad;
	for (int j = 0; j < nh; j++)
		memcpy(&m[(size_t)(ny + j) * r[2] + nx], &p->ov.name[(size_t)j * nw],
		        (size_t)nw * sizeof(*m));
	for (int i = 0; i < OV_LINES; i++) {
		int x = pad, y = top + i * 7 * sc;
		for (const char *t = p->ov.line[i]; *t;) {
			const struct glyph *g = glyph_of(next_cp(&t));
			for (int row = 0; row < 6 * sc; row++)
				for (int col = 0; col < g->w * sc; col++)
					if (g->rows[row / sc] >> (g->w - 1 - col / sc) & 1) {
						int px = x + col, py = y + row; /* the picture's orientation */
						m[p->turns ? (size_t)(lw - 1 - px) * r[2] + py
						           : (size_t)py * r[2] + px] = 0xffff;
					}
			x += (g->w + 1) * sc;
		}
	}
	p->ov.x = r[0];
	p->ov.y = r[1];
	p->ov.w = r[2];
	p->ov.h = r[3];
}

/* The overlay onto the picture just copied: its box darkened to a quarter, its text white. The
   last one drawn is cleared where it was outside the picture. On every picture, so it takes two
   pixels at a time: x and w are even, and so is the box's width. */
static void ov_draw(struct player *p) {
	if (p->ov.dw)
		clear_outside(p, p->ov.dx, p->ov.dy, p->ov.dw, p->ov.dh);
	p->ov.dw = 0;
	if (!p->ov.on)
		return;
	if (p->ov.dirty)
		ov_render(p);
	if (!p->ov.w)
		return;
	clear_outside(p, p->ov.x, p->ov.y, p->ov.w, p->ov.h);
	typedef uint32_t __attribute__((may_alias)) pair;
	const pair *m = (const pair *)p->ov.mask;
	for (int j = 0; j < p->ov.h; j++) {
		pair *px = (pair *)&p->box[(size_t)(p->ov.y + j) * p->box_w + p->ov.x];
		for (int i = 0; i < p->ov.w; i += 2, px++) {
			uint32_t t = *m++, v = (*px >> 2) & 0x39e739e7;
			if (t & 0xffff)
				v = (v & 0xffff0000) | (t & 0xffff);
			if (t >> 16)
				v = (v & 0xffff) | (t & 0xffff0000);
			*px = v;
		}
	}
	p->ov.dx = p->ov.x;
	p->ov.dy = p->ov.y;
	p->ov.dw = p->ov.w;
	p->ov.dh = p->ov.h;
}

/* The time over the picture when shown. fresh: the engine just copied a new picture into the
   box; otherwise its last one is copied again, from under a time drawn before. */
static void compose(struct player *p, bool fresh) {
	struct osd o = osd_of(p);
	/* Only the picture changed: a new one, and no time or overlay drawn before or now. */
	bool pic_only = fresh && p->osd_drawn == VIEW_NONE && !p->ov.dw && !p->ov.on;
	if (!fresh) {
		uint32_t seq = 0;
		if (p->fv && fw89_video_frame(p->fv, pic_at(p), p->box_w, &seq))
			p->seq = seq;
	}
	clear_band(p, &o);
	ov_draw(p);
	if (osd_visible(p)) {
		draw_osd(p);
		p->osd_drawn = shown_ms(p) / 1000;
	} else {
		p->osd_drawn = VIEW_NONE;
	}
	if (!p->has_img || !p->s)
		return;
	if (pic_only && p->osd_drawn == VIEW_NONE)
		fw89_element_redraw_image_part(p->s, p->img, (p->box_w - p->pw) / 2, (p->box_h - p->ph) / 2,
		        p->pw, p->ph);
	else
		fw89_element_redraw_image(p->s, p->img);
}

/* The time over the picture for a while; in full screen nothing covers the picture. */
static void show_osd(struct player *p) {
	if (!p->fullscreen)
		p->osd_until = fw89_uptime_ms() + OSD_MS;
}

/* After a scrub, seek, play or pause: in full screen too, more briefly. */
static void show_seek_osd(struct player *p) {
	p->osd_until = fw89_uptime_ms() + (p->fullscreen ? FULL_OSD_MS : OSD_MS);
}

static void fmt(char *buf, size_t len, const char *key, int pairs, ...);

/* A count in at most five characters: 9999, 9999k, 9999M. */
static void count_text(char *buf, size_t len, uint32_t n) {
	if (n < 10000)
		snprintf(buf, len, "%u", (unsigned)n);
	else if (n < 10000000)
		snprintf(buf, len, "%uk", (unsigned)(n / 1000));
	else
		snprintf(buf, len, "%uM", (unsigned)(n / 1000000));
}

/* " 768k", " 12M": a bit rate after a space; "" when unknown. */
static void rate_text(char *buf, size_t len, uint32_t bps) {
	unsigned k = (unsigned)((bps + 500) / 1000);
	if (!bps)
		buf[0] = '\0';
	else if (k < 10000)
		snprintf(buf, len, " %uk", k);
	else
		snprintf(buf, len, " %uM", (k + 500) / 1000);
}

/* "Constrained Baseline" -> "CBP": each word's first letter (a number whole), and P. */
static void abbreviate(char *buf, size_t len, const char *profile) {
	size_t o = 0;
	for (const char *w = profile; *w && o + 2 < len;) {
		if (*w >= '0' && *w <= '9')
			while (*w && *w != ' ' && o + 2 < len)
				buf[o++] = *w++;
		else
			buf[o++] = *w;
		while (*w && *w != ' ')
			w++;
		while (*w == ' ')
			w++;
	}
	buf[o++] = 'P';
	buf[o] = '\0';
}

/* The first of the candidates that fits the overlay, or the last cut to fit. */
static void ov_fit(char *line, size_t len, const char *const *cand, int n) {
	for (int i = 0; i < n; i++) {
		snprintf(line, len, "%s", cand[i]);
		if (text_w(line) <= OV_MAX_W)
			return;
	}
	size_t l = strlen(line);
	while (l && text_w(line) > OV_MAX_W) {
		while (l && (line[l - 1] & 0xc0) == 0x80)
			l--;
		line[l ? --l : 0] = '\0';
	}
}

/* The overlay's four lines under the name: frames shown in the last second against the file's rate and the
   drops; the coded and the drawn size; the picture's codec; the sound's. Technical, the same on
   every phone and, but for a few words, in every language. */
static void ov_lines(struct player *p) {
	const struct fw89_video_info *vi = &p->info;
	char a[96], b[96], c[96], d[16], e[16];
	const char *cand[3];

	fw89_video_get_info(p->fv, &p->info);
	struct fw89_video_statistics st;
	fw89_video_get_statistics(p->fv, &st);
	if (p->state != FW89_VIDEO_PLAYING)
		snprintf(d, sizeof(d), "0");
	else if (p->ov.fps < 0)
		snprintf(d, sizeof(d), "-"); /* the first second */
	else
		snprintf(d, sizeof(d), "%d", p->ov.fps < 999 ? p->ov.fps : 999);
	if (vi->frames_per_second_x100)
		snprintf(a, sizeof(a), "%s/%ufps", d, (unsigned)((vi->frames_per_second_x100 + 50) / 100));
	else
		snprintf(a, sizeof(a), "%sfps", d);
	count_text(d, sizeof(d), st.frames_dropped);
	count_text(e, sizeof(e), st.frames_shown);
	fmt(b, sizeof(b), "video.ov_fps", 3, "fps", a, "dropped", d, "shown", e);
	cand[0] = b;
	ov_fit(p->ov.line[0], sizeof(p->ov.line[0]), cand, 1);

	snprintf(a, sizeof(a), "%dx%d=>%dx%d", vi->width, vi->height, p->turns ? p->ph : p->pw,
	        p->turns ? p->pw : p->ph);
	cand[0] = a;
	ov_fit(p->ov.line[1], sizeof(p->ov.line[1]), cand, 1);

	/* H.264 and H.265 levels are "4.1"; MPEG-4 Part 2's "L5"; MPEG-2's "Main@High". */
	char lv[16] = "";
	if (vi->video_level[0] >= 'A')
		snprintf(lv, sizeof(lv), "@%s", vi->video_level);
	else if (vi->video_level[0])
		snprintf(lv, sizeof(lv), " %s%s", strcmp(vi->video_codec, "MPEG-4") ? "" : "L", vi->video_level);
	rate_text(d, sizeof(d), vi->video_bits_per_second);
	char ab[16];
	abbreviate(ab, sizeof(ab), vi->video_profile);
	const char *sp = vi->video_profile[0] ? " " : "";
	snprintf(a, sizeof(a), "%s%s%s%s%s", vi->video_codec, sp, vi->video_profile, lv, d);
	snprintf(b, sizeof(b), "%s%s%s%s%s", vi->video_codec, sp, vi->video_profile[0] ? ab : "", lv, d);
	snprintf(c, sizeof(c), "%s%s%s%s", vi->video_codec, sp, vi->video_profile[0] ? ab : "", d);
	cand[0] = a;
	cand[1] = b;
	cand[2] = c;
	ov_fit(p->ov.line[2], sizeof(p->ov.line[2]), cand, 3);

	if (!vi->audio_codec[0]) {
		snprintf(a, sizeof(a), "%s", fw89_tr("video.ov_no_sound"));
	} else if (!vi->has_sound) {
		fmt(a, sizeof(a), "video.ov_no_play", 1, "codec", vi->audio_codec);
	} else {
		rate_text(d, sizeof(d), vi->audio_bits_per_second);
		snprintf(a, sizeof(a), "%s%s%s %uk %s%s", vi->audio_codec, vi->audio_profile[0] ? " " : "",
		        vi->audio_profile, (unsigned)(vi->audio_sample_rate_hz / 1000),
		        fw89_tr(vi->audio_channels > 1 ? "video.ov_stereo" : "video.ov_mono"), d);
		snprintf(b, sizeof(b), "%s %uk %s%s", vi->audio_codec, (unsigned)(vi->audio_sample_rate_hz / 1000),
		        fw89_tr(vi->audio_channels > 1 ? "video.ov_stereo" : "video.ov_mono"), d);
	}
	cand[0] = a;
	cand[1] = b;
	ov_fit(p->ov.line[3], sizeof(p->ov.line[3]), cand, vi->audio_codec[0] && vi->has_sound ? 2 : 1);
	p->ov.dirty = true;
}

/* Each second: the frames shown since the last sample; the overlay's lines when it is on. */
static bool ov_sample(struct player *p) {
	uint32_t now = fw89_uptime_ms(), el = now - p->ov.t;
	if (!p->fv || el < 1000)
		return false;
	struct fw89_video_statistics st;
	fw89_video_get_statistics(p->fv, &st);
	p->ov.fps = st.frames_shown >= p->ov.shown && el < 3000
	                    ? (int)(((st.frames_shown - p->ov.shown) * 1000 + el / 2) / el)
	                    : -1;
	p->ov.t = now;
	p->ov.shown = st.frames_shown;
	if (!p->ov.on)
		return false;
	ov_lines(p);
	return true;
}

static void ov_reset(struct player *p) {
	p->ov.t = fw89_uptime_ms();
	p->ov.shown = 0;
	p->ov.fps = -1;
}

/* --- Playing ---------------------------------------------------------------------------------- */

static void layout(struct player *p) {
	p->turns = p->fullscreen && p->info.width >= p->info.height;
	int w = fw89_theme_size(FW89_SIZE_SCREEN_W), h = fw89_theme_size(FW89_SIZE_SCREEN_H);
	if (!p->fullscreen)
		h -= fw89_theme_size(FW89_SIZE_STATUS_BAR_HEIGHT) + fw89_theme_size(FW89_SIZE_TITLE_HEIGHT) +
		     fw89_theme_size(FW89_SIZE_SOFTKEY_BAR_HEIGHT);
	if (w != p->box_w || h != p->box_h || !p->box) {
		uint16_t *box = calloc((size_t)w * h, 2);
		if (!box)
			return;
		free(p->box);
		p->box = box;
		p->box_w = w;
		p->box_h = h;
	} else {
		memset(p->box, 0, (size_t)w * h * 2);
	}
	p->ov.dw = 0;
	p->ov.dirty = true;
	p->ov.have_name = false;
	if (!p->fv)
		return;
	int pw, ph;
	/* A smaller destination saves both conversion work and panel traffic. */
	if (p->compact) {
		int side = p->info.width > p->info.height ? p->info.width : p->info.height;
		if (side > 160)
			side = 160;
		if (w > side)
			w = side;
		if (h > side)
			h = side;
	}
	fw89_video_view(p->fv, w, h, p->turns, &pw, &ph);
	p->pw = pw > 0 && pw <= w ? pw : 0;
	p->ph = ph > 0 && ph <= h ? ph : 0;
	p->seq = 0; /* the box was cleared: the picture again */
	if (p->ov.on)
		ov_lines(p); /* the drawn size */
}

/* Why playback stopped. The format of the pictures may be known only once one is decoded: gray and
   planar YUV are shown, and Microsoft Video 1's RGB. */
static const char *failure_key(struct player *p) {
	fw89_video_get_info(p->fv, &p->info);
	const char *f = p->info.pixel_format;
	bool shown = !f[0] || !strncmp(f, "yuv", 3) || !strcmp(f, "gray") || !strncmp(f, "rgb555", 6);
	return shown ? "video.err_read" : "video.err_kind";
}

static void set_state(struct player *p, enum fw89_video_state st) {
	if (st == p->state)
		return;
	p->state = st;
	fw89_app_set_keep_screen_on(p->app, st == FW89_VIDEO_PLAYING);
	if (p->s)
		fw89_screen_rebuild(p->s); /* the centre softkey's icon */
	if (st == FW89_VIDEO_FAILED)
		fw89_error_show(fw89_tr(failure_key(p)));
}

static bool clock_in_border(struct player *p) {
	struct osd o = osd_of(p);
	int spare = o.lh - (p->turns ? p->pw : p->ph);
	return spare - spare / 2 >= band_h(&o);
}

/* Whether the overlay leaves the picture to the direct path: off, or while playing given to the
   engine, which draws it into each picture. */
static bool ov_alone(struct player *p) {
	int x = 0, y = 0;
	bool give = p->ov.on && p->state == FW89_VIDEO_PLAYING;
	if (give && p->ov.dirty)
		ov_render(p);
	if (give) {
		x = p->ov.x - (p->box_w - p->pw) / 2;
		y = p->ov.y - (p->box_h - p->ph) / 2;
		give = p->ov.w && x >= 0 && y >= 0 && x + p->ov.w <= p->pw && y + p->ov.h <= p->ph;
	}
	if (give || p->ov.direct)
		p->ov.direct = !fw89_video_set_text_overlay(p->fv, give ? p->ov.mask : NULL, x, y, p->ov.w, p->ov.h) &&
		               give;
	return p->ov.on ? p->ov.direct : !p->ov.dw;
}

/* The newest picture: straight to the panel while nothing is drawn over it (2), else copied
   into the box (1); 0 when there is none. */
static bool pic_alone(struct player *p) {
	if (!p->has_img || !p->s || !ov_alone(p))
		return false;
	if (p->osd_drawn == VIEW_NONE && !osd_visible(p))
		return true;
	/* The time in the letterbox doesn't cover any video pixels. */
	return p->state == FW89_VIDEO_PLAYING && !p->scrubbing && clock_in_border(p);
}

static int pull(struct player *p) {
	if (pic_alone(p)) {
		int x = (p->box_w - p->pw) / 2, y = (p->box_h - p->ph) / 2;
		bool rgb = p->s75 && p->compact && !(p->flags & FW89_VIDEO_DIRECT_DISPLAY);
		int r = rgb ? fw89_video_frame_rgb_direct(p->fv, p->s, p->img, x, y, &p->seq)
		            : fw89_video_frame_direct(p->fv, p->s, p->img, x, y, &p->seq);
		if (r >= 0)
			return r ? 2 : 0;
	}
	return fw89_video_frame(p->fv, pic_at(p), p->box_w, &p->seq) ? 1 : 0;
}

static void tick(void *ctx) {
	struct player *p = ctx;
	if (!p->fv || !p->pw || !p->box)
		return;
	bool got = pull(p) == 1;
	set_state(p, fw89_video_get_state(p->fv));
	/* The next direct picture brings the new text. */
	bool ov = ov_sample(p) && !(p->ov.direct && p->state == FW89_VIDEO_PLAYING);
	uint32_t want = osd_visible(p) ? shown_ms(p) / 1000 : VIEW_NONE;
	if (got || ov || want != p->osd_drawn)
		compose(p, got);
}

static void ticking(struct player *p, bool on) {
	if (!on || !p->fv) {
		fw89_timer_stop(p->tick);
		p->tick = 0;
		return;
	}
	/* A full picture takes the panel 31 ms of the 40 at 25 fps: look for the next one soon. */
	bool fast = p->state == FW89_VIDEO_PLAYING && p->info.frames_per_second_x100 >= 2400 &&
	            p->pw * p->ph > 16 * 1024;
	unsigned ms = fast ? TICK_MS / 2 : TICK_MS;
	/* Even at 12 fps this checks for a new picture twice per frame. */
	if ((p->compact || p->fullscreen) && p->state == FW89_VIDEO_PLAYING && !p->ov.on &&
	        p->info.frames_per_second_x100 && p->info.frames_per_second_x100 <= 1200)
		ms = 2 * TICK_MS;
	if (p->tick > 0 && p->tick_ms == ms)
		return;
	int t = fw89_timer_start_repeating(p->app, ms, tick, p);
	if (t > 0) {
		fw89_timer_stop(p->tick);
		p->tick = t;
		p->tick_ms = ms;
	}
}

/* *: the overlay on or off; it stays on for the next videos. */
static void ov_toggle(struct player *p) {
	p->ov.on = !p->ov.on;
	if (p->tick > 0)
		ticking(p, true);
	if (p->ov.on && p->fv)
		ov_lines(p);
	if (p->fv && p->pw && p->box)
		compose(p, false);
}

static void pause_video(struct player *p) {
	if (p->fv && p->state == FW89_VIDEO_PLAYING) {
		fw89_video_pause(p->fv);
		set_state(p, FW89_VIDEO_PAUSED);
	}
}

static void open_current(struct player *p, bool play, uint32_t start_ms);

/* The file couldn't be opened or read on, but may be there again: its card was out. */
static bool can_retry(const struct player *p) {
	return p->fv ? p->state == FW89_VIDEO_FAILED
	             : p->err == -ENOENT || p->err == -EIO || p->err == -EBUSY || p->err == -ENOMEM;
}

static void play_pause(struct player *p) {
	if (can_retry(p)) {
		open_current(p, true, p->fv ? fw89_video_position_ms(p->fv) : p->resume_ms);
		p->call_paused = false;
		return;
	}
	if (!p->fv)
		return;
	if (p->state == FW89_VIDEO_PLAYING) {
		pause_video(p);
	} else {
		if (p->state == FW89_VIDEO_ENDED)
			fw89_video_seek(p->fv, 0);
		if (fw89_video_play(p->fv) == 0)
			set_state(p, FW89_VIDEO_PLAYING);
		p->call_paused = false;
	}
	show_seek_osd(p);
	tick(p);
}

static void close_video(struct player *p) {
	ticking(p, false);
	fw89_video_close(p->fv);
	p->fv = NULL;
	p->state = FW89_VIDEO_PAUSED;
	p->scrubbing = false;
	p->lr_role = 0;
	fw89_app_set_keep_screen_on(p->app, false);
	p->pw = p->ph = 0;
	p->seq = 0;
}

static void open_current(struct player *p, bool play, uint32_t start_ms) {
	fw89_timer_stop(p->reopen);
	p->reopen = 0;
	p->suspended = false;
	p->resume_ms = start_ms;
	close_video(p);
	if (p->n)
		snprintf(p->path, sizeof(p->path), "%s%s%s", p->dir,
		        p->dir[0] && p->dir[strlen(p->dir) - 1] != '/' ? "/" : "", p->names[p->at]);
	p->ov.have_name = false;
	fw89_app_set_switcher_name(p->app, fw89_path_file_name(p->path));
	/* The switcher needs the picture after close. Allocate it before the decoder's
	   temporary buffers so it doesn't split the space they return to Java. */
	if (!p->box)
		layout(p);
	p->err = fw89_video_open(p->path, p->flags, &p->fv);
	if (p->err) {
		p->fv = NULL;
	} else {
		fw89_video_get_info(p->fv, &p->info);
		if (!p->info.has_sound && p->info.audio_codec[0]) {
			char t[48];
			int err = fw89_video_sound_error(p->fv);
			fmt(t, sizeof(t), "video.no_sound", 1, "codec", p->info.audio_codec);
			fw89_toast_show(err == -ELIBACC   ? fw89_tr("video.no_sound_extra")
			           : err == -ELIBBAD ? fw89_tr("video.no_sound_extra_old")
			                             : t,
			        FW89_ICON_INFO | FW89_ICON_FILL);
		}
		ov_reset(p);
		layout(p);
		/* The file may have been replaced by a shorter one. */
		if (start_ms && (!p->info.duration_ms || start_ms <= p->info.duration_ms))
			fw89_video_seek(p->fv, start_ms);
		if (play && fw89_video_play(p->fv) == 0)
			p->state = FW89_VIDEO_PLAYING;
		fw89_app_set_keep_screen_on(p->app, p->state == FW89_VIDEO_PLAYING);
		show_osd(p);
		if (p->in_front)
			ticking(p, true);
	}
	if (p->s)
		fw89_screen_rebuild(p->s);
}

/* --- The folder ------------------------------------------------------------------------------- */

static int by_name(const void *a, const void *b) {
	return fw89_name_compare(*(char *const *)a, *(char *const *)b);
}

static void free_names(struct player *p) {
	for (unsigned i = 0; i < p->n; i++)
		free(p->names[i]);
	free(p->names);
	p->names = NULL;
	p->n = p->at = 0;
}

/* The videos in path's folder, path among them even if its name isn't a video's. */
static void load_folder(struct player *p, const char *path) {
	free_names(p);
	size_t pl = fw89_path_parent_length(path);
	snprintf(p->dir, sizeof(p->dir), "%.*s", (int)pl, path);
	const char *self = fw89_path_file_name(path);
	unsigned cap = 0;
	DIR *d = opendir(p->dir);
	struct dirent *e;
	while (d && (e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, self) && (e->d_name[0] == '.' || !fw89_video_name(e->d_name)))
			continue;
		if (p->n == cap) {
			char **m = realloc(p->names, (cap = cap ? cap * 2 : 16) * sizeof(*m));
			if (!m)
				break;
			p->names = m;
		}
		if ((p->names[p->n] = strdup(e->d_name)) != NULL)
			p->n++;
	}
	if (d)
		closedir(d);
	qsort(p->names, p->n, sizeof(*p->names), by_name);
	while (p->at < p->n && strcmp(p->names[p->at], self))
		p->at++;
	if (p->at == p->n) {
		free_names(p);
		p->dir[0] = '\0'; /* the folder can't be listed: path alone */
	}
}

static void step(struct player *p, bool forward) {
	if (p->n < 2)
		return;
	p->at = (p->at + (forward ? 1 : p->n - 1)) % p->n;
	open_current(p, true, 0);
}

/* --- Info ------------------------------------------------------------------------------------- */

#define INFO_ROWS 16

struct info {
	unsigned n;
	const char *label[INFO_ROWS];
	char value[INFO_ROWS][96];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct info *in = fw89_screen_data(s);
	r->label = fw89_tr(in->label[i]);
	r->second_line = in->value[i];
	r->second_line_large = true;
	r->second_line_scrolls = true;
}

static void info_build(fw89_screen *s) {
	struct info *in = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr("video.info_title"));
	fw89_screen_set_list(s, in->n, FW89_ROW_DOUBLE, info_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_destroy(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	if (p && p->info_s == s)
		p->info_s = NULL;
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition info_def = {
        .id = "video-info", .build = info_build, .destroy = info_destroy};

/* The string of key with each {name} replaced by its value; pairs of name and value. */
static void fmt(char *buf, size_t len, const char *key, int pairs, ...) {
	const char *src = fw89_tr(key);
	size_t o = 0;
	va_list ap;
	while (*src && o + 1 < len) {
		bool done = false;
		if (*src == '{') {
			va_start(ap, pairs);
			for (int i = 0; i < pairs && !done; i++) {
				const char *name = va_arg(ap, const char *), *value = va_arg(ap, const char *);
				size_t nl = strlen(name);
				if (!strncmp(src + 1, name, nl) && src[1 + nl] == '}') {
					o += (size_t)snprintf(buf + o, len - o, "%s", value);
					src += nl + 2;
					done = true;
				}
			}
			va_end(ap);
		}
		if (!done)
			buf[o++] = *src++;
		if (o >= len)
			o = len - 1;
	}
	buf[o] = '\0';
}

static void info_add(struct info *in, const char *label, const char *value) {
	if (in->n >= INFO_ROWS)
		return;
	in->label[in->n] = label;
	snprintf(in->value[in->n], sizeof(in->value[0]), "%s", value);
	in->n++;
}

static void kbps(char *buf, size_t len, uint32_t bps) {
	char k[16];
	snprintf(k, sizeof(k), "%u", (unsigned)((bps + 500) / 1000));
	fmt(buf, len, "video.kbps_value", 1, "kbps", k);
}

static void push_info(struct player *p) {
	if (!p->fv)
		return;
	struct info *in = calloc(1, sizeof(*in));
	if (!in)
		return;
	fw89_video_get_info(p->fv, &p->info); /* the profile and format the decoder has found */
	const struct fw89_video_info *vi = &p->info;
	char a[96], b[48], c[16];
	info_add(in, "video.name_label", fw89_path_file_name(p->path));
	info_add(in, "video.container", vi->container);
	char w[12], h[12];
	snprintf(w, sizeof(w), "%d", vi->width);
	snprintf(h, sizeof(h), "%d", vi->height);
	fmt(a, sizeof(a), "video.picture_value", 3, "codec", vi->video_codec, "w", w, "h", h);
	if (vi->reduced_size)
		snprintf(a + strlen(a), sizeof(a) - strlen(a), ", %s", fw89_tr("video.reduced"));
	info_add(in, "video.picture", a);
	if (vi->video_profile[0] && vi->video_level[0])
		fmt(a, sizeof(a), "video.profile_level", 2, "profile", vi->video_profile, "level", vi->video_level);
	else if (vi->video_level[0])
		fmt(a, sizeof(a), "video.level_value", 1, "level", vi->video_level);
	else
		snprintf(a, sizeof(a), "%s", vi->video_profile);
	if (a[0])
		info_add(in, "video.profile", a);
	if (vi->pixel_format[0])
		info_add(in, "video.pix_fmt", vi->pixel_format);
	if (p->pw && p->ph) {
		snprintf(w, sizeof(w), "%d", p->turns ? p->ph : p->pw);
		snprintf(h, sizeof(h), "%d", p->turns ? p->pw : p->ph);
		fmt(a, sizeof(a), "video.size_value", 2, "w", w, "h", h);
		info_add(in, "video.drawn", a);
	}
	if (vi->frames_per_second_x100) {
		snprintf(c, sizeof(c), "%u.%02u", (unsigned)(vi->frames_per_second_x100 / 100),
		        (unsigned)(vi->frames_per_second_x100 % 100));
		fmt(a, sizeof(a), "video.fps_value", 1, "fps", c);
		info_add(in, "video.frame_rate", a);
	}
	if (vi->video_bits_per_second) {
		kbps(a, sizeof(a), vi->video_bits_per_second);
		info_add(in, "video.video_rate", a);
	}
	if (!vi->audio_codec[0]) {
		info_add(in, "video.sound", fw89_tr("video.sound_none"));
	} else if (!vi->has_sound) {
		fmt(a, sizeof(a), "video.sound_silent", 1, "codec", vi->audio_codec);
		info_add(in, "video.sound", a);
	} else {
		snprintf(c, sizeof(c), "%u", (unsigned)((vi->audio_sample_rate_hz + 500) / 1000));
		const char *ch = vi->audio_channels > 1 ? fw89_tr("video.stereo") : fw89_tr("video.mono");
		fmt(a, sizeof(a), "video.sound_value", 3, "codec", vi->audio_codec, "khz", c, "ch", ch);
		info_add(in, "video.sound", a);
	}
	if (vi->audio_profile[0])
		info_add(in, "video.sound_profile", vi->audio_profile);
	if (vi->audio_bits_per_second && vi->audio_codec[0]) {
		kbps(a, sizeof(a), vi->audio_bits_per_second);
		info_add(in, "video.sound_rate", a);
	}
	if (vi->duration_ms) {
		clock_text(a, sizeof(a), vi->duration_ms);
		info_add(in, "video.duration", a);
	}
	struct fw89_video_statistics st;
	fw89_video_get_statistics(p->fv, &st);
	snprintf(b, sizeof(b), "%u", (unsigned)st.frames_dropped);
	snprintf(c, sizeof(c), "%u", (unsigned)(st.frames_shown + st.frames_dropped));
	fmt(a, sizeof(a), "video.dropped_value", 2, "dropped", b, "total", c);
	info_add(in, "video.dropped", a);
	struct stat sb;
	if (stat(p->path, &sb) == 0) {
		fw89_format_size(a, sizeof(a), (uint64_t)sb.st_size);
		info_add(in, "video.file_size", a);
	}
	pause_video(p);
	if (!(p->info_s = fw89_screen_push(p->app, &info_def, in)))
		free(in);
}

/* --- The screen ------------------------------------------------------------------------------- */

static void rotate(struct player *p) {
	p->fullscreen = !p->fullscreen;
	if (p->fullscreen)
		p->osd_until = fw89_uptime_ms(); /* full screen starts with the picture alone */
	else
		show_osd(p);
	if (p->s)
		fw89_screen_rebuild(p->s);
}

static const char *error_key(int err) {
	switch (err) {
		case -EFBIG:
			return "video.err_big";
		case -ENOMEM:
			return "video.err_memory";
		case -ENOTSUP:
			return "video.err_kind";
		case -EBUSY:
			return "video.err_busy";
		case -ENOPKG:
			return "video.err_ffmpeg";
		case -ENOEXEC:
			return "video.err_library";
		case -ELIBACC:
			return "video.err_extra";
		case -ELIBBAD:
			return "video.err_extra_old";
		case -EAGAIN:
			return "store.busy";
		case -ENOENT:
		case -EIO:
			return "video.err_read";
		default:
			return "video.err_damaged";
	}
}

static void view_build(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	p->s = s;
	p->has_img = false;
	bool open = p->fv || p->suspended;
	fw89_screen_set_layout(s, p->fullscreen && open ? FW89_SCREEN_LAYOUT_FULL_SCREEN : FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_title_data(s, fw89_path_file_name(p->path));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"),
	        !open && !can_retry(p)           ? FW89_ICON_NONE
	        : p->state == FW89_VIDEO_PLAYING ? FW89_ICON_PAUSE
	                                         : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
	if (!open) {
		if (p->err)
			fw89_screen_set_empty_message(
			        s, FW89_ICON_WARNING, fw89_tr("video.cant_open"), fw89_tr(error_key(p->err)));
		else
			fw89_screen_set_empty_message(s, FW89_ICON_PLAY, fw89_path_file_name(p->path), "");
		return;
	}
	layout(p);
	if (!p->box)
		return;
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_0);
	p->img = fw89_panel_add_image(s, root, 0, p->box, p->box_w, p->box_h, p->box_w);
	p->has_img = true;
	if (p->tick > 0)
		ticking(p, true);
	if (p->pw)
		compose(p, false);
}

static void scrub(struct player *p, bool forward, unsigned repeats) {
	if (!p->fv)
		return;
	if (!p->scrubbing) {
		p->scrubbing = true;
		p->scrub_ms = fw89_video_position_ms(p->fv);
	}
	uint32_t step = repeats < 20 ? 2000 : repeats < 40 ? 5000 : 10000, d = p->info.duration_ms;
	if (forward) {
		uint32_t last = d > 1000 ? d - 1000 : 0;
		p->scrub_ms = d && p->scrub_ms + step > last ? (last > p->scrub_ms ? last : p->scrub_ms)
		                                             : p->scrub_ms + step;
	} else {
		p->scrub_ms = p->scrub_ms > step ? p->scrub_ms - step : 0;
	}
	tick(p);
}

static void scrub_end(struct player *p) {
	p->scrubbing = false;
	if (p->fv && fw89_video_seek(p->fv, p->scrub_ms) == 0 && p->state == FW89_VIDEO_ENDED &&
	        fw89_video_play(p->fv) == 0)
		set_state(p, FW89_VIDEO_PLAYING);
	show_seek_osd(p);
	tick(p);
}

static void volume_step(int d) {
	unsigned v = fw89_audio_volume();
	if (d > 0 && v < FW89_VOLUME_MAX)
		v++;
	else if (d < 0 && v > 0)
		v--;
	fw89_audio_set_volume(v);
	fw89_volume_overlay_show(v, FW89_VOLUME_MAX);
}

static void change_mode(struct player *p, unsigned flags) {
	unsigned changed = flags ^ p->flags;
	if (!changed)
		return;
	p->flags = flags;
	if ((changed & FW89_VIDEO_REDUCE_SIZE) && p->settings)
		fw89_settings_set_bool(p->settings, SMOOTH, flags & FW89_VIDEO_REDUCE_SIZE);
	if (!p->fv || p->state == FW89_VIDEO_FAILED ||
	        (changed == FW89_VIDEO_REDUCE_SIZE && !fw89_video_can_reduce_size(p->fv)))
		return;
	bool playing = p->state == FW89_VIDEO_PLAYING;
	uint32_t pos = p->state == FW89_VIDEO_ENDED ? 0 : fw89_video_position_ms(p->fv);
	open_current(p, playing, pos);
}

static void compact_view(struct player *p, bool compact) {
	if (p->compact == compact)
		return;
	p->compact = compact;
	if (p->s)
		fw89_screen_rebuild(p->s);
}

static void start_full(struct player *p, bool on) {
	p->start_full = on;
	if (p->settings)
		fw89_settings_set_bool(p->settings, START_FULL, on);
}

/* The next video takes the place of the one deleted, paused. */
static void delete_shown(fw89_screen *s, const char *path) {
	struct player *p = player_of(fw89_screen_app(s));
	if (strcmp(path, p->path)) { /* another one was opened meanwhile */
		file_delete(path);
		return;
	}
	uint32_t at = p->fv ? fw89_video_position_ms(p->fv) : 0;
	close_video(p);
	if (file_delete(path)) {
		if (p->n < 2) {
			fw89_screen_pop(s);
			return;
		}
		free(p->names[p->at]);
		p->n--;
		memmove(p->names + p->at, p->names + p->at + 1, (p->n - p->at) * sizeof(*p->names));
		p->at %= p->n;
		at = 0;
	}
	open_current(p, false, at);
}

static void option_chosen(fw89_screen *s, int i) {
	struct player *p = player_of(fw89_screen_app(s));
	switch (i < 0 ? i : p->offered[i]) {
		case ROTATE:
			rotate(p);
			break;
		case INFO:
			push_info(p);
			break;
		case DETAIL:
			change_mode(p, p->flags ^ FW89_VIDEO_REDUCE_SIZE);
			break;
		case COMPACT:
			compact_view(p, !p->compact);
			break;
		case FULL:
			start_full(p, !p->start_full);
			break;
		case DIRECT:
			change_mode(p, p->flags ^ FW89_VIDEO_DIRECT_DISPLAY);
			break;
		case OWN_OPTIONS + FILE_SEND:
			file_send(p->path);
			break;
		case OWN_OPTIONS + FILE_SHOW:
			file_show(p->path);
			break;
		case OWN_OPTIONS + FILE_DELETE:
			pause_video(p);
			file_ask_delete(s, p->path, delete_shown);
			break;
		default:
			break;
	}
}

static void options(struct player *p) {
	const char *own[OWN_OPTIONS] = {[ROTATE] = fw89_tr("video.rotate"),
	        [INFO] = fw89_tr("video.info"),
	        [DETAIL] = fw89_tr(p->flags & FW89_VIDEO_REDUCE_SIZE ? "video.detail" : "video.smooth"),
	        [COMPACT] = fw89_tr(p->compact ? "video.fit" : "video.compact"),
	        [FULL] = fw89_tr(p->start_full ? "video.start_normal" : "video.start_full"),
	        [DIRECT] = fw89_tr(
	                p->flags & FW89_VIDEO_DIRECT_DISPLAY ? "video.normal_lcd" : "video.direct_lcd")};
	const char *items[OPTIONS];
	unsigned n = 0;
	for (unsigned i = 0; i < OWN_OPTIONS; i++) {
		/* The first ones are about the video that is open. */
		if ((i < FULL && !p->fv) || (i == DIRECT && !p->s75))
			continue;
		items[n] = own[i];
		p->offered[n++] = (uint8_t)i;
	}
	for (unsigned a = 0; a < FILE_ACTIONS; a++) {
		if (!file_action_offered(a))
			continue;
		items[n] = file_action_label(a);
		p->offered[n++] = (uint8_t)(OWN_OPTIONS + a);
	}
	fw89_sheet(p->s, fw89_tr("ui.options"), items, n, 0, option_chosen);
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	struct player *p = player_of(fw89_screen_app(s));
	bool press = k->type == FW89_KEY_PRESS;
	if (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT) {
		bool forward = k->role == FW89_KEY_ROLE_RIGHT;
		/* A short press goes to the next or previous video at its release; a held one scrubs,
		   and seeks once at the release. */
		if (press) {
			p->lr_role = k->role;
			p->scrubbing = false;
		} else if (k->type == FW89_KEY_REPEAT && p->lr_role == k->role) {
			scrub(p, forward, k->repeat_count);
		} else if (k->type == FW89_KEY_RELEASE && p->lr_role == k->role) {
			p->lr_role = 0;
			if (p->scrubbing)
				scrub_end(p);
			else
				step(p, forward);
		} else {
			return false;
		}
		return true;
	}
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_UP:
		case FW89_KEY_ROLE_DOWN:
			volume_step(k->role == FW89_KEY_ROLE_UP ? 1 : -1);
			return true;
		case FW89_KEY_ROLE_CENTER:
			if (press)
				play_pause(p);
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (press)
				options(p);
			return true;
		default:
			break;
	}
	if (!press)
		return false;
	if (k->code == FW89_KEY_CODE_HASH) {
		rotate(p);
		return true;
	}
	if (k->code == FW89_KEY_CODE_STAR) {
		ov_toggle(p);
		return true;
	}
	switch (fw89_key_digit(k)) {
		case 0:
			compact_view(p, !p->compact);
			return true;
		case 5:
			push_info(p);
			return true;
		default:
			show_osd(p);
			return false;
	}
}

static const char *view_where(fw89_screen *s) {
	return fw89_path_file_name(player_of(fw89_screen_app(s))->path);
}

static void view_destroy(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	if (p->s == s) {
		p->s = NULL;
		p->has_img = false;
	}
}

static const struct fw89_screen_definition view_def = {.id = "video",
        .build = view_build,
        .key = view_key,
        .destroy = view_destroy,
        .switcher_subtitle = view_where};

/* --- The app ---------------------------------------------------------------------------------- */

/* A call coming in or going out pauses the video; it stays paused after the call. */
static void on_event(const struct fw89_event *ev, void *ctx) {
	struct player *p = ctx;
	uint8_t st = ev->data.call.state;
	if (ev->type != FW89_EVENT_CALL || st == FW89_CALL_NONE || st == FW89_CALL_ENDED)
		return;
	if (p->state == FW89_VIDEO_PLAYING) {
		pause_video(p);
		p->call_paused = true;
	} else if (p->fv) {
		fw89_video_pause(p->fv); /* nor does it go on after an alarm */
	}
}

static int video_create(fw89_app *app) {
	struct player *p = calloc(1, sizeof(*p));
	if (!p)
		return -ENOMEM;
	p->app = app;
	const char *model = fw89_device_model();
	p->s75 = !strcmp(model, "S75") || !strcmp(model, "C81");
	fw89_settings_open(&prefs, &p->settings);
	bool smooth = false;
	if (p->settings)
		fw89_settings_get_bool(p->settings, SMOOTH, &smooth);
	if (smooth)
		p->flags = FW89_VIDEO_REDUCE_SIZE;
	p->start_full = false;
	if (p->settings)
		fw89_settings_get_bool(p->settings, START_FULL, &p->start_full);
	p->osd_drawn = VIEW_NONE;
	p->in_front = true;
	fw89_app_set_data(app, p);
	fw89_event_subscribe(app, FW89_EVENT_CALL, on_event, p);
	p->s = fw89_screen_push(app, &view_def, NULL);
	return p->s ? 0 : -ENOMEM;
}

static void open_path(fw89_app *app, const char *arg, bool play) {
	struct player *p = player_of(app);
	if (!arg || arg[0] != '/' || !p->s)
		return;
	if (p->info_s)
		fw89_screen_pop(p->info_s);
	p->fullscreen = p->start_full;
	p->osd_until = fw89_uptime_ms();
	p->turns = 0;
	load_folder(p, arg);
	snprintf(p->path, sizeof(p->path), "%s", arg);
	open_current(p, play, 0);
}

static void video_open_arg(fw89_app *app, const char *arg) {
	open_path(app, arg, true);
}

static void video_destroy(fw89_app *app) {
	struct player *p = player_of(app);
	if (!p)
		return;
	close_video(p);
	if (p->settings)
		fw89_settings_close(p->settings);
	free_names(p);
	free(p->box);
	free(p->ov.mask);
	free(p->ov.name);
	free(p);
}

static void video_pause_app(fw89_app *app) {
	struct player *p = player_of(app);
	p->in_front = false;
	fw89_timer_stop(p->reopen);
	p->reopen = 0;
	/* A hidden decoder can occupy the only block large enough for a MIDlet. Keep the
	   display buffer until the switcher has taken its thumbnail. */
	if (p->fv) {
		p->resume_ms = fw89_video_position_ms(p->fv);
		p->suspended = true;
		close_video(p);
	}
}

static void reopen(void *ctx) {
	struct player *p = ctx;
	p->reopen = 0;
	open_current(p, false, p->resume_ms);
}

/* The suspended file opens again from a timer: when Files brought Video back with another one,
   video_open_arg comes first and drops it. */
static void video_resume(fw89_app *app) {
	struct player *p = player_of(app);
	p->in_front = true;
	if (!p->suspended)
		return;
	p->reopen = fw89_timer_start_once(app, 0, reopen, p);
	if (p->reopen <= 0)
		reopen(p);
}

/* Waits, on the UI thread, until the engine has shown a picture and then none for 300 ms (5 s at
   most): the walks' and tests' still frames after a cue, seek or turn. */
static void settle(struct player *p) {
	const struct timespec ten = {0, 10 * 1000 * 1000};
	bool any = false;
	int last = 0;
	for (int i = 0, idle = 0; p->fv && p->pw && p->box && i < 500 && (!any || idle < 30); i++) {
		int got = pull(p);
		if (got) {
			any = true;
			last = got;
			idle = 0;
			if (got == 1)
				compose(p, true);
		} else {
			idle++;
		}
		nanosleep(&ten, NULL);
	}
	if (p->fv)
		set_state(p, fw89_video_get_state(p->fv));
	if (p->pw && p->box && !(last == 2 && pic_alone(p)))
		compose(p, false);
}

/* fw89 video open PATH: as Files opens it; cue PATH: the same, paused at the start (the walks'
   still frames); play, pause, seek MS, rotate, info, settle; state; overlay (its lines). */
static int video_command(fw89_app *app, int argc, char *argv[]) {
	struct player *p = player_of(app);
	if (p->reopen > 0) {
		fw89_timer_stop(p->reopen);
		reopen(p);
	}
	if (argc && !strcmp(argv[0], "mode")) {
		if (argc == 3) {
			bool on = !strcmp(argv[2], "on");
			if (!on && strcmp(argv[2], "off"))
				return -EINVAL;
			if (!strcmp(argv[1], "compact")) {
				compact_view(p, on);
			} else if (!strcmp(argv[1], "full")) {
				start_full(p, on);
			} else {
				unsigned flag = !strcmp(argv[1], "smooth") ? FW89_VIDEO_REDUCE_SIZE
				        : p->s75 && !strcmp(argv[1], "direct") ? FW89_VIDEO_DIRECT_DISPLAY : 0;
				if (!flag)
					return -EINVAL;
				change_mode(p, on ? p->flags | flag : p->flags & ~flag);
			}
		} else if (argc != 1) {
			return -EINVAL;
		}
		printf("video mode: smooth=%d direct=%d reduced=%d compact=%d full=%d\n",
		        !!(p->flags & FW89_VIDEO_REDUCE_SIZE), !!(p->flags & FW89_VIDEO_DIRECT_DISPLAY),
		        p->fv && p->info.reduced_size, p->compact, p->start_full);
		return 0;
	}
	if (argc == 2 && (!strcmp(argv[0], "open") || !strcmp(argv[0], "cue"))) {
		open_path(app, argv[1], argv[0][0] == 'o');
		return 0;
	}
	if (argc == 2 && !strcmp(argv[0], "seek") && p->fv) {
		fw89_video_seek(p->fv, (uint32_t)strtoul(argv[1], NULL, 10));
		show_seek_osd(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "play")) {
		if (p->state != FW89_VIDEO_PLAYING)
			play_pause(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "pause")) {
		pause_video(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "rotate")) {
		rotate(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "settle")) {
		settle(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "info")) {
		push_info(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "overlay")) {
		if (p->ov.on && p->fv)
			printf("video overlay: on | %s | %s | %s | %s | %s\n", fw89_path_file_name(p->path),
			        p->ov.line[0], p->ov.line[1], p->ov.line[2], p->ov.line[3]);
		else
			printf("video overlay: %s\n", p->ov.on ? "on" : "off");
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "state")) {
		static const char *const names[] = {"paused", "playing", "ended", "failed"};
		struct fw89_video_statistics st = {0};
		if (p->fv)
			fw89_video_get_statistics(p->fv, &st);
		printf("video: %s %s pos %u dur %u shown %u dropped %u av %d view %dx%d turns %d err "
		       "%d decoded %u sound %d osd %d%s\n",
		        fw89_path_file_name(p->path), p->fv ? names[p->state & 3] : "closed",
		        (unsigned)(p->fv ? fw89_video_position_ms(p->fv) : 0), (unsigned)p->info.duration_ms,
		        (unsigned)st.frames_shown, (unsigned)st.frames_dropped, (int)st.picture_delay_ms, p->pw, p->ph, p->turns,
		        p->err, (unsigned)st.frames_decoded, p->fv && p->info.has_sound, p->fv && osd_visible(p),
		        p->call_paused ? " call" : "");
		return 0;
	}
	return -1;
}

/* The play/pause key, on any of its screens (ui/appmgr/appmgr.c asks here first). */
static bool video_key(fw89_app *app, const struct fw89_key *k) {
	struct player *p = player_of(app);
	if (k->role != FW89_KEY_ROLE_PLAY_PAUSE || !(p->fv || can_retry(p)))
		return false;
	if (k->type == FW89_KEY_PRESS)
		play_pause(p);
	return true;
}

const struct fw89_app_definition fw89_app_video = {.id = "video",
        .name = "video.name",
        .status_line = "video.status",
        .icon = FW89_ICON_FILM_STRIP,
        .create = video_create,
        .resume = video_resume,
        .pause = video_pause_app,
        .destroy = video_destroy,
        .key = video_key,
        .open = video_open_arg,
        .hidden_in_menu = true,
        .console_command = video_command};
