/* SPDX-License-Identifier: MIT */
/*
 * javad: FW89's host of a Java virtual machine (doc/java.md, D16 and D61). It runs one VM at a
 * time, in a thread of its own: the main class of a jar under JAVA_DIR, on the CLDC 1.1 class
 * library the VM carries in its ROM. Whatever the VM prints (System.out, uncaught exceptions)
 * goes into an output buffer that the UI thread reads with java_output_read(); apps get it
 * through the SDK (fw89/java.h).
 *
 * The VM is phoneME's CLDC HotSpot (GPL-2.0-only), so the service is built only with the
 * FW89_JAVA option (tools/fw89.py build --java): those images are GPL-2.0 as a whole and are
 * prototypes, not releases. Without the option only the output buffer exists and every request
 * fails with -ENOENT (no endpoint answers).
 *
 * Bus: endpoint BUS_EP_JAVA (queue "java") answers
 *   JAVA_REQ_RUN    struct java_req: the jar and its main class; reply 0, -ENOENT (no such
 *                   jar), -EBUSY (a VM is running) or -ENOMEM
 *   JAVA_REQ_STOP   asks the running VM to stop; reply 0 or -EINVAL (none is running)
 *   JAVA_REQ_STATUS reply struct java_status
 * and publishes on BUS_TOPIC_JAVA
 *   JAVA_EVT_OUTPUT  output is waiting in the buffer
 *   JAVA_EVT_STATE   struct java_status: the VM started, exited or failed.
 *
 * Console: "fw89 java run JAR MAIN", "fw89 java stop", "fw89 java status" and "fw89 java
 * output" (drains the buffer); javad logs "javad: ..." lines.
 */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus/types.h"

#define JAVA_DIR         "/data/java"
#define JAVA_HEAP_BYTES  (1024u * 1024u) /* the Java heap of one run */
#define JAVA_OUTPUT_BYTES 4096           /* the output buffer: the newest lines are kept */

enum java_state {
	JAVA_IDLE = 0,
	JAVA_RUNNING,
	JAVA_EXITED, /* main returned or System.exit(): code is its exit code */
	JAVA_FAILED, /* the jar could not be run: code is a negative errno */
};

/* The jar's path under JAVA_DIR (at most sizeof(path) - 1 bytes) and the main class. */
struct java_req {
	char path[40];
	char main[16];
};

struct java_status {
	uint8_t state; /* enum java_state */
	uint8_t pad;
	int16_t code;  /* the exit code, or the error of a failed run */
	uint32_t ms;   /* how long the last run took */
};

static_assert(sizeof(struct java_req) <= BUS_PAYLOAD_MAX, "java_req payload");
static_assert(sizeof(struct java_status) <= BUS_PAYLOAD_MAX, "java_status payload");

/*
 * The output buffer, filled by the VM's thread and read on the UI thread. Writes append and
 * drop the oldest bytes when full. read() copies out at most len bytes and returns their
 * number, 0 when nothing is waiting. An event (JAVA_EVT_OUTPUT, FW89_EV_JAVA) may still come
 * for output that was read already; reading then returns 0.
 */
size_t java_output_read(char *buf, size_t len);
/* True when output arrived since the last read; the reader clears it. */
bool java_output_pending(void);
void java_output_clear_pending(void);

/* Starts the daemon's thread (services/init, before the UI; FW89_JAVA builds only). 0 or
   -errno. */
int javad_start(void);
