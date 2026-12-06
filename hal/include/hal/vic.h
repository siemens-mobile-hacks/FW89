/* SPDX-License-Identifier: MIT */
/*
 * The VIC (doc/hw/interrupts.md facts 7-9) for an OS layer without a chip port of its own: os/bare
 * builds hal/os.h's interrupt calls on it. Drivers use hal/os.h, never this header.
 */
#pragma once

/* VIC source numbers run from 1 to HAL_VIC_SOURCES - 1; 0 means "none". */
#define HAL_VIC_SOURCES 170

/* Every source masked and routed to IRQ, the priority masks cleared, open frames closed. */
void hal_vic_init(void);
/* prio 1..15 lets the source through at that priority, 0 masks it. */
void hal_vic_set_prio(int irq, int prio);
/*
 * Start of IRQ processing: the highest-priority pending source, or 0. A source other than 0
 * opens a priority frame that hal_vic_irq_done() closes.
 */
int hal_vic_irq_claim(void);
void hal_vic_irq_done(void);
