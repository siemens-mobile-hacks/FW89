/* SPDX-License-Identifier: MIT */
/* TrueType is read only during import. Each installed file contains fixed-size metrics and
 * packed LVGL bitmaps; never save pointers or executable code. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#include <fw89/fs.h>
#include <text/text.h>
#include <fw89/system/fonts.h>
#include <safefile/safefile.h>
#include "ui/core.h"

#ifndef FONT_DIR
#define FONT_DIR FW89_VAR_SETTINGS "/fonts"
#endif
#define CHOICE FONT_DIR "/selected"
/* A slash and any unsigned. */
#define PATH_LEN (sizeof(FONT_DIR) + 11)
#define BPP      (UI_DENSITY_COMPACT ? 1 : 4)
#define MAGIC    (0x464e0100u + BPP)
#define LIMIT    (UI_DENSITY_COMPACT ? 128u * 1024 : 384u * 1024)
enum {
	STYLES = UI_T_DISPLAY + 1,
	LETTERS = 95 + 224 + 256,
	CLOCK_LEN = 16
};
static const char clock_chars[] = "0123456789:APM *";
static const unsigned regular[] = {13, 13, 16, 16, 17, 22, 60};
static const unsigned compact[] = {10, 10, 12, 12, 13, 16, 34};

struct header {
	uint32_t magic, size, check;
	char name[FW89_FONT_NAME];
};
typedef lv_font_fmt_txt_glyph_dsc_t glyph;
struct pack {
	struct header h;
	glyph chars[1 + UI_T_DISPLAY * LETTERS + CLOCK_LEN];
	uint8_t bits[];
};
struct fw89_font_job {
	FT_Library library;
	FT_Face face;
	uint8_t *source;
	struct pack *pack;
	unsigned index, capacity;
};

static unsigned code(unsigned style, unsigned i) {
	if (style == UI_T_DISPLAY)
		return clock_chars[i];
	if (i < 95)
		return 32 + i;
	if (i < 319)
		return 160 + i - 95;
	return 0x400 + i - 319;
}

static unsigned role_of(unsigned style) {
	if (style == UI_T_DISPLAY)
		return FW89_FONT_CLOCK;
	return style == UI_T_CAPTION || style == UI_T_BODY ? FW89_FONT_NORMAL : FW89_FONT_BOLD;
}

static int render(struct fw89_font_job *j, unsigned style, unsigned letter, glyph *g) {
	FT_Face face = j->face;
	unsigned px = (UI_DENSITY_COMPACT ? compact : regular)[style];
	const lv_font_t *base = ui_builtin_font(style);
	unsigned id = FT_Get_Char_Index(face, letter);
	if (!id || FT_Set_Pixel_Sizes(face, 0, px) ||
	        FT_Load_Glyph(face, id, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP))
		return 0;
	FT_GlyphSlot slot = face->glyph;
	if (role_of(style) == FW89_FONT_BOLD && !(face->style_flags & FT_STYLE_FLAG_BOLD))
		FT_GlyphSlot_Embolden(slot);
	if (slot->advance.x < 32 || slot->advance.x > 128 * (long)px ||
	        slot->metrics.width > 128 * (long)px || slot->metrics.height > 128 * (long)px ||
	        FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL))
		return 0;
	FT_Bitmap *b = &slot->bitmap;
	int descent = base->base_line, ascent = base->line_height - descent;
	if (b->width > 2 * px || b->rows > (unsigned)base->line_height ||
	        slot->bitmap_left < -(int)px || slot->bitmap_left > (int)px ||
	        slot->bitmap_top > ascent + 3 || slot->bitmap_top - (int)b->rows < -descent - 3 ||
	        (b->width && b->pixel_mode != FT_PIXEL_MODE_GRAY))
		return 0;
	int y = slot->bitmap_top - (int)b->rows;
	if (y < -descent)
		y = -descent;
	if (y + (int)b->rows > ascent)
		y = ascent - (int)b->rows;
	unsigned n = (b->width * b->rows * BPP + 7) / 8;
	unsigned used = j->pack->h.size;
	if (used + n > LIMIT)
		return -EFBIG;
	if (used + n > j->capacity) {
		unsigned cap = used + n + 8192;
		struct pack *p = realloc(j->pack, cap);
		if (!p)
			return -ENOMEM;
		j->pack = p;
		j->capacity = cap;
	}
	*g = (glyph){.bitmap_index = used - sizeof(struct pack),
	        .adv_w = (slot->advance.x + 2) / 4,
	        .box_w = b->width,
	        .box_h = b->rows,
	        .ofs_x = slot->bitmap_left,
	        .ofs_y = y};
	uint8_t *out = (uint8_t *)j->pack + used;
	memset(out, 0, n);
	unsigned bit = 0;
	for (unsigned row = 0; row < b->rows; row++)
		for (unsigned x = 0; x < b->width; x++, bit += BPP)
			out[bit / 8] |= (b->buffer[row * b->pitch + x] >> (8 - BPP)) << (8 - BPP - bit % 8);
	j->pack->h.size += n;
	return 0;
}

