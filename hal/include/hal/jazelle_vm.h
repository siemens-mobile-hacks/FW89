/* SPDX-License-Identifier: MIT */
/*
 * Jazelle DBX for the Java VM (doc/java.md "Jazelle"). The VM's interpreter dispatches every
 * bytecode with BXJ through its 1 KiB-aligned dispatch table (phoneME patch 0014): with
 * JMCR.JE set the hardware runs bytecodes until one it hands to its handler in that table;
 * with JE clear, or without Jazelle (the emulator: BXJ is BX), BXJ goes to the handler.
 *
 * The table's entries 0xFE and 0xFF and its special handlers (table + 0x400) are here
 * (jazelle_handlers.S): null reference and index out of bounds go to the VM's throwers given to
 * hal_jazelle_vm_init(); a configuration-invalid call gets the stock's configuration
 * (doc/hw/stock-java.md fact 5) and BXJ again; Jazelle state resumed with JE clear (the
 * VM's tick, hal_jazelle_vm_preempt()) puts the hardware's stack into memory and goes on in
 * software until hal_jazelle_vm_resume(); anything else is the VM's fatal error.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* JMCR as the stock VM sets it: JE and bits 27-29 (bit 29: array elements in the object). */
#define HAL_JAZELLE_VM_JMCR  0x38000001u
/* c3, the array layout: the first element at word 2, the length at word 1 (phoneME's). */
#define HAL_JAZELLE_VM_ARRAY 0x00001200u

enum hal_jazelle_vm_fatal {
	HAL_JAZELLE_VM_FATAL_IMPDEP1 = 1, /* entry 0xFE outside the spill */
	HAL_JAZELLE_VM_FATAL_IMPDEP2,     /* entry 0xFF */
	HAL_JAZELLE_VM_FATAL_UNUSED,      /* + 0x408 */
	HAL_JAZELLE_VM_FATAL_PREFETCH,    /* + 0x414: a prefetch abort inside a bytecode */
	HAL_JAZELLE_VM_FATAL_SPILL,       /* BXJ did not enter Jazelle state to spill the stack */
};

struct hal_jazelle_vm_targets {
	/* Entered with lr at the bytecode, r5-r8, r11 and sp the interpreter's, the stack in
	   memory and r6 past its top. */
	void (*null)(void);
	void (*bounds)(void);
	/* reason: enum hal_jazelle_vm_fatal; lr: the bytecode's address. Must not return. */
	void (*fatal)(int reason, uint32_t lr);
};

struct hal_jazelle_vm_stats {
	uint32_t config_calls; /* configuration-invalid calls answered */
	uint32_t disabled;     /* Jazelle state resumed with JE clear: a preempt caught it running */
	uint32_t spills;       /* stacks put into memory by hal code */
	uint32_t nulls, bounds;
};

/* The VM's throwers and fatal error; once, before the first hal_jazelle_vm_start(). */
void hal_jazelle_vm_init(const struct hal_jazelle_vm_targets *targets);

/* A run uses Jazelle: clears JOSCR.CV, so that the first BXJ asks for the configuration, and
   sets JMCR (HAL_JAZELLE_VM_JMCR). Clears the statistics. */
void hal_jazelle_vm_start(void);
/* The run has ended: JMCR 0. */
void hal_jazelle_vm_stop(void);
/* JE clear while the run is started (from any thread): a VM thread in Jazelle state goes on
   in software. Interrupt-safe. */
void hal_jazelle_vm_preempt(void);
/* JE set again if the run is started (the VM's thread, between time slices). */
void hal_jazelle_vm_resume(void);
bool hal_jazelle_vm_started(void);

void hal_jazelle_vm_stats(struct hal_jazelle_vm_stats *out);

/* JIDR is not 0: the CPU has Jazelle (the emulator's reads 0). */
bool hal_jazelle_present(void);

/* Enters each handler directly with a table and stack in mem (HAL_JAZELLE_MEM_BYTES, aligned
   to HAL_JAZELLE_MEM_ALIGN, hal/jazelle.h) and checks where it goes, a line each through
   print. Without Jazelle the spill must fail and the configuration is skipped. Returns the
   failures, or -1 while a run has Jazelle started. */
int hal_jazelle_vm_selftest(void *mem, void (*print)(const char *line));
