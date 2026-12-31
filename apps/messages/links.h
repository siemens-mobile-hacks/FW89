/* SPDX-License-Identifier: MIT */
/* The addresses and phone numbers in a message's text, for "Links and numbers". */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define LINKS_MAX    24
#define LINKS_DIGITS 20
/* Room for all of a text of n bytes: each has at most its terminator more. */
#define LINKS_SIZE(n) ((n) + LINKS_MAX)

/* Copies them as they are written into buf and points items at them. Returns how many. */
unsigned links_find(const char *text, char *buf, size_t size, const char *items[LINKS_MAX]);
/* An address, not a number. */
bool links_is_url(const char *item);
/* A number without what only parts its digits. */
void links_dialled(const char *item, char number[LINKS_DIGITS + 2]);