static int read_all(int fd, void *buf, size_t n) {
	while (n) {
		ssize_t r = read(fd, buf, n);
		if (r <= 0)
			return -EIO;
		buf = (char *)buf + r;
		n -= r;
	}
	return 0;
}

void fw89_font_close(struct fw89_font_job *j) {
	if (!j)
		return;
	if (j->face)
		FT_Done_Face(j->face);
	if (j->library)
		FT_Done_FreeType(j->library);
	free(j->source);
	free(j->pack);
	free(j);
}

static bool has_letters(FT_Face face) {
	for (unsigned i = 0; i < LETTERS; i++) {
		unsigned c = code(0, i);
		if (c != ' ' && c != 0xA0 && FT_Get_Char_Index(face, c))
			return true;
	}
	return false;
}

int fw89_font_open(const char *path, struct fw89_font_job **out) {
	*out = NULL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	struct stat st;
	struct fw89_font_job *j = calloc(1, sizeof(*j));
	int ret = -ENOMEM;
	if (!j)
		goto end;
	ret = -EINVAL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 12)
		goto end;
	ret = -EFBIG;
	if (st.st_size > 4 * 1024 * 1024)
		goto end;
	ret = -ENOMEM;
	j->capacity = sizeof(struct pack);
	j->pack = calloc(1, j->capacity);
	j->source = malloc(st.st_size);
	if (!j->pack || !j->source || FT_Init_FreeType(&j->library))
		goto end;
	ret = read_all(fd, j->source, st.st_size);
	if (ret)
		goto end;
	ret = -EINVAL;
	if (memcmp(j->source, "\0\1\0\0", 4) ||
	        FT_New_Memory_Face(j->library, j->source, st.st_size, 0, &j->face) ||
	        !FT_IS_SCALABLE(j->face) || FT_Select_Charmap(j->face, FT_ENCODING_UNICODE))
		goto end;
	ret = -ENODATA;
	if (!has_letters(j->face))
		goto end;
	j->pack->h.magic = MAGIC;
	j->pack->h.size = j->capacity;
	tx_utf8_copy(j->pack->h.name, FW89_FONT_NAME, fw89_path_file_name(path));
	*out = j;
	ret = 0;
end:
	close(fd);
	if (ret)
		fw89_font_close(j);
	return ret;
}

#define TOTAL (UI_T_DISPLAY * LETTERS + CLOCK_LEN)
int fw89_font_step(struct fw89_font_job *j) {
	for (unsigned n = 0; n < 12 && j->index < TOTAL; n++, j->index++) {
		unsigned t = j->index / LETTERS;
		glyph g = {0};
		int r = render(j, t, code(t, j->index % LETTERS), &g);
		if (r)
			return r;
		j->pack->chars[1 + j->index] = g;
	}
	if (j->index == TOTAL) {
		for (unsigned i = 0; i < TOTAL; i++)
			if (j->pack->chars[1 + i].box_w)
				return 1000;
		return -EINVAL;
	}
	return j->index * 1000 / TOTAL;
}

