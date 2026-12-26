/* SPDX-License-Identifier: MIT */
/*
 * "fw89 hang WAY" in debug flash images: a thread of a known name that hangs or crashes the phone,
 * for the crash report's test (test/emu/hang_test.py, doc/logs.md "Crash reports").
 *   loop    hang-loop runs at the UI's priority and never beats
 *   block   hang-block waits for a lock hang-holder has and never gives back
 *   starve  hang-starve runs above the watchdog thread
 *   masked  hang-masked runs with interrupts masked
 *   nested  hang-nested faults, and the report faults in its thread table
 *   badsp   hang-badsp faults with a stack pointer that points nowhere
 *   irq     a timer's handler faults
 *   busy    hang-busy faults while hang-writer fills a file on /data
 *   flash   hang-flash faults inside a command sequence of the flash driver
 */
#include <nuttx/config.h>

#if defined(CONFIG_DEBUG_FEATURES) && !defined(CONFIG_FW89_RAMBOOT)

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kthread.h>
#include <nuttx/mutex.h>
#include <nuttx/sched.h>
#include <nuttx/signal.h>
#include <nuttx/wdog.h>

#include <board.h>
#include <hal/cfi.h>
#include <platform/flashmap.h>
#include <platform/logs.h>
#include <platform/watchdog.h>

#include "fw89_crash.h"

#define NOWHERE     0xDEAD0000u
#define UI_PRIO     100
#define ABOVE_PRIO  225
#define CLIENT_MS   WATCHDOG_CHECK_MS

static mutex_t g_lock = NXMUTEX_INITIALIZER;

static void fault(void) {
	*(volatile uint32_t *)NOWHERE = 1;
}

static void spin(void) {
	for (volatile uint32_t n = 0;; n++)
		;
}

static int loop(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	watchdog_register("hang-loop", CLIENT_MS);
	spin();
	return 0;
}

static int holder(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	nxmutex_lock(&g_lock);
	for (;;)
		nxsig_sleep(60);
	return 0;
}

static int block(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	watchdog_register("hang-block", CLIENT_MS);
	nxmutex_lock(&g_lock);
	return 0;
}

static int starve(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	spin();
	return 0;
}

static int masked(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	up_irq_save();
	spin();
	return 0;
}

static int nested(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	struct tcb_s *t = nxsched_get_tcb(0);

	up_irq_save();
	t->task_state = TSTATE_WAIT_SEM;
	t->waitobj = (void *)NOWHERE;
	fault();
	return 0;
}

static int badsp(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	__asm__ volatile("mov sp, %0\n\tstr r0, [sp]" : : "r"(NOWHERE));
	return 0;
}

static void irq_fault(wdparm_t arg) {
	(void)arg;
	fault();
}

static int writer(int argc, char *argv[]) {
	static uint8_t buf[4096];
	(void)argc;
	(void)argv;
	for (;;) {
		int fd = open("/data/hang-busy.bin", O_WRONLY | O_CREAT | O_TRUNC, 0666);
		for (int i = 0; i < 64; i++, buf[0]++)
			write(fd, buf, sizeof(buf));
		close(fd);
	}
	return 0;
}

static int busy(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	/* Until the driver is in the middle of an operation. */
	nxsig_usleep(500000);
	for (int i = 0; i < 10000 && !hal_cfi_busy(); i++)
		nxsig_usleep(10000);
	fault();
	return 0;
}

static int flash(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	const uint32_t at = fw89_board()->apps_min;
	hal_cfi_lock_state(flashmap_chip(at), at);
	fault();
	return 0;
}

int fw89_hang_test(const char *way) {
	static const struct {
		const char *way, *name;
		int prio;
		main_t run;
	} ways[] = {
	        {"loop", "hang-loop", UI_PRIO, loop},
	        {"block", "hang-holder", UI_PRIO, holder},
	        {"block", "hang-block", UI_PRIO, block},
	        {"starve", "hang-starve", ABOVE_PRIO, starve},
	        {"masked", "hang-masked", UI_PRIO, masked},
	        {"nested", "hang-nested", UI_PRIO, nested},
	        {"badsp", "hang-badsp", UI_PRIO, badsp},
	        {"busy", "hang-writer", 50, writer},
	        {"busy", "hang-busy", UI_PRIO, busy},
	        {"flash", "hang-flash", UI_PRIO, flash},
	};
	int ret = -EINVAL;

	syslog(LOG_INFO, "hang: mark-%s\n", way);
	if (!strcmp(way, "irq")) {
		static struct wdog_s wd;
		return wd_start(&wd, MSEC2TICK(100), irq_fault, 0);
	}
	for (unsigned i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
		if (strcmp(way, ways[i].way))
			continue;
		ret = kthread_create(ways[i].name, ways[i].prio, 4096, ways[i].run, NULL);
		if (ret < 0)
			return ret;
		nxsig_usleep(20000);
		ret = 0;
	}
	return ret;
}

#endif
