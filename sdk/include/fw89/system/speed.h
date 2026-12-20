/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/bus.h>

int speed_read(unsigned key, char number[FW89_NUMBER_MAX + 1]);
int speed_write(unsigned key, const char *number);
