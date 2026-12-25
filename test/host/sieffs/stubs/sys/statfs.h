/* SPDX-License-Identifier: MIT */
/* NuttX's: the C library's names the parts of f_fsid otherwise. */
#pragma once

#include <stdint.h>
#include <sys/types.h>

struct statfs {
	uint32_t f_type;
	size_t f_namelen, f_bsize;
	uint64_t f_blocks, f_bfree, f_bavail, f_files, f_ffree;
	struct {
		int val[2];
	} f_fsid;
};
