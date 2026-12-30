/* SPDX-License-Identifier: MIT */
/* The self-test of the VM's Jazelle handlers (hal/jazelle_vm.h): each is entered directly with
   a table and stack of its own; jazelle_call.S brings it back. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <hal/jazelle.h>
#include <hal/jazelle_vm.h>
#include <hal/os.h>

#include "jazelle_vm_state.h"

/* jazelle_call.S's layout. */
struct jz_call {
	uint32_t r0, r1, r5, r6, r7, lr, target, sp, exit, cpsr, sp_out;
	uint32_t out[14]; /* r0-r12, lr */
};
_Static_assert(offsetof(struct jz_call, out) == 44, "jazelle_call.S C_OUT");

enum { EXIT_TABLE = 1, EXIT_NULL, EXIT_BOUNDS, EXIT_FATAL };

void hal_jazelle_vm_call(struct jz_call *c);
void hal_jazelle_vm_call_table(void);
void hal_jazelle_vm_call_null(void);
void hal_jazelle_vm_call_bounds(void);
void hal_jazelle_vm_call_fatal(void);

void hal_jazelle_vm_impdep1(void);
void hal_jazelle_vm_impdep2(void);
void hal_jazelle_vm_null(void);
void hal_jazelle_vm_bounds(void);
void hal_jazelle_vm_unused(void);
void hal_jazelle_vm_disabled(void);
void hal_jazelle_vm_config(void);
void hal_jazelle_vm_prefetch(void);

#define OFF_STACK 0x500
#define OFF_CODE  0x600
#define CACHE_2   ((2u << 2) | 1u) /* two cached words with r1 at the top */
#define JOSCR_VALID (1u << 1)

static const char *exit_name(uint32_t e) {
	static const char *const names[] = {"?", "table", "null", "bounds", "fatal"};
	return e < 5 ? names[e] : "?";
}

static uint32_t read_jmcr(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c2, c0, 0" : "=r"(v));
	return v;
}

static uint32_t read_joscr(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c1, c0, 0" : "=r"(v));
	return v;
}

static void write_jmcr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c2, c0, 0" : : "r"(v) : "memory");
}

static void write_joscr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c1, c0, 0" : : "r"(v) : "memory");
}

struct check {
	const char *name;
	void (*target)(void);
	uint32_t r5_low;
	uint32_t lr_off; /* the bytecode lr points at, from the code */
	bool hardware;   /* needs Jazelle: skipped without it */
	uint32_t exit;   /* expected */
	uint32_t reason; /* with EXIT_FATAL */
};

