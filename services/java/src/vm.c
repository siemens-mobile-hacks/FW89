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
#include <unistd.h>

#include <jvm.h>
#include <jvmspi.h>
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
	midp_wake();
}

void JVMSPI_PrintRaw(const char *s, int length) {
	java_output_write(s, (size_t)length);
#ifdef FW89_DEBUG
	/* Debug images also log what the VM says: its error reports stop the phone, and the
	 emulator tests expect a program's lines on the console. */
	fwrite(s, 1, (size_t)length, stdout);
	fflush(stdout);
#endif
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

/* Everything Java is waiting. The VM's own timer may want the thread back in timeout ms
   (-1: no limit); a MIDlet's event loop that waits in getEvent() is unblocked by its event or
   its deadline; a stop request or an event wakes the wait. The VM's scheduler is checked
   again before the VM runs on. */
void JVMSPI_CheckEvents(JVMSPI_BlockedThreadInfo *blocked_threads, int blocked_threads_count,
        jlong timeout) {
	midp_events_check(blocked_threads, blocked_threads_count);
	if (running.stop)
		JVM_Stop(-EINTR);
	long ms = midp_next_deadline();
	if (timeout >= 0 && (ms < 0 || timeout < ms))
		ms = timeout;
	/* The wait ends by itself at least every second: a deadline the VM keeps to itself
	   must not be missed. */
	if (ms < 0 || ms > 1000)
		ms = 1000;
	midp_wait(ms);
	midp_events_check(blocked_threads, blocked_threads_count);
	if (running.stop)
		JVM_Stop(-EINTR);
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
	jchar classpath[160];
	char cp[160];
	char suite[40];
	char *argv[2];
	struct timespec start, end;
	bool midlet = main[0] == 0;
	size_t n;
	int code;

	/* The suite's name, for the record stores' directory: the jar's name without ".jar". */
	const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	n = strlen(base);
	if (n >= sizeof(suite)) {
		code = -ENAMETOOLONG;
		goto out;
	}
	strcpy(suite, base);
	if (n > 4 && strcmp(suite + n - 4, ".jar") == 0)
		suite[n - 4] = 0;

	if (midlet) {
		midp_set_suite(suite);
		snprintf(cp, sizeof(cp), "%s;%s", path, JAVA_MIDP_JAR);
	}
	else
		snprintf(cp, sizeof(cp), "%s", path);
	n = strlen(cp);
	if (n >= sizeof(classpath) / sizeof(classpath[0])) {
		code = -ENAMETOOLONG;
		goto out;
	}
	for (size_t i = 0; i < n; i++)
		classpath[i] = (jchar)(unsigned char)cp[i];
	classpath[n] = 0;

	memset(&running, 0, sizeof(running));
	running.bus = bus;
	clock_gettime(CLOCK_MONOTONIC, &start);
	size_t heap = midlet ? JAVA_MIDP_HEAP_BYTES : JAVA_HEAP_BYTES;
	midp_events_clear();
#ifdef FW89_DEBUG
	/* A file named "trace" in JAVA_DIR switches on the VM's trace of the classes and the
	   jars it loads; the debug console shows it (JVMSPI_PrintRaw). */
	if (access(JAVA_TRACE_FILE, F_OK) == 0) {
		extern bool Verbose, VerboseClassLoading, TraceClassLoading, TraceJarCache;
		Verbose = VerboseClassLoading = TraceClassLoading = TraceJarCache = true;
	}
#endif
	JVM_Initialize();
	JVM_SetConfig(JVM_CONFIG_SLAVE_MODE, KNI_TRUE);
	JVM_SetConfig(JVM_CONFIG_HEAP_CAPACITY, heap);
	/* The MIDlet launcher gets the suite's name and the jar's path. */
	argv[0] = suite;
	argv[1] = (char *)path;
	if (JVM_Start(classpath, (char *)(midlet ? JAVA_MIDP_MAIN : main), midlet ? 2 : 0,
	        midlet ? argv : NULL) != 0) {
		code = running.exited ? running.exit_code : -EINVAL;
		if (JVM_IsStarted())
			JVM_CleanUp();
		if (code > 0)
			code = -EINVAL;
		goto out;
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
out:
	clock_gettime(CLOCK_MONOTONIC, &end);
	vm_last_ms = (uint32_t)(end.tv_sec - start.tv_sec) * 1000u + end.tv_nsec / 1000000u -
	        start.tv_nsec / 1000000u;
	java_output_notify(bus);
	return code;
}
