/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void screenshot_prepare(lv_obj_t *screen);
void screenshot_discard(void);
void screenshot_save(void);
bool screenshot_tick(void);
