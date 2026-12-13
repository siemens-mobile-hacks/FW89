/* SPDX-License-Identifier: MIT */
/* S66 flash diagnostic, doc/hw/sgold-startup.md. No data or BSS until the SDRAM test. */
#define FW89_REGS_PMB8875
#include <board.h>
#include <hal/board.h>
#include <hal/clock.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <pmb887x.h>

#include "boot-internal.h"

#ifndef FW89_SGOLD_ONLY
static const struct fw89_board_dies s66_dies[] = {
        {.cs = {{.vendor = 0x89, .device = 0x880D, .size_log2 = 25}}}};

static const struct fw89_board s66 = {.name = "s66",
        .model = "S66",
        .phone = FW89_PHONE_S66,
        .chip = SCU_CHIPID_CHIPD_PMB8875,
        .hardware_id = 333,
        .bootcore = "BC65",
        .bootcore_version = 0x0200,
        .dies = s66_dies,
        .die_sets = 1};
#endif

#ifdef FW89_SK65
static bool layout_ru HAL_SRAM_NOINIT;
static bool package_ru(void);
bool hal_sk65_ru(void) {
	return layout_ru;
}
#endif

/* Boot runs before .data and .bss. The pin list stays in the image. */
static const uint8_t straps[] = {GPIO_PIPESTAT0, GPIO_PIPESTAT1, GPIO_PIPESTAT2, GPIO_TRACEPKT0,
        GPIO_TRACEPKT1, GPIO_TRACEPKT2, GPIO_TRACEPKT3, GPIO_TRACEPKT4};

#ifdef FW89_S66_RAM
static void settle(void) {
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < 4)
		;
}

static void put_byte(uint8_t n) {
	static const char hex[] = "0123456789abcdef";
	hal_usart0_putc(hex[n >> 4]);
	hal_usart0_putc(hex[n & 15]);
}
#endif

const struct fw89_board *hal_sgold_detect(struct hal_board_facts *facts) {
	const volatile uint8_t *model = (const volatile uint8_t *)0xA0000210;
#ifdef FW89_S66_RAM
	bool is_s66 = model[0] == 'S' && model[1] == '6' && model[2] == '6' && !model[3];
#endif
	uint8_t raw = 0;
	for (unsigned i = 0; i < sizeof(straps); i++) {
		uint32_t pin = GPIO_PIN(straps[i]);
		if (pin & GPIO_DATA)
			raw |= 1u << i;
#ifdef FW89_S66_RAM
		if (is_s66) {
			GPIO_PIN(straps[i]) = pin | GPIO_ENAQ;
			GPIO_PIN(straps[i]) = GPIO_PS_MANUAL;
		}
#endif
	}
	facts->straps = raw;
#ifdef FW89_S66_RAM
	if (is_s66) {
		uint8_t first = 0, second = 0;
		settle();
		for (unsigned i = 0; i < sizeof(straps); i++) {
			if (GPIO_PIN(straps[i]) & GPIO_DATA)
				first |= 1u << i;
			settle();
			uint32_t pin = GPIO_PIN(straps[i]);
			if (pin & GPIO_DATA)
				second |= 1u << i;
			GPIO_PIN(straps[i]) = pin | GPIO_ENAQ;
		}
		facts->straps = first;
		hal_usart0_puts("S66 straps raw=");
		put_byte(raw);
		hal_usart0_puts(" input=");
		put_byte(first);
		hal_usart0_putc('/');
		put_byte(second);
		hal_usart0_puts(" expected=46\r\n");
		hal_usart0_flush();
		if (first != second)
			return NULL;
	}
#ifndef FW89_SGOLD_ONLY
	else {
		hal_usart0_puts("S66 straps raw=");
		put_byte(raw);
		hal_usart0_puts(" model bytes=");
		for (unsigned i = 0; i < 4; ++i)
			put_byte(model[i]);
		hal_usart0_puts(" expected=53363600\r\n");
		hal_usart0_flush();
	}
#endif
#endif
#ifdef FW89_SGOLD_ONLY
	unsigned matches;
	const struct fw89_board *detected =
	        hal_board_match(facts, fw89_boards, FW89_IMAGE_BOARDS, &matches);
	if (!detected || matches != 1 || fw89_sgold_straps[detected - fw89_boards] != facts->straps)
		return NULL;
#else
	const struct fw89_board *detected = &s66;
	if (hal_board_check(facts, detected))
		return NULL;
#endif
	for (unsigned i = 0; i < 8; i++) {
		if (model[i] != (uint8_t)detected->model[i])
			return NULL;
		if (!model[i]) {
#ifdef FW89_SK65
			layout_ru = detected->phone == FW89_PHONE_SK65 && package_ru();
#endif
			return detected;
		}
	}
	return NULL;
}

#if !defined(FW89_RAMBOOT) || defined(FW89_S66_RAM_104)
#ifdef FW89_S66_RAM_104
/* Stock A14B78C0..D8 divides only the CPU. Never touch the PLL or the
 * EBU while running the UI. The 104 MHz state has a dormant /2 setting. */
