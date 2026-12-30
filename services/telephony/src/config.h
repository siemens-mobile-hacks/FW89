/* SPDX-License-Identifier: MIT */
/* The stack's configuration file: never started on half a file. */
#ifndef FW89_TELEPHONY_CONFIG_H
#define FW89_TELEPHONY_CONFIG_H

#include <stddef.h>

enum {
	TELEPHONY_CONFIG_KEPT = 0,    /* the file that was there, or its finished replacement */
	TELEPHONY_CONFIG_WRITTEN = 1, /* the default, over nothing or over a cut first write */
};

/* path before the app reads it: recovered after a power cut (safefile_recover()), or written
 * from text, the default configuration. TELEPHONY_CONFIG_* or a negative errno. */
int telephony_config_prepare(const char *path, const char *text, size_t len);

/* The configuration's line from becomes to: 0, -ENOENT without it. Both start and end with a newline. */
int telephony_config_line(const char *path, const char *from, const char *to);

#endif
