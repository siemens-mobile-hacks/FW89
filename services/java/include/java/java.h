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
 *                   with java_run_path_set(), which writes its request ID into java_req.path.
 *   JAVA_REQ_STOP   a MIDlet is asked to end (destroyApp) and the VM is stopped after
 *                   JAVA_MIDLET_STOP_MS otherwise; a CLDC program's VM is stopped at once. The
 *                   VM takes a stop at its next time slice, a Java thread that never waits
 *                   included. Reply 0 once the run has ended, -EINVAL (none is running), or
 *                   -ETIMEDOUT when the VM has not ended JAVA_VM_STOP_MS after its stop: the
 *                   run is JAVA_STUCK, and no other run starts until its thread ends. javad
 *                   answers other requests while a stop is in progress
 *   JAVA_REQ_STATUS reply struct java_status
 * and takes without a reply
 *   JAVA_REQ_KEY    struct java_key: a key of the MIDlet's screen, queued for its event loop
 *   JAVA_REQ_SHOWN  struct java_shown: whether the run's screen is in front. Hidden (its app
 *                   in the background), javad's floor for the idle waits is 6.5 MHz instead
 *                   of 52 (D70), and a suite set to pause when minimized pauses. Every run
 *                   starts shown
 *   JAVA_REQ_FRONT  struct java_shown: whether the user sees the MIDlet (the UI's app manager): not
 *                   while its app is minimized, nor behind a call, the switcher or a dialog of
 *                   the phone. The MIDlet's canvas gets hideNotify() and showNotify(), once for
 *                   both requests
 * and publishes on BUS_TOPIC_JAVA
 *   JAVA_EVT_OUTPUT  output is waiting in the buffer
 *   JAVA_EVT_STATE   struct java_status: the VM started, exited or failed
 *   JAVA_EVT_FRAME   a MIDlet put a new frame in the frame buffer (java_frame_take); at most one
 *                    waits for the UI at a time (java_frame_announce)
 *   JAVA_EVT_LINK    the program wants something opened (java_link_take)
 *
 * Console: "fw89 java run JAR MAIN", "fw89 java stop", "fw89 java status" and "fw89 java
 * output" (drains the buffer); javad logs "javad: ..." lines.
 */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "bus/bus.h"
#include "platform/paths.h"

/* Where games go on the phone, a folder per game holding its .jar and .jad (the SDK's
   FW89_JAVA_DIR, doc/java-games.md): javad makes it when it is missing. A jar run by name
   (java_req.path without a leading slash) is under it. */
#define JAVA_DIR              "/data/Java"
/* FW89's own Java files, under the root of every file FW89 writes for itself (D113): record
   stores, options and the developer switches below. */
#define JAVA_OWN_DIR          FW89_VAR_JAVA
#ifdef FW89_JAVA_PACKAGE
#define JAVA_MIDP_DIR "/app/share/j2me" /* the j2me package's files (platform/appfs.h) */
#else
#define JAVA_MIDP_DIR "/rom" /* a RAM boot's own read-only files (D68) */
#endif
#define JAVA_MIDP_JAR         JAVA_MIDP_DIR "/midp20.jar" /* FW89's MIDP 2.0 classes */
#define JAVA_RMS_DIR          JAVA_OWN_DIR "/rms" /* a directory per suite, a file per store */
/* A file per suite, named as its record stores' directory: its options (fw89_java_set_options,
   read by fw89.midp.Centre, which has the path too): "centre=auto|on|off",
   "scale=fit|smooth|integer|fill|off", "size=WxH", "platform=auto|fw89|siemens". */
#define JAVA_OPTIONS_DIR      JAVA_OWN_DIR "/options"
/* The length of the suite's name in its jar's file name: without ".jar", in any case. */
static inline size_t java_suite_len(const char *file) {
	size_t n = strlen(file);
	return n > 4 && strcasecmp(file + n - 4, ".jar") == 0 ? n - 4 : n;
}
#define JAVA_MIDP_MAIN        "fw89.midp.Midp" /* their entry point */
#define JAVA_HEAP_BYTES       (1024u * 1024u) /* the Java heap of a CLDC program */
#define JAVA_MIDP_HEAP_BYTES  (6u * 1024u * 1024u) /* of a MIDlet suite: images are int[] */
/* A RAM boot leaves 3.1 MiB free when Java starts, on the SGOLD phones (8 MiB of SDRAM) as on the
   others. The stock S66's VM has a 1500 KiB heap (its HeapCapacity, 0x177000), the floor here; the
   SGOLD native reserve is what a run on the S66 needs beside it. */
#define JAVA_MIDP_HEAP_MIN_BYTES (1536u * 1024u) /* the last try, after 6 through 2 MiB */
#ifdef FW89_SGOLD_FULL
#define JAVA_HEAP_RESERVE_BYTES  (1024u * 1024u) /* left free besides the heap: VM, services */
#else
#define JAVA_HEAP_RESERVE_BYTES  (1536u * 1024u) /* left free besides the heap: VM, services */
#endif
#define JAVA_OUTPUT_BYTES     4096 /* the output buffer: the newest lines are kept */
#define JAVA_OUTPUT_MS        300  /* a running CLDC program's output is announced this often */
#define JAVA_MIDLET_STOP_MS   1000 /* how long a MIDlet gets to end before the VM stops */
#define JAVA_VM_STOP_MS       2000 /* how long the stopped VM gets to end before it is stuck */
#define JAVA_VM_PRIORITY     50 /* SCHED_FIFO, below the UI's and the system's 100: a MIDlet that
                                   * never waits must not starve them (NuttX has no time slicing) */
#define JAVA_TICK_PRIORITY   (JAVA_VM_PRIORITY + 1) /* the VM's tick: above the VM's thread */
/* Its presence: runs are interpreted only, without the dynamic compiler (doc/java.md "Speed"). */
#define JAVA_NOJIT_FILE       JAVA_OWN_DIR "/nojit"
/* Jazelle DBX for the interpreter (doc/java.md "Jazelle"): off unless JAVA_JAZELLE_FILE is
   there, and JAVA_NOJAZELLE_FILE turns it off whatever else says on. */
#define JAVA_JAZELLE_FILE     JAVA_OWN_DIR "/jazelle"
#define JAVA_NOJAZELLE_FILE   JAVA_OWN_DIR "/nojazelle"
#define JAVA_TRACE_FILE       JAVA_OWN_DIR "/trace" /* debug builds: its presence switches on the VM's trace */
#define JAVA_FATAL_FILE       JAVA_OWN_DIR "/fatal" /* debug builds: the next run ends in a fatal error of the VM */
#define JAVA_HANG_FILE        JAVA_OWN_DIR "/hang" /* debug builds: the next run takes its stop too late */
#define JAVA_PATH_MAX         255 /* bytes of a jar's absolute path (without NUL) */

enum java_state {
	JAVA_IDLE = 0,
	JAVA_RUNNING,
	JAVA_EXITED, /* main returned or System.exit(): code is its exit code */
	JAVA_FAILED, /* the jar could not be run: code is a negative errno */
	JAVA_STUCK,  /* a stop was not taken (JAVA_REQ_STOP): the VM's thread goes on, no run starts */
};

/* The jar's name under JAVA_DIR or a staged request ID starting with '/' and the main class. An
   empty main class means a MIDlet suite: the VM runs JAVA_MIDP_MAIN on the jar and
   JAVA_MIDP_JAR. */
struct java_req {
	char path[40];
	char main[16];
};

/* A key of the MIDlet's screen as the UI reports it (sdk/include/fw89/input.h's struct
   fw89_key), as the MIDP launcher wants it (fw89_java_send_key fills it in): the event types are
   press 1, release 2 and repeat 3, as the first three of enum fw89_key_type; 0 is no event,
   a long press (4 is the launcher's own event asking it to end). */
struct java_key {
	uint8_t type;  /* 1 press, 2 release, 3 repeat, 0 none */
	uint8_t game;  /* enum fw89_game_action, FW89_GAME_NONE if none */
	uint8_t digit; /* 0-9, 100 for *, 101 for #, 255 for none */
	uint8_t role;  /* enum fw89_key_role, FW89_KEY_ROLE_NONE if none */
	uint8_t code;  /* enum fw89_key_code of a key without a role, else 0 */
	uint8_t pad[3];
};

struct java_status {
	uint8_t state; /* enum java_state */
	uint8_t pad;
	int16_t code;  /* the exit code, or the error of a failed run */
	uint32_t ms;   /* how long the last run took */
};

struct java_shown {
	uint8_t shown; /* 1: the run's screen is in front, 0: hidden */
	uint8_t pad[3];
};

static_assert(sizeof(struct java_req) <= BUS_PAYLOAD_MAX, "java_req payload");
static_assert(sizeof(struct java_status) <= BUS_PAYLOAD_MAX, "java_status payload");
static_assert(sizeof(struct java_key) <= BUS_PAYLOAD_MAX, "java_key payload");

/* The apps store's library lookup (sdk/src/store.c), for the VM in the j2me package
   (FW89_JAVA_PACKAGE, D131): open maps library NAME and resolves N names into ADDRS; 0 or
   -errno. java_library is NULL until the store sets it. */
struct java_library_ops {
	int (*open)(const char *name, const char *const *names, unsigned n, void **addrs,
	        const void **handle);
	void (*close)(const void *handle);
};
extern const struct java_library_ops *java_library;
void java_set_library_ops(const struct java_library_ops *ops);

/*
 * The output buffer, filled by the VM's thread and read on the UI thread. Writes append and
 * drop the oldest bytes when full. read() copies out at most len bytes and returns their
 * number, 0 when nothing is waiting. An event (JAVA_EVT_OUTPUT, FW89_EV_JAVA) may still come
 * for output that was read already; reading then returns 0.
 */
size_t java_output_read(char *buf, size_t len);

/*
 * Stages an absolute path of at most JAVA_PATH_MAX bytes and writes its ID in req->path.
 * Returns -EINVAL for an invalid path or -EBUSY while another path is staged.
 * javad takes the matching path once. The caller clears its ID after the bus call so an
 * undelivered request releases the slot and a late request cannot take a later path.
 */
int java_run_path_set(const char *path, struct java_req *req);
bool java_run_path_take(const char *id, char *out, size_t len);
void java_run_path_clear(const char *id);
/* The path of the jar that runs: javad sets it, "" once the run has ended. False when none runs
   or it does not fit len. */
void java_run_jar_set(const char *path);
/* The phone's language and clock, which the next MIDlets are told (siemens_property.h): the SDK sets
   them with each run. */
struct java_locale {
	bool russian, h12;
	bool russian_input; /* the editors' letters: the property fw89.input */
	bool browser;       /* there is one for java_link_set() */
};
void java_locale_set(struct java_locale l);
struct java_locale java_locale_get(void);
/* What the running program asks the phone to open (MIDlet.platformRequest), in place of what nobody
   took yet: an http(s) address, or "tel:" and a number, which becomes the characters that are dialled.
   0, or -EINVAL for anything else. java_link_take(): false when there is none. */
int java_link_set(const char *url);
bool java_link_take(char *out, size_t len);
bool java_run_jar_get(char *out, size_t len);
/* True when output arrived since the last read; the reader clears it. */
bool java_output_pending(void);
void java_output_clear_pending(void);

/*
 * The MIDlet frame buffer (D88): the screen's size in ARGB8888 words, 0xAARRGGBB as the MIDlet
 * flushed them (the alpha byte is kept, not used yet), filled by the VM's thread and shown by the
 * UI thread from where it is: no copy, no conversion. The buffer exists while a MIDlet runs and
 * keeps the last frame after it ended while something shows it (so the screen can be shown until
 * the user leaves it); then it goes (java_frame_ended, java_frame_close). The next run starts
 * without a frame (java_frame_reset). java_frame_size() returns 0 and the screen's size once the
 * running MIDlet has put a frame there, -ENOENT otherwise.
 */
int java_frame_size(int *w, int *h);
/* An element showing the buffer opens a view: the pixels and the screen's size, or NULL (and no
   view) before the first frame. The buffer stays where it is while a view is open; it is closed
   when the element goes, and the buffer of a run that has ended is freed once none is open. */
const uint32_t *java_frame_open(int *w, int *h);
void java_frame_close(void);
/* The UI thread's reading: between hold and release the pixels stay still (a write, a window
   change or a reset waits for the release), so an LVGL refresh or a send to the panel shows
   one frame whole. */
void java_frame_hold(void);
void java_frame_release(void);
/* What was written since the last call: x, y, w, h in area (w 0: nothing new). Returns the
   frame's number (0: none yet) or -ENOENT when no MIDlet has drawn. */
int java_frame_take(int area[4]);
/* The VM's thread, after a write: JAVA_EVT_FRAME, unless the UI has yet to see the one before (a
   game may draw faster than the UI takes messages). The UI thread, when it has taken that event
   off the bus and before it looks at the frame: the next write is announced again. */
void java_frame_announce(void);
void java_frame_announced(void);
/* java_frame_announce's: no event waits, and from now on one does. */
bool java_frame_due(void);
void java_frame_reset(void);
/* Makes the next run's buffer, still without a frame: javad does it before the VM's heap
   exists, so that the buffer, which outlives the run, does not split the heap's memory once
   it is freed. 0 or -errno (the first flush then tries again). */
int java_frame_prepare(void);
/* javad: the run's VM has ended. */
void java_frame_ended(void);
/* Copy an in-bounds opaque GameCanvas rectangle to the screen snapshot and UI frame.
   False leaves both untouched and requests a normal clipped flush. */
bool java_frame_game(const int *src, int *screen, int count, int capacity, int stride,
        int x, int y, int w, int h);
/* The writer's side: the w x h ARGB pixels at (x, y) of the window, as the VM's thread
   flushes them (cut to the window); rgb holds count ints, offset is the region's (x, y). A
   scaled window reads the pixels around the region too: rgb must then hold the whole window,
   from offset - y * scanlength - x. Returns the frame number or 0 if nothing was written. */
unsigned java_frame_write(const int *rgb, int count, int offset, int scanlength, int x, int y,
        int w, int h);
/* The window the writes go to (D74): the MIDlet's w x h pixels shown at (x, y) of the screen as
   dw x dh (dw >= w, dh >= h: scaled up when larger, doc/java.md "Scaling": each screen pixel the
   nearest of the MIDlet's, or with smooth an area filter's blend), the rest black.
   Every run starts with the whole screen. 0, -EINVAL when it does not fit the screen, or
   -ENOMEM (no room for the scaling tables). */
int java_frame_window(int w, int h, int x, int y, int dw, int dh, bool smooth);

/* Estimated MIDlet heap before starting the VM thread, or zero if the minimum cannot fit. */
size_t java_midp_heap_bytes(void);

/* Starts the daemon's thread (services/init, before the UI; FW89_JAVA builds only). 0 or
   -errno. */
int javad_start(void);
/* Makes the folder games go into, once the UI is up: at the first start it formats /data. */
void javad_folders(void);
/* Ends the daemon's thread and closes and unlinks its endpoint's queues. -EBUSY while a run
   exists (its VM still uses the endpoint, a stuck one too). 0 or -errno. */
int javad_stop(void);