bool hal_s66_set_cpu_mhz(unsigned mhz) {
	uint32_t mask = CGU_CON2_CPU_DIV | CGU_CON2_CPU_DIV_EN;
	uint32_t old = CGU_CON2;

	if ((mhz != 104 && mhz != 52 && mhz != 26) || (old & ~mask) != (0x2000E122 & ~mask) ||
	        hal_clock_ahb_hz() != 104000000)
		return false;
	uint32_t next = (old & ~mask) | (mhz == 104 ? 0x100u : mhz == 52 ? 0x1100u : 0x1300u);
	if (old != next) {
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
		CGU_CON2 = next;
		if (CGU_CON2 != next) {
			CGU_CON2 = old;
			return false;
		}
	}
	return true;
}

/* SRAM only, including the stack and literal pools. A failed transition must never
 * fetch another instruction from external memory. Let the PMIC watchdog expire. */
static HAL_ALWAYS_INLINE void require_ready(bool ready) {
	if (!ready)
		for (;;)
			;
}
#endif

HAL_RAMFUNC void hal_sgold_clocks(void) {
	CGU_OSC = 0x01070000;
	CGU_OSC = 0x00030000;
	CGU_OSC = 0x00030001;
#ifdef FW89_S66_RAM_104
	for (unsigned n = 100000; !(CGU_STAT & CGU_STAT_LOCK); --n)
		require_ready(n != 0);
#else
	while ((CGU_STAT & CGU_STAT_LOCK) == 0)
		;
#endif
	CGU_OSC = 0x00030101;
	CGU_CON2 = 0x20000000;
	CGU_CON2 = 0x20000002;
	CGU_CON2 = 0x20000102;
	CGU_CON1 = 0x00200000;
	CGU_CON1 = 0x00200002;
	CGU_CON1 = 0x00220002;
	CGU_CON2 = 0x2000C102;
	CGU_CON2 = 0x2000C122;
	CGU_CON2 = 0x2000E122;
}
#endif

#ifdef FW89_S66_RAM_104
/* The S66 cable preloader uses controller 0 at CAS3. The cold-start pass
 * (hal_sgold_start) changes controllers and mode and would destroy the payload.
 * Preserve the BSP layout and use its live-SDRAM handshake. See sgold-startup.md. */
static HAL_ALWAYS_INLINE bool s66_ram_layout(void) {
	return EBU_ADDRSEL(1) == 0xA8000041 && EBU_BUSCON(1) == 0x30700200 &&
	       EBU_SDRMCON(0) == 0x0087CFFF && EBU_SDRMOD(0) == 0x33 &&
	       (EBU_SDRMREF(0) & EBU_SDRMREF_REFRESHC) == 6 &&
	       !(EBU_SDRSTAT(0) & EBU_SDRSTAT_SDRM_BUSY);
}

HAL_RAMFUNC bool hal_s66_ram_clocks(void) {
	if ((SCU_CHIPID & 0xFFFF) != 0x1A05 || !s66_ram_layout() ||
	        EBU_ADDRSEL(0) != 0xA0000011 || EBU_BUSCON(0) != 0x80502600 ||
	        (EBU_ADDRSEL(4) & 1) || (EBU_ADDRSEL(5) & 1) ||
	        (CGU_OSC & CGU_OSC_PLL_BYPASS_N) || (CGU_CON2 & CGU_CON2_EBU_CLKSEL))
		return false;

	/* As on the flash path, keep NOR on the protected asynchronous window. */
	EBU_BUSCON(4) = 0x80520637;
	EBU_BUSAP(4) = 0xFFFFFFFF;
	EBU_ADDRSEL(4) = 0xA0000011;
	EBU_ADDRSEL(0) = 0xA0000010;
	hal_boot_sdram_self_refresh(true);
	hal_sgold_clocks();
	SCU_EBUCLC2 |= BIT(SCU_EBUCLC2_FLAG1_SHIFT);
	for (unsigned n = 100000; !(SCU_EBUCLC2 & BIT(SCU_EBUCLC2_READY_SHIFT)); --n)
		require_ready(n != 0);
	hal_boot_sdram_self_refresh(false);
	require_ready(s66_ram_layout() && CGU_CON1 == 0x00220002 && CGU_CON2 == 0x2000E122);
	return true;
}
#endif

#ifdef FW89_SK65
/* Package-only trailer, immediately after the complete shared payload. */
static bool package_ru(void) {
	extern const uint8_t _fw89_header[];
	uint32_t size = *(const volatile uint32_t *)(_fw89_header + 0x5c);
	if (size < 0x104 || size > 0x180000 - 8)
		return false;
	const volatile uint8_t *tag = _fw89_header + size;
	for (unsigned i = 0; i < 8; i++)
		if (tag[i] != (uint8_t)"SK65-RU"[i])
			return false;
	return true;
}
#endif
