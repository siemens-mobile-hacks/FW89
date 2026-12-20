/* SPDX-License-Identifier: MIT */
/* Single worker, one active FatFs mount. Long names in FW89's UTF-8. */
#pragma once
#include <ffconf.h>
#undef FF_USE_MKFS
#define FF_USE_MKFS 1
#undef FF_USE_EXPAND
#define FF_USE_EXPAND 1
#undef FF_USE_LABEL
#define FF_USE_LABEL 1
#undef FF_CODE_PAGE
#define FF_CODE_PAGE 437
#undef FF_USE_LFN
#define FF_USE_LFN 1
#undef FF_LFN_BUF
#define FF_LFN_BUF (3 * FF_MAX_LFN)
#undef FF_LFN_UNICODE
#define FF_LFN_UNICODE 2
#undef FF_FS_NORTC
#define FF_FS_NORTC 1
