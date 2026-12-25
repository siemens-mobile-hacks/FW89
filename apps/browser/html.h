/* SPDX-License-Identifier: MIT */
/*
 * HTML to plain text (html.c): tags dropped, script, style and comments left out, the common
 * entities decoded, whitespace collapsed, block elements keeping their line breaks, links
 * numbered in the text and listed at the end.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <fw89/system/url.h>

#define HTML_LINKS_MAX 32

struct html_link {
	char url[URL_MAX + 1];
};

struct html_links {
	struct html_link link[HTML_LINKS_MAX];
	unsigned count;
};

/* Converts len bytes of a document (UTF-8; other encodings pass through as they are) to a
 * NUL-terminated text. Links are resolved against base; they get their numbers in the text and,
 * when links_title is given, a list at the end, followed by tail (a note of the caller's, or
 * NULL). Returns the text, malloc'd, and fills links (optional); NULL without memory. */
char *html_to_text(const char *html, size_t len, const struct url *base, struct html_links *links,
        const char *links_title, const char *tail);
