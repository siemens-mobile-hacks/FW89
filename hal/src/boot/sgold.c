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
#include "s66_sdram.h"

#ifndef FW89_SGOLD_ONLY
static const struct fw89_board_dies s66_dies[] = {
        {.cs = {{.size_log2 = 25, .any_id = 1}}}};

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

static void settle(void) {
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < 4)
		;
}

#ifdef FW89_S66_RAM
static void put_byte(uint8_t n) {
	static const char hex[] = "0123456789abcdef";
	hal_usart0_putc(hex[n >> 4]);
	hal_usart0_putc(hex[n & 15]);
}
#endif

/* The stock's strap read on every SGOLD (doc/hw/sgold-hwid.md facts 2-3): each pin to input,
 * manual, no pull, then two samples a few microseconds apart. The value out of reset differs. */
const struct fw89_board *hal_sgold_detect(struct hal_board_facts *facts) {
	const volatile uint8_t *model = (const volatile uint8_t *)0xA0000210;
	uint8_t raw = 0, first = 0, second = 0;

	for (unsigned i = 0; i < sizeof(straps); i++) {
		uint32_t pin = GPIO_PIN(straps[i]);
		if (pin & GPIO_DATA)
			raw |= 1u << i;
		GPIO_PIN(straps[i]) = pin | GPIO_ENAQ;
		GPIO_PIN(straps[i]) = GPIO_PS_MANUAL;
	}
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
	facts->straps_raw = raw;
	unsigned len = 0;
	while (len < sizeof(facts->model) - 1 && model[len] >= ' ' && model[len] < 0x7F) {
		facts->model[len] = (char)model[len];
		len++;
	}
	facts->model[len] = 0;
	if (len >= sizeof(facts->model) - 1 || model[len])
		facts->model[0] = 0;
#ifdef FW89_S66_RAM
	hal_usart0_puts("SGOLD straps raw=");
	put_byte(raw);
	hal_usart0_puts(" input=");
	put_byte(first);
	hal_usart0_putc('/');
	put_byte(second);
	hal_usart0_puts(" model=");
	hal_usart0_puts(facts->model[0] ? facts->model : "?");
	hal_usart0_puts("\r\n");
	hal_usart0_flush();
#endif
	if (first != second)
		return NULL;
#ifdef FW89_SGOLD_ONLY
	unsigned matches;
	const struct fw89_board *detected =
	        hal_board_match(facts, fw89_boards, FW89_IMAGE_BOARDS, &matches);
	if (!detected)
		return NULL;
#else
	const struct fw89_board *detected = &s66;
	if (hal_board_check(facts, detected))
		return NULL;
#endif
#ifdef FW89_SK65
	layout_ru = detected->phone == FW89_PHONE_SK65 && package_ru();
#endif
	return detected;
}

#if !defined(FW89_RAMBOOT) || defined(FW89_S66_RAM_104)
#ifdef FW89_S66_RAM_104
/* Experimental PMB8875 AHB source. Keep the cable configuration of every
 * external bus. Never touch the SDRAM controller, PLL ratio or supply. */
#define S66_PHASE2_ENABLE (CGU_OSC_PHASE2_POWER_UP | CGU_OSC_PHASE2_BYPASS_N)
#define S66_PHASE2_208 (1u << CGU_CON0_PHASE2_K1_SHIFT)

static uint32_t saved_con0;

static bool stable_memory_clock(void) {
	return (SCU_EBUCLC2 & 0x11) == 0x11 &&
	       (CGU_CON2 & CGU_CON2_EBU_CLKSEL) == CGU_CON2_EBU_CLKSEL_PLL &&
	       !(EBU_CON & (EBU_CON_SDCMSEL | EBU_CON_BUSCLK)) &&
	       EBU_ADDRSEL(1) == 0xA8000041 && EBU_BUSCON(1) == 0x30700200 &&
	       s66_loader_timing(EBU_SDRMCON(0)) && EBU_SDRMOD(0) == 0x33 &&
	       (EBU_SDRMREF(0) & EBU_SDRMREF_REFRESHC) == 6 &&
	       EBU_ADDRSEL(4) == 0xA0000011 && EBU_BUSCON(4) == 0x80520637;
}

