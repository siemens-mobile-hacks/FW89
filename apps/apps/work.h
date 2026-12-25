/* SPDX-License-Identifier: MIT */
/*
 * One piece of work off the UI thread: run() on a thread below the UI's priority, then done() on
 * the UI thread. Work that is dropped goes on without anyone waiting for it.
 */
#pragma once

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#include <fw89/fw89.h>

struct work;

struct work_def {
	void (*run)(void *arg, const atomic_bool *dropped);
	void (*done)(void *arg);    /* not after work_drop() */
	void (*release)(void *arg); /* frees arg, after done() or once dropped work has ended */
};

/* NULL when the thread can't start: then arg is still the caller's. */
struct work *work_start(fw89_app *app, const struct work_def *def, void *arg);
void work_drop(struct work *w);
/* Waits up to ms for the work and calls its done() (tests). NULL is done. */
bool work_wait(struct work *w, unsigned ms);

/* The attributes of a thread that never holds up a key. */
void work_attr(pthread_attr_t *attr, size_t stack);
