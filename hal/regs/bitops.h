/* SPDX-License-Identifier: MIT */
/*
 * The bsp's peripheral register headers (lib/gen/peripheral/...) include <bitops.h> for BIT and
 * GENMASK; with hal/regs first on the include path they find this file, which takes the macros
 * from the register shim instead of the bsp's runtime library.
 */
#pragma once

#include <pmb887x.h>