/* Called with IRQ masked. Switch from SRAM and read the selector back before
 * powering a source down. Preserve the inactive phase configuration. */
static HAL_RAMFUNC bool phase2_select(bool on, uint32_t base) {
	const uint32_t normal = 0x00220002, fast = 0x00420002;
	const uint32_t osc = 0x00030101;
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
	if (on) {
		uint32_t next = (base & ~CGU_CON0_PHASE2_CONFIG) | S66_PHASE2_208;
		CGU_CON0 = next;
		CGU_OSC = osc | S66_PHASE2_ENABLE;
		uint32_t start = STM_TIM0;
		for (unsigned n = 0; n < 10000 && STM_TIM0 - start < 2; ++n)
			;
		if (STM_TIM0 - start >= 2 && CGU_CON0 == next &&
		        CGU_OSC == (osc | S66_PHASE2_ENABLE) && (CGU_STAT & CGU_STAT_LOCK)) {
			CGU_CON1 = fast;
			if (CGU_CON1 == fast)
				return true;
		}
	}
	CGU_CON1 = normal;
	if (CGU_CON1 != normal)
		return false;
	CGU_OSC = osc;
	CGU_CON0 = base;
	return !on;
}

bool hal_s66_set_cpu_mhz(unsigned mhz) {
	uint32_t mask = CGU_CON2_CPU_DIV | CGU_CON2_CPU_DIV_EN;
	uint32_t old = CGU_CON2;
	bool fast = CGU_CON1 == 0x00420002;

	if ((mhz != 208 && mhz != 104 && mhz != 52 && mhz != 26) ||
	        (old & ~mask) != (0x2000E122 & ~mask) ||
	        (!fast && CGU_CON1 != 0x00220002))
		return false;
	if (fast && mhz != 208 && !phase2_select(false, saved_con0))
		return false;
	if (!fast && mhz == 208) {
		if (CGU_OSC != 0x00030101 || !stable_memory_clock() ||
		        hal_clock_ahb_hz() != 104000000)
			return false;
		saved_con0 = CGU_CON0;
		if (!phase2_select(true, saved_con0))
			return false;
	}
	uint32_t next = (old & ~mask) | (mhz >= 104 ? 0x100u : mhz == 52 ? 0x1100u : 0x1300u);
	if (old != next) {
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
		CGU_CON2 = next;
	}
	if (CGU_CON2 != next || hal_clock_cpu_hz() != mhz * 1000000u ||
	        (mhz == 208 && !stable_memory_clock())) {
		if (mhz == 208)
			phase2_select(false, saved_con0);
		CGU_CON2 = old;
		return false;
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

#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
/*
 * The stock S65/S66's CPU clock domain (doc/hw/sgold-s66-clocks.md "Clock switching"): the CPU on
 * the PLL's 104 MHz through CGU_CON2's divider alone, 0100 for / 1, 1100 for / 2 and 1300 for / 4.
 * The AHB, the EBU (and with it SDRAM refresh and the NOR burst timings), the DSP and every
 * peripheral clock stay where hal_sgold_clocks() put them. HAL_CLOCK_6M5 is the 26 MHz level here
 * and HAL_CLOCK_208M the 104 MHz one: this part has no faster source.
 */
#define PSR_IF       (BIT(7) | BIT(6))
#define CON2_CPU     (CGU_CON2_CPU_DIV_EN | CGU_CON2_CPU_DIV)
#define PLL_HZ       104000000u

static uint32_t level_div(enum hal_clock_level level) {
	return level == HAL_CLOCK_6M5 ? 4 : level == HAL_CLOCK_52M ? 2 : 1;
}

static uint32_t con2_div(uint32_t con2) {
	return (con2 & CGU_CON2_CPU_DIV_EN) ? ((con2 & CGU_CON2_CPU_DIV) >> CGU_CON2_CPU_DIV_SHIFT) + 1 : 1;
}

static uint32_t con2_with(uint32_t con2, uint32_t div) {
	return (con2 & ~CON2_CPU) | (div == 4 ? 0x1300u : div == 2 ? 0x1100u : 0x0100u);
}

static enum hal_clock_level div_level(uint32_t div) {
	return div >= 4 ? HAL_CLOCK_6M5 : div == 2 ? HAL_CLOCK_52M : HAL_CLOCK_104M;
}

static bool ahb_on_pll(void) {
	return (CGU_CON1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PLL;
}

static uint32_t irq_mask(void) {
	uint32_t psr;

	__asm__ volatile("mrs %0, cpsr" : "=r"(psr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr | PSR_IF) : "memory");
	return psr;
}

static void irq_restore(uint32_t psr) {
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr) : "memory");
}

/* The stock's idle routine (A14B78B0): the divider for the wait, the write buffer drained, wait
 * for interrupt, the saved CGU_CON2 back. */
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out) {
	uint32_t psr = irq_mask();
	uint32_t con2 = CGU_CON2, div = level_div(level), run = con2_div(con2), t1, t2, tmp;

	if (div < run || !ahb_on_pll())
		div = run;
	uint32_t low = div == run ? con2 : con2_with(con2, div);
	uint32_t t0 = STM_TIM0;
	__asm__ volatile("str %[low], [%[reg]]\n\t"
	                 "ldr %[t1], [%[stm]]\n\t"
	                 "mov %[tmp], #0\n\t"
	                 "mcr p15, 0, %[tmp], c7, c10, 4\n\t"
	                 "mcr p15, 0, %[tmp], c7, c0, 4\n\t"
	                 "ldr %[t2], [%[stm]]\n\t"
	                 "str %[con2], [%[reg]]"
	        : [t1] "=&r"(t1), [t2] "=&r"(t2), [tmp] "=&r"(tmp)
	        : [reg] "r"(&CGU_CON2), [stm] "r"(&STM_TIM0), [con2] "r"(con2), [low] "r"(low)
	        : "memory");
	uint32_t t3 = STM_TIM0;
	irq_restore(psr);
	if (out) {
		out->level = div == run ? div_level(run) : div_level(div);
		out->down_us = t1 - t0;
		out->wait_us = t2 - t1;
		out->up_us = t3 - t2;
	}
}

