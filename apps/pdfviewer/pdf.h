/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <fw89/picture.h>
#include "pdfdraw.h"

struct pdf;
struct pdf *pdf_open(const char *path);
unsigned pdf_pages(const struct pdf *pdf);
/* Caller frees both results independently. Either may be unavailable. */
char *pdf_read_page(const struct pdf *pdf, unsigned page, const struct fw89_picture_options *box,
        struct bitmap **out);
void pdf_close(struct pdf *pdf);
/* Single JPEG scan, borrowed until pdf_close. */
const void *pdf_scan(const struct pdf *pdf, unsigned page, size_t *length);
