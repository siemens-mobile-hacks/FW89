/* SPDX-License-Identifier: MIT */
/*
 *   fw89 java run JAR MAIN    start the jar's main class on the VM (JAR under /data/Java)
 *   fw89 java midlet PATH     start the MIDlet suite at PATH (anywhere, as Files does; spaces
 *                             as typed), without the UI
 *   fw89 java stop            ask the running VM to stop: "java: stop <ms> ms", how long javad took
 *   fw89 java status          "java: status <state> code <n> ms <n>" and "java: heap free <n>
 *                             largest <n>", the system heap's free bytes and largest block
 *   fw89 java output          "java: output" followed by the VM's output since the last read
 *   fw89 java jazelle probe   the Jazelle registers (doc/java.md "Jazelle")
 *   fw89 java jazelle run [HEX...]
 *                             also runs bytecodes through BXJ (default 1a 06 60 fe) and prints
 *                             how they came back
 *   fw89 java jazelle tests   the back end's experiments, each with what it expects
 *   fw89 java jazelle scan [all]
 *                             every opcode through BXJ once: a map of hardware and software
 *   fw89 java jazelle selftest
 *                             the back end's handlers entered directly, each checked
 *   fw89 java jazelle preempt [je|cv|code]
 *                             a Java loop through BXJ at the lowest priority, poked from here
 *                             (JE cleared, then the configuration, then the code) until it ends
 *   fw89 java jazelle on|off|status
 *                             Jazelle for the next Java runs (/data/fw89var/java/jazelle), and how the
 *                             last one went
 */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <platform/jazelle.h>

#include "bus/bus.h"
#include "java/java.h"

#include "debug_cmd.h"

#define TIMEOUT_MS 2000
/* A stop's two phases (java/java.h), and a second for the answer. */
#define STOP_TIMEOUT_MS (JAVA_MIDLET_STOP_MS + JAVA_VM_STOP_MS + 1000)

static const char *state_name(unsigned state) {
	static const char *const names[] = {"idle", "running", "exited", "failed", "stuck"};
	return state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

#ifndef FW89_SGOLD_FULL /* its image has no Jazelle probe */
static void print_line(const char *line) {
	printf("%s\n", line);
}

static void *loop_thread(void *arg) {
	jazelle_loop_run(arg);
	return NULL;
}

/* Waits up to ms for the loop to end. */
static bool loop_wait(const struct jazelle_loop *l, unsigned ms) {
	for (unsigned i = 0; i < ms / 10 && !jazelle_loop_done(l); i++)
		usleep(10000);
	return jazelle_loop_done(l);
}

static int jazelle_preempt(const char *first) {
	static const char *const names[] = {"je", "cv", "code"};
	int from = 0;
	while (first && from < 3 && strcmp(first, names[from]) != 0)
		from++;
	if (from == 3) {
		printf("java: FAIL usage jazelle preempt [je|cv|code]\n");
		return -1;
	}
	struct jazelle_loop *l = jazelle_loop_new();
	if (!l) {
		printf("java: FAIL a Java run uses Jazelle\n");
		return -1;
	}
	pthread_attr_t attr;
	struct sched_param low = {.sched_priority = 1};
	pthread_attr_init(&attr);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &low);
	pthread_attr_setstacksize(&attr, 2048);
	pthread_t t;
	int err = pthread_create(&t, &attr, loop_thread, l);
	pthread_attr_destroy(&attr);
	if (err) {
		printf("java: FAIL thread %d\n", err);
		return -1;
	}
	/* The loop counts at the lowest priority, so only while this thread sleeps. */
	usleep(200000);
	for (int how = from; how < 3 && !jazelle_loop_done(l); how++) {
		printf("jazelle: preempt: poke %s\n", names[how]);
		fflush(stdout);
		jazelle_loop_poke(l, (enum jazelle_poke)how);
		loop_wait(l, 500);
	}
	jazelle_loop_report(l, print_line);
	if (!jazelle_loop_done(l)) {
		pthread_detach(t);
		printf("java: FAIL\n");
		return -1;
	}
	pthread_join(t, NULL);
	printf("java: OK\n");
	return 0;
}

static int jazelle_switch(const char *how) {
	if (strcmp(how, "on") == 0) {
		int fd = open(JAVA_JAZELLE_FILE, O_WRONLY | O_CREAT, 0644);
		if (fd < 0) {
			printf("java: FAIL %s %d\n", JAVA_JAZELLE_FILE, errno);
			return -1;
		}
		close(fd);
		unlink(JAVA_NOJAZELLE_FILE);
	} else if (strcmp(how, "off") == 0) {
		unlink(JAVA_JAZELLE_FILE);
	}
	struct jazelle_vm_stats st;
	jazelle_vm_stats(&st);
	printf("jazelle: next runs %s (%s %s, %s %s), CPU %s, a run uses it now: %s\n",
	        access(JAVA_JAZELLE_FILE, F_OK) == 0 && access(JAVA_NOJAZELLE_FILE, F_OK) != 0 ? "on"
	                                                                                    : "off",
	        JAVA_JAZELLE_FILE, access(JAVA_JAZELLE_FILE, F_OK) == 0 ? "there" : "absent",
	        JAVA_NOJAZELLE_FILE, access(JAVA_NOJAZELLE_FILE, F_OK) == 0 ? "there" : "absent",
	        jazelle_present() ? "has Jazelle" : "has no Jazelle", jazelle_vm_started() ? "yes" : "no");
	printf("jazelle: last run: %lu preempts, %lu configurations, %lu spills, %lu null, %lu bounds\n",
	        (unsigned long)st.disabled, (unsigned long)st.config_calls, (unsigned long)st.spills,
	        (unsigned long)st.nulls, (unsigned long)st.bounds);
	printf("java: OK\n");
	return 0;
}

