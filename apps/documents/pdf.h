/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>

struct pdf;
struct pdf *pdf_open(const char *path);
unsigned pdf_pages(const struct pdf *pdf);
/* Reflowed UTF-8, owned by the caller. */
char *pdf_text(const struct pdf *pdf, unsigned page);
void pdf_close(struct pdf *pdf);
/* Single JPEG scan, borrowed until pdf_close. */
const void *pdf_scan(const struct pdf *pdf, unsigned page, size_t *length);