/* The stock's domain 1 configurations (A0839768): CON1 keeps the AHB on the PLL, CON2's divider
 * picks the CPU clock. Read back; the old clock stays when the readback differs. */
void hal_clock_run(enum hal_clock_level level) {
	uint32_t psr = irq_mask();
	uint32_t old = CGU_CON2, next = con2_with(old, level_div(level));

	if (ahb_on_pll() && next != old) {
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
		CGU_CON2 = next;
		if (CGU_CON2 != next || hal_clock_cpu_hz() != PLL_HZ / level_div(level))
			CGU_CON2 = old;
	}
	irq_restore(psr);
}

uint32_t hal_clock_level_hz(enum hal_clock_level level) {
	return PLL_HZ / level_div(level);
}
#endif

#ifdef FW89_S66_RAM_104
/* The S66 cable preloader uses controller 0 at CAS3. The cold-start pass
 * (hal_sgold_start) changes controllers and mode and would destroy the payload.
 * Preserve the BSP layout and use its live-SDRAM handshake. See sgold-startup.md. */
static HAL_ALWAYS_INLINE bool s66_ram_layout(uint32_t expected) {
	return EBU_ADDRSEL(1) == 0xA8000041 && EBU_BUSCON(1) == 0x30700200 &&
	       EBU_SDRMCON(0) == expected && EBU_SDRMOD(0) == 0x33 &&
	       (EBU_SDRMREF(0) & EBU_SDRMREF_REFRESHC) == 6 &&
	       !(EBU_SDRSTAT(0) & EBU_SDRSTAT_SDRM_BUSY);
}

