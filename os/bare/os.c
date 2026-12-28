/* SPDX-License-Identifier: MIT */
/*
 * hal/os.h on bare metal: one thread, MMU and D-cache off. Interrupts are dispatched through the
 * VIC once bare_os_init() has run; handlers run with IRQ masked (no nesting). Time comes from
 * polling the STM. Every wait spins and serves the PMIC watchdog; hal_log writes to the polled
 * USART0.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/vic.h>
#include <hal/wdt.h>

#include "bare.h"

#define DMA_POOL_SIZE 0x8000u
#define PSR_I         0x80u

/* Linker symbols (os/bare/fw89-bare.ld). The updater clears its own .bss. */
extern uint32_t _eronly[], _sdata[], _edata[], _sbss[], _ebss[];

void bare_vectors_install(void);
void bare_irq_dispatch(void);
_Noreturn void bare_exception(uint32_t kind, uint32_t pc, uint32_t spsr);

void bare_init_ram(void) {
	const uint32_t *src = _eronly;

	for (uint32_t *dst = _sdata; dst < _edata;)
		*dst++ = *src++;
	for (uint32_t *dst = _sbss; dst < _ebss;)
		*dst++ = 0;
}

static struct {
	hal_irq_handler_t handler;
	void *arg;
	uint8_t prio;
	bool enabled;
} irqs[HAL_VIC_SOURCES];

static uint32_t unhandled;

static bool irq_valid(int irq) {
	return irq > 0 && irq < HAL_VIC_SOURCES;
}

void bare_os_init(void) {
	hal_vic_init();
	bare_vectors_install();
	for (int irq = 1; irq < HAL_VIC_SOURCES; irq++) {
		if (irqs[irq].enabled)
			hal_vic_set_prio(irq, irqs[irq].prio);
	}
	hal_irq_restore(hal_irq_save() & ~PSR_I);
}

static volatile bool in_irq;

void bare_irq_dispatch(void) {
	int irq = hal_vic_irq_claim();

	if (irq == 0)
		return;
	if (irq_valid(irq) && irqs[irq].handler) {
		in_irq = true;
		irqs[irq].handler(irq, irqs[irq].arg);
		in_irq = false;
	} else {
		hal_vic_set_prio(irq, 0);
		if (irq_valid(irq))
			irqs[irq].enabled = false;
		unhandled++;
	}
	hal_vic_irq_done();
}

uint32_t bare_irq_unhandled(void) {
	return unhandled;
}

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	if (!irq_valid(irq))
		return -1;

	hal_irqstate_t state = hal_irq_save();
	irqs[irq].handler = handler;
	irqs[irq].arg = arg;
	if (irqs[irq].prio == 0)
		irqs[irq].prio = HAL_IRQ_PRIO_DEFAULT;
	hal_irq_restore(state);
	return 0;
}

void hal_irq_enable(int irq) {
	if (!irq_valid(irq))
		return;

	hal_irqstate_t state = hal_irq_save();
	if (irqs[irq].prio == 0)
		irqs[irq].prio = HAL_IRQ_PRIO_DEFAULT;
	irqs[irq].enabled = true;
	hal_vic_set_prio(irq, irqs[irq].prio);
	hal_irq_restore(state);
}

void hal_irq_disable(int irq) {
	if (!irq_valid(irq))
		return;

	hal_irqstate_t state = hal_irq_save();
	irqs[irq].enabled = false;
	hal_vic_set_prio(irq, 0);
	hal_irq_restore(state);
}

