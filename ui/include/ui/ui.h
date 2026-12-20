/* SPDX-License-Identifier: MIT */
/*
 * The UI's entry points for the init task (services/init): starting the UI thread, and, in
 * debug builds, the UI's console commands (D26).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Starts the UI thread: display, LVGL, the app manager and its home screen under the boot (or
   charging) screen. Returns 0 or a negative errno. Prints nothing unless a test configuration
   asks for traces. */
int ui_start(void);
/* The rest of the start (DSP, audiod, mediad) is done: the boot screen closes, and the UI reads
   the playback state and the queue again. Returns once the UI thread has taken it. */
void ui_started(void);

/*
 * Runs a UI console command on the UI thread and waits for it (debug builds; fw89 <command>):
 *   ui-state                    current app, screen and overlay
 *   test-cfg KEY=VALUE...       test settings (fixed clock, no animations, ...; ui/README.md)
 *   ui-status KEY=VALUE...      status bar inputs until the services publish them
 *   ui-alert low-battery N | battery-empty N | boot | shutdown [1: the audio step] | charging
 *            | none
 *   ui-bench                    list render time, update rate, LVGL heap
 *   ui-pause, ui-resume         stop drawing and taking keys, and start again
 * Returns 0, or -1 for an unknown command or a failure (printed as "<command>: FAIL ...").
 */
int ui_command(int argc, char *argv[]);
/* True if argv[0] names a UI command. */
int ui_is_command(const char *name);
void ui_command_help(void);
const char *ui_command_at(unsigned index);
#ifdef FW89_DEBUG
/* Single consumer on the debug command thread. */
void ui_console_register(const char *(*at)(unsigned), void (*wake)(void));
int ui_console_take(char *line, size_t size);
void ui_console_done(void);
#endif
/* ui-pause without its output line: for the debug commands that use the display or the keys. */
void ui_pause(void);

/* The theme's cover sizes (thumb, widget, player; doc/ui/tokens.json "cover") and the colour
   under transparent cover pixels (0xRRGGBB), for mediad's thumbnails. */
void ui_cover_sizes(uint16_t sizes[3], uint32_t *bg);
