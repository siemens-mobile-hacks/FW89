/* SPDX-License-Identifier: MIT */
/*
 * The javacall functions that the VM's javacall port (cldc/src/vm/os/javacall) and PCSL call, on
 * POSIX (doc/java.md): time, printing, the tick timer and the heap. The rest of javacall (mutexes,
 * conditions, sockets, files) isn't needed: FW89's MIDP has its own natives (midp.c).
 */
#include <pthread.h>
#include <stdbool.h>
#include "java_internal.h"
#include <sched.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <javacall_defs.h>
#include <javacall_memory.h>
#include <javacall_os.h>
#include <platform/cache.h>
#include <platform/jazelle.h>

#include "java/java.h"
#include "java_internal.h"

/* javacall_time.h needs javacall_int64 and javacall_uint64, which javacall_platform_defs.h of
   the javacall output directory defines. */
#include <javacall_time.h>

void javacall_os_initialize(void) {
}

/* javacall_logging.h: the printf formats of javacall_int64 and javacall_uint64. */
const char *javacall_jlong_format_specifier(void) {
	return "%lld";
}

const char *javacall_julong_format_specifier(void) {
	return "%llu";
}

void javacall_os_dispose(void) {
}

/* The dynamic compiler's code, written into the Java heap, and code it patches or moves. */
void javacall_os_flush_icache(unsigned char *address, int size) {
	if (size > 0)
		cache_code_sync(address, (size_t)size);
}

void javacall_print(const char *s) {
	java_output_write(s, strlen(s));
}

void javacall_print_chars(const char *s, int length) {
	java_output_write(s, (size_t)length);
}

static struct {
	javacall_callback_func fn;
	javacall_handle handle;
	int ms;
	volatile int running;
	pthread_t thread;
} timer;

/* The VM's time slice: a thread of its own calls back every ms milliseconds. The tick is what
   makes a Java thread that never waits give the VM's loop back (the interpreter checks it at
   every branch), and so what lets a stop reach such a thread. */
static pthread_mutex_t tick_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t tick_resume = PTHREAD_COND_INITIALIZER;
static bool parked;
void vm_park_ticks(bool pause) {
	pthread_mutex_lock(&tick_lock);
	parked = pause;
	if (!pause)
		pthread_cond_signal(&tick_resume);
	pthread_mutex_unlock(&tick_lock);
}
static void *tick(void *arg) {
	(void)arg;
	while (timer.running) {
		pthread_mutex_lock(&tick_lock);
		while (parked && timer.running)
			pthread_cond_wait(&tick_resume, &tick_lock);
		pthread_mutex_unlock(&tick_lock);
		if (!timer.running)
			break;
		timer.fn(timer.handle);
		/* A Java thread in Jazelle state never reaches the interpreter's check of the tick:
		   with JE clear it goes on in software (hal/jazelle_vm.h) and sees it at its next
		   branch. The VM's loop sets JE again before the next time slice (vm.c). */
		jazelle_vm_preempt();
		usleep((useconds_t)timer.ms * 1000u);
	}
	return NULL;
}

javacall_result javacall_time_initialize_timer(int wakeup_in_milliseconds_from_now,
        javacall_bool cyclic, javacall_callback_func func, javacall_handle *handle) {
	if (timer.running || !cyclic)
		return JAVACALL_FAIL;
	timer.fn = func;
	timer.handle = handle;
	timer.ms = wakeup_in_milliseconds_from_now > 0 ? wakeup_in_milliseconds_from_now : 1;
	timer.running = 1;
	/* Above the VM's thread, which starts it: NuttX gives a thread made without attributes
	 * its creator's priority and has no time slicing, so a tick at the VM's priority waited
	 * behind a Java thread that never waits, and that thread never saw a tick. */
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = JAVA_TICK_PRIORITY};
	pthread_attr_init(&attr);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int ret = pthread_create(&timer.thread, &attr, tick, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		timer.running = 0;
		return JAVACALL_FAIL;
	}
	return JAVACALL_OK;
}

javacall_result javacall_time_finalize_timer(javacall_handle handle) {
	(void)handle;
	if (timer.running) {
		timer.running = 0;
		vm_park_ticks(false);
		pthread_join(timer.thread, NULL);
	}
	return JAVACALL_OK;
}

void javacall_time_suspend_ticks(javacall_handle handle) {
	(void)handle;
}

void javacall_time_resume_ticks(javacall_handle handle) {
	(void)handle;
}

void javacall_time_sleep(javacall_uint64 ms) {
	usleep((useconds_t)ms * 1000u);
}

char *javacall_time_get_local_timezone(void) {
	return "GMT";
}

javacall_int64 javacall_time_get_milliseconds_since_1970(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (javacall_int64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

javacall_int64 javacall_time_get_monotonic_clock_counter(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (javacall_int64)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

javacall_int64 javacall_time_get_monotonic_clock_frequency(void) {
	return 1000000000;
}

void *javacall_memory_heap_allocate(long size, long *out_size) {
	void *p = malloc((size_t)size);
	if (out_size)
		*out_size = p ? size : 0;
	return p;
}

void javacall_memory_heap_deallocate(void *heap) {
	free(heap);
}
