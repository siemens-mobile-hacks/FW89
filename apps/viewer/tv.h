/* SPDX-License-Identifier: MIT */
/*
 * The viewer's logic without the UI (doc/ui/README.md, "Viewer"; D79): whether a file is text
 * and in which encoding, its characters, a window of the file read as it is needed, lines
 * wrapped to a width, and hex rows. POSIX only, so the host tests run it as it is.
 *
 * Wrapping never needs the whole file: a line starts after a line end (LF, CR LF, a lone CR,
 * FF), at a wrap, or at an active anchor. Anchors are the first character boundary at or after
 * each multiple of TV_BLOCK bytes; one is active when the TV_BLOCK bytes before it hold no line
 * end, and no line runs past an active anchor. So every line start can be found from at most
 * 2 * TV_BLOCK bytes before it, going back as well as forward, and only text with no line end
 * for TV_BLOCK bytes is cut where it isn't wrapped.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TV_SAMPLE 4096u /* bytes the detection reads */
#define TV_BLOCK  2048u /* anchors */
#define TV_WIN    8192u /* the file window */
#define TV_LINE   512u  /* bytes of UTF-8 in a line at most */

enum tv_enc {
	TV_UTF8,
	TV_CP1251,
	TV_UTF16LE,
	TV_UTF16BE,
};

struct tv_detect {
	bool text;
	uint8_t enc; /* enum tv_enc; TV_UTF8 when not text */
	uint8_t bom; /* bytes of the byte order mark, 0 if none */
};

/* Decides from the first n bytes of a file whether it is text. cut: the file goes on past them
   (a UTF-8 sequence cut at the end is then not an error). */
void tv_detect(const uint8_t *p, size_t n, bool cut, struct tv_detect *out);

/* The BOM of enc at the start of p (n bytes), or 0. */
unsigned tv_bom(enum tv_enc enc, const uint8_t *p, size_t n);

/* One character of enc from p[0..n), n >= 1: its code point in *cp and the bytes it takes. An
   ill-formed one is '?' and takes at least one byte (two in UTF-16); a sequence cut by n is
   ill-formed. */
unsigned tv_decode(enum tv_enc enc, const uint8_t *p, size_t n, uint32_t *cp);

/* A window of the file (TV_WIN bytes of heap). */
struct tv_win {
	int fd;
	uint64_t size;
	uint64_t base; /* the file offset of buf[0] */
	size_t len;    /* bytes in buf */
	uint8_t *buf;
	int err; /* of the last read, a negative errno; 0 */
};

int tv_win_open(struct tv_win *w, int fd, uint64_t size);
void tv_win_close(struct tv_win *w);
/* Bytes at off: a pointer and how many follow it in the window (at least min(want, size - off),
   want <= 3 * TV_WIN / 4), or NULL past the end or on a read error (w->err). */
const uint8_t *tv_win_at(struct tv_win *w, uint64_t off, size_t want, size_t *got);

/* Text laid out in lines. */
struct tv_text {
	struct tv_win *win;
	uint8_t enc;    /* enum tv_enc */
	uint64_t start; /* after the BOM */
	int width;      /* pixels a line may take */
	int tab;        /* pixels between tab stops */
	/* Lines not wrapped: tv_line() goes to the line's end and gives the characters that lie whole
	   between skip and skip + width, and sets line_w to the whole line's pixels. Lines longer
	   than TV_BLOCK bytes still go on in the next one. */
	bool nowrap;
	int skip, line_w;
	/* Pixels of one character, as UTF-8 (len bytes). */
	int (*measure)(void *ctx, const char *utf8, size_t len);
	void *ctx;
	uint32_t cache[256]; /* code point << 8 | width; measured once */
	uint64_t active_at;  /* the anchor whether it is active was last found for */
	bool active;
};

void tv_text_init(struct tv_text *t, struct tv_win *w, enum tv_enc enc, int width,
        int (*measure)(void *ctx, const char *utf8, size_t len), void *ctx);
/* Lays out the line that starts at off: its text as UTF-8 into out (TV_LINE bytes, may be NULL),
   and returns where the next one starts (the file's size after the last line). */
uint64_t tv_line(struct tv_text *t, uint64_t off, char *out);
/* The start of the line n lines before the one starting at off (the first line if there are
   fewer). */
uint64_t tv_back(struct tv_text *t, uint64_t off, unsigned n);
/* The start of the line that holds the byte at off. */
uint64_t tv_line_of(struct tv_text *t, uint64_t off);

/* Hex rows: "0001F0" (digits), " 48 65 6c 6c", " Hell". */
struct tv_hex {
	unsigned digits; /* of the offset */
	unsigned bytes;  /* per row */
};

/* The layout for a file of size bytes that fits cols cells: the most bytes per row of 16, 8, 4,
   2, 1 (at least 1). */
void tv_hex_layout(struct tv_hex *h, uint64_t size, unsigned cols);
/* The cells a row takes. */
unsigned tv_hex_cells(const struct tv_hex *h);
/* The three parts of the row at off from n bytes (n <= bytes); buffers of 17, 3 * 16 + 1 and
   16 + 2 bytes. */
void tv_hex_row(const struct tv_hex *h, uint64_t off, const uint8_t *p, size_t n, char *offs,
        char *hex, char *chars);

/* Up to four bytes, zero when the character cannot be represented. */
size_t tv_encode(enum tv_enc enc,uint32_t cp,uint8_t *out);