int hal_irq_set_prio(int irq, int prio) {
	if (!irq_valid(irq) || prio < HAL_IRQ_PRIO_MIN || prio > HAL_IRQ_PRIO_MAX)
		return -1;

	hal_irqstate_t state = hal_irq_save();
	irqs[irq].prio = (uint8_t)prio;
	if (irqs[irq].enabled)
		hal_vic_set_prio(irq, prio);
	hal_irq_restore(state);
	return 0;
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

/* No SCCU sleep: os/bare has no layer 1 to give it frames, and no timer list to tell its budget. */
uint32_t hal_os_sleep_budget_us(void) {
	return 0;
}

void hal_os_sleep_limit(char *out, size_t size) {
	if (size)
		out[0] = '\0';
}

void hal_os_sleep_enter(void) {
}

void hal_os_sleep_exit(void) {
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

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)timeout_ms;
	hal_mutex_lock(m);
	return true;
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

struct bare_timer {
	void (*fn)(void *arg);
	void *arg;
};

void hal_sched_hold(bool on) {
	(void)on;
}

void hal_sched_yield(void) {
}

void hal_timer_init(hal_timer_t *t, void (*fn)(void *arg), void *arg) {
	*(struct bare_timer *)t->opaque = (struct bare_timer){fn, arg};
}

void hal_timer_start(hal_timer_t *t, uint32_t ms) {
	struct bare_timer *b = (struct bare_timer *)t->opaque;
	(void)ms;
	b->fn(b->arg);
}

void hal_timer_stop(hal_timer_t *t) {
	(void)t;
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

#ifndef FW89_UPDATER /* os/updater/mem.c runs with the D-cache on */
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
#endif

void hal_code_sync(const void *addr, size_t len) {
	(void)addr;
	(void)len;
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\tmcr p15, 0, %0, c7, c5, 0" : : "r"(0)
	                 : "memory");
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

void hal_dma_free(void *p) {
	(void)p;
}

bool hal_dma_reachable(const void *addr, size_t len) {
	(void)addr;
	(void)len;
	return true;
}

/*
 * Enough of printf for driver messages: %c %s %d %i %u %x %p %%, a width and the 0 and l flags,
 * written through put(). The console uses it through hal_usart0_putc(), vsnprintf() below into a
 * buffer, for the platform code a HAL test links (the DSP manager's refusals).
 */
typedef void (*bare_put_t)(void *ctx, char c);

static void bare_vformat(bare_put_t put, void *ctx, const char *fmt, va_list ap) {
	void put_str(const char *s) {
		while (*s)
			put(ctx, *s++);
	}
	void put_number(uint32_t v, unsigned int base, bool negative, unsigned int width, char pad) {
		char buf[12];
		unsigned int n = 0;

		do {
			buf[n++] = "0123456789abcdef"[v % base];
			v /= base;
		} while (v != 0);
		if (negative)
			buf[n++] = '-';
		while (width > n) {
			put(ctx, pad);
			width--;
		}
		while (n > 0)
			put(ctx, buf[--n]);
	}

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(ctx, *fmt);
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
				put(ctx, (char)va_arg(ap, int));
				break;
			case 's': {
				const char *s = va_arg(ap, const char *);
				put_str(s ? s : "(null)");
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
				put_str("0x");
				put_number((uint32_t)(uintptr_t)va_arg(ap, void *), 16, false, 8, '0');
				break;
			case '%':
				put(ctx, '%');
				break;
			default:
				return;
		}
	}
}

/* A line logged by an interrupt's handler while the code it interrupted is in the middle of a
 * line (a HAL test's TAP line) waits here for that line's end, so that neither is cut. */
static volatile bool mid_line;
static char held[512];
static volatile size_t held_n;

static void flush_held(void) {
	char buf[sizeof(held)];

	for (;;) {
		hal_irqstate_t state = hal_irq_save();
		size_t n = held_n;

		for (size_t i = 0; i < n; i++)
			buf[i] = held[i];
		held_n = 0;
		hal_irq_restore(state);
		if (!n)
			return;
		for (size_t i = 0; i < n; i++)
			hal_usart0_putc(buf[i]);
	}
}

static void put_serial(void *ctx, char c) {
	(void)ctx;
	hal_usart0_putc(c);
	if (!in_irq) {
		mid_line = c != '\n';
		if (!mid_line)
			flush_held();
	}
}

void bare_vprintf(const char *fmt, va_list ap) {
	bare_vformat(put_serial, NULL, fmt, ap);
}

struct buf_sink {
	char *buf;
	size_t size;
	size_t n;
};

static void put_buf(void *ctx, char c) {
	struct buf_sink *s = ctx;

	if (s->n + 1 < s->size)
		s->buf[s->n] = c;
	s->n++;
}

/* The length the text would have had, as C's vsnprintf; always terminated when size > 0. */
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
	struct buf_sink s = {buf, size, 0};

	bare_vformat(put_buf, &s, fmt, ap);
	if (size)
		buf[s.n < size ? s.n : size - 1] = '\0';
	return (int)s.n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}

