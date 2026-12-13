/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stdbool.h>
int archive_process(const char *path, const char *dest, int index,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx);
int archive_pack(const char *path, bool (*cancel)(void *), void *ctx);
