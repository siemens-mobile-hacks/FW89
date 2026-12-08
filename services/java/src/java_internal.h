/* SPDX-License-Identifier: MIT */
/* javad's internals (services/java): the output buffer, the VM host and the daemon. */
#ifndef FW89_SERVICES_JAVA_INTERNAL_H
#define FW89_SERVICES_JAVA_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct bus;

/*
 * Runs the main class of the jar (a path under JAVA_DIR) on the calling thread until it
 * returns, System.exit() is called, or vm_stop() asks it to stop (checked whenever every Java
 * thread waits). Returns the exit code, or a negative errno when the VM could not run it. The
 * caller's stack must be large: at least FW89_JAVA_STACK_BYTES.
 */
int vm_run(struct bus *bus, const char *path, const char *main);
/* Asks the running VM to stop. */
void vm_stop(void);
/* How long the last run took (vm_run fills it in). */
extern uint32_t vm_last_ms;

/* Output buffer (java/java.h): the writer side. */
void java_output_write(const char *s, size_t n);

/* Whether output arrived since the reader last looked, and the reader's clear. */
bool java_output_pending(void);
void java_output_clear_pending(void);
/* Publishes "output is waiting" on BUS_TOPIC_JAVA when output is pending. */
void java_output_notify(struct bus *bus);

#endif
