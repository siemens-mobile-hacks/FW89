/* SPDX-License-Identifier: MIT */
/*
 * Java: a jar on the phone's CLDC 1.1 virtual machine (doc/java.md), run by javad
 * (services/java). An app starts a run with fw89_java_start_program() and reads what the program printed
 * with fw89_java_read_output(); FW89_EV_JAVA (fw89/bus.h) says there is some, that the state changed
 * (fw89_java_get_status()) or that a MIDlet flushed a new frame (fw89_java_show_new_frame()).
 *
 * Every image has the VM (D61, D66); in a host build without it fw89_java_start_program() fails with
 * -ENOENT.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/ui.h>

#ifdef __cplusplus
extern "C" {
#endif


/* Where games go (doc/java-games.md): a folder FW89_JAVA_FOLDER, ignoring case, on the phone
   (FW89_JAVA_DIR, made at boot when missing) and on the card, holding a folder per game with
   its .jar and .jad ("Java/Chess/Chess.jar"). Apps also lists a jar right in it, and the
   stock firmware's folders. A jar that fw89_java_start_program() runs by name is in FW89_JAVA_DIR. */
#define FW89_JAVA_FOLDER   "Java"
#define FW89_JAVA_DIR      "/data/" FW89_JAVA_FOLDER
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

#define FW89_STRUCT_V_JAVA_STATUS 1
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
int fw89_java_start_program(const char *jar, const char *main_class);
/*
 * A MIDlet suite: the jar's MIDlet-1 runs on FW89's MIDP 2.0 classes (doc/java.md), drawing
 * into the frame buffer and taking its keys from the screen in front. Same returns.
 */
int fw89_java_start_midlet(const char *jar);
/* Asks the running program to stop: a MIDlet ends when its destroyApp() returns, and the VM
   stops it after 1 s otherwise, a thread that never waits included; a CLDC program's VM stops
   at once. 0 once it has ended, -EINVAL (none runs), -ETIMEDOUT (the VM did not end 2 s after
   its stop: the run is FW89_JAVA_STUCK), or -EBUSY when the answer took longer than the call
   waits (the stop goes on). */
int fw89_java_stop(void);
/* The last run's state. */
int fw89_java_get_status(struct fw89_java_status *out);
/*
 * Copies what the program printed since the last call (at most len bytes, not NUL-terminated)
 * into buf and returns their number; 0 when nothing is waiting.
 */
int fw89_java_read_output(char *buf, size_t len);
/* What the MIDlet asks the phone to open (platformRequest), once, when the user agrees: an http or
   https address, or "tel:" and a number. False when it asks for nothing. Also after it has ended. */
bool fw89_java_take_link(char *url, size_t len);
/*
 * The MIDlet's frame: the screen's size, the pixels a MIDlet last flushed, in javad's buffer
 * (its pixel format is the firmware's business: doc/decisions.md D88). fw89_java_has_frame()
 * gives the size once the running MIDlet has drawn, -ENOENT before. The app shows the frame in
 * a full-screen surface (FW89_SCREEN_LAYOUT_FULL_SCREEN) as an element of its panel,
 * fw89_panel_add_java_frame(), which shows the buffer where it is (-1 before the first frame), and
 * calls fw89_java_show_new_frame() after each FW89_EV_JAVA event: what changed goes straight to
 * the panel when nothing covers the element, otherwise the UI draws it under what covers it.
 * fw89_java_show_new_frame() returns the frame's number (0: none yet) or -ENOENT when no MIDlet has
 * drawn. The buffer of a run that ended stays while such an element shows it.
 */
int fw89_java_has_frame(int *w, int *h);
fw89_element fw89_panel_add_java_frame(fw89_screen *s, fw89_element parent, unsigned flags);
int fw89_java_show_new_frame(fw89_screen *s, fw89_element el);
/* A key for the MIDlet: the screen in front passes every key of a running MIDlet. */
int fw89_java_send_key(const struct fw89_key *key);
/*
 * The app showing the run says whether its screen is in front: false when the app goes to the
 * background (its pause), true when it comes back (its resume). While hidden, the phone idles
 * at its lowest clock between the program's wake-ups (D70); the program itself sees no change.
 * Every run starts shown. 0, or -ENOENT (no VM).
 */
int fw89_java_set_visible(bool shown);

/* Where a MIDlet suite's canvas goes on the screen (doc/decisions.md D74). */
enum fw89_java_centre {
	FW89_JAVA_CENTRE_AUTO = 0, /* a suite that never asks for the canvas's size is centred at
	                              the size it draws; one that asks has the whole screen */
	FW89_JAVA_CENTRE_ON,       /* the canvas is w x h (getWidth, getHeight), centred */
	FW89_JAVA_CENTRE_OFF,      /* the whole screen, drawn from the top left */
};

/* How a canvas smaller than the screen is shown (doc/java.md "Scaling", SDK 0.44). The canvas
   keeps its size (getWidth, getHeight); only what the screen shows grows. */
enum fw89_java_scale {
	FW89_JAVA_SCALE_FIT = 0, /* as large as the screen holds, its aspect kept, each screen pixel
	                            the game's nearest (as fast as unscaled); not for less than a
	                            quarter larger */
	FW89_JAVA_SCALE_SMOOTH,  /* FIT's size, blended where a screen pixel straddles two of the
	                            game's: smoother, dearer */
	FW89_JAVA_SCALE_INTEGER, /* by the largest whole factor that fits, pixels kept sharp */
	FW89_JAVA_SCALE_FILL,    /* the whole screen, its aspect not kept, nearest pixels */
	FW89_JAVA_SCALE_OFF,     /* its own size, centred */
};

/* The microedition.platform a suite reads (doc/java.md "System properties", SDK 0.44). */
enum fw89_java_platform {
	FW89_JAVA_PLATFORM_AUTO = 0, /* the suite's FW89-Platform property (siemens), else FW89 */
	FW89_JAVA_PLATFORM_FW89,     /* "FW89 (phoneME CLDC HotSpot)" */
	FW89_JAVA_PLATFORM_SIEMENS,  /* the phone's own, "SIE-EL71/45" */
};

#define FW89_STRUCT_V_JAVA_OPTIONS 1
struct fw89_java_options {
	uint8_t centre;   /* enum fw89_java_centre */
	uint16_t w, h;    /* the canvas of FW89_JAVA_CENTRE_ON */
	uint8_t scale;    /* enum fw89_java_scale (SDK 0.44) */
	uint8_t platform; /* enum fw89_java_platform (SDK 0.44) */
};

/*
 * A suite's options, kept per suite in FW89_FOLDER_SYSTEM "/java" and read when it starts: jar is its
 * name or path, with ".jar" or without (the file name counts, as for its record stores). get gives
 * the defaults (FW89_JAVA_CENTRE_AUTO, 132 x 176 or, on a smaller screen, 128 x 128,
 * FW89_JAVA_SCALE_FIT, FW89_JAVA_PLATFORM_AUTO) when none were set. 0, or -EINVAL (a bad name or
 * value), or the error of the save.
 */
enum fw89_java_background {
	FW89_JAVA_RUN,
	FW89_JAVA_DELAY,
	FW89_JAVA_PAUSE
};
int fw89_java_background_get(const char *jar);
int fw89_java_background_set(const char *jar, int mode);
int fw89_java_get_options(const char *jar, struct fw89_java_options *out);
int fw89_java_set_options(const char *jar, const struct fw89_java_options *options);

#ifdef __cplusplus
}
#endif
