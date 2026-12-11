/* SPDX-License-Identifier: MIT */
/*
 * javad: FW89's host of a Java virtual machine (doc/java.md, D16 and D61). It runs one VM at a
 * time, in a thread of its own: either a CLDC program (the main class of a jar under
 * JAVA_DIR, on the CLDC 1.1 class library the VM carries in its ROM) or a MIDlet suite (the
 * same, with FW89's MIDP 2.0 classes, services/java/midp, on the classpath and their natives
 * in this service). Whatever the VM prints (System.out, uncaught exceptions) goes into an
 * output buffer that the UI thread reads with java_output_read(); apps get it through the SDK
 * (fw89/java.h).
 *
 * The VM is phoneME's CLDC HotSpot (GPL-2.0-only). The service is built with the FW89_JAVA
 * option, which every tools/fw89.py build of FW89's userland sets. Without the option only the
 * output buffer exists and every request fails with -ENOENT (no endpoint answers).
 *
 * Bus: endpoint BUS_EP_JAVA (queue "java") answers
 *   JAVA_REQ_RUN    struct java_req: the jar and its main class (empty: a MIDlet suite);
 *                   reply 0, -ENOENT (no such jar), -EBUSY (a VM is running) or -ENOMEM.
 *                   A jar anywhere else (Files opens one on the card) is a path of up to
 *                   JAVA_PATH_MAX bytes, too long for a bus message: the caller stages it
 *                   with java_run_path_set() and sends JAVA_REQ_PATH as the jar's name.
 *   JAVA_REQ_STOP   a CLDC program: the VM stops when every Java thread waits; a MIDlet: it
 *                   is asked to end and stopped after 2 s otherwise. Reply 0, or -EINVAL (none
 *                   is running)
 *   JAVA_REQ_STATUS reply struct java_status
 * and takes without a reply
 *   JAVA_REQ_KEY    struct java_key: a key of the MIDlet's screen, queued for its event loop
 * and publishes on BUS_TOPIC_JAVA
 *   JAVA_EVT_OUTPUT  output is waiting in the buffer
 *   JAVA_EVT_STATE   struct java_status: the VM started, exited or failed
 *   JAVA_EVT_FRAME   a MIDlet put a new frame in the frame buffer (java_frame_read)
 *
 * Console: "fw89 java run JAR MAIN", "fw89 java stop", "fw89 java status" and "fw89 java
 * output" (drains the buffer); javad logs "javad: ..." lines.
 */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus/bus.h"

#define JAVA_DIR              "/data/java"
#define JAVA_MIDP_DIR         "/rom" /* the image's own read-only files (D68) */
#define JAVA_MIDP_JAR         JAVA_MIDP_DIR "/midp20.jar" /* FW89's MIDP 2.0 classes */
#define JAVA_RMS_DIR          JAVA_DIR "/rms" /* a directory per suite, a file per store */
#define JAVA_MIDP_MAIN        "fw89.midp.Midp" /* their entry point */
#define JAVA_HEAP_BYTES       (1024u * 1024u) /* the Java heap of a CLDC program */
#define JAVA_MIDP_HEAP_BYTES  (6u * 1024u * 1024u) /* of a MIDlet suite: images are int[] */
#define JAVA_MIDP_HEAP_MIN_BYTES (3u * 1024u * 1024u) /* the least a suite is started with */
#define JAVA_HEAP_RESERVE_BYTES  (1536u * 1024u) /* left free beside the heap: VM, services */
#define JAVA_OUTPUT_BYTES     4096 /* the output buffer: the newest lines are kept */
#define JAVA_MIDLET_STOP_MS   2000 /* how long a MIDlet gets to end before the VM stops */
#define JAVA_VM_PRIORITY     50 /* SCHED_FIFO, below the UI's and the system's 100: a MIDlet that
                                   * never waits must not starve them (NuttX has no time slicing) */
#define JAVA_TRACE_FILE       JAVA_DIR "/trace" /* debug builds: its presence switches on the VM's trace */
#define JAVA_FATAL_FILE       JAVA_DIR "/fatal" /* debug builds: the next run ends in a fatal error of the VM */
#define JAVA_PATH_MAX         255 /* bytes of a jar's absolute path (without NUL) */
#define JAVA_REQ_PATH         "/" /* java_req.path: the path staged with java_run_path_set() */

