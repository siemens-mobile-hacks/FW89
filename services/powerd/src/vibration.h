/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

void vibration_init(void);
int vibration_request(unsigned sender, int strength, int ms, bool available);
uint32_t vibration_wait(void);
void vibration_shutdown(void);
