/* SPDX-License-Identifier: MIT */
/*
 * "fw89 hang WAY" in debug flash images: a thread of a known name that hangs or crashes the phone,
 * for the crash report's test (test/emu/hang_test.py, doc/logs.md "Crash reports").
 *   loop    hang-loop runs at the UI's priority and never beats
 *   block   hang-block waits for a lock hang-holder has and never gives back
 *   abort   hang-abort stores to an unmapped address
 *   assert  hang-assert fails an assertion
 *   starve  hang-starve runs above the watchdog thread
 *   masked  hang-masked runs with interrupts masked
 *   nested  hang-nested faults, and the report faults in its thread table
 *   task    hang-task, an ordinary task, fails an assertion, and the report faults in its stack section
 *   badsp   hang-badsp faults with a stack pointer that points nowhere
 *   irq     a timer's handler faults
 *   busy    hang-busy faults while hang-writer fills a file on /data
 *   flash   hang-flash faults inside a command sequence of the flash driver
 *   noexit  hang-noexit never beats and its report finds no place in EXIT; then the running phone asks
 *           for the charge gate and crashes
 *   off     hang-stuck has the PMIC's lock and never gives it back, then hang-off switches off
 *   sleep   the next deep sleep doesn't wake: no report, only the RTC's mark (hal/rtc.h)
 */
#include <nuttx/config.h>

#if defined(CONFIG_DEBUG_FEATURES) && !defined(CONFIG_FW89_RAMBOOT)

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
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
#include <hal/pmic.h>
#include <hal/sccu.h>
#include <platform/flashmap.h>
#include <platform/logs.h>
#include <platform/power.h>
#include <platform/watchdog.h>

#include "fw89_crash.h"

#define NOWHERE     0xDEAD0000u
#define UI_PRIO     100
#define ABOVE_PRIO  225
#define CLIENT_MS   WATCHDOG_CHECK_MS

static mutex_t g_lock = NXMUTEX_INITIALIZER;

static noinline_function void fault(void) {
	*(volatile uint32_t *)NOWHERE = 1;
}

static void spin(void) {
	for (volatile uint32_t n = 0;; n++)
		;
}

static int hang_loop(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	watchdog_register("hang-loop", CLIENT_MS);
	spin();
	return 0;
}

static int hang_holder(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	nxmutex_lock(&g_lock);
	for (;;)
		nxsig_sleep(60);
	return 0;
}

static int hang_block(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	watchdog_register("hang-block", CLIENT_MS);
	nxmutex_lock(&g_lock);
	return 0;
}

static int hang_abort(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	fault();
	return 0;
}

/* A kernel thread's failed assertion stops the phone; a task's only leaves its report. */
static int hang_assert(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	PANIC();
	return 0;
}

static int hang_starve(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	spin();
	return 0;
}

static int hang_masked(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	up_irq_save();
	spin();
	return 0;
}

static int hang_nested(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	struct tcb_s *t = nxsched_get_tcb(0);

	up_irq_save();
	t->task_state = TSTATE_WAIT_SEM;
	t->waitobj = (void *)NOWHERE;
	fault();
	return 0;
}

static int hang_task(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	fw89_crash_stack_faults = true;
	PANIC();
	return 0;
}

static int hang_badsp(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	__asm__ volatile("mov sp, %0\n\tstr r0, [sp]" : : "r"(NOWHERE));
	return 0;
}

static void hang_irq(wdparm_t arg) {
	(void)arg;
	fault();
	__asm__ volatile(""); /* no tail call: the report has to lead here */
}

static int hang_writer(int argc, char *argv[]) {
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

static int hang_busy(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	/* Until the driver is in the middle of an operation. */
	nxsig_usleep(500000);
	for (int i = 0; i < 10000 && !hal_cfi_busy(); i++)
		nxsig_usleep(10000);
	fault();
	return 0;
}

static int hang_flash(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	const uint32_t at = fw89_board()->apps_min;
	hal_cfi_lock_state(flashmap_chip(at), at);
	fault();
	return 0;
}

static int hang_noexit(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	fw89_crash_no_exit = true;
	watchdog_register("hang-noexit", CLIENT_MS);
	while (fw89_crash_no_exit)
		nxsig_usleep(10000);
	hal_pmic_charge_uc_high();
	syslog(LOG_INFO, "hang: gate=%d\n", hal_pmic_charge_uc_is_high());
	fault();
	return 0;
}

static int hang_stuck(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	hal_pmic_stick();
	return 0;
}

static int hang_off(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	power_off();
	return 0;
}

int fw89_hang_test(const char *way) {
	static const struct {
		const char *way, *name;
		int prio;
		main_t run;
	} ways[] = {
	        {"loop", "hang-loop", UI_PRIO, hang_loop},
	        {"block", "hang-holder", UI_PRIO, hang_holder},
	        {"block", "hang-block", UI_PRIO, hang_block},
	        {"abort", "hang-abort", UI_PRIO, hang_abort},
	        {"assert", "hang-assert", UI_PRIO, hang_assert},
	        {"starve", "hang-starve", ABOVE_PRIO, hang_starve},
	        {"masked", "hang-masked", UI_PRIO, hang_masked},
	        {"nested", "hang-nested", UI_PRIO, hang_nested},
	        {"task", "hang-task", UI_PRIO, hang_task},
	        {"badsp", "hang-badsp", UI_PRIO, hang_badsp},
	        {"busy", "hang-writer", 50, hang_writer},
	        {"busy", "hang-busy", UI_PRIO, hang_busy},
	        {"flash", "hang-flash", UI_PRIO, hang_flash},
	        {"noexit", "hang-noexit", UI_PRIO, hang_noexit},
	        {"off", "hang-stuck", UI_PRIO, hang_stuck},
	        {"off", "hang-off", UI_PRIO, hang_off},
	};
	int ret = -EINVAL;

	syslog(LOG_INFO, "hang: mark-%s\n", way);
	if (!strcmp(way, "sleep")) {
		hal_sccu_sleep_stick();
		return 0;
	}
	if (!strcmp(way, "irq")) {
		static struct wdog_s wd;
		return wd_start(&wd, MSEC2TICK(100), hang_irq, 0);
	}
	for (unsigned i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
		if (strcmp(way, ways[i].way))
			continue;
		ret = ways[i].run == hang_task
		              ? task_create(ways[i].name, ways[i].prio, 4096, ways[i].run, NULL)
		              : kthread_create(ways[i].name, ways[i].prio, 4096, ways[i].run, NULL);
		if (ret < 0)
			return ret;
		nxsig_usleep(20000);
		ret = 0;
	}
	return ret;
}

#endif