int hal_jazelle_vm_selftest(void *mem, void (*print)(const char *line)) {
	uintptr_t base = (uintptr_t)mem;
	if (!mem || (base & (HAL_JAZELLE_MEM_ALIGN - 1)) || hal_jazelle_vm_started())
		return -1;
	bool present = hal_jazelle_present();
	uint32_t *table = mem;
	uint32_t *stack = (uint32_t *)(base + OFF_STACK);
	uint8_t *code = (uint8_t *)(base + OFF_CODE);

	/* Entries 0-0xFD and the throwers come back here; 0xFE, 0xFF and the specials are the
	   VM's own, which the hardware may call on the phone. */
	memset(mem, 0, HAL_JAZELLE_MEM_BYTES);
	for (int i = 0; i < 0xfe; i++)
		table[i] = (uint32_t)(uintptr_t)hal_jazelle_vm_call_table;
	void (*const specials[])(void) = {hal_jazelle_vm_impdep1, hal_jazelle_vm_impdep2,
	        hal_jazelle_vm_null, hal_jazelle_vm_bounds, hal_jazelle_vm_unused,
	        hal_jazelle_vm_disabled, hal_jazelle_vm_config, hal_jazelle_vm_prefetch};
	for (int i = 0; i < 8; i++)
		table[0xfe + i] = (uint32_t)(uintptr_t)specials[i];
	static const uint8_t bytecodes[] = {0x60, 0xfe, 0xfe, 0xfe}; /* iadd, impdep1 */
	memcpy(code, bytecodes, sizeof(bytecodes));
	hal_code_sync(mem, HAL_JAZELLE_MEM_BYTES);

	const struct check checks[] = {
	        {"disabled", hal_jazelle_vm_disabled, 0, 0, false, EXIT_TABLE, 0},
	        {"null", hal_jazelle_vm_null, 0, 0, false, EXIT_NULL, 0},
	        {"bounds", hal_jazelle_vm_bounds, 0, 0, false, EXIT_BOUNDS, 0},
	        {"impdep1", hal_jazelle_vm_impdep1, 0, 0, false, EXIT_FATAL,
	         HAL_JAZELLE_VM_FATAL_IMPDEP1},
	        {"impdep2", hal_jazelle_vm_impdep2, 0, 0, false, EXIT_FATAL,
	         HAL_JAZELLE_VM_FATAL_IMPDEP2},
	        {"unused", hal_jazelle_vm_unused, 0, 0, false, EXIT_FATAL, HAL_JAZELLE_VM_FATAL_UNUSED},
	        {"prefetch", hal_jazelle_vm_prefetch, 0, 0, false, EXIT_FATAL,
	         HAL_JAZELLE_VM_FATAL_PREFETCH},
	        /* Two words in r0-r3: the spill. Without Jazelle BXJ cannot enter its state: the
	           fatal error; with it, the words in memory and the bytecode's software handler. */
	        {"spill", hal_jazelle_vm_disabled, CACHE_2, 0, false, present ? EXIT_TABLE : EXIT_FATAL,
	         present ? 0 : HAL_JAZELLE_VM_FATAL_SPILL},
	        /* The configuration, then BXJ to iadd (5 + 7) in hardware, which hands impdep1 at
	           offset 1 to entry 0xFE: not the spill's, so the fatal error at code + 1. */
	        {"config", hal_jazelle_vm_config, 0, 0, true, EXIT_FATAL, HAL_JAZELLE_VM_FATAL_IMPDEP1},
	};

	struct jazelle_vm_state saved = hal_jazelle_vm_state;
	uint32_t jmcr = read_jmcr(), joscr = read_joscr();
	hal_jazelle_vm_state.null = hal_jazelle_vm_call_null;
	hal_jazelle_vm_state.bounds = hal_jazelle_vm_call_bounds;
	hal_jazelle_vm_state.fatal = (void (*)(int, uint32_t))hal_jazelle_vm_call_fatal;
	hal_jazelle_vm_state.jmcr_now = 0;

	int failures = 0;
	for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
		const struct check *k = &checks[i];
		char line[200];
		if (k->hardware && !present) {
			snprintf(line, sizeof(line), "jazelle: selftest %-8s skipped (no Jazelle)", k->name);
			print(line);
			continue;
		}
		stack[0] = 5;
		stack[1] = 7;
		struct jz_call c = {
		        .r0 = 0x1111,
		        .r1 = 0x2222,
		        .r5 = base | k->r5_low,
		        .r6 = (uint32_t)(uintptr_t)(stack + 2),
		        .r7 = (uint32_t)(uintptr_t)(stack + 32),
		        .lr = (uint32_t)(uintptr_t)(code + k->lr_off),
		        .target = (uint32_t)(uintptr_t)k->target,
		};
		struct jazelle_vm_state before = hal_jazelle_vm_state;
		hal_irqstate_t irq = hal_irq_save();
		/* Hardware sets CV before the configuration handler and leaves it set at a spill. */
		if (present && (k->hardware || k->r5_low))
			write_joscr(JOSCR_VALID);
		hal_jazelle_vm_call(&c);
		write_jmcr(0);
		hal_irq_restore(irq);

		const struct jazelle_vm_state *s = &hal_jazelle_vm_state;
		uint32_t r5 = c.out[5], r6 = c.out[6], r12 = c.out[12], lr = c.out[13];
		/* Out of Jazelle and Thumb state, sp as it was, r5 the table's address. */
		bool ok = c.exit == k->exit && (r5 & ~0x3ffu) == base && c.sp_out == c.sp &&
		          !(c.cpsr & 0x01000020);
		if (k->exit != EXIT_FATAL)
			ok = ok && (r5 & 0x3ff) == 0;
		if (k->exit == EXIT_FATAL) {
			uint32_t at = (uint32_t)(uintptr_t)code + (k->hardware ? 1 : 0);
			ok = ok && c.out[0] == k->reason && c.out[1] == at;
		} else {
			ok = ok && lr == c.lr;
		}
		if (k->exit == EXIT_TABLE)
			ok = ok && r12 == code[k->lr_off];
		if (k->target == hal_jazelle_vm_null)
			ok = ok && s->nulls == before.nulls + 1;
		if (k->target == hal_jazelle_vm_bounds)
			ok = ok && s->bounds_count == before.bounds_count + 1;
		if (k->target == hal_jazelle_vm_disabled)
			ok = ok && s->disabled == before.disabled + 1;
		if (k->r5_low)
			ok = ok && s->spills == before.spills + 1;
		if (k->r5_low && present)
			ok = ok && r6 == c.r6 + 8 && stack[2] == c.r0 && stack[3] == c.r1;
		else if (!k->hardware)
			ok = ok && r6 == c.r6;
		if (k->hardware)
			ok = ok && s->config_calls == before.config_calls + 1 && r6 == c.r6 - 4 &&
			     stack[0] == 12;
		failures += !ok;
		snprintf(line, sizeof(line),
		        "jazelle: selftest %-8s %s: exit %s r0 %08lx r1 %08lx r5 %08lx r6 %+ld r12 %08lx "
		        "lr %+ld sp %s stack %08lx %08lx %08lx",
		        k->name, ok ? "ok" : "FAIL", exit_name(c.exit), (unsigned long)c.out[0],
		        (unsigned long)c.out[1], (unsigned long)r5, (long)r6 - (long)c.r6,
		        (unsigned long)r12, (long)lr - (long)(uintptr_t)code,
		        c.sp_out == c.sp ? "kept" : "moved", (unsigned long)stack[0],
		        (unsigned long)stack[1], (unsigned long)stack[2]);
		print(line);
	}

	hal_irqstate_t irq = hal_irq_save();
	hal_jazelle_vm_state = saved;
	write_joscr(joscr);
	write_jmcr(jmcr);
	hal_irq_restore(irq);
	return failures;
}
