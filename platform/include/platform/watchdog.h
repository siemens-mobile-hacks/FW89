/* SPDX-License-Identifier: MIT */
/*
 * FW89's watchdog policy (doc/hw/watchdog.md, "FW89's policy"). Threads whose hang should end in a
 * switch-off register with a timeout and beat at least that often. The watchdog thread calls
 * watchdog_check() every WATCHDOG_CHECK_MS; a client that waits for an event says so
 * (watchdog_idle()) and is not checked meanwhile; while every registered thread is alive, it lets
 * the PMIC watchdog be served for WATCHDOG_LEASE_MS more. When one misses its heartbeat, a
 * report of it goes into the EXIT log (platform_hang_report()), then serving stops: the PMIC
 * switches the phone off within 3 s (fact 21). If the watchdog thread itself stops running, the
 * lease runs out, which the OS tick sees and does the same.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The stock serves its PMIC watchdog every 2.2 s (doc/hw/watchdog.md fact 16): each check serves
   it (hal_pmic_wdt_serve()), at deadlines 2.18 s apart so that a toggle comes at most 2.2 s
   (HAL_PMIC_WDT_MAX_US) after the last with up to two ticks of wake-up latency; the lease
   outlasts two checks. */
#define WATCHDOG_CHECK_MS 2180u
#define WATCHDOG_LEASE_MS 5000u
/* Until the watchdog thread runs, the boot gets this long. */
#define WATCHDOG_BOOT_LEASE_MS 30000u
#define WATCHDOG_MAX_CLIENTS   8

/* From the thread to be watched. Returns an id for watchdog_beat(), or -ENOSPC. timeout_ms >= WATCHDOG_CHECK_MS. */
int watchdog_register(const char *name, uint32_t timeout_ms);
void watchdog_unregister(int id);
/* Safe from any thread; cheap. */
void watchdog_beat(int id);
/* The client waits for an event (a key, a message) with no timeout: it is not checked until
   its next watchdog_beat(), which it gives when the wait ends. */
void watchdog_idle(int id);

/* A client that waits with watchdog_idle() is still caught when it hangs in its wait
   (doc/hw/watchdog.md, "Idle clients"), given its event source:
   - pending(ctx): whether input waits for the thread, asked without taking it and without
     poll() (a driver may have one poll slot, the client's own): bus_pending(), FIONREAD.
     Input seen at a check and still unanswered (no beat since) WATCHDOG_EVENT_MS later is a
     hang: "event not handled".
   - ping(ctx): wakes the thread through that source (as a producer would). A client idle and
     without a beat for WATCHDOG_PING_MS gets one at a check, and must beat within
     WATCHDOG_LEASE_MS: else "no answer to ping".
   Both run on the watchdog thread, must not block, and must be safe while the client runs. */
#define WATCHDOG_EVENT_MS 10000u
#define WATCHDOG_PING_MS  180000u
struct watchdog_source {
	bool (*pending)(void *ctx);
	void (*ping)(void *ctx);
	void *ctx;
};
/* Before the client's first watchdog_idle(); src stays valid until watchdog_unregister(). */
void watchdog_source(int id, const struct watchdog_source *src);

/* Client i (0 .. WATCHDOG_MAX_CLIENTS - 1): false for a free slot. longest_ms is the longest gap
   between its heartbeats, the current one included, since it registered or since
   watchdog_reset_longest() (fw89 wdt). */
bool watchdog_client(int i, const char **name, uint32_t *timeout_ms, uint32_t *longest_ms);
void watchdog_reset_longest(void);

/* One check; returns false once serving has stopped. Called by the watchdog thread only. */
bool watchdog_check(void);
/* Permanently stop servicing the watchdog after a power-off request. */
void watchdog_shutdown(void);
/* Serving ended with watchdog_shutdown(), not with a hang. */
bool watchdog_shut_down(void);
