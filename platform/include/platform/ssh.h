/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

int platform_ssh_start(const char *ip, const char *password);
void platform_ssh_stop(void);
bool platform_ssh_running(void);
