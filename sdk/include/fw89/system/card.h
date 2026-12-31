/* SPDX-License-Identifier: MIT */
/*
 * A new file system for the memory card, for FW89's own Settings. Not part of the SDK's table of
 * exports, like the other headers here.
 */
#pragma once

#include <stdbool.h>

struct fw89_card_format {
	bool busy;
	unsigned percent;
	int error; /* of the last one, once it isn't busy: 0 or a negative errno */
};

/*
 * Begins to format the card, which goes on by itself: the card is gone until then (FW89_EVENT_CARD).
 * Everything on it is lost. 0, -ENODEV without a card, -EBUSY while a PC or the firmware needs it
 * or a format runs, -EROFS for a write-protected one.
 */
int fw89_card_format(void);
void fw89_card_format_get(struct fw89_card_format *out);
