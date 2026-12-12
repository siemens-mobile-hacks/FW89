/* SPDX-License-Identifier: MIT */
/* The Jazelle DBX probe for the debug console (doc/java.md "Jazelle"); not in the SDK. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reports the Jazelle registers through print, one line a call. With code (len bytes, at most
   HAL_JAZELLE_CODE_MAX; len 0: iload_0, iconst_3, iadd, impdep1), it also runs it through BXJ
   with interrupts masked, locals 0x10, 0x20, 0x30, 0x40, and reports how it came back. Returns
   0, or -1 when the run could not be set up. */
int jazelle_probe(const uint8_t *code, size_t len, void (*print)(const char *line));

/* The experiments the back end's open questions need (doc/java.md "Jazelle", step 1), each
   with what it expects in its output. tests: r4, long order, arrays, null and bounds, a few
   bytecodes. scan: every opcode once, as hardware, software handler or special exit (verbose:
   a line for each, else for those the hardware ran). */
int jazelle_probe_tests(void (*print)(const char *line));
int jazelle_probe_scan(bool verbose, void (*print)(const char *line));
/* The back end's handlers entered directly (hal/jazelle_vm.h): the failures, -1 if it could
   not run. */
int jazelle_vm_selftest(void (*print)(const char *line));

/* A Java loop (iinc, goto) through BXJ with interrupts on, for the preempt experiment: one
   thread runs it at a low priority, another pokes it until it comes back. */
enum jazelle_poke {
	JAZELLE_POKE_JE,   /* JE cleared: the back end's time-slice exit */
	JAZELLE_POKE_CV,   /* the configuration invalidated */
	JAZELLE_POKE_CODE, /* the goto rewritten to impdep1 */
};
struct jazelle_loop;
struct jazelle_loop *jazelle_loop_new(void); /* NULL while a Java run uses Jazelle */
void jazelle_loop_run(struct jazelle_loop *l);
bool jazelle_loop_done(const struct jazelle_loop *l);
void jazelle_loop_poke(struct jazelle_loop *l, enum jazelle_poke how);
/* Prints what happened and frees l: only after jazelle_loop_done(). If the loop never ends
   it prints that, and l stays with the thread. */
void jazelle_loop_report(struct jazelle_loop *l, void (*print)(const char *line));

/* Jazelle DBX for the Java VM (doc/java.md "Jazelle", hal/jazelle_vm.h): services/java's
   switch. jazelle_vm_init() once with the VM's throwers and fatal error; then per run
   jazelle_vm_start() and jazelle_vm_stop(); jazelle_vm_preempt() from the VM's tick and
   jazelle_vm_resume() between its time slices. */
struct jazelle_vm_stats {
	uint32_t config_calls; /* configuration-invalid calls answered */
	uint32_t disabled;     /* a preempt caught the VM in Jazelle state */
	uint32_t spills;       /* the hardware's stack put into memory by hand */
	uint32_t nulls, bounds;
};

void jazelle_vm_init(void (*null_thrower)(void), void (*bounds_thrower)(void),
        void (*fatal)(int reason, uint32_t lr));
void jazelle_vm_start(void);
void jazelle_vm_stop(void);
void jazelle_vm_preempt(void);
void jazelle_vm_resume(void);
bool jazelle_vm_started(void);
void jazelle_vm_stats(struct jazelle_vm_stats *out);
/* The CPU has Jazelle (JIDR is not 0; the emulator's is). */
bool jazelle_present(void);
/* The reason a fatal error of jazelle_vm_init() names, in words. */
const char *jazelle_vm_fatal_name(int reason);
