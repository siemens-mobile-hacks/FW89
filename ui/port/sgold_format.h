/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

struct bus;
bool ui_format_setup(void);
bool ui_format_pending(void);
/* After the UI's start: says so when /data is the S66's old disk (no apps area until Erase
 * drives). */
void ui_format_notice(void);
void ui_format_run(int fd, int wdt, struct bus *bus);
