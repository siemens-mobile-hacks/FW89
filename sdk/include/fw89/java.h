/* SPDX-License-Identifier: MIT */
/*
 * Java: a jar on the phone's CLDC 1.1 virtual machine (doc/java.md), run by javad
 * (services/java). An app starts a run with fw89_java_run() and reads what the program printed
 * with fw89_java_output(); FW89_EV_JAVA (fw89/bus.h) says there is some, that the state changed
 * (fw89_java_status()) or that a MIDlet flushed a new frame (fw89_java_frame()).
 *
 * Every image has the VM (D61, D66); in a host build without it fw89_java_run() fails with
 * -ENOENT.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define FW89_JAVA_DIR      "/data/java" /* the jars (with a .jad beside them: doc/java.md) */
#define FW89_JAVA_NAME_MAX 39          /* bytes of a jar's name (without NUL) */
#define FW89_JAVA_MAIN_MAX 15          /* bytes of a main class's name (without NUL) */
#define FW89_JAVA_PATH_MAX 255         /* bytes of a jar's absolute path (without NUL) */

enum fw89_java_state {
	FW89_JAVA_IDLE = 0,
	FW89_JAVA_RUNNING,
	FW89_JAVA_EXITED, /* the main class returned or called System.exit(): code is its exit code */
	FW89_JAVA_FAILED, /* the jar could not be run: code is a negative errno */
	FW89_JAVA_STUCK,  /* a stop was not taken: the VM's thread goes on, no run starts (-EBUSY)
	                     until it ends; nothing of it is to be shown */
};

struct fw89_java_status {
	uint8_t state; /* enum fw89_java_state */
	int16_t code;  /* the exit code, or the error of a failed run */
	uint32_t ms;   /* how long the last run took */
};

struct fw89_key;

/*
 * Runs the main class of JAR on a thread of javad's: JAR is its name under FW89_JAVA_DIR (at
 * most FW89_JAVA_NAME_MAX bytes) or an absolute path anywhere ("/card/Games/x.jar", at most
 * FW89_JAVA_PATH_MAX bytes; its file name at most FW89_JAVA_NAME_MAX, as its record stores are
 * named after it); main_class at most FW89_JAVA_MAIN_MAX. 0 once it started, -ENOENT (no such jar, or
 * this image has no VM), -EBUSY (a run is going on), -EINVAL, -ENOMEM.
 */
int fw89_java_run(const char *jar, const char *main_class);
/*
 * A MIDlet suite: the jar's MIDlet-1 runs on FW89's MIDP 2.0 classes (doc/java.md), drawing
 * into the frame buffer and taking its keys from the screen in front. Same returns.
 */
int fw89_java_run_midlet(const char *jar);
/* Asks the running program to stop: a MIDlet ends when its destroyApp() returns, and the VM
   stops it after 1 s otherwise, a thread that never waits included; a CLDC program's VM stops
   at once. 0 once it has ended, -EINVAL (none runs), -ETIMEDOUT (the VM did not end 2 s after
   its stop: the run is FW89_JAVA_STUCK), or -EBUSY when the answer took longer than the call
   waits (the stop goes on). */
int fw89_java_stop(void);
/* The last run's state. */
int fw89_java_status(struct fw89_java_status *out);
/*
 * Copies what the program printed since the last call (at most len bytes, not NUL-terminated)
 * into buf and returns their number; 0 when nothing is waiting.
 */
int fw89_java_output(char *buf, size_t len);
/*
 * The MIDlet's frame: the screen's size in RGB565, the pixels a MIDlet last flushed. The app
 * shows it in a full-screen surface (FW89_SCREEN_FULLSCREEN) and copies it after each
 * FW89_EV_JAVA event. fw89_java_frame() returns the frame's number (0: none yet) or -ENOENT
 * when no MIDlet has run.
 */
int fw89_java_frame_size(int *w, int *h);
int fw89_java_frame(uint16_t *dst, int stride);
/* A key for the MIDlet: the screen in front passes every key of a running MIDlet. */
int fw89_java_key(const struct fw89_key *key);
