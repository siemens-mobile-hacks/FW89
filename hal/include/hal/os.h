/* SPDX-License-Identifier: MIT */
/*
 * The contract between hal/ and platform/ drivers and the OS underneath (doc/architecture.md
 * section 2, "hal/os.h"). Implemented by os/nuttx/adapters/ and os/bare/.
 */
#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Interrupts. irq is the VIC source number (the bsp's VIC_*_IRQ). */
typedef void (*hal_irq_handler_t)(int irq, void *arg);
typedef uint32_t hal_irqstate_t;

#define HAL_IRQ_PRIO_MIN         1
#define HAL_IRQ_PRIO_MAX         15
#define HAL_IRQ_PRIO_DEFAULT     1
#define HAL_IRQ_PRIO_LOW_LATENCY 7

/* Returns 0, or a negative value if the source doesn't exist or the OS has no dispatch. */
int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg);
void hal_irq_enable(int irq);
void hal_irq_disable(int irq);
/* HAL_IRQ_PRIO_MIN..MAX; a higher number is served first. Returns 0 or a negative value. */
int hal_irq_set_prio(int irq, int prio);
/* The calling thread's id. */
int hal_os_thread_id(void);
/* Masks IRQ (not FIQ) on this core and returns the previous state. */
hal_irqstate_t hal_irq_save(void);
void hal_irq_restore(hal_irqstate_t state);

/* Time. hal_udelay busy-waits; hal_msleep may block the calling thread. */
void hal_udelay(uint32_t us);
void hal_msleep(uint32_t ms);
/* Microseconds since an arbitrary point at boot; never wraps in practice. */
uint64_t hal_time_us(void);

/*
 * The SCCU sleep (hal/sccu.h, D86), IRQ masked, from the idle thread: microseconds until the OS's
 * next timer is due (UINT32_MAX: none); that timer's owner for the console, what keeps the
 * sleeps short (the waiting task's name, or the timer function's address); and the OS tick stopped
 * before the sleep and started again after it, the timers that came due meanwhile run by the next
 * tick interrupt.
 */
uint32_t hal_os_sleep_budget_us(void);
void hal_os_sleep_limit(char *out, size_t size);
void hal_os_sleep_enter(void);
void hal_os_sleep_exit(void);
/* Re-anchor wall time only, after the periodic tick has caught up. */
bool hal_os_sleep_sync(uint32_t refout);

/*
 * Wake-up counts for doc/power-wakeups.md (`fw89 wakeups`): every OS timer that expired, by
 * owner (a task's own timed wait or sleep: its name, a pthread's with ":p:" and its start
 * routine's address; a delayed work item: "w:" and the worker's
 * address; any other timer: "f:" and its function's address), the ticks in which at least one
 * expired (each would end a sleep), and the interrupts per VIC source. Counted since boot or
 * the last reset.
 */
struct hal_os_wake {
	char owner[24];
	uint32_t count;
};
size_t hal_os_wakeups(struct hal_os_wake *out, size_t max, uint32_t *instants, uint64_t *since_us);
uint32_t hal_os_irq_count(unsigned int irq);
void hal_os_wakeups_reset(void);
/* The busiest threads since the last call as "name=percent ...", for a log; empty in a release
 * build, which doesn't count. */
void hal_os_threads(char *out, size_t size);

/*
 * Locks with opaque storage. HAL_OS_OPAQUE_SIZE covers the OS's semaphore and mutex types in
 * every NuttX configuration measured; the OS adapter checks it with static_assert.
 */
#define HAL_OS_OPAQUE_SIZE  48
#define HAL_OS_OPAQUE_ALIGN 8

typedef struct {
	_Alignas(HAL_OS_OPAQUE_ALIGN) unsigned char opaque[HAL_OS_OPAQUE_SIZE];
} hal_mutex_t;

typedef struct {
	_Alignas(HAL_OS_OPAQUE_ALIGN) unsigned char opaque[HAL_OS_OPAQUE_SIZE];
} hal_sem_t;

void hal_mutex_init(hal_mutex_t *m);
void hal_mutex_destroy(hal_mutex_t *m);
void hal_mutex_lock(hal_mutex_t *m);
/* Acquire once, waiting at most timeout_ms. */
bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms);
void hal_mutex_unlock(hal_mutex_t *m);

void hal_sem_init(hal_sem_t *s, unsigned int value);
void hal_sem_destroy(hal_sem_t *s);
void hal_sem_wait(hal_sem_t *s);
/* Returns false if the timeout passed first. */
bool hal_sem_timedwait(hal_sem_t *s, uint32_t timeout_ms);
/* Safe in interrupt handlers. */
void hal_sem_post(hal_sem_t *s);

/* While held, no other thread runs; interrupts do. The holder must not sleep. */
void hal_sched_hold(bool on);
/* Give another ready thread at this priority a turn without waiting for a timer tick. */
void hal_sched_yield(void);

/*
 * A one-shot timer. fn(arg) runs in interrupt context, so nothing in it may block. Starting one that
 * runs starts it again; once hal_timer_stop has returned with IRQ masked, fn isn't called. The
 * bare-metal adapter has no timers and calls fn at once.
 */
#define HAL_TIMER_SIZE 64

typedef struct {
	_Alignas(HAL_OS_OPAQUE_ALIGN) unsigned char opaque[HAL_TIMER_SIZE];
} hal_timer_t;

void hal_timer_init(hal_timer_t *t, void (*fn)(void *arg), void *arg);
void hal_timer_start(hal_timer_t *t, uint32_t ms);
void hal_timer_stop(hal_timer_t *t);

/*
 * Cache and DMA. Before a memory-to-peripheral transfer, clean the buffer (this also drains the
 * write buffer); before a peripheral-to-memory transfer, invalidate it. DMA buffers come from
 * hal_dma_alloc, so they never share a cache line with other data.
 */
#define HAL_DCACHE_LINE 32

void hal_dcache_clean(const void *addr, size_t len);
void hal_dcache_invalidate(void *addr, size_t len);
/* Code written as data (a dynamic compiler's): cleans the D-cache and invalidates the I-cache
   over the range, so the CPU runs what was written. Any thread. */
void hal_code_sync(const void *addr, size_t len);
/* HAL_DCACHE_LINE aligned, size rounded up to a whole line. */
void *hal_dma_alloc(size_t size);
/* Gives back a hal_dma_alloc block that no DMA owns any more. The bare-metal pool keeps it. */
void hal_dma_free(void *p);
/*
 * False if any of [addr, addr + len) is paged memory (a RAM-boot image's paged libraries, D89):
 * its virtual address is no physical one, so it must never reach a DMA channel, and touching it
 * may wait for the card, so a driver must not touch it while holding its lock.
 */
bool hal_dma_reachable(const void *addr, size_t len);

/* Diagnostics. A message is one line without its newline; the OS adds it. */
enum hal_log_level {
	HAL_LOG_ERR,
	HAL_LOG_WARN,
	HAL_LOG_INFO,
	HAL_LOG_DEBUG,
};

void hal_log(enum hal_log_level level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap)
        __attribute__((format(printf, 2, 0)));
_Noreturn void hal_panic(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
