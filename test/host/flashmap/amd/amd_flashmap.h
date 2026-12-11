// SPDX-License-Identifier: MIT
/* platform/flashmap reads the CPU's flash window through this: the model's array data. */
#pragma once

#include "amd_chip.h"

#define FLASHMAP_PTR(a) ((const void *)amd_mem(a))
