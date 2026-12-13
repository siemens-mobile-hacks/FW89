/* SPDX-License-Identifier: MIT */
/*
 * Interrupt numbers of the PMB887x chip: NuttX's IRQ number is the VIC source number, as in the
 * bsp's VIC_*_IRQ macros. Source 0 does not exist; the VIC reports 0 for "none".
 */
#ifndef __ARCH_PMB887X_INCLUDE_IRQ_H
#define __ARCH_PMB887X_INCLUDE_IRQ_H

/* VIC_IRQ_COUNT of the PMB8876 (third_party/bsp/lib/gen/pmb8876_regs.h). */
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#define NR_IRQS 128
#else
#define NR_IRQS 170
#endif

#endif
