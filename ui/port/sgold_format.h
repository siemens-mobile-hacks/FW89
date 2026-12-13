/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

bool ui_format_setup(void);
bool ui_format_pending(void);
void ui_format_run(int fd, int wdt);
