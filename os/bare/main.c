/* SPDX-License-Identifier: MIT */
/*
 * Bare-metal first light (task T1.3): banner, SDRAM test, .data and .bss, then a heartbeat. The
 * serial lines are matched by test/emu/bare_hello.py; their format is in
 * doc/tasks/T1.3-bare-hello.md.
 *
 * The RAM-boot build (os/bare/build.sh --ram, doc/ramboot.md) runs from SDRAM: it adds
 * " ram-boot (flash read-only)" to the banner, tests only the SDRAM above its own image and keeps
 * the console at the rate boot.sh set (test/emu/ramboot_test.py). After FW89_BARE_HEARTBEATS
 * heartbeats (build.sh sets 20; 0 = never) it stops serving the PMIC watchdog, so the PMIC switches
 * the phone off and no battery has to come out (doc/ramboot.md, "Ending a session").
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/board.h>
#include <hal/boot.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>

#include "bare.h"

_Static_assert(HAL_SDRAM_SIZE == FW89_BOARD_RAM_SIZE, "the bsp board's RAM size");

#define BAUD 115200

/* The image header that fw89img mkimage or mkram fills in, at the image's first byte. */
extern const uint8_t _fw89_header[];
#define HEADER_GIT_ID (*(const volatile uint32_t *)(_fw89_header + 0x4C))
#define HEADER_FLAGS  (*(const volatile uint16_t *)(_fw89_header + 0x50))
#define HEADER_DIRTY  0x1

#ifdef FW89_RAMBOOT
/* The image ends at _ebss; the test covers the SDRAM above it, from the next 4 KiB. */
extern uint32_t _ebss[];
#define TEST_BASE (((uint32_t)_ebss + 0xFFFu) & ~0xFFFu)
#else
#define TEST_BASE HAL_SDRAM_BASE
#endif
#ifdef FW89_DIAG_132
#define MEMORY_SIZE (fw89_board_is(FW89_PHONE_S66) ? 8u << 20 : HAL_SDRAM_SIZE)
#else
#define MEMORY_SIZE HAL_SDRAM_SIZE
#endif
#define TEST_SIZE (HAL_SDRAM_BASE + MEMORY_SIZE - TEST_BASE)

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
	hal_usart0_puts(" board=");
	hal_usart0_puts(fw89_board()->name);
	hal_usart0_puts(" hwid=");
	put_u32(hal_board_hwid(hal_board_facts()), 10, 1);
	hal_usart0_puts(" cpu=");
	put_u32(hal_clock_cpu_hz() / 1000000, 10, 1);
	hal_usart0_puts(" sdram=");
	put_u32(MEMORY_SIZE >> 20, 10, 1);
#ifdef FW89_DIAG_132
	char facts[160];
	hal_board_facts_text(hal_board_facts(), facts, sizeof(facts));
	hal_usart0_puts("\n");
	hal_usart0_puts(facts);
#endif
#ifdef FW89_RAMBOOT
	hal_usart0_puts(" ram-boot (flash read-only)");
#endif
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
 * Fills the SDRAM under test with pattern(), then reads it back. The flash image runs from flash
 * with its stack in SRAM, so nothing lives in SDRAM yet and all of it is tested.
 */
static bool sdram_pass(uint32_t (*pattern)(uint32_t index, uint32_t addr)) {
	volatile uint32_t *mem = (volatile uint32_t *)TEST_BASE;
	const uint32_t words = TEST_SIZE / 4;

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

/* In .data and .bss on purpose: the heartbeat shows that bare_init_ram() worked. */
static volatile uint32_t hb_period_us = 1000000;
static uint32_t hb_count;

_Noreturn void fw89_os_start(uint32_t boot_flags) {
	uint32_t baud = hal_boot_console_baud();

	hal_usart0_init(baud ? baud : BAUD);
	banner();
	if (boot_flags & HAL_BOOT_SCU_WDT_ON)
		hal_usart0_puts("WARN scu watchdog still on\n");

	if (!sdram_pass(walking_one) || !sdram_pass(own_address)) {
		for (;;)
			hal_pmic_wdt_poll();
	}
	hal_usart0_puts("SDRAM OK ");
	put_u32(TEST_SIZE >> 20, 10, 1);
	hal_usart0_puts("\n");

	bare_init_ram();

	uint32_t next = hal_stm_us() + hb_period_us;
	for (;;) {
		hal_pmic_wdt_poll();
		if ((int32_t)(hal_stm_us() - next) >= 0) {
			next += hb_period_us;
			hal_usart0_puts("HB ");
			put_u32(++hb_count, 10, 1);
			hal_usart0_puts("\n");
#if defined(FW89_BARE_HEARTBEATS) && FW89_BARE_HEARTBEATS > 0
			if (hb_count == FW89_BARE_HEARTBEATS) {
				hal_pmic_wdt_stop();
				hal_usart0_puts("PM_WADOG: no longer served, the PMIC switches the phone off "
				                "within about 3 s\n");
			}
#endif
		}
	}
}