static uint32_t checksum(struct pack *p) {
	uint32_t sum = 2166136261u;
	for (unsigned i = offsetof(struct header, name); i < p->h.size; i++)
		sum = (sum ^ ((uint8_t *)p)[i]) * 16777619u;
	return sum;
}

static void slot_path(char *path, unsigned slot) {
	snprintf(path, PATH_LEN, FONT_DIR "/%u", slot);
}

static bool valid_header(const struct header *h) {
	return h->magic == MAGIC && h->size >= sizeof(struct pack) && h->size <= LIMIT && h->name[0] &&
	       !h->name[FW89_FONT_NAME - 1];
}

static bool valid_pack(struct pack *p) {
	if (p->h.check != checksum(p))
		return false;
	unsigned size = p->h.size - sizeof(*p);
	for (unsigned i = 0; i < TOTAL; i++) {
		glyph g = p->chars[1 + i];
		unsigned px = (UI_DENSITY_COMPACT ? compact : regular)[i / LETTERS];
		const lv_font_t *base = ui_builtin_font(i / LETTERS);
		if (g.box_w > 2 * px || g.box_h > base->line_height || g.adv_w > 32 * px ||
		        abs(g.ofs_x) > (int)px || g.ofs_y < -base->base_line ||
		        g.ofs_y + g.box_h > base->line_height - base->base_line || g.bitmap_index > size ||
		        (g.box_w * g.box_h * BPP + 7u) / 8 > size - g.bitmap_index)
			return false;
	}
	return true;
}

static struct pack *load(const char *path) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return NULL;
	struct header h;
	struct pack *p = NULL;
	if (!read_all(fd, &h, sizeof(h)) && valid_header(&h)) {
		p = malloc(h.size);
		if (p) {
			p->h = h;
			if (read_all(fd, (uint8_t *)p + sizeof(h), h.size - sizeof(h)) || !valid_pack(p)) {
				free(p);
				p = NULL;
			}
		}
	}
	close(fd);
	return p;
}

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct pack *p = load(path);
	if (!p)
		return false;
	free(p);
	return true;
}

int fw89_font_name(unsigned slot, char name[FW89_FONT_NAME]) {
	if (!slot || slot > FW89_FONT_SLOTS)
		return -EINVAL;
	char path[PATH_LEN];
	slot_path(path, slot);
	int fd = safefile_open(path, complete, NULL);
	if (fd < 0)
		return fd;
	struct header h;
	int r = read_all(fd, &h, sizeof(h));
	close(fd);
	if (r || !valid_header(&h))
		return -EINVAL;
	memcpy(name, h.name, FW89_FONT_NAME);
	return 0;
}

int fw89_font_install(struct fw89_font_job *j) {
	if (j->index != TOTAL)
		return -EINVAL;
	int r = safefile_mkdirs(FONT_DIR);
	if (r)
		return r;
	unsigned slot = 0;
	for (unsigned i = 1; i <= FW89_FONT_SLOTS; i++) {
		char name[FW89_FONT_NAME];
		r = fw89_font_name(i, name);
		if (!r) {
			if (!strcmp(name, j->pack->h.name))
				return -EEXIST;
		} else if (r != -ENOENT && r != -EINVAL)
			return r;
		else if (!slot)
			slot = i;
	}
	if (!slot)
		return -ENOSPC;
	char path[PATH_LEN];
	slot_path(path, slot);
	j->pack->h.check = checksum(j->pack);
	r = safefile_replace(path, j->pack, j->pack->h.size);
	return r ? r : (int)slot;
}

/* Stable LVGL font addresses let existing labels remeasure when the selection changes.
 * Leave the whole original fallback chain (including CJK and emoji) behind each proxy. */
static lv_font_t fonts[STYLES];
static lv_font_fmt_txt_dsc_t data[STYLES];
static struct pack *loaded[FW89_FONT_SLOTS + 1];
static uint8_t selected[FW89_FONT_ROLES];

