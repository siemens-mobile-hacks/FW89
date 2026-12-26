/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>

#include <bus/bus.h>

struct telephony_access;

/* Before the stack starts, with its configuration. */
void telephony_network_start(const char *config);
/* The status thread's turn: the bus event of a change, and the mode of the next start. */
void telephony_network_publish(struct bus *bus);

/* telephony.c, the settings: 1 with an access point of the user's, else 0; a NULL one removes it. */
int telephony_access_kept(struct telephony_access *out);
int telephony_access_keep(const struct telephony_access *a);
/* Whether requests make sense: GSM is on and the stack runs (status.c). */
bool telephony_status_up(void);
/* The configuration's line from becomes to: 0, -ENOENT without it. Both start and end with a newline. */
int telephony_config_line(const char *path, const char *from, const char *to);
