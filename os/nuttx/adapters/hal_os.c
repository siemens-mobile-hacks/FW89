/* SPDX-License-Identifier: MIT */
/* hal/os.h on NuttX (doc/architecture.md section 2). Compiled into the chip's library. */
#include <nuttx/config.h>

#include <assert.h>
#include <errno.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/cache.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/mutex.h>
#include <nuttx/sched.h>
#include <nuttx/semaphore.h>
#include <nuttx/signal.h>
#include <nuttx/syslog/syslog.h>
#include <nuttx/wdog.h>

#include <hal/os.h>
#include <platform/flashmap.h>
#include <platform/logs.h>
#include <platform/sgold_storage.h>
#include <hal/stm.h>

#include "chip.h"

static_assert(sizeof(sem_t) <= HAL_OS_OPAQUE_SIZE, "sem_t does not fit hal_sem_t");
static_assert(_Alignof(sem_t) <= HAL_OS_OPAQUE_ALIGN, "sem_t needs more alignment");
static_assert(sizeof(mutex_t) <= HAL_OS_OPAQUE_SIZE, "mutex_t does not fit hal_mutex_t");
static_assert(_Alignof(mutex_t) <= HAL_OS_OPAQUE_ALIGN, "mutex_t needs more alignment");
static_assert(HAL_DCACHE_LINE == 32, "ARM926EJ-S cache line");

#define LOG_LINE_MAX 160

struct irq_slot {
	hal_irq_handler_t handler;
	void *arg;
};

static struct irq_slot g_irq_slots[NR_IRQS];

static int irq_trampoline(int irq, void *context, void *arg) {
	const struct irq_slot *slot = arg;

	UNUSED(context);
	slot->handler(irq, slot->arg);
	return OK;
}

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	if (irq <= 0 || irq >= NR_IRQS || handler == NULL)
		return -EINVAL;

	irqstate_t flags = up_irq_save();
	g_irq_slots[irq].handler = handler;
	g_irq_slots[irq].arg = arg;
	int ret = irq_attach(irq, irq_trampoline, &g_irq_slots[irq]);
	up_irq_restore(flags);
	return ret;
}

void hal_irq_enable(int irq) {
	up_enable_irq(irq);
}

void hal_irq_disable(int irq) {
	up_disable_irq(irq);
}

int hal_irq_set_prio(int irq, int prio) {
#ifdef CONFIG_ARCH_IRQPRIO
	return up_prioritize_irq(irq, prio);
#else
	UNUSED(irq);
	UNUSED(prio);
	return -ENOSYS;
#endif
}

hal_irqstate_t hal_irq_save(void) {
	return up_irq_save();
}

void hal_irq_restore(hal_irqstate_t state) {
	up_irq_restore(state);
}

void hal_udelay(uint32_t us) {
	up_udelay(us);
}

void hal_msleep(uint32_t ms) {
	if (ms >= 1000)
		nxsig_sleep(ms / 1000);
	if (ms % 1000)
		nxsig_usleep((ms % 1000) * 1000);
}

int hal_os_thread_id(void) {
	return nxsched_gettid();
}

/* The images without fw89_crash.c's: a RAM boot's, the NSH ones. */
__attribute__((weak)) void platform_hang_report(
        enum platform_hang how, const char *what, int tid, const uint32_t *regs) {
	UNUSED(how);
	UNUSED(what);
	UNUSED(tid);
	UNUSED(regs);
}

__attribute__((weak)) int platform_hang_test(const char *way) {
	UNUSED(way);
	return -ENOSYS;
}

uint64_t hal_time_us(void) {
	return hal_stm_us64();
}

static mutex_t *os_mutex(hal_mutex_t *m) {
	return (mutex_t *)m->opaque;
}

static sem_t *os_sem(hal_sem_t *s) {
	return (sem_t *)s->opaque;
}

void hal_mutex_init(hal_mutex_t *m) {
	nxmutex_init(os_mutex(m));
}

void hal_mutex_destroy(hal_mutex_t *m) {
	nxmutex_destroy(os_mutex(m));
}

void hal_mutex_lock(hal_mutex_t *m) {
	nxmutex_lock(os_mutex(m));
}

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	return nxmutex_timedlock(os_mutex(m), timeout_ms) == OK;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	nxmutex_unlock(os_mutex(m));
}

void hal_sem_init(hal_sem_t *s, unsigned int value) {
	nxsem_init(os_sem(s), 0, (int32_t)value);
}

