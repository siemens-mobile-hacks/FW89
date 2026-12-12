/* SPDX-License-Identifier: MIT */
/*
 * Jazelle DBX probe (doc/java.md "Jazelle", doc/hw/stock-java.md): reads the Jazelle registers
 * and runs a few bytecodes through BXJ with the stock VM's register conventions (r5 the handler
 * table, r6 an upward Java stack, r7 the locals, r8 a constant pool, lr the bytecodes). Every
 * way out comes back to the caller: BXJ that branches to its ARM fallback (no Jazelle, or JE
 * clear), any software handler, the special handlers at table + 0x400. A configuration-invalid
 * call is answered with the stock's sequence (JMCR, c3 = 0x1200, c0 = 0) and BXJ again, at
 * most HAL_JAZELLE_CONFIG_MAX times. The emulator has no Jazelle (doc/emu-gaps/
 * 2026-12-11-no-jazelle.md): there BXJ is BX and the probe ends at the fallback.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct hal_jazelle_regs {
	uint32_t jidr;  /* c0: the implementation's id; 0 in the emulator */
	uint32_t joscr; /* c1 */
	uint32_t jmcr;  /* c2 */
};

void hal_jazelle_regs(struct hal_jazelle_regs *out);

enum hal_jazelle_exit {
	HAL_JAZELLE_FALLBACK, /* BXJ branched to its ARM fallback: no Jazelle state */
	HAL_JAZELLE_HANDLER,  /* the software handler of the bytecode at lr */
	HAL_JAZELLE_SPECIAL,  /* + n: the special handler at table + 0x400 + 4n */
	HAL_JAZELLE_CONFIG_FALLBACK = HAL_JAZELLE_SPECIAL + 8, /* BXJ again after a configuration
	                                                         call fell back */
};

#define HAL_JAZELLE_CONFIG_MAX  3
#define HAL_JAZELLE_MEM_BYTES   2048 /* the memory hal_jazelle_run() works in */
#define HAL_JAZELLE_MEM_ALIGN   1024 /* the handler table's alignment */
#define HAL_JAZELLE_CODE_MAX    320
#define HAL_JAZELLE_LOCALS      16
#define HAL_JAZELLE_STACK_SHOWN 16

struct hal_jazelle_result {
	struct hal_jazelle_regs before;
	uint32_t jmcr_written; /* JMCR while BXJ ran */
	uint32_t jmcr_after;   /* read back before it is restored */
	int exit;              /* enum hal_jazelle_exit */
	uint32_t regs[9];      /* r0-r8 as the exit found them */
	uint32_t lr, cpsr;
	unsigned config_calls;
	uint32_t code;        /* address of the bytecodes, for offsets from lr */
	uint32_t stack;       /* the stack's base: r6 starts here */
	unsigned stack_words; /* words between the base and the exit's r6, if r6 is sane */
	uint32_t stack_top[HAL_JAZELLE_STACK_SHOWN]; /* the first of them */
};

/* Runs len bytes of bytecode (at most HAL_JAZELLE_CODE_MAX) with JMCR = jmcr and the given
   locals (HAL_JAZELLE_LOCALS) in mem (HAL_JAZELLE_MEM_BYTES, HAL_JAZELLE_MEM_ALIGN-aligned),
   interrupts masked, and restores JMCR afterwards. The code must end in a bytecode the hardware
   hands to software (0xFE, impdep1, is never executed in hardware). Returns 0, or -1 for bad
   arguments. Privileged modes only. */
int hal_jazelle_run(void *mem, const uint8_t *code, size_t len, const int32_t *locals,
        uint32_t jmcr, struct hal_jazelle_result *out);
