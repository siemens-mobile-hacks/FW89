/* SPDX-License-Identifier: MIT */
/*
 * Host stand-in for hal/regs/pmb887x.h: the bsp's generated register macros on a register file
 * the test owns (fake_mmio32() in the test), so hal/ sources that touch a few registers build on
 * the host.
 */
#pragma once

#include <stdint.h>

#define BIT(n)        (1U << (n))
#define GENMASK(h, l) ((~0U << (l)) & (~0U >> (31 - (h))))
#define MMIO32(addr)  (*fake_mmio32((uint32_t)(addr)))

volatile uint32_t *fake_mmio32(uint32_t addr);

#ifdef FW89_REGS_PMB8875
#include <pmb8875_regs.h>
#else
#include <pmb8876_regs.h>
#endif
