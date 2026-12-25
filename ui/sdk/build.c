/* SPDX-License-Identifier: MIT */
#include "ui/build.h"

#include "fw89_build.h"

#define FIRST_BLOCK __attribute__((section(".fw89.build")))

const char ui_build_commit[] FIRST_BLOCK = FW89_BUILD_COMMIT;
const char ui_build_date[] FIRST_BLOCK = FW89_BUILD_DATE;
