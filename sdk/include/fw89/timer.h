/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*fw89_timer_callback)(void *context);

/* Positive timer ID or negative errno. Runs once on the UI thread, after at least the delay. A zero
 * delay posts to the next turn. Expires before callback. */
int fw89_timer_start_once(
        fw89_app *app, unsigned delay_ms, fw89_timer_callback callback, void *context);

/* Positive timer ID or negative errno. Interval must be nonzero. Coalesce missed ticks. Pause does
 * not cancel the timer. Closing the app does. */
int fw89_timer_start_repeating(
        fw89_app *app, unsigned interval_ms, fw89_timer_callback callback, void *context);

/* As start_repeating, but only while the app owns the front screen. Missed
 * intervals are discarded. Rebuild the screen from current state on return. */
int fw89_timer_start_foreground(
        fw89_app *app, unsigned interval_ms, fw89_timer_callback callback, void *context);

/* Register on the UI thread. The callback runs there on demand, including
 * while minimized. Stop with fw89_timer_stop before freeing its context. */
int fw89_app_listen(fw89_app *app, fw89_timer_callback callback, void *context);

/* Worker safe. Signal a listener or request an early tick of a repeating
 * timer. Repeated signals coalesce. Stopped or expired IDs are harmless.
 * A worker still needs its own lifetime and synchronization for shared data. */
void fw89_app_post(int id);

/* Stops future ticks on the UI thread. Safe from the timer callback. Invalid and expired IDs do
 * nothing. */
void fw89_timer_stop(int timer_id);

/* Monotonic milliseconds modulo 2³². For elapsed time use unsigned subtraction across wraparound.
 */
uint32_t fw89_uptime_ms(void);

#ifdef __cplusplus
}
#endif
