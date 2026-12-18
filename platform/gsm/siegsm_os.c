/* SPDX-License-Identifier: MIT */
/*
 * SieGSM's OS and log port (third_party/siegsm/include/siegsm/port/os.h, log.h) on hal/os.h: the
 * same opaque lock storage, so a SieGSM lock is a hal lock.
 */
#include <stdarg.h>

#include <hal/os.h>
#include <siegsm/port/log.h>
#include <siegsm/port/os.h>

_Static_assert(sizeof(siegsm_mutex_t) == sizeof(hal_mutex_t) &&
                       _Alignof(siegsm_mutex_t) == _Alignof(hal_mutex_t),
        "mutex storage");
_Static_assert(
        sizeof(siegsm_sem_t) == sizeof(hal_sem_t) && _Alignof(siegsm_sem_t) == _Alignof(hal_sem_t),
        "semaphore storage");
_Static_assert(sizeof(siegsm_irqstate_t) == sizeof(hal_irqstate_t), "interrupt state");
_Static_assert((int)SIEGSM_LOG_ERR == HAL_LOG_ERR && (int)SIEGSM_LOG_WARN == HAL_LOG_WARN &&
                       (int)SIEGSM_LOG_INFO == HAL_LOG_INFO &&
                       (int)SIEGSM_LOG_DEBUG == HAL_LOG_DEBUG,
        "log levels");

void siegsm_mutex_init(siegsm_mutex_t *m) {
	hal_mutex_init((hal_mutex_t *)m);
}

void siegsm_mutex_lock(siegsm_mutex_t *m) {
	hal_mutex_lock((hal_mutex_t *)m);
}

bool siegsm_mutex_timedlock(siegsm_mutex_t *m, uint32_t timeout_ms) {
	return hal_mutex_timedlock((hal_mutex_t *)m, timeout_ms);
}

void siegsm_mutex_unlock(siegsm_mutex_t *m) {
	hal_mutex_unlock((hal_mutex_t *)m);
}

void siegsm_sem_init(siegsm_sem_t *s, unsigned int value) {
	hal_sem_init((hal_sem_t *)s, value);
}

void siegsm_sem_destroy(siegsm_sem_t *s) {
	hal_sem_destroy((hal_sem_t *)s);
}

void siegsm_sem_post(siegsm_sem_t *s) {
	hal_sem_post((hal_sem_t *)s);
}

bool siegsm_sem_timedwait(siegsm_sem_t *s, uint32_t timeout_ms) {
	return hal_sem_timedwait((hal_sem_t *)s, timeout_ms);
}

uint64_t siegsm_time_us(void) {
	return hal_time_us();
}

void siegsm_msleep(uint32_t ms) {
	hal_msleep(ms);
}

siegsm_irqstate_t siegsm_irq_save(void) {
	return hal_irq_save();
}

void siegsm_irq_restore(siegsm_irqstate_t state) {
	hal_irq_restore(state);
}

void siegsm_log(enum siegsm_log_level level, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog((enum hal_log_level)level, fmt, ap);
	va_end(ap);
}
