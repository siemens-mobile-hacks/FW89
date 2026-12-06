/* SPDX-License-Identifier: MIT */
/*
 * hal/os.h on bare metal: one thread, no interrupt dispatch (T2.3 adds the VIC), MMU and D-cache
 * off. Every wait spins and serves the PMIC watchdog; hal_log writes to the polled USART0.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>

#define DMA_POOL_SIZE 0x8000u

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	(void)irq;
	(void)handler;
	(void)arg;
	return -1;
}

void hal_irq_enable(int irq) {
	(void)irq;
}

void hal_irq_disable(int irq) {
	(void)irq;
}

int hal_irq_set_prio(int irq, int prio) {
	(void)irq;
	(void)prio;
	return -1;
}

hal_irqstate_t hal_irq_save(void) {
	uint32_t cpsr, masked;

	__asm__ volatile("mrs %0, cpsr\n\t"
	                 "orr %1, %0, #0x80\n\t"
	                 "msr cpsr_c, %1"
	        : "=r"(cpsr), "=r"(masked)
	        :
	        : "memory");
	return cpsr;
}

void hal_irq_restore(hal_irqstate_t state) {
	__asm__ volatile("msr cpsr_c, %0" : : "r"(state) : "memory");
}

void hal_udelay(uint32_t us) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start <= us)
		;
}

void hal_msleep(uint32_t ms) {
	uint64_t end = hal_stm_us64() + (uint64_t)ms * 1000u;

	while (hal_stm_us64() < end)
		hal_pmic_wdt_poll();
}

uint64_t hal_time_us(void) {
	return hal_stm_us64();
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_destroy(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

struct bare_sem {
	volatile unsigned int count;
};

_Static_assert(sizeof(struct bare_sem) <= sizeof(hal_sem_t), "hal_sem_t storage too small");

static struct bare_sem *bare_sem(hal_sem_t *s) {
	return (struct bare_sem *)s->opaque;
}

void hal_sem_init(hal_sem_t *s, unsigned int value) {
	bare_sem(s)->count = value;
}

void hal_sem_destroy(hal_sem_t *s) {
	(void)s;
}

static bool sem_trytake(struct bare_sem *sem) {
	hal_irqstate_t state = hal_irq_save();
	bool taken = sem->count > 0;

	if (taken)
		sem->count--;
	hal_irq_restore(state);
	return taken;
}

void hal_sem_wait(hal_sem_t *s) {
	while (!sem_trytake(bare_sem(s)))
		hal_pmic_wdt_poll();
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t timeout_ms) {
	uint64_t end = hal_stm_us64() + (uint64_t)timeout_ms * 1000u;

	while (!sem_trytake(bare_sem(s))) {
		if (hal_stm_us64() >= end)
			return false;
		hal_pmic_wdt_poll();
	}
	return true;
}

void hal_sem_post(hal_sem_t *s) {
	hal_irqstate_t state = hal_irq_save();

	bare_sem(s)->count++;
	hal_irq_restore(state);
}

/* With the D-cache off only the write buffer can hold data back from a DMA master. */
void hal_dcache_clean(const void *addr, size_t len) {
	(void)addr;
	(void)len;
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

void hal_dcache_invalidate(void *addr, size_t len) {
	(void)addr;
	(void)len;
}

void *hal_dma_alloc(size_t size) {
	static unsigned char pool[DMA_POOL_SIZE] __attribute__((aligned(HAL_DCACHE_LINE)));
	static size_t used;
	size_t lines = (size + HAL_DCACHE_LINE - 1) / HAL_DCACHE_LINE;

	if (lines > (DMA_POOL_SIZE - used) / HAL_DCACHE_LINE)
		return NULL;
	void *p = &pool[used];
	used += lines * HAL_DCACHE_LINE;
	return p;
}

static void put_number(uint32_t v, unsigned int base, bool negative, unsigned int width, char pad) {
	char buf[12];
	unsigned int n = 0;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v != 0);
	if (negative)
		buf[n++] = '-';
	while (width > n) {
		hal_usart0_putc(pad);
		width--;
	}
	while (n > 0)
		hal_usart0_putc(buf[--n]);
}

/* Enough of printf for driver messages: %c %s %d %i %u %x %p %%, a width and the 0 and l flags. */
static void bare_vprint(const char *fmt, va_list ap) {
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			hal_usart0_putc(*fmt);
			continue;
		}
		char pad = ' ';
		unsigned int width = 0;

		if (*++fmt == '0')
			pad = '0';
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (unsigned int)(*fmt++ - '0');
		while (*fmt == 'l')
			fmt++;
		switch (*fmt) {
			case 'c':
				hal_usart0_putc((char)va_arg(ap, int));
				break;
			case 's': {
				const char *s = va_arg(ap, const char *);
				hal_usart0_puts(s ? s : "(null)");
				break;
			}
			case 'd':
			case 'i': {
				int v = va_arg(ap, int);
				put_number(v < 0 ? 0u - (uint32_t)v : (uint32_t)v, 10, v < 0, width, pad);
				break;
			}
			case 'u':
				put_number(va_arg(ap, unsigned int), 10, false, width, pad);
				break;
			case 'x':
			case 'X':
				put_number(va_arg(ap, unsigned int), 16, false, width, pad);
				break;
			case 'p':
				hal_usart0_puts("0x");
				put_number((uint32_t)(uintptr_t)va_arg(ap, void *), 16, false, 8, '0');
				break;
			case '%':
				hal_usart0_putc('%');
				break;
			default:
				return;
		}
	}
}

void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	static const char *const prefix[] = {"E ", "W ", "I ", "D "};

	hal_usart0_puts(prefix[level <= HAL_LOG_DEBUG ? level : HAL_LOG_DEBUG]);
	bare_vprint(fmt, ap);
	hal_usart0_putc('\n');
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog(level, fmt, ap);
	va_end(ap);
}

/* No watchdog service from here on: the PMIC resets the phone. */
_Noreturn void hal_panic(const char *fmt, ...) {
	va_list ap;

	hal_irq_save();
	hal_usart0_puts("PANIC ");
	va_start(ap, fmt);
	bare_vprint(fmt, ap);
	va_end(ap);
	hal_usart0_putc('\n');
	hal_usart0_flush();
	for (;;)
		;
}
