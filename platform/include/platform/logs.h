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
#include <stdint.h>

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

/*
 * A hang (doc/hw/watchdog.md "FW89's policy"): its report into the EXIT log, then the phone stays
 * stopped for the PMIC watchdog. what: a line of the log. tid: the thread that hangs, -1 the one
 * interrupted; regs: its registers (NuttX's order) if it was running, else NULL. Returns only when
 * nothing could be written (a RAM boot, a second call), serving being stopped then.
 */
enum platform_hang {
	PLATFORM_HANG_CLIENT,
	PLATFORM_HANG_STARVED,
	PLATFORM_HANG_MASKED,
};
void platform_hang_report(enum platform_hang how, const char *what, int tid, const uint32_t *regs);
/* Debug images: makes the phone hang or crash in one of the ways PLATFORM_HANG_TESTS names.
 * -EINVAL: no such way. */
#define PLATFORM_HANG_TESTS "loop block starve masked abort assert nested badsp irq busy flash off sleep"
int platform_hang_test(const char *way);

/* The build's git id, from the image's header (flash images). */
uint32_t platform_build_id(void);

/* Holds (true) or releases (false) the writer's appends while media plays: they wait until the
   last hold goes, unless the ring would otherwise drop lines. Counted; platform_log_flush and
   crash reports still write at once. */
void platform_log_quiet(bool on);

/* Makes PLATFORM_LOG_DIR if /data is a mounted, writable sieffs. 0, or a negative errno. */
int platform_log_dir(void);

/* The ring's lines as text, oldest first, handed to emit a piece at a time (fw89 dmesg, the
   Developer app's System log): the bytes handed out, or a negative errno. Thread context. */
int platform_log_text(void (*emit)(const char *text, size_t n, void *ctx), void *ctx);

/* The exit log (platform/exitlog.h) for Developer > Restarts and crashes. newest: the ids of up to
   max records, newest first: their count. read: a record's time (Unix, 0 unknown), its name and
   all of it as text, with the report of a FW89 crash; NULL for what isn't wanted. 1 for a crash, 0
   for a turn-off. Negative errno: -ENOSYS in a RAM boot, -ENODEV on a flash FW89 doesn't write a
   crash log to. Thread context; may wait for a flash operation. */
int platform_exit_newest(uint32_t *ids, unsigned max);
int platform_exit_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size);

/* Independent reader. A null buffer sets the cursor to the oldest available record. */
size_t platform_log_read(uint32_t *cursor, uint8_t *buf, size_t size, uint32_t *lost);

#endif
