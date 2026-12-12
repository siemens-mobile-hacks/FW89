/* SPDX-License-Identifier: MIT */
/*
 *   fw89 java run JAR MAIN    start the jar's main class on the VM (JAR under /data/java)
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
 */
#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static void print_line(const char *line) {
	printf("%s\n", line);
}

static int jazelle(int argc, char *argv[]) {
	uint8_t code[64];
	size_t len = 0;
	bool run = argc >= 3 && strcmp(argv[2], "run") == 0;
	if (argc < 3 || (!run && strcmp(argv[2], "probe") != 0) || argc - 3 > (int)sizeof(code)) {
		printf("java: FAIL usage jazelle probe | jazelle run [HEX...]\n");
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
	if (strcmp(argv[1], "jazelle") == 0)
		return jazelle(argc, argv);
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
		if (len >= sizeof(path) || java_run_path_set(path) != 0) {
			printf("java: FAIL path\n");
			bus_close(b);
			return -1;
		}
		strcpy(req.path, JAVA_REQ_PATH);
		n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &req, sizeof(req), &reply, TIMEOUT_MS);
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
