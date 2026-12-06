/* SPDX-License-Identifier: MIT */
/*
 * Bare-metal first light (task T1.3): banner, SDRAM test, .data and .bss, then a heartbeat. The
 * serial lines are matched by test/emu/bare_hello.py; their format is in
 * doc/tasks/T1.3-bare-hello.md.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/boot.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>

_Static_assert(HAL_SDRAM_SIZE == FW89_BOARD_RAM_SIZE, "the bsp board's RAM size");

#define BAUD 115200

/* The image header that fw89img mkimage fills in (tools/fw89img/README.md). */
#define HEADER_GIT_ID (*(const volatile uint32_t *)(0xA0080000u + 0x4C))
#define HEADER_FLAGS  (*(const volatile uint16_t *)(0xA0080000u + 0x50))
#define HEADER_DIRTY  0x1

/* Linker symbols (os/bare/fw89-bare.ld). */
extern uint32_t _eronly[], _sdata[], _edata[], _sbss[], _ebss[];

static void put_u32(uint32_t v, unsigned base, unsigned min_digits) {
	char buf[11];
	unsigned n = 0;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v != 0 || n < min_digits);
	while (n > 0)
		hal_usart0_putc(buf[--n]);
}

static void banner(void) {
	hal_usart0_puts("FW89 ");
	put_u32(HEADER_GIT_ID, 16, 8);
	if (HEADER_FLAGS & HEADER_DIRTY)
		hal_usart0_puts("-dirty");
	hal_usart0_puts(" board=" FW89_BOARD_ID " hwid=");
	put_u32(hal_boot_hwid(), 10, 1);
	hal_usart0_puts(" cpu=");
	put_u32(hal_clock_cpu_hz() / 1000000, 10, 1);
	hal_usart0_puts(" sdram=");
	put_u32(HAL_SDRAM_SIZE >> 20, 10, 1);
	hal_usart0_puts("\n");
}

static uint32_t walking_one(uint32_t index, uint32_t addr) {
	(void)addr;
	return 1u << (index & 31);
}

static uint32_t own_address(uint32_t index, uint32_t addr) {
	(void)index;
	return addr;
}

#define WDT_POLL_WORDS 0x10000u

/*
 * Fills all of SDRAM with pattern(), then reads it back. Runs from flash with its stack in SRAM:
 * nothing may live in SDRAM yet.
 */
static bool sdram_pass(uint32_t (*pattern)(uint32_t index, uint32_t addr)) {
	volatile uint32_t *mem = (volatile uint32_t *)HAL_SDRAM_BASE;
	const uint32_t words = HAL_SDRAM_SIZE / 4;

	for (uint32_t i = 0; i < words; i++) {
		if (i % WDT_POLL_WORDS == 0)
			hal_pmic_wdt_poll();
		mem[i] = pattern(i, (uint32_t)&mem[i]);
	}
	for (uint32_t i = 0; i < words; i++) {
		uint32_t want = pattern(i, (uint32_t)&mem[i]);
		uint32_t got = mem[i];

		if (i % WDT_POLL_WORDS == 0)
			hal_pmic_wdt_poll();
		if (got != want) {
			hal_usart0_puts("SDRAM FAIL addr=");
			put_u32((uint32_t)&mem[i], 16, 8);
			hal_usart0_puts(" wrote=");
			put_u32(want, 16, 8);
			hal_usart0_puts(" read=");
			put_u32(got, 16, 8);
			hal_usart0_puts("\n");
			return false;
		}
	}
	return true;
}

static void init_ram(void) {
	const uint32_t *src = _eronly;

	for (uint32_t *dst = _sdata; dst < _edata;)
		*dst++ = *src++;
	for (uint32_t *dst = _sbss; dst < _ebss;)
		*dst++ = 0;
}

/* In .data and .bss on purpose: the heartbeat shows that init_ram() worked. */
static volatile uint32_t hb_period_us = 1000000;
static uint32_t hb_count;

_Noreturn void fw89_os_start(uint32_t boot_flags) {
	hal_usart0_init(BAUD);
	banner();
	if (boot_flags & HAL_BOOT_SCU_WDT_ON)
		hal_usart0_puts("WARN scu watchdog still on\n");

	if (!sdram_pass(walking_one) || !sdram_pass(own_address)) {
		for (;;)
			hal_pmic_wdt_poll();
	}
	hal_usart0_puts("SDRAM OK ");
	put_u32(HAL_SDRAM_SIZE >> 20, 10, 1);
	hal_usart0_puts("\n");

	init_ram();

	uint32_t next = hal_stm_us() + hb_period_us;
	for (;;) {
		hal_pmic_wdt_poll();
		if ((int32_t)(hal_stm_us() - next) >= 0) {
			next += hb_period_us;
			hal_usart0_puts("HB ");
			put_u32(++hb_count, 10, 1);
			hal_usart0_puts("\n");
		}
	}
}
