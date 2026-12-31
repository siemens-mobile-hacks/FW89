/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


#define FW89_USSD_CODE 33
#define FW89_USSD_TEXT 549

#define FW89_STRUCT_V_USSD 1
struct fw89_ussd {
	int status; /* -EINPROGRESS, 0 for a response or a negative errno */
	bool more; /* the network expects an answer */
	char text[FW89_USSD_TEXT]; /* UTF-8 */
};

/* One session at a time. The last response remains readable until the next send. FW89 itself shows
   the sessions that the network opens, and lets the user answer. */
int fw89_ussd_start(const char *code, uint32_t *id);
int fw89_ussd_get_result(uint32_t id, struct fw89_ussd *out);
/* Letters, digits and signs of the GSM alphabet, 182 at most (a few count twice): -EILSEQ for
   another character, -E2BIG. Before SDK 0.79 digits, "*" and "#", 32 at most. */
int fw89_ussd_reply(uint32_t id, const char *text);
int fw89_ussd_cancel(uint32_t id);

#ifdef __cplusplus
}
#endif