static bool report_reg(const char *name, uint32_t value, bool accepted) {
	hal_usart0_puts(name);
	hal_usart0_putc(accepted ? '=' : '!');
	for (int shift = 24; shift >= 0; shift -= 8)
		put_byte((uint8_t)(value >> shift));
	return accepted;
}

/* Capture each guarded field once. Mark the exact failing fields before any
 * transition. No bus-dependent code or logging inside the switch itself. */
bool hal_s66_ram_ready(const struct fw89_board *board, uint32_t *expected) {
	uint32_t chip = SCU_CHIPID, osc = CGU_OSC, con1 = CGU_CON1, con2 = CGU_CON2;
	uint32_t cs0 = EBU_ADDRSEL(0), bus0 = EBU_BUSCON(0), cs4 = EBU_ADDRSEL(4);
	uint32_t cs1 = EBU_ADDRSEL(1), bus1 = EBU_BUSCON(1), cs5 = EBU_ADDRSEL(5);
	uint32_t timing = EBU_SDRMCON(0), mode = EBU_SDRMOD(0), ref = EBU_SDRMREF(0);
	uint32_t stat = EBU_SDRSTAT(0);
	uint32_t cpu_hz = hal_clock_cpu_hz(), ebu = EBU_CON;
	hal_usart0_puts("S66 board=");
	hal_usart0_puts(board->name);
	bool ok = report_reg(" hwid", board->hardware_id,
	        board->phone == FW89_PHONE_S66 && board->hardware_id == 333);
	ok &= report_reg(" ram", board->ram_size, board->ram_size == (8u << 20));
	ok &= report_reg(" cpu_hz", cpu_hz, cpu_hz == 26000000);
	ok &= report_reg("\r\nS66 chip", chip, (chip & 0xFFFF) == 0x1A05);
	ok &= report_reg(" osc", osc, !(osc & CGU_OSC_PLL_BYPASS_N));
	ok &= report_reg(" con1", con1, con1 == 0);
	ok &= report_reg(" con2", con2, con2 == 0);
	ok &= report_reg("\r\nS66 cs0", cs0, cs0 == 0xA0000011);
	/* An unfamiliar protected CS0 can remain exactly as used at 26 MHz.
	 * Never use it to justify switching clocks or changing the NOR alias. */
	bool switch_ok = report_reg(" bus0", bus0, bus0 == 0x80502600);
	ok &= (bus0 & BIT(31)) != 0;
	ok &= report_reg(" cs4", cs4, !(cs4 & 1));
	/* The handset reads 68 (arbitration fields, apparently the reset value), the emulator 0.
	 * Only the bus clock divider and SDRAM clock select matter for the switch. */
	switch_ok &= report_reg(" ebu", ebu, !(ebu & (EBU_CON_SDCMSEL | EBU_CON_BUSCLK)));
	ok &= report_reg("\r\nS66 cs1", cs1, cs1 == 0xA8000041);
	ok &= report_reg(" bus1", bus1, bus1 == 0x30700200);
	ok &= report_reg(" cs5", cs5, !(cs5 & 1));
	ok &= report_reg("\r\nS66 timing", timing, s66_loader_timing(timing));
	ok &= report_reg(" mode", mode, mode == 0x33);
	ok &= report_reg(" ref", ref, (ref & EBU_SDRMREF_REFRESHC) == 6);
	ok &= report_reg(" stat", stat, !(stat & EBU_SDRSTAT_SDRM_BUSY));
	hal_usart0_puts("\r\n");
	hal_usart0_flush();
	*expected = switch_ok ? timing : 0;
	return ok;
}

HAL_RAMFUNC void hal_s66_ram_clocks(uint32_t expected) {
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
	require_ready(s66_ram_layout(expected) && CGU_CON1 == 0x00220002 && CGU_CON2 == 0x2000E122);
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
