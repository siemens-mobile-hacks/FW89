/* SPDX-License-Identifier: MIT */
/*
 * FW89's host of the CLDC HotSpot VM: the JVMSPI functions the VM calls (jvmspi.h of the
 * phoneME build, doc/java.md) and the loop that runs it in slave mode, as MIDP's host does.
 *
 * The VM is single-threaded and cooperative: its threads are switched by the tick timer of
 * javacall.c. System.exit() is the VM's own JVM_Stop(), and a stop request calls JVM_Stop() from
 * JVMSPI_CheckEvents(), which the VM anticipates: no Java code runs after it, JVM_TimeSlice()
 * returns -2 and JVM_CleanUp() frees the Java heap. JVMSPI_Exit() only reports fatal startup
 * errors there, where the VM cannot continue (NuttX has no longjmp to jump out of it). A stop
 * request is noticed when every Java thread waits: a program that never waits runs until the
 * phone is restarted.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <jvm.h>
#include <jvmspi.h>
#include <pcsl_memory.h>
#include <sni.h>

#include "java/java.h"
#include "java_internal.h"

uint32_t vm_last_ms;

static struct {
	struct bus *bus;
	volatile bool stop;
	bool exited; /* JVMSPI_Exit was called: a fatal error, the VM cannot go on */
	int exit_code;
} running;

void vm_stop(void) {
	running.stop = true;
}

void JVMSPI_PrintRaw(const char *s, int length) {
	java_output_write(s, (size_t)length);
}

void JVMSPI_Exit(int code) {
	running.exit_code = code;
	running.exited = true;
	java_output_notify(running.bus);
}

jboolean JVMSPI_CheckExit(void) {
	return KNI_TRUE;
}

void JVMSPI_DisplayUsage(char *message) {
	java_output_write(message, strlen(message));
	java_output_write("\n", 1);
}

char *JVMSPI_GetSystemProperty(const char *name) {
	if (strcmp(name, "microedition.configuration") == 0)
		return "CLDC-1.1";
	if (strcmp(name, "microedition.platform") == 0)
		return "FW89 (phoneME CLDC HotSpot)";
	if (strcmp(name, "microedition.encoding") == 0)
		return "ISO8859-1";
	if (strcmp(name, "microedition.hostname") == 0)
		return "fw89";
	return NULL;
}

void JVMSPI_SetSystemProperty(const char *name, const char *value) {
	(void)name;
	(void)value;
}

void JVMSPI_FreeSystemProperty(const char *value) {
	(void)value;
}

/* Everything Java is waiting: sleep until the VM wants to run again, in short naps so that a
   stop request is noticed. */
void JVMSPI_CheckEvents(JVMSPI_BlockedThreadInfo *blocked_threads, int blocked_threads_count,
        jlong timeout) {
	(void)blocked_threads;
	(void)blocked_threads_count;
	if (running.stop)
		JVM_Stop(-EINTR);
	if (timeout > 100)
		timeout = 100;
	if (timeout > 0) {
		struct timespec ts = {.tv_sec = timeout / 1000, .tv_nsec = timeout % 1000 * 1000000};
		nanosleep(&ts, NULL);
	}
}

static void report(const char *class_name, int class_len, const char *message) {
	char line[160];
	int n = snprintf(line, sizeof(line), "Uncaught exception: %.*s", class_len, class_name);
	if (message && *message && n > 0)
		snprintf(line + n, sizeof(line) - (size_t)n, ": %s", message);
	java_output_write(line, strlen(line));
	java_output_write("\n", 1);
}

int JVMSPI_HandleUncaughtException(const int isolate_id, const char *exception_class_name,
        const int exception_class_name_length, const char *message, const int flags,
        int *exit_code) {
	(void)isolate_id;
	report(exception_class_name, exception_class_name_length, message);
	if (flags & JVMSPI_LAST_THREAD) {
		*exit_code = 1;
		return JVMSPI_ABORT;
	}
	return JVMSPI_IGNORE;
}

int JVMSPI_HandleOutOfMemory(const int isolate_id, const int limit, const int reserve,
        const int used, const int alloc_size, const int flags, int *exit_code) {
	char line[160];
	(void)isolate_id;
	snprintf(line, sizeof(line), "Out of memory: limit %d reserve %d used %d asked %d\n", limit,
	        reserve, used, alloc_size);
	java_output_write(line, strlen(line));
	if (flags & JVMSPI_LAST_THREAD) {
		*exit_code = 1;
		return JVMSPI_ABORT;
	}
	return JVMSPI_RETRY;
}

int vm_run(struct bus *bus, const char *path, const char *main) {
	jchar classpath[96];
	size_t n = strlen(path);
	struct timespec start, end;
	int code;

	if (n >= sizeof(classpath) / sizeof(classpath[0]))
		return -ENAMETOOLONG;
	for (size_t i = 0; i < n; i++)
		classpath[i] = (jchar)(unsigned char)path[i];
	classpath[n] = 0;

	memset(&running, 0, sizeof(running));
	running.bus = bus;
	clock_gettime(CLOCK_MONOTONIC, &start);
	pcsl_mem_initialize(NULL, JAVA_HEAP_BYTES);
	JVM_Initialize();
	JVM_SetConfig(JVM_CONFIG_SLAVE_MODE, KNI_TRUE);
	JVM_SetConfig(JVM_CONFIG_HEAP_CAPACITY, JAVA_HEAP_BYTES);
	if (JVM_Start(classpath, (char *)main, 0, NULL) != 0) {
		code = running.exited ? running.exit_code : -EINVAL;
		if (JVM_IsStarted())
			JVM_CleanUp();
		pcsl_mem_finalize();
		return code < 0 ? code : -EINVAL;
	}
	for (;;) {
		jlong timeout = JVM_TimeSlice();
		if (timeout <= -2)
			break;
		JVMSPI_BlockedThreadInfo *blocked;
		int count;
		blocked = SNI_GetBlockedThreads(&count);
		JVMSPI_CheckEvents(blocked, count, timeout);
	}
	code = JVM_CleanUp();
	if (running.stop)
		code = -EINTR;
	else if (running.exited)
		code = running.exit_code;
	pcsl_mem_finalize();
	clock_gettime(CLOCK_MONOTONIC, &end);
	vm_last_ms = (uint32_t)(end.tv_sec - start.tv_sec) * 1000u + end.tv_nsec / 1000000u -
	        start.tv_nsec / 1000000u;
	java_output_notify(bus);
	return code;
}
