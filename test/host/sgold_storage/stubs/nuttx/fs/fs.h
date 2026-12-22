/* SPDX-License-Identifier: MIT */
#pragma once

#include <sys/types.h>

struct mtd_dev_s;
int register_mtddriver(const char *path, struct mtd_dev_s *mtd, mode_t mode, void *priv);
int nx_mount(const char *source, const char *target, const char *type, unsigned long flags,
             const void *data);
int nx_umount2(const char *target, unsigned int flags);
