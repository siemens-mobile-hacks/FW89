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

#include <stdbool.h>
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
#define HAL_JAZELLE_MEM_BYTES   4096 /* the memory hal_jazelle_run() works in */
#define HAL_JAZELLE_MEM_ALIGN   1024 /* the handler table's alignment */
#define HAL_JAZELLE_CODE_MAX    320
#define HAL_JAZELLE_LOCALS      16
#define HAL_JAZELLE_STACK_SHOWN 24
#define HAL_JAZELLE_STACK_IN    16 /* words on the stack before the code runs */
#define HAL_JAZELLE_ARRAY_MAX   8
/* A local or stack word with this value is the test array's address. */
#define HAL_JAZELLE_ARRAY_REF   0xA77A7000u

/* A run of hal_jazelle_run_setup(). */
struct hal_jazelle_setup {
	const uint8_t *code;
	size_t len;
	int32_t locals[HAL_JAZELLE_LOCALS];
	uint32_t stack[HAL_JAZELLE_STACK_IN]; /* the stack before the run, bottom first */
	unsigned stack_words;
	/* The test array in memory: a class word 0, the length (array_len), the elements: the
	   stock's layout (c3 = 0x1200), which is phoneME's. */
	int32_t array[HAL_JAZELLE_ARRAY_MAX];
	unsigned array_len;
	bool r4_given; /* r4 is r4, not locals[0] (Jazelle's copy of local 0) */
	uint32_t r4;
	bool interrupts; /* interrupts stay enabled while BXJ runs */
	bool invalidate; /* JOSCR = 0 first: the run begins with a configuration call */
	uint32_t jmcr;
};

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
	uint32_t joscr_after;
	uint32_t array; /* the test array's address */
	int32_t locals[HAL_JAZELLE_LOCALS]; /* in memory after the run */
	int32_t array_after[HAL_JAZELLE_ARRAY_MAX];
};

/* Runs len bytes of bytecode (at most HAL_JAZELLE_CODE_MAX) with JMCR = jmcr and the given
   locals (HAL_JAZELLE_LOCALS) in mem (HAL_JAZELLE_MEM_BYTES, HAL_JAZELLE_MEM_ALIGN-aligned),
   interrupts masked, and restores JMCR afterwards. The code must end in a bytecode the hardware
   hands to software (0xFE, impdep1, is never executed in hardware). Returns 0, or -1 for bad
   arguments. Privileged modes only. */
int hal_jazelle_run(void *mem, const uint8_t *code, size_t len, const int32_t *locals,
        uint32_t jmcr, struct hal_jazelle_result *out);
/* The same with a prepared stack, r4, a test array, interrupts on, the configuration
   invalidated first. A run with interrupts on may be preempted: another thread can clear JE
   (hal_jazelle_write_jmcr) or CV (hal_jazelle_write_joscr), or rewrite the code
   (hal_jazelle_code(mem), then hal_code_sync), to see how Jazelle state ends. One run at a
   time in the whole system. */
int hal_jazelle_run_setup(void *mem, const struct hal_jazelle_setup *setup,
        struct hal_jazelle_result *out);
uint8_t *hal_jazelle_code(void *mem);
void hal_jazelle_write_jmcr(uint32_t v);
void hal_jazelle_write_joscr(uint32_t v);