static int index_of(unsigned t, uint32_t c) {
	if (t == UI_T_DISPLAY) {
		const char *s = c && c < 128 ? strchr(clock_chars, (int)c) : NULL;
		return s ? (int)(s - clock_chars) : -1;
	}
	if (c >= 32 && c < 127)
		return c - 32;
	if (c >= 160 && c < 384)
		return c - 160 + 95;
	if (c >= 0x400 && c < 0x500)
		return c - 0x400 + 319;
	return -1;
}

static bool describe(const lv_font_t *font, lv_font_glyph_dsc_t *d, uint32_t c, uint32_t next) {
	(void)next;
	unsigned t = font - fonts;
	const glyph *chars = data[t].glyph_dsc;
	if (!chars)
		return false;
	int i = index_of(t, c);
	if (i < 0 || !chars[i + 1].adv_w)
		return false;
	const glyph *g = &chars[i + 1];
	d->adv_w = (g->adv_w + 8) >> 4;
	d->box_w = g->box_w;
	d->box_h = g->box_h;
	d->ofs_x = g->ofs_x;
	d->ofs_y = g->ofs_y;
	d->format = BPP;
	d->gid.index = i + 1;
	return true;
}

const lv_font_t *ui_font(enum ui_type t) {
	return (unsigned)t < STYLES && fonts[t].fallback ? &fonts[t] : ui_builtin_font(t);
}

static void discard_unused(void) {
	for (unsigned i = 1; i <= FW89_FONT_SLOTS; i++) {
		if (memchr(selected, i, sizeof(selected)))
			continue;
		free(loaded[i]);
		loaded[i] = NULL;
	}
}

static int apply(uint8_t ids[FW89_FONT_ROLES], bool save) {
	for (unsigned i = 0; i < FW89_FONT_ROLES; i++) {
		unsigned id = ids[i];
		if (id > FW89_FONT_SLOTS)
			return -EINVAL;
		if (id && !loaded[id]) {
			char path[PATH_LEN];
			slot_path(path, id);
			safefile_recover(path, complete, NULL);
			loaded[id] = load(path);
			if (!loaded[id]) {
				if (save) {
					discard_unused();
					return -EINVAL;
				}
				ids[i] = 0;
			}
		}
	}
	if (save) {
		int r = safefile_mkdirs(FONT_DIR);
		if (!r)
			r = safefile_replace(CHOICE, ids, sizeof(selected));
		if (r) {
			discard_unused();
			return r;
		}
	}
	memcpy(selected, ids, sizeof(selected));
	for (unsigned t = 0; t < STYLES; t++) {
		const lv_font_t *base = ui_builtin_font(t);
		struct pack *p = loaded[selected[role_of(t)]];
		fonts[t] = (lv_font_t){.line_height = base->line_height,
		        .base_line = base->base_line,
		        .get_glyph_dsc = describe,
		        .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
		        .fallback = base,
		        .dsc = &data[t],
		        .static_bitmap = 1};
		data[t] = (lv_font_fmt_txt_dsc_t){.glyph_bitmap = p ? p->bits : NULL,
		        .glyph_dsc = p ? p->chars + t * LETTERS : NULL,
		        .bpp = BPP};
	}
	discard_unused();
	if (save) {
		lv_obj_report_style_change(NULL);
		lv_obj_invalidate(lv_screen_active());
		lv_obj_invalidate(lv_layer_top());
	}
	return 0;
}

static bool read_choice(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	uint8_t ids[FW89_FONT_ROLES];
	int r = read_all(fd, ids, sizeof(ids));
	close(fd);
	if (r)
		return false;
	for (unsigned i = 0; i < sizeof(ids); i++)
		if (ids[i] > FW89_FONT_SLOTS)
			return false;
	memcpy(ctx, ids, sizeof(ids));
	return true;
}

void ui_fonts_start(void) {
	uint8_t ids[FW89_FONT_ROLES] = {0};
	safefile_recover(CHOICE, read_choice, ids);
	read_choice(CHOICE, ids);
	apply(ids, false);
}

