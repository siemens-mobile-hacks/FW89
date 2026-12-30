/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* "3.0 GB", "512 KB" (the mockup's size()); "3.0 GB free" */
void ui_size_text(char *buf, size_t len, uint64_t bytes);
void ui_free_text(char *buf, size_t len, uint64_t bytes);