/* GCC emits memset for zeroed structs (hal/src/boot/sgold_flash.h). Volatile, so that the loop
 * isn't turned back into a call to itself; weak, for the test programs that bring their own
 * (SieGSM's test/emu/gsm-sync/mem.c). */
__attribute__((weak)) void *memset(void *dst, int c, size_t n) {
	volatile unsigned char *p = dst;

	while (n--)
		*p++ = (unsigned char)c;
	return dst;
}

/* The SIM driver's. */
__attribute__((weak)) void *memcpy(void *restrict dst, const void *restrict src, size_t n) {
	volatile unsigned char *d = dst;
	const unsigned char *s = src;
	while (n--)
		*d++ = *s++;
	return dst;
}

__attribute__((weak)) int memcmp(const void *a, const void *b, size_t n) {
	const volatile unsigned char *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

int strcmp(const char *a, const char *b) {
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

void bare_printf(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	bare_vprintf(fmt, ap);
	va_end(ap);
}

void hal_vlog(enum hal_log_level level, const char *fmt, va_list ap) {
	static const char *const prefix[] = {"E ", "W ", "I ", "D "};
	const char *p = prefix[level <= HAL_LOG_DEBUG ? level : HAL_LOG_DEBUG];

	if (in_irq && mid_line) {
		struct buf_sink s = {held + held_n, sizeof(held) - held_n, 0};

		while (*p)
			put_buf(&s, *p++);
		bare_vformat(put_buf, &s, fmt, ap);
		put_buf(&s, '\n');
		if (s.n < s.size)
			held_n += s.n;
		return;
	}
	while (*p)
		put_serial(NULL, *p++);
	bare_vprintf(fmt, ap);
	put_serial(NULL, '\n');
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
	if (mid_line)
		hal_usart0_putc('\n');
	flush_held();
	hal_usart0_puts("PANIC ");
	va_start(ap, fmt);
	bare_vprintf(fmt, ap);
	va_end(ap);
	hal_usart0_putc('\n');
	hal_usart0_flush();
	for (;;)
		;
}

/* vectors.S's EXC_* values. */
enum {
	EXC_RESET,
	EXC_UNDEF,
	EXC_SWI,
	EXC_PABT,
	EXC_DABT,
	EXC_RESERVED,
	EXC_FIQ,
	EXC_KINDS
};

/* Called by vectors.S in the exception's mode, on its own stack. */
_Noreturn void bare_exception(uint32_t kind, uint32_t pc, uint32_t spsr) {
	static const char *const names[EXC_KINDS] = {
	        [EXC_RESET] = "jump to address 0",
	        [EXC_UNDEF] = "undefined instruction",
	        [EXC_SWI] = "SWI",
	        [EXC_PABT] = "prefetch abort",
	        [EXC_DABT] = "data abort",
	        [EXC_RESERVED] = "reserved vector",
	        [EXC_FIQ] = "FIQ",
	};
	uint32_t fsr = 0, far = 0;

	if (kind == EXC_PABT)
		__asm__ volatile("mrc p15, 0, %0, c5, c0, 1" : "=r"(fsr));
	if (kind == EXC_DABT) {
		__asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(fsr));
		__asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(far));
	}
	hal_panic("%s at pc=%08x spsr=%08x fsr=%08x far=%08x",
	        kind < EXC_KINDS ? names[kind] : "exception", (unsigned)pc, (unsigned)spsr,
	        (unsigned)fsr, (unsigned)far);
}
