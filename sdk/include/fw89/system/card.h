/* SPDX-License-Identifier: MIT */
/*
 * The memory card for FW89's own apps: why it can't be used, and a new file system for it. Not part
 * of the SDK's table of exports, like the other headers here.
 */
#pragma once

#include <stdbool.h>

/* NULL while the card is mounted. Else why not, as the user reads it: no card, one that can't be read,
   or shared with a PC. NAMED: in a row that is called "Memory card" already. In *HINT, unless HINT is
   NULL, what to do about it. */
const char *fw89_card_missing(bool named, const char **hint);
/* Says so to a user who asked for something on the card. */
void fw89_card_missing_show(void);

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
