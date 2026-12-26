/* SPDX-License-Identifier: MIT */
/*
 * A MIDlet suite's own icon for Apps (doc/java.md, "The programs on the phone"), decoded on a thread of
 * the app's: only for the rows on screen, kept in RAM for as long as the app runs.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/fw89.h>

struct icons;

/* The cache; box is the side of the square the icons fit in, bg 0xRRGGBB under transparency. */
struct icons *icons_new(fw89_app *app, unsigned box, uint32_t bg);
/* Stops the thread (waits for the icon it decodes) and frees every icon. */
void icons_free(struct icons *c);
/* The list screen the thread's results refresh, or NULL. */
void icons_set_screen(struct icons *c, fw89_screen *s);

/* The icon of the jar at path (stamp: java_jar's, another one is another icon): fills row->image
   when it is decoded, else asks the thread for it and leaves the row as it is. UI thread. */
void icons_row(struct icons *c, const char *path, uint32_t stamp, struct fw89_row *row);
/* Icons that failed are tried again: the card is back. */
void icons_again(struct icons *c);

/* Waits up to ms for the thread to decode every icon asked for, and shows them (tests). */
bool icons_wait(struct icons *c, unsigned ms);
/* Icons are decoded, or decoded and not shown yet. */
bool icons_busy(const struct icons *c);

/* What the thread does for one jar: the icon's name from the .jad or the manifest, its file read
   from the jar and decoded into at most box x box. 0 or a negative errno. Any thread. */
int jar_icon(const char *path, const char *jad, unsigned box, uint32_t bg, uint16_t **px,
        uint16_t *w, uint16_t *h);

struct jar_info {
	char name[96], vendor[96], version[24]; /* "" for none */
};

/* What the .jad says of a suite, else its manifest. Any thread. */
void jar_info(const char *path, const char *jad, struct jar_info *out);
