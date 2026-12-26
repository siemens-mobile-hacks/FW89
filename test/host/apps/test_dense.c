/* SPDX-License-Identifier: MIT */
/* apps/developer/dense.c: a crash's record, log lines and NuttX dump on a wide and a narrow screen;
 * "test_dense FILE [narrow]" prints FILE's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dense.h"

#define UP(s) "2026-12-26 08:37:50 up=5.480 " s "\n"

static const char report[] =
        "Data_Abort! Address: 0xA05772FC\n"
        "addr a05772fc cpsr 0000007f id 52\n"
        "r0  00000000 00000000\n"
        "r2  0000dead 30000000\n"
        "r4  a83c220a 00000000\n"
        "r6  00000002 00000000\n"
        "\ntask: fw89_main\n\nlast lines:\n"
        "2026-12-26 08:37:46 up=1.960 telephony: searching\n"
        "2026-12-26 08:37:47 up=2.010 r4 is not a register line\n"
        "2026-12-26 09:00:00 up=3.000 the clock was set\n"
        "2026-12-26 09:00:02 up=4.850 input: END released\n"
        "\ndump:\n" UP("dump_assert_info: Assertion failed panic: task: fw89_main") UP(
                "up_dump_register: R0: 00000000 R1: 00000000 R2: 0000dead  R3: 30000000")
                UP("up_dump_register: R4: a83c220a R5: 00000000 R6: 00000002  R7: 00000001") UP(
                        "up_dump_register: CPSR: 0000007f") UP("dump_stackinfo: User Stack:")
                        UP("dump_stackinfo:   base: 0xa83ba3b0") UP("dump_stackinfo:     sp: "
                                                                    "0xa83c2158") UP(
                                "stack_dump: 0xa83c2138: 00000000 00000001 00000002 00000224 "
                                "a83c2158 a80e3308 a05772fc 0000007f")
                                UP("stack_dump: 0xa83c2158: deadbeef deadbeef deadbeef deadbeef "
                                   "deadbeef deadbeef deadbeef deadbeef") UP(
                                        "stack_dump: 0xa83c2178: deadbeef deadbeef deadbeef "
                                        "deadbeef deadbeef deadbeef deadbeef 00000000")
                                        UP("dump_task:       0     0   0 FIFO     Kthread -   "
                                           "Ready   0xa80f0018      2024   Idle_Task") "cut li";

static const char wide[] = "Data_Abort! Address: 0xA05772FC\n"
                           "addr a05772fc cpsr 0000007f id 52\n"
                           "r0  00000000 00000000 0000dead 30000000\n"
                           "r4  a83c220a 00000000 00000002 00000000\n"
                           "task: fw89_main\nlast lines:\n"
                           "2026-12-26 08:37:46 up=1.960 telephony: searching\n"
                           "2.010 r4 is not a register line\n"
                           "2026-12-26 09:00:00 up=3.000 the clock was set\n"
                           "4.850 input: END released\n"
                           "dump:\n"
                           "Assertion failed panic: task: fw89_main\n"
                           "r4  a83c220a 00000000 00000002 00000001\n"
                           "CPSR: 0000007f\n"
                           "User Stack: base: 0xa83ba3b0 sp: 0xa83c2158\n"
                           "stack a83c2138\n"
                           "138 00000000 00000001 00000002 00000224\n"
                           "148 a83c2158 a80e3308 a05772fc 0000007f\n"
                           "158 deadbeef deadbeef deadbeef deadbeef\n"
                           "*\n"
                           "188 deadbeef deadbeef deadbeef 00000000\n"
                           "0 0 0 FIFO Kthread - Ready 0xa80f0018 2024 Idle_Task\n"
                           "cut li\n";

static const char narrow[] = "r0  00000000 00000000\nr2  0000dead 30000000\nr4  a83c220a "
                             "00000000\nr6  00000002 00000000\n"
                             "task: fw89_main\n";

int main(int argc, char *argv[]) {
	static char in[65536], out[65536];
	if (argc > 1) {
		FILE *f = fopen(argv[1], "r");
		if (!f)
			return 2;
		in[fread(in, 1, sizeof(in) - 1, f)] = 0;
		dense(in, out, sizeof(out), argc < 3);
		fputs(out, stdout);
		return 0;
	}
	int fail = 0;
	dense(report, out, sizeof(out), true);
	if (strcmp(out, wide)) {
		printf("wide:\n%s", out);
		fail = 1;
	}
	dense(report, out, sizeof(out), false);
	if (!strstr(out, narrow) || !strstr(out, "\nr6  00000002 00000001\nCPSR") ||
	        !strstr(out, "\n138 00000000 00000001\n140 00000002 00000224\n") ||
	        strstr(out, "\nr4  a83c220a 00000000\nr6  00000002 00000001")) {
		printf("narrow:\n%s", out);
		fail = 1;
	}
	for (size_t n = 1; n < sizeof(wide); n++) {
		char *small = malloc(n);
		dense(report, small, n, true);
		if (strlen(small) != n - 1 || (n > 1 && memcmp(small, wide, n - 2))) {
			printf("cut to %zu: %s\n", n, small);
			fail = 1;
		}
		free(small);
		if (fail)
			break;
	}
	puts(fail ? "test_dense: FAIL" : "test_dense: ok");
	return fail;
}
