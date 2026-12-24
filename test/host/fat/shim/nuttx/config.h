/* SPDX-License-Identifier: MIT */
/* What NuttX's fs/fat needs to build on the host, configured as FW89's boards are. */
#pragma once
#define _GNU_SOURCE
#define CONFIG_FS_FAT                   1
#define CONFIG_FAT_LCNAMES              1
#define CONFIG_FAT_LFN                  1
#define CONFIG_FAT_MAXFNAME             255
#define CONFIG_NAME_MAX                 255
#define CONFIG_FAT_LFN_UTF8             1
#define CONFIG_FAT_LFN_ALIAS_TRAILCHARS 0
#define CONFIG_FS_FATTIME               1
#define CONFIG_FAT_DMAMEMORY            1
#define CONFIG_FAT_DIRECT_RETRY         1

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* The phones' off_t: CONFIG_FS_LARGEFILE is off. After the host's headers. */
#define off_t   int32_t
#define PRIdOFF "d"

#define FAR
#define OK                0
#define ERROR             -1
#define MSDOS_SUPER_MAGIC 0x4d44
#define DTYPE_FILE        1
#define DTYPE_DIRECTORY   2
#define fwarn(...)        ((void)0)
#define ferr(...)         ((void)0)
#define finfo(...)        ((void)0)
#define DEBUGASSERT(x)                                                          \
	do {                                                                        \
		if (!(x)) {                                                             \
			fprintf(stderr, "DEBUGASSERT %s:%d: %s\n", __FILE__, __LINE__, #x); \
			abort();                                                            \
		}                                                                       \
	} while (0)
