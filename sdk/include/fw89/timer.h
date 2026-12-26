/* SPDX-License-Identifier: MIT */
/*
 * Time on the UI thread: timers, the clock and its text. (Named timer.h rather than the brief's
 * time.h, so that it can't be mistaken for <time.h>.)
 *
 * Timer callbacks run on the UI thread between key and screen updates, never during a build. A
 * timer belongs to an app and is stopped when the app closes. The clock is the one the UI shows:
 * debug builds may fix it with the test configuration (clock=, date=), so screenshots repeat.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/app.h>

typedef struct fw89_timer fw89_timer;

/* Calls fn(ctx) after ms milliseconds, and every ms milliseconds after that if repeat. NULL
   without memory. */
fw89_timer *fw89_timer_start(
        fw89_app *app, unsigned ms, bool repeat, void (*fn)(void *ctx), void *ctx);
/* Stops it; t may be NULL. A one-shot timer that has fired is stopped already: don't stop it
   again. */
void fw89_timer_stop(fw89_timer *t);

/* Milliseconds since start, for measuring time on the UI thread. */
uint32_t fw89_ms(void);

#define FW89_STRUCT_V_DATETIME 1
struct fw89_datetime {
	int year;
	int mon;  /* 1-12 */
	int mday; /* 1-31 */
	int wday; /* 0 Sunday - 6 Saturday */
	int hour, min;
};

void fw89_now(struct fw89_datetime *t);
/* Sets the clock to t, in the time fw89_now gives (the time zone setting applies; wday is
   ignored). 0, -EINVAL for a date or time that doesn't exist, or the error of setting it. */
int fw89_time_set(const struct fw89_datetime *t);
/* Asks an internet time server for the time once and sets the clock by it, in the background. It
   costs data: only when the user asks for it. 0, -EBUSY while one runs, or -errno. (SDK 0.73) */
int fw89_time_sync_start(void);
/* How it went: -EAGAIN while it runs, 0 (also before the first), or -errno: -EHOSTUNREACH without
   an address of the server, -ETIMEDOUT without an answer, -EBADMSG for one that can't be right,
   -ECANCELED when the user set the clock meanwhile, which then stays. */
int fw89_time_sync_result(void);
/* The clock as the status bar shows it: "14:41", or "2:41 PM" with the 12-hour setting. */
void fw89_format_clock(char *buf, size_t len);
/* The date as the idle screen shows it, in the interface language: "Sun, 6 Dec". */
void fw89_format_date(char *buf, size_t len);
/* A Unix time in the phone's time zone and clock setting. Short: "14:41" today, "6 Dec" this year,
   else "06.12.2025"; in full: "Sun, 6 Dec 2026, 14:41". "" for 0. (SDK 0.73) */
void fw89_format_when(char *buf, size_t len, uint32_t when, bool full);
/* A Unix time in the phone's time zone, with the summer time of that day. (SDK 0.82) */
int fw89_local_time(uint32_t when, struct fw89_datetime *t);
/* The regions of FW89_SYS_TIME_REGION, from west to east: the nth's number (n from 0), or 0 after
   the last; a region's largest city in the interface language, or NULL; its UTC offset in minutes
   now. (SDK 0.82) */
unsigned fw89_region_at(unsigned n);
const char *fw89_region_name(unsigned region);
int fw89_region_offset(unsigned region);