enum java_state {
	JAVA_IDLE = 0,
	JAVA_RUNNING,
	JAVA_EXITED, /* main returned or System.exit(): code is its exit code */
	JAVA_FAILED, /* the jar could not be run: code is a negative errno */
};

/* The jar's path under JAVA_DIR (at most sizeof(path) - 1 bytes) and the main class; an
   empty main class means a MIDlet suite: the VM runs JAVA_MIDP_MAIN on the jar and
   JAVA_MIDP_JAR. */
struct java_req {
	char path[40];
	char main[16];
};

/* A key of the MIDlet's screen as the UI reports it (sdk/include/fw89/input.h's struct
   fw89_key), as the MIDP launcher wants it (fw89_java_key fills it in): the event types are
   press 1, release 2 and repeat 3, as the first three of enum fw89_key_type; 0 is no event,
   a long press (4 is the launcher's own event asking it to end). */
struct java_key {
	uint8_t type;  /* 1 press, 2 release, 3 repeat, 0 none */
	uint8_t game;  /* enum fw89_game, FW89_GAME_NONE if none */
	uint8_t digit; /* 0-9, 100 for *, 101 for #, 255 for none */
	uint8_t role;  /* enum fw89_role, FW89_ROLE_NONE if none */
	uint8_t code;  /* enum fw89_keycode of a key without a role, else 0 */
	uint8_t pad[3];
};

struct java_status {
	uint8_t state; /* enum java_state */
	uint8_t pad;
	int16_t code;  /* the exit code, or the error of a failed run */
	uint32_t ms;   /* how long the last run took */
};

static_assert(sizeof(struct java_req) <= BUS_PAYLOAD_MAX, "java_req payload");
static_assert(sizeof(struct java_status) <= BUS_PAYLOAD_MAX, "java_status payload");
static_assert(sizeof(struct java_key) <= BUS_PAYLOAD_MAX, "java_key payload");

/*
 * The output buffer, filled by the VM's thread and read on the UI thread. Writes append and
 * drop the oldest bytes when full. read() copies out at most len bytes and returns their
 * number, 0 when nothing is waiting. An event (JAVA_EVT_OUTPUT, FW89_EV_JAVA) may still come
 * for output that was read already; reading then returns 0.
 */
size_t java_output_read(char *buf, size_t len);

/*
 * The path of the next JAVA_REQ_RUN whose jar is JAVA_REQ_PATH: java_run_path_set() stages it
 * (an absolute path of at most JAVA_PATH_MAX bytes; -EINVAL otherwise), java_run_path_take()
 * copies it out once (false when none is staged or it does not fit len).
 */
int java_run_path_set(const char *path);
bool java_run_path_take(char *out, size_t len);
/* True when output arrived since the last read; the reader clears it. */
bool java_output_pending(void);
void java_output_clear_pending(void);

/*
 * The MIDlet frame buffer: the screen's size in RGB565, filled by the VM's thread from the
 * pixels a MIDlet flushes and copied out on the UI thread. The buffer exists while a MIDlet
 * runs and keeps the last frame after it ended (so the screen can be shown until the user
 * leaves it); the next run starts without one (java_frame_reset). java_frame_size() returns 0
 * and the screen's size once the running MIDlet has put a frame there, -ENOENT otherwise.
 * java_frame_read() copies the newest frame into dst (a
 * line is stride pixels) and returns its number, or -ENOENT.
 */
int java_frame_size(int *w, int *h);
int java_frame_read(uint16_t *dst, int stride);
void java_frame_reset(void);
/* The writer's side: the w x h ARGB pixels at (x, y) of the screen, as the VM's thread
   flushes them. Returns the frame's number. */
unsigned java_frame_write(const int *rgb, int offset, int scanlength, int x, int y, int w, int h);

/* Starts the daemon's thread (services/init, before the UI; FW89_JAVA builds only). 0 or
   -errno. */
int javad_start(void);