static int jazelle(int argc, char *argv[]) {
	uint8_t code[64];
	size_t len = 0;
	if (argc == 3 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0 ||
	                         strcmp(argv[2], "status") == 0))
		return jazelle_switch(argv[2]);
	if (argc >= 3 && strcmp(argv[2], "preempt") == 0 && argc <= 4)
		return jazelle_preempt(argc == 4 ? argv[3] : NULL);
	if (argc >= 3 && (strcmp(argv[2], "tests") == 0 || strcmp(argv[2], "scan") == 0 ||
	                         strcmp(argv[2], "selftest") == 0)) {
		int ret;
		if (strcmp(argv[2], "tests") == 0)
			ret = jazelle_probe_tests(print_line);
		else if (strcmp(argv[2], "scan") == 0)
			ret = jazelle_probe_scan(argc == 4 && strcmp(argv[3], "all") == 0, print_line);
		else
			ret = jazelle_vm_selftest(print_line);
		printf("java: %s\n", ret ? "FAIL" : "OK");
		return ret;
	}
	bool run = argc >= 3 && strcmp(argv[2], "run") == 0;
	if (argc < 3 || (!run && strcmp(argv[2], "probe") != 0) || argc - 3 > (int)sizeof(code)) {
		printf("java: FAIL usage jazelle probe | run [HEX...] | tests | scan [all] | "
		       "selftest | preempt [je|cv|code] | on | off | status\n");
		return -1;
	}
	for (int i = 3; i < argc; i++) {
		char *end;
		unsigned long v = strtoul(argv[i], &end, 16);
		if (*end || v > 0xff) {
			printf("java: FAIL byte %s\n", argv[i]);
			return -1;
		}
		code[len++] = (uint8_t)v;
	}
	int ret = jazelle_probe(run ? code : NULL, len, print_line);
	printf("java: %s\n", ret ? "FAIL" : "OK");
	return ret;
}
#endif

static int output(void) {
	struct bus *b = bus_open(BUS_EP_TEST0, 0);
	char buf[256];
	size_t total = 0, n;
	if (!b)
		return -1;
	printf("java: output\n");
	while ((n = java_output_read(buf, sizeof(buf))) > 0) {
		fwrite(buf, 1, n, stdout);
		total += n;
	}
	java_output_clear_pending();
	printf("\njava: output %lu bytes\n", (unsigned long)total);
	bus_close(b);
	return 0;
}

int java_cmd(int argc, char *argv[]) {
	struct bus *b;
	struct bus_msg reply;
	struct java_req req;
	struct java_status st;
	int n;

	if (argc < 2) {
		printf("java: usage run JAR MAIN | midlet PATH | stop | status | output | jazelle\n"
		       "java: FAIL usage\n");
		return -1;
	}
	if (strcmp(argv[1], "output") == 0)
		return output();
#ifndef FW89_SGOLD_FULL
	if (strcmp(argv[1], "jazelle") == 0)
		return jazelle(argc, argv);
#endif
	b = bus_open(BUS_EP_TEST0, 0);
	if (!b) {
		printf("java: FAIL bus\n");
		return -1;
	}
	if (strcmp(argv[1], "run") == 0 && argc == 4) {
		memset(&req, 0, sizeof(req));
		if (strlen(argv[2]) >= sizeof(req.path) || strlen(argv[3]) >= sizeof(req.main)) {
			printf("java: FAIL too long\n");
			bus_close(b);
			return -1;
		}
		strcpy(req.path, argv[2]);
		strcpy(req.main, argv[3]);
		n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &req, sizeof(req), &reply, TIMEOUT_MS);
	} else if (strcmp(argv[1], "midlet") == 0 && argc >= 3) {
		char path[JAVA_PATH_MAX + 1] = "";
		size_t len = 0;
		for (int i = 2; i < argc && len < sizeof(path); i++)
			len += (size_t)snprintf(path + len, sizeof(path) - len, "%s%s", i > 2 ? " " : "", argv[i]);
		memset(&req, 0, sizeof(req));
		if (len >= sizeof(path) || java_run_path_set(path, &req) != 0) {
			printf("java: FAIL path\n");
			bus_close(b);
			return -1;
		}
		n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &req, sizeof(req), &reply, TIMEOUT_MS);
		java_run_path_clear(req.path);
	} else if (strcmp(argv[1], "stop") == 0) {
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_STOP, NULL, 0, &reply, STOP_TIMEOUT_MS);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		if (n >= 0)
			printf("java: stop %ld ms\n", (long)((t1.tv_sec - t0.tv_sec) * 1000 +
			                                      (t1.tv_nsec - t0.tv_nsec) / 1000000));
	} else if (strcmp(argv[1], "status") == 0) {
		n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, TIMEOUT_MS);
		struct mallinfo mi = mallinfo();
		printf("java: heap free %lu largest %lu\n", (unsigned long)mi.fordblks,
		        (unsigned long)mi.mxordblk);
	} else {
		printf("java: FAIL usage\n");
		bus_close(b);
		return -1;
	}
	bus_close(b);
	if (n < 0) {
		printf("java: FAIL %d\n", n);
		return -1;
	}
	memset(&st, 0, sizeof(st));
	if ((size_t)n >= sizeof(st))
		memcpy(&st, reply.data, sizeof(st));
	if (st.state != JAVA_IDLE || st.code)
		printf("java: status %s code %d ms %lu\n", state_name(st.state), st.code,
		        (unsigned long)st.ms);
	printf("java: %s\n", reply.h.status ? "FAIL" : "OK");
	return reply.h.status;
}