void hal_sem_destroy(hal_sem_t *s) {
	nxsem_destroy(os_sem(s));
}

void hal_sem_wait(hal_sem_t *s) {
	nxsem_wait_uninterruptible(os_sem(s));
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t timeout_ms) {
	return nxsem_tickwait_uninterruptible(os_sem(s), MSEC2TICK(timeout_ms)) == OK;
}

void hal_sem_post(hal_sem_t *s) {
	nxsem_post(os_sem(s));
}

void hal_sched_hold(bool on) {
	if (on)
		sched_lock();
	else
		sched_unlock();
}

void hal_sched_yield(void) {
	sched_yield();
}

struct os_timer {
	struct wdog_s wd;
	void (*fn)(void *arg);
	void *arg;
};

static_assert(sizeof(struct os_timer) <= HAL_TIMER_SIZE, "os_timer does not fit hal_timer_t");
static_assert(_Alignof(struct os_timer) <= HAL_OS_OPAQUE_ALIGN, "os_timer needs more alignment");

static void timer_expired(wdparm_t arg) {
	struct os_timer *t = (struct os_timer *)arg;
	t->fn(t->arg);
}

void hal_timer_init(hal_timer_t *t, void (*fn)(void *arg), void *arg) {
	*(struct os_timer *)t->opaque = (struct os_timer){.fn = fn, .arg = arg};
}

void hal_timer_start(hal_timer_t *t, uint32_t ms) {
	struct os_timer *o = (struct os_timer *)t->opaque;
	wd_start(&o->wd, MSEC2TICK(ms), timer_expired, (wdparm_t)o);
}

void hal_timer_stop(hal_timer_t *t) {
	wd_cancel(&((struct os_timer *)t->opaque)->wd);
}

void hal_dcache_clean(const void *addr, size_t len) {
	pmb887x_dcache_clean((uintptr_t)addr, (uintptr_t)addr + len);
}

void hal_dcache_invalidate(void *addr, size_t len) {
	up_invalidate_dcache((uintptr_t)addr, (uintptr_t)addr + len);
}

void hal_code_sync(const void *addr, size_t len) {
	pmb887x_code_sync((uintptr_t)addr, (uintptr_t)addr + len);
}

void *hal_dma_alloc(size_t size) {
	size_t rounded = (size + HAL_DCACHE_LINE - 1) & ~(size_t)(HAL_DCACHE_LINE - 1);

	return kmm_memalign(HAL_DCACHE_LINE, rounded);
}

void hal_dma_free(void *p) {
	kmm_free(p);
}

bool hal_dma_reachable(const void *addr, size_t len) {
#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
	return !pmb887x_paging_overlaps((uintptr_t)addr, len);
#else
	(void)addr;
	(void)len;
	return true;
#endif
}

/* The line and its LF go to the channel in one syslog_write(), whatever SYSLOG_BUFSIZE is (a
   syslog() line longer than it is written in pieces, another thread's output between them). */
void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	static const int priority[] = {LOG_ERR, LOG_WARNING, LOG_INFO, LOG_DEBUG};
	char line[LOG_LINE_MAX + 1];
	int len;

	if (!(setlogmask(0) & LOG_MASK(priority[level <= HAL_LOG_DEBUG ? level : HAL_LOG_DEBUG])))
		return;
	len = vsnprintf(line, LOG_LINE_MAX, fmt, ap);
	if (len < 0)
		return;
	if (len > LOG_LINE_MAX - 1)
		len = LOG_LINE_MAX - 1;
	line[len++] = '\n';
	syslog_write(line, (size_t)len);
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog(level, fmt, ap);
	va_end(ap);
}

_Noreturn void hal_panic(const char *fmt, ...) {
	char line[LOG_LINE_MAX];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	syslog(LOG_EMERG, "PANIC %s\n", line);
	PANIC();
	for (;;)
		;
}

/* Images without the system log (fw89_logs.c, D101, D113): NSH and shell builds. */
__attribute__((weak)) void platform_log_feed(const char *buf, size_t len) {
	(void)buf;
	(void)len;
}

__attribute__((weak)) void platform_log_feed_stdio(const char *buf, size_t len) {
	(void)buf;
	(void)len;
}

__attribute__((weak)) void platform_log_unlogged(void) {
}

__attribute__((weak)) void platform_log_console(const char *text, size_t len) {
	syslog(LOG_INFO, "%.*s", (int)len, text);
}

