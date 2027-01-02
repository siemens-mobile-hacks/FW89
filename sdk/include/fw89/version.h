/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_SDK_VERSION_MAJOR 1
#define FW89_SDK_VERSION_MINOR 4
#define FW89_SDK_VERSION       ((FW89_SDK_VERSION_MAJOR * 65536u) + FW89_SDK_VERSION_MINOR)
#define FW89_SDK_MAJOR(v)      ((uint32_t)(v) >> 16)
#define FW89_SDK_MINOR(v)      ((uint32_t)(v) & 0xffffu)

/* Returns the firmware SDK version packed as 16-bit major and minor components. Decode with
 * FW89_SDK_MAJOR and FW89_SDK_MINOR. Build-time version is FW89_SDK_VERSION. */
uint32_t fw89_sdk_version(void);

#ifdef __cplusplus
}
#endif
