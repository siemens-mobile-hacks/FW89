/* SPDX-License-Identifier: MIT */
/* The lists of calls (doc/ui/README.md, "Call lists"), newest first, for the UI thread. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <fw89/bus.h>

enum calls_list {
	CALLS_DIALLED,
	CALLS_MISSED,
	CALLS_RECEIVED, /* answered or rejected */
	CALLS_LISTS,
};

#define CALLS_MAX 20

struct calls_entry {
	char number[FW89_PHONE_NUMBER_MAX + 1]; /* "": withheld */
	uint8_t times;                    /* calls of this number since it came into the list, up to 255 */
	uint8_t spare[2];
	uint32_t when;    /* the last one's start, Unix time */
	uint32_t seconds; /* the last one's length; 0: never connected */
};

/* The entries, at most CALLS_MAX, or a negative errno. */
int calls_read(enum calls_list list, struct calls_entry e[CALLS_MAX]);
/* Puts the call at the top; an earlier one of the same number goes. 0 or a negative errno. */
int calls_add(enum calls_list list, const char *number, uint32_t when, uint32_t seconds);
/* Removes entry i, all of them with i negative. */
int calls_delete(enum calls_list list, int i);
