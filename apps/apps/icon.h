/* SPDX-License-Identifier: MIT */
/*
 * A MIDlet suite's own icon for Apps (doc/java.md, "The icons are kept"), only for the rows on
 * screen: from the file of them at once, else decoded on a thread of the app's. In RAM for as long
 * as the app runs.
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
   when it is there or kept, else asks the thread for it and leaves the row as it is. UI thread. */
void icons_row(struct icons *c, const char *path, uint32_t stamp, struct fw89_row *row);
/* Icons that failed are tried again: the card is back. */
void icons_again(struct icons *c);

/* Waits up to ms for the thread to decode every icon asked for, and shows them (tests). */
bool icons_wait(struct icons *c, unsigned ms);
/* Icons are decoded, or decoded and not shown yet. */
bool icons_busy(const struct icons *c);
