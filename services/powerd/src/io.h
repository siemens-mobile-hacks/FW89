/* SPDX-License-Identifier: MIT */
/*
 * powerd's threads and its file writer (D127). powerd's threads run at POWERD_PRIORITY, above
 * every FW89 thread but the watchdog's, so a busy thread cannot starve its heartbeat. They touch
 * no file: the charging log's lines and the settings' saves go to a writer thread at
 * POWERD_IO_PRIORITY, the background writers' level (the Files app's jobs, D111's installs), so
 * neither powerd's flash writes starve the UI nor a file system held by another thread stalls
 * powerd. The settings' values live in memory; a change holds at once and is saved after, and one
 * that can't be saved is taken back.
 */
#ifndef FW89_POWERD_IO_H
#define FW89_POWERD_IO_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <bus/bus.h>
#include <platform/paths.h>

/* The watchdog's thread is at 220 (os/nuttx/boards/pmb887x/src/pmb887x_power.c), the pager at
   210, input and the charger at 200, audiod at 180 and below. */
#define POWERD_PRIORITY    215
#define POWERD_IO_PRIORITY 80

static inline uint32_t powerd_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

/* A detached SCHED_FIFO thread at prio, named. 0 or a positive errno. */
int powerd_thread(const char *name, int prio, size_t stack, void *(*fn)(void *));

/* Reads the settings (before any powerd thread) and starts the writer. bus publishes the
   settings' changes; NULL publishes none. */
void powerd_io_start(struct bus *bus);

/* The value in memory: the saved one, a change not saved yet, or the key's default. */
int32_t powerd_setting_get(int id);
/* Range-checks value (POWERD_VALUE_DEFAULT: the key's default), holds it and queues its save:
   0, -ENOENT for an unknown id or -ERANGE. If the save fails, the saved value holds again and
   powerd gets POWERD_REQ_UNSAVED. */
int powerd_setting_set(int id, int32_t value);

/* What powerd keeps of the battery (key: enum powerd_state): the value read by powerd_io_start(), 0 none,
   or the last one given to powerd_state_save(), which queues the write of a changed one. */
int32_t powerd_state_get(int key);
void powerd_state_save(int key, int32_t value);

/* Queues one line, without its newline, for POWERD_CHARGE_LOG (rotated at max bytes). A full
   queue drops the line; the next one written says how many went. */
void powerd_charge_log_line(const char *line, long max);

/* While the screen is off: the writer reclaims /data's blocks ahead of the next saves. A nearly
   full /data otherwise holds one save in twenty, and whoever waits for it, for over a second.
   Off stops it after the block at hand. */
void powerd_io_tidy(bool on);

/* Waits up to timeout_ms for the writer to empty its queue (before a sync and a switch-off): 0,
   or -ETIMEDOUT. */
int powerd_io_flush(unsigned int timeout_ms);

/* An empty file that the next powerd_start() finds and removes: 0 or a negative errno. */
int powerd_leave_mark(const char *path);
#define POWERD_RESTART_MARK FW89_VAR "/.restart"
/* A switch-off with a supply in: the start after it is a charge-only one. A charger that is in already
   gives no new insertion edge after a switch-off. */
#define POWERD_OFFLINE_MARK FW89_VAR "/.offline-charge"

/* Has mediad stop and write its queue, before a sync and a switch-off: 0 or a negative error. */
int powerd_music_save(struct bus *bus, unsigned int timeout_ms);

#endif
