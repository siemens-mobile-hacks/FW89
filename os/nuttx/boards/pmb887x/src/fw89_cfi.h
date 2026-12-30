/* SPDX-License-Identifier: MIT */
#pragma once

#include <errno.h>
#include <hal/cfi.h>

static inline int fw89_cfi_errno(int err) {
	switch (err) {
		case 0:
			return 0;
		case HAL_CFI_ERR_PARAM:
			return -EINVAL;
		case HAL_CFI_ERR_LOCKED:
		case HAL_CFI_ERR_REFUSED:
			return -EACCES;
		case HAL_CFI_ERR_TIMEOUT:
			return -ETIMEDOUT;
		case HAL_CFI_ERR_BUSY:
			return -EBUSY;
		default:
			return -EIO;
	}
}
