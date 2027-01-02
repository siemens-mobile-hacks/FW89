/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

struct bus;
bool ui_format_setup(void);
bool ui_format_pending(void);
void ui_format_run(int fd, int wdt, struct bus *bus);

/* D125: once a boot when the UI is up, or when Settings asks (ui_cut_prompt()), the drives whose
 * last format was cut, one question each: Format or Not now. At start also that /data couldn't be
 * opened. */
void ui_cut_prompt(void);
/* The first start with a blank drive: formats it, without a question, before anything reads /data.
 * Nothing when it has a file system. */
void ui_format_first(int fd, struct bus *bus);
bool ui_cut_due(void);
void ui_cut_run(int fd, int wdt, struct bus *bus);
