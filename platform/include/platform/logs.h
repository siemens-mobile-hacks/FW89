/* SPDX-License-Identifier: MIT */
/*
 * The system log and crash reports in PLATFORM_LOG_DIR (doc/decisions.md D101, D113;
 * doc/debug-console.md "Logs on the phone"): what reaches the serial console (syslog, the banner, and services'
 * stdio) is kept in a RAM ring and appended to dmesg.log there by a low-priority thread.
 */
#ifndef FW89_PLATFORM_LOGS_H
#define FW89_PLATFORM_LOGS_H

#include <stdbool.h>
#include <stddef.h>

#include <platform/paths.h>

#define PLATFORM_LOG_DIR FW89_VAR_LOGS

/* os-internal: the console paths copy into the ring. Any context, also before the OS runs. */
void platform_log_feed(const char *buf, size_t len);
/* The same for stdio on /dev/console: skipped for platform_log_unlogged() threads. */
void platform_log_feed_stdio(const char *buf, size_t len);

/* The calling thread's console writes (stdio) stay out of the log: the debug console's command
   thread, whose replies and file dumps would otherwise loop back into dmesg.log. */
void platform_log_unlogged(void);

/* TEXT to the serial console only, never into the log: what the emulator's tests and benches read
   at every key or check, and a phone's log has no use for. Thread context. */
void platform_log_console(const char *text, size_t len);

/* Developer > Logging: off, the ring takes nothing and no log file is written (kept as the file
   PLATFORM_LOG_DIR "/off", read once /data is mounted; the boot's lines up to then are dropped).
   The serial console and crash reports go on. set: 0, or a negative errno (nothing changes). */
bool platform_log_enabled(void);
int platform_log_set(bool on);

/* Writes what the ring holds to dmesg.log now (thread context; waits for the writer). 0, or a
   negative errno when /data can't take it (the lines stay in the ring). */
int platform_log_flush(void);

/* The watchdog is about to switch the phone off: the writer saves the ring now, above whichever
   thread hangs. Doesn't wait; lost if that thread holds /data. */
void platform_log_last_words(void);

/* Holds (true) or releases (false) the writer's appends while media plays: they wait until the
   last hold goes, unless the ring would otherwise drop lines. Counted; platform_log_flush and
   crash reports still write at once. */
void platform_log_quiet(bool on);

/* Makes PLATFORM_LOG_DIR if /data is a mounted, writable sieffs. 0, or a negative errno. */
int platform_log_dir(void);

/* The ring's lines as text, oldest first, handed to emit a piece at a time (fw89 dmesg, the
   Developer app's System log): the bytes handed out, or a negative errno. Thread context. */
int platform_log_text(void (*emit)(const char *text, size_t n, void *ctx), void *ctx);

#endif
