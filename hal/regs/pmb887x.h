/* SPDX-License-Identifier: MIT */
/*
 * Register shim: the only way into the bsp's generated PMB8876 register header
 * (third_party/bsp/lib/gen/pmb8876_regs.h, doc/architecture.md section 2). Only hal/ and the
 * NuttX chip port include it.
 *
 * Include paths: -Ihal/regs before -Ithird_party/bsp/lib/gen, and never -Ithird_party/bsp/lib.
 * The generated header includes <pmb887x.h> itself; with these paths that include finds this
 * file again (skipped by #pragma once) instead of the bsp's own runtime library header. This
 * file provides the helper macros the generated header uses. The bsp's gen/ also has a board.h:
 * boardgen's output directory must come before it.
 *
 * Only the SGOLD-specific startup translation unit selects the PMB8875 header.
 */
#pragma once

#include <stdint.h>

#define BIT(n)        (1U << (n))
#define GENMASK(h, l) ((~0U << (l)) & (~0U >> (31 - (h))))
#define MMIO32(addr)  (*(volatile uint32_t *)(addr))

#ifdef FW89_REGS_PMB8875
#include <pmb8875_regs.h>
#else
#include <pmb8876_regs.h>
#endif
