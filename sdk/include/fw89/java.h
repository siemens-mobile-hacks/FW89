/* SPDX-License-Identifier: MIT */
/*
 * Java: a jar's main class on the phone's CLDC 1.1 virtual machine (doc/java.md), run by javad
 * (services/java). An app starts a run with fw89_java_run() and reads what the program printed
 * with fw89_java_output(); FW89_EV_JAVA (fw89/bus.h) says there is some, or that the state
 * changed (fw89_java_status()).
 *
 * Only the opt-in --java prototype images have the VM (their whole firmware is then GPL-2.0):
 * on any other image fw89_java_run() fails with -ENOENT.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FW89_JAVA_DIR      "/data/java" /* the jars (with a .jad beside them: doc/java.md) */
#define FW89_JAVA_NAME_MAX 39          /* bytes of a jar's name (without NUL) */
#define FW89_JAVA_MAIN_MAX 15          /* bytes of a main class's name (without NUL) */

enum fw89_java_state {
	FW89_JAVA_IDLE = 0,
	FW89_JAVA_RUNNING,
	FW89_JAVA_EXITED, /* the main class returned or called System.exit(): code is its exit code */
	FW89_JAVA_FAILED, /* the jar could not be run: code is a negative errno */
};

struct fw89_java_status {
	uint8_t state; /* enum fw89_java_state */
	int16_t code;  /* the exit code, or the error of a failed run */
	uint32_t ms;   /* how long the last run took */
};

/*
 * Runs the main class of JAR (its name under FW89_JAVA_DIR, at most FW89_JAVA_NAME_MAX bytes;
 * main_class at most FW89_JAVA_MAIN_MAX) on a thread of javad's. 0 once it started, -ENOENT
 * (no such jar, or this image has no VM), -EBUSY (a run is going on), -EINVAL, -ENOMEM.
 */
int fw89_java_run(const char *jar, const char *main_class);
/* Asks the running program to stop, which happens when every Java thread waits: 0 or -EINVAL. */
int fw89_java_stop(void);
/* The last run's state. */
int fw89_java_status(struct fw89_java_status *out);
/*
 * Copies what the program printed since the last call (at most len bytes, not NUL-terminated)
 * into buf and returns their number; 0 when nothing is waiting.
 */
int fw89_java_output(char *buf, size_t len);
