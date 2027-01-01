/* SPDX-License-Identifier: MIT */
/* The crash report (fw89_crash.c) and what it takes from the log's ring (fw89_logs.c). */
#ifndef FW89_CRASH_H
#define FW89_CRASH_H

#include <stdbool.h>
#include <stdint.h>

#include <platform/logring.h>

#define CRASH_TEXT 7168u

/* The report in .sram_noinit: an assertion that ended only its thread, and what a restart leaves
 * when EXIT had no place. text is the report's: lines of its own, and the ring's bytes with their
 * stamps (logfmt_run()). */
struct crash_record {
	uint32_t magic;
	uint32_t crc; /* of everything after it */
	uint32_t up_ms, rt_s;
	uint32_t fatal;
	int32_t pid;
	uint32_t pc;
	uint32_t mark; /* the ring's head at the crash */
	char task[32];
	char where[96];
	uint32_t len;
	uint8_t text[CRASH_TEXT];
};
extern struct crash_record g_crash;

void fw89_crash_initialize(void);
/* fw89_hang_test.c, debug images: platform_hang_test(). */
int fw89_hang_test(const char *way);
/* Debug images, for that test: the next report finds no place in EXIT and clears it. */
extern volatile bool fw89_crash_no_exit;
/* The same: every report faults in its stack section. */
extern volatile bool fw89_crash_stack_faults;
bool fw89_crash_valid(void);
/* A thread's assertion: adds NuttX's dump of it, which followed in the ring. */
void fw89_crash_add_dump(void);
/* FW89's firmware info for EXIT (exitlog.h): version, git id, build time, project, board. */
void fw89_crash_info(const char *info[]);

/* fw89_logs.c: the ring, and up to where it is in dmesg.log. */
const struct logring *fw89_logs_ring(uint32_t *written);
/* The console's lines go to the ring from here on, also with the log switched off; thread: the
 * report of an assertion waits for the writer. */
void fw89_logs_crashed(bool thread);
void fw89_logs_stamps(uint32_t *up_ms, uint32_t *rt_s);

#endif
