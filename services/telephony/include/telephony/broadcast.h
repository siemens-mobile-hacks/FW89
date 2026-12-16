/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

#define TELEPHONY_BROADCAST_TOPICS 8
struct telephony_broadcast {
	uint16_t id, serial;
	uint8_t dcs, page, pages;
	char text[281]; /* At most 93 three-byte UTF-8 characters per page. */
};

/* Replace the session topic list. Zero topics disables reception. */
int telephony_broadcast_subscribe(const uint16_t *topics, unsigned count);
/* Return the topic count or -ENOSPC when the caller's array is too small. */
int telephony_broadcast_topics(uint16_t *topics, unsigned capacity);
/* Page numbers start at 1. -ENOENT until a complete message is available. */
int telephony_broadcast_read(unsigned page, struct telephony_broadcast *out);