unsigned fw89_font_selected(enum fw89_font_role role) {
	return (unsigned)role < FW89_FONT_ROLES ? selected[role] : 0;
}

int fw89_font_select(enum fw89_font_role role, unsigned slot) {
	if ((unsigned)role >= FW89_FONT_ROLES || slot > FW89_FONT_SLOTS)
		return -EINVAL;
	uint8_t ids[FW89_FONT_ROLES];
	memcpy(ids, selected, sizeof(ids));
	ids[role] = slot;
	if (role == FW89_FONT_NORMAL)
		ids[FW89_FONT_BOLD] = slot;
	return apply(ids, true);
}

int fw89_font_reset(void) {
	if (!selected[0] && !selected[1] && !selected[2] && access(CHOICE, F_OK))
		return 0;
	return apply((uint8_t[FW89_FONT_ROLES]){0}, true);
}

int fw89_font_remove(unsigned slot) {
	if (!slot || slot > FW89_FONT_SLOTS)
		return -EINVAL;
	uint8_t ids[FW89_FONT_ROLES];
	memcpy(ids, selected, sizeof(ids));
	for (unsigned i = 0; i < sizeof(ids); i++)
		if (ids[i] == slot)
			ids[i] = 0;
	if (memcmp(ids, selected, sizeof(ids))) {
		int r = apply(ids, true);
		if (r)
			return r;
	}
	char path[PATH_LEN];
	slot_path(path, slot);
	return unlink(path) ? -errno : 0;
}

/* Render a few glyphs before committing to a full conversion. */
void fw89_font_preview(struct fw89_font_job *j, uint16_t *pixels, int width, int height,
        uint16_t fg, uint16_t bg) {
	static const uint16_t sample[][16] = {
	        {'A', 'a', ' ', 'B', 'b', ' ', 'C', 'c', ' ', 'X', 'y', 'z'},
	        {0x410, 0x430, ' ', 0x411, 0x431, ' ', 0x412, 0x432, ' ', 0x416, 0x436, ' ', 0x42f,
	                0x44f},
	        {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'}, {'1', '2', ':', '3', '4'}};
	static const unsigned styles[] = {UI_T_BODY, UI_T_BODY_STRONG, UI_T_HEADLINE, UI_T_DISPLAY};
	enum {
		ROWS = sizeof(styles) / sizeof(styles[0])
	};
	for (int i = 0; i < width * height; i++)
		pixels[i] = bg;
	int space = height;
	for (unsigned row = 0; row < ROWS; row++)
		space -= ui_builtin_font(styles[row])->line_height;
	int gap = space > 0 ? space / (ROWS + 1) : 0;
	int top = gap;
	for (unsigned row = 0; row < ROWS; row++) {
		unsigned t = styles[row];
		const lv_font_t *base = ui_builtin_font(t);
		unsigned old = j->pack->h.size, n = 0;
		glyph line[16] = {0};
		int length = 0;
		while (sample[row][n] && !render(j, t, sample[row][n], &line[n])) {
			length += (line[n].adv_w + 8) / 16;
			n++;
		}
		int pen = length < width ? (width - length) / 2 : 0;
		for (unsigned i = 0; i < n; i++) {
			glyph g = line[i];
			const uint8_t *p = j->pack->bits + g.bitmap_index;
			unsigned bit = 0;
			for (int y = 0; y < g.box_h; y++)
				for (int x = 0; x < g.box_w; x++, bit += BPP) {
					int dx = pen + g.ofs_x + x,
					    dy = top + base->line_height - base->base_line - g.ofs_y - g.box_h + y;
					if (dx < 0 || dx >= width || dy < 0 || dy >= height)
						continue;
					unsigned mask = (1 << BPP) - 1;
					unsigned v = ((p[bit / 8] >> (8 - BPP - bit % 8)) & mask) * 255 / mask;
					pixels[dy * width + dx] = lv_color_16_16_mix(fg, bg, v);
				}
			pen += (g.adv_w + 8) / 16;
		}
		j->pack->h.size = old;
		top += base->line_height + gap;
	}
}
