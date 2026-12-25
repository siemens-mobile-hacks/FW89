/* SPDX-License-Identifier: MIT */
/*
 * A page's encoding (charset.c): what the server or the page says it is, else what its bytes look
 * like, and the page in UTF-8.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define CHARSET_NAME_MAX 24

/* The malloc'd body (len bytes, NUL-terminated) in UTF-8: itself, or a new one in its place, which
   is freed. content_type is the header's value, html whether a <meta> of the page may name the
   encoding. NULL without memory, or, with the encoding's name in unknown, for a page with letters
   in an encoding FW89 doesn't have; the body is the caller's still. */
char *charset_utf8(char *body, size_t *len, const char *content_type, bool html,
        char unknown[CHARSET_NAME_MAX]);