__attribute__((weak)) bool platform_log_enabled(void) {
	return false;
}

__attribute__((weak)) int platform_log_set(bool on) {
	(void)on;
	return -ENOSYS;
}

__attribute__((weak)) int platform_log_flush(void) {
	return -ENOSYS;
}

__attribute__((weak)) void platform_log_quiet(bool on) {
	(void)on;
}

__attribute__((weak)) void platform_log_last_words(void) {
}

__attribute__((weak)) int platform_log_dir(void) {
	return -ENOSYS;
}

__attribute__((weak)) int platform_log_text(void (*emit)(const char *text, size_t n, void *ctx),
        void *ctx) {
	(void)emit;
	(void)ctx;
	return -ENOSYS;
}

/* RAM boots have no exit log code (tools/ramboot/check_flash_writes.py). */
__attribute__((weak)) int platform_exit_newest(uint32_t *ids, unsigned max) {
	(void)ids;
	(void)max;
	return -ENOSYS;
}

__attribute__((weak)) int platform_exit_read(uint32_t id, uint32_t *time, char *name,
        size_t name_size, char *text, size_t text_size) {
	(void)id;
	(void)time;
	(void)name;
	(void)name_size;
	(void)text;
	(void)text_size;
	return -ENOSYS;
}

__attribute__((weak)) int platform_volume_tidy(const char *mount, uint32_t room) {
	(void)mount;
	(void)room;
	return -ENOSYS;
}

/* Images without a writable stock or FW89 drive (D125): no drive waits for its format. */
__attribute__((weak)) unsigned fw89_storage_cut(const char *points[], unsigned max) {
	(void)points;
	(void)max;
	return 0;
}

__attribute__((weak)) bool fw89_storage_first(void) {
	return false;
}

__attribute__((weak)) bool fw89_storage_failed(void) {
	return false;
}

__attribute__((weak)) bool fw89_storage_readonly(void) {
	return false;
}

__attribute__((weak)) int fw89_storage_format_cut(const char *point) {
	(void)point;
	return -ENOENT;
}

/* SGOLD images without the stock volumes' writer (fw89_sgold_storage.c): nothing to wait for. */
__attribute__((weak)) int flashmap_freeze(uint32_t timeout_ms) {
	(void)timeout_ms;
	return 0;
}

#ifdef CONFIG_SCHED_CPULOAD_EXTCLK
enum { TOP_THREADS = 8, RUN_SLOTS = 64 };

static struct {
	pid_t pid;
	uint32_t us;
} ran[RUN_SLOTS];
static uint32_t ran_at, ran_since;

/* NuttX patch 0030: TCB is about to give the CPU away. IRQs are masked. The time of an interrupt
 * counts for the thread it came into. */
void up_thread_ran(struct tcb_s *tcb) {
	uint32_t now = hal_stm_us();
	unsigned i = (unsigned)tcb->pid % RUN_SLOTS;
	if (ran[i].pid != tcb->pid) {
		ran[i].pid = tcb->pid;
		ran[i].us = 0;
	}
	ran[i].us += now - ran_at;
	ran_at = now;
}

void hal_os_threads(char *out, size_t size) {
	size_t at = 0;
	out[0] = 0;
	hal_irqstate_t flags = hal_irq_save();
	uint32_t all = hal_stm_us() - ran_since;
	hal_irq_restore(flags);
	for (unsigned n = 0; n < TOP_THREADS && at < size; n++) {
		unsigned best = 0;
		for (unsigned i = 1; i < RUN_SLOTS; i++)
			if (ran[i].pid && (!ran[best].pid || ran[i].us > ran[best].us))
				best = i;
		if (!ran[best].pid || ran[best].us < all / 100u)
			break;
		struct tcb_s *tcb = nxsched_get_tcb(ran[best].pid);
		at += snprintf(out + at, size - at, "%s%s=%lu", n ? " " : "", tcb ? get_task_name(tcb) : "?",
		        (unsigned long)(ran[best].us / (all / 100u)));
		ran[best].us = 0;
	}
	flags = hal_irq_save();
	for (unsigned i = 0; i < RUN_SLOTS; i++)
		ran[i].us = 0;
	ran_since = hal_stm_us();
	hal_irq_restore(flags);
}
#else
void hal_os_threads(char *out, size_t size) {
	if (size)
		out[0] = 0;
}
#endif
