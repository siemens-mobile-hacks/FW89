/* SPDX-License-Identifier: MIT */
/* S66 flash diagnostic, doc/hw/sgold-startup.md. No data or BSS until the SDRAM test. */
#define FW89_REGS_PMB8875
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/clock.h>
#include <hal/dma.h>
#include <hal/sgold.h>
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

#ifdef FW89_SGOLD_ONLY
/*
 * A phone that matches no board (doc/hw/sgold-generic.md): it starts on a copy of the nearest
 * board, the one with its model, else the first with its mobile type, else the R65 default, and
 * the start-up log says what was detected and what was taken from that board. Set before .data
 * and .bss exist.
 */
enum { FROM_MODEL, FROM_TYPE, FROM_DEFAULT };
static struct fw89_board generic HAL_SRAM_NOINIT;
static struct {
	bool active, unstable, ram_probed;
	uint8_t from;
	const char *template;
	unsigned why;
} generic_info HAL_SRAM_NOINIT;

/* memcpy() runs from SDRAM, not loaded yet: the copy is by words, which the compiler can't turn
 * into a call through the volatile accesses. */
static void copy_board(struct fw89_board *dst, const struct fw89_board *src) {
	_Static_assert(sizeof(*dst) % 4 == 0 && _Alignof(struct fw89_board) >= 4, "word copy");
	const volatile uint32_t *s = (const volatile uint32_t *)src;
	volatile uint32_t *d = (volatile uint32_t *)dst;
	for (unsigned i = 0; i < sizeof(*dst) / 4; i++)
		d[i] = s[i];
}

static const struct fw89_board *sgold_generic(const struct hal_board_facts *f, bool unstable) {
	const struct fw89_board *t = NULL;
	uint8_t from = FROM_MODEL;

	/* FW89 runs from CS0's NOR: without a die there it can't be this flash. */
	if (!f->probed || !f->die[0].size_log2)
		return NULL;
	for (unsigned i = 0; i < FW89_IMAGE_BOARDS && !t && f->model[0]; i++)
		if (strcmp(f->model, fw89_boards[i].model) == 0)
			t = &fw89_boards[i];
	for (unsigned i = 0; i < FW89_IMAGE_BOARDS && !t && !unstable; i++)
		if (fw89_sgold_types[i] == (f->straps & 0x1F)) {
			t = &fw89_boards[i];
			from = FROM_TYPE;
		}
	if (!t) {
		t = &fw89_boards[fw89_sgold_generic_template];
		from = FROM_DEFAULT;
	}
	copy_board(&generic, t);
	generic.name = "sgold";
	generic.model = f->model[0] ? f->model : "?";
	generic.hardware_id = 0;
	if (from != FROM_MODEL) {
		/* Nothing phone-specific (the S66's battery, light, card) on another phone. */
		generic.phone = FW89_PHONE_SGOLD;
		generic.has_card = false;
		generic.eelite = generic.eefull = 0;
		generic.speaker_route = FW89_SPEAKER_NONE;
	}
	generic_info.active = true;
	generic_info.unstable = unstable;
	generic_info.ram_probed = false;
	generic_info.from = from;
	generic_info.template = t->name;
	generic_info.why = hal_board_check(f, t);
	return &generic;
}

bool hal_sgold_generic(void) {
	return generic_info.active;
}

void hal_sgold_generic_bridge(uint8_t bridge, bool wide, uint8_t panel) {
	/* A board with the phone's own model already has its display path. */
	if (!generic_info.active || generic_info.from == FROM_MODEL)
		return;
	generic.bridge = bridge;
	generic.bridge_wide = wide;
	generic.panel = panel;
	generic.panel_name = panel == FW89_PANEL_SSD1286 ? "ssd1286" : "lr38826";
}

void hal_sgold_ram_probed(uint32_t bytes) {
	if (!generic_info.active)
		return;
	generic.ram_size = bytes;
	generic_info.ram_probed = true;
}

static void text_put(char *buf, size_t size, size_t *len, const char *s) {
	for (; *s; s++, (*len)++)
		if (*len + 1 < size)
			buf[*len] = *s;
	if (size)
		buf[*len < size ? *len : size - 1] = 0;
}

size_t hal_sgold_generic_text(char *buf, size_t size) {
	static const char *const from[] = {
	        [FROM_MODEL] = "same model", [FROM_TYPE] = "same mobile type",
	        [FROM_DEFAULT] = "R65 default"};
	size_t len = 0;

	if (size)
		buf[0] = 0;
	if (!generic_info.active)
		return 0;
	text_put(buf, size, &len, "detected-generic from ");
	text_put(buf, size, &len, generic_info.template);
	text_put(buf, size, &len, " (");
	text_put(buf, size, &len, from[generic_info.from]);
	text_put(buf, size, &len, "); differs in");
	if (generic_info.why & HAL_BOARD_WRONG_HWID)
		text_put(buf, size, &len, generic_info.from == FROM_MODEL ? " straps" : " model");
	if (generic_info.why & HAL_BOARD_WRONG_FLASH)
		text_put(buf, size, &len, " flash");
	if (generic_info.why & HAL_BOARD_WRONG_BOOTCORE)
		text_put(buf, size, &len, " bootcore");
	if (generic_info.unstable)
		text_put(buf, size, &len, " (straps unstable)");
	text_put(buf, size, &len, generic_info.ram_probed ? "; ram probed" : "; ram assumed");
	text_put(buf, size, &len, "; assumed: keypad, display path, light, audio of ");
	text_put(buf, size, &len, generic_info.template);
	return len;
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
#ifdef FW89_SGOLD_ONLY
	unsigned matches;
	const struct fw89_board *detected =
	        first == second ? hal_board_match(facts, fw89_boards, FW89_IMAGE_BOARDS, &matches)
	                        : NULL;
	generic_info.active = false;
	if (!detected)
		detected = sgold_generic(facts, first != second);
	if (!detected)
		return NULL;
#else
	if (first != second)
		return NULL;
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
	       s66_ram_window(EBU_ADDRSEL(1)) && EBU_BUSCON(1) == 0x30700200 &&
	       s66_loader_timing(EBU_SDRMCON(0), EBU_ADDRSEL(1)) && EBU_SDRMOD(0) == 0x33 &&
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

static bool phase2(bool on) {
	uint32_t channels = hal_dma_halt();
	bool ok = phase2_select(on, saved_con0);
	hal_dma_resume(channels);
	return ok;
}

bool hal_s66_set_cpu_mhz(unsigned mhz) {
	uint32_t mask = CGU_CON2_CPU_DIV | CGU_CON2_CPU_DIV_EN;
	/* The bridge's 32 kHz clock (hal_clk32_request) may be on, as in the stock (2100E122). */
	uint32_t ignore = mask | CGU_CON2_CLK32K_EN;
	uint32_t old = CGU_CON2;
	bool fast = CGU_CON1 == 0x00420002;

	if ((mhz != 208 && mhz != 104 && mhz != 52 && mhz != 26) ||
	        (old & ~ignore) != (0x2000E122 & ~ignore) ||
	        (!fast && CGU_CON1 != 0x00220002))
		return false;
	if (fast && mhz != 208 && !phase2(false))
		return false;
	if (!fast && mhz == 208) {
		if (CGU_OSC != 0x00030101 || !stable_memory_clock() ||
		        hal_clock_ahb_hz() != 104000000)
			return false;
		saved_con0 = CGU_CON0;
		if (!phase2(true))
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
			phase2(false);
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
 * The CPU clock on SGOLD flash images (doc/hw/sgold-s66-clocks.md "Clock switching" and "208 MHz").
 * 104, 52 and 26 MHz are the stock S65/S66's CPU domain: the CPU on the PLL's 104 MHz through
 * CGU_CON2's divider alone, 0100 for / 1, 1100 for / 2 and 1300 for / 4. 208 MHz is the community
 * PMB8875 patches' (doc/hw/sgold-208-evidence.md): the AHB on phase shifter 2 at 208 MHz with the
 * CPU undivided. At every level the EBU stays on the PLL's 104 MHz, the source hal_sgold_clocks()
 * gave it. The NOR read profiles below leave SDRAM refresh (SDRMREF) alone.
 * The DSP, FPI1, FPI2 and fSYS keep their sources too.
 */
#define PSR_IF      (BIT(7) | BIT(6))
#define CON2_CPU    (CGU_CON2_CPU_DIV_EN | CGU_CON2_CPU_DIV)
#define OSC_PHASE2  (CGU_OSC_PHASE2_POWER_UP | CGU_OSC_PHASE2_BYPASS_N)
/* K1 = 1, K2 = 0: 104 MHz x 12 / 6, the patches' phase 2 byte 08. */
#define PHASE2_208  (1u << CGU_CON0_PHASE2_K1_SHIFT)
#define EBUCLC2_REQ BIT(SCU_EBUCLC2_FLAG1_SHIFT)
#define EBUCLC2_RDY BIT(SCU_EBUCLC2_READY_SHIFT)
#define EBUCLC1_REQ BIT(SCU_EBUCLC1_FLAG1_SHIFT)
#define EBUCLC1_RDY BIT(SCU_EBUCLC1_READY_SHIFT)

static const uint16_t level_mhz[HAL_CLOCK_LEVELS] = {26, 52, 104, 208};

static bool ahb_on_phase2(void) {
	return (CGU_CON1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PHASE2;
}

static uint32_t ahb_mhz(void) {
	uint32_t sel = CGU_CON1 & CGU_CON1_AHB_CLKSEL;

	return sel == CGU_CON1_AHB_CLKSEL_PHASE2 ? 208 : sel == CGU_CON1_AHB_CLKSEL_PLL ? 104 : 0;
}

static uint32_t con2_div(uint32_t con2) {
	return (con2 & CGU_CON2_CPU_DIV_EN) ? ((con2 & CGU_CON2_CPU_DIV) >> CGU_CON2_CPU_DIV_SHIFT) + 1 : 1;
}

static uint32_t con2_with(uint32_t con2, uint32_t div) {
	return (con2 & ~CON2_CPU) | (div >= 4 ? 0x1300u : div == 2 ? 0x1100u : 0x0100u);
}

static enum hal_clock_level level_of(uint32_t mhz) {
	return mhz >= 208 ? HAL_CLOCK_208M : mhz >= 104 ? HAL_CLOCK_104M : mhz >= 52 ? HAL_CLOCK_52M
	                                                                           : HAL_CLOCK_6M5;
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

/* As the stock's clock_domain_apply() does it (S66 A082DB18), in one write from the running code. */
void hal_sgold_ebu_follow_ahb(void) {
	uint32_t psr = irq_mask();

	if ((CGU_CON1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PLL &&
	        (CGU_CON2 & CGU_CON2_EBU_CLKSEL) != CGU_CON2_EBU_CLKSEL_AHB)
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_EBU_CLKSEL) | CGU_CON2_EBU_CLKSEL_AHB;
	irq_restore(psr);
}

/* The stock's idle routine (A14B78B0): the divider for the wait, the write buffer drained, wait
 * for interrupt, the saved CGU_CON2 back. At 208 MHz the divider's / 4 gives 52 MHz at most. */
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out) {
	uint32_t psr = irq_mask();
	uint32_t con2 = CGU_CON2, ahb = ahb_mhz(), run = con2_div(con2), div = run, t1, t2, tmp;
	uint32_t want = level_mhz[level < HAL_CLOCK_LEVELS ? level : HAL_CLOCK_208M];

	if (ahb && want < ahb / run) {
		/* The stocks' limit while DMA runs (doc/hw/sgold-s66-peripherals.md D6). */
		unsigned most = DMAC_EN_CHAN ? 2 : 4;
		div = ahb / want;
		if (div > most)
			div = most > run ? most : run;
	}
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
		out->level = level_of(ahb / div);
		out->down_us = t1 - t0;
		out->wait_us = t2 - t1;
		out->up_us = t3 - t2;
	}
}

/* EBU_CON's SDRAM clock mode under the EBU's own handshake, as the SGOLD2 stock changes it
 * (hal/src/boot/clock.c run_switch). */
static HAL_RAMFUNC bool sdram_clock_mode(bool sdcmsel) {
	SCU_EBUCLC1 |= EBUCLC1_REQ;
	for (unsigned n = 100000; !(SCU_EBUCLC1 & EBUCLC1_RDY); n--)
		if (!n) {
			SCU_EBUCLC1 = 0;
			return false;
		}
	if (sdcmsel)
		EBU_CON |= EBU_CON_SDCMSEL;
	else
		EBU_CON &= ~EBU_CON_SDCMSEL;
	SCU_EBUCLC1 = 0;
	return true;
}

/*
 * The 208 MHz switch runs from SRAM on a stack in SRAM, with the D-cache cleaned first: between
 * its first clock write and the end of its checks nothing touches SDRAM but the checks themselves
 * (doc/hw/sgold-s66-clocks.md "208 MHz"). Its state is in SRAM for the same reason.
 */
#define FLASH_LINES 4
#define GUARD       0x5A0F3CC3u
#define SW_STACK    192

/* The NOR at 208 MHz: profile 0 as the CF75/C75 patches leave it; profile 1 with BFCON's EXTCLOCK
 * one divider step slower, for a burst flash clock that follows the AHB (doc/hw/sgold-s66-clocks.md
 * "208 MHz"). SDRAM keeps its clocks: slower, its refresh would be too. */
#define EBU_PROFILES 4

static struct {
	const volatile uint32_t *flash[FLASH_LINES];
	uint32_t want[FLASH_LINES][8];
	uint32_t sdrmod[2];
	uint32_t bfcon, busap0, buscon0;
	bool sdcmsel, s66_intel;
	uint8_t profile, first;
	struct hal_clock_bus bus;
} sw HAL_SRAM_NOINIT;
static uint32_t sw_stack[SW_STACK] HAL_SRAM_NOINIT __attribute__((aligned(8)));
/* The last switch's fault (hal_clock_run_fault()) and whether sw.bus holds a switch's registers. */
static uint32_t run_fault;
static bool switched;
/* SDRAM: lines 0 and 3 guard the two lines the check writes. */
static uint32_t probe[32] __attribute__((aligned(32)));

static HAL_ALWAYS_INLINE void drain(void) {
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

static HAL_ALWAYS_INLINE void line_invalidate(const volatile void *p) {
	__asm__ volatile("mcr p15, 0, %0, c7, c6, 1" : : "r"((uintptr_t)p & ~31u) : "memory");
}

static HAL_ALWAYS_INLINE void line_clean(const volatile void *p) {
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"((uintptr_t)p & ~31u) : "memory");
}

static HAL_ALWAYS_INLINE void dcache_clean(void) {
	__asm__ volatile("1: mrc p15, 0, APSR_nzcv, c7, c10, 3\n\tbne 1b" : : : "cc", "memory");
	drain();
}

static HAL_ALWAYS_INLINE void bus_read(struct hal_clock_bus *b) {
	b->ebu_con = EBU_CON;
	b->bfcon = EBU_BFCON;
	b->buscon0 = EBU_BUSCON(0);
	for (unsigned n = 0; n < 2; n++) {
		b->sdrmod[n] = EBU_SDRMOD(n);
		b->sdrmcon[n] = EBU_SDRMCON(n);
	}
	b->con0 = CGU_CON0;
	b->con1 = CGU_CON1;
	b->con2 = CGU_CON2;
	b->osc = CGU_OSC;
	b->ebuclc1 = SCU_EBUCLC1;
	b->ebuclc2 = SCU_EBUCLC2;
}

/* NOR through fresh line fills against what they read before the switch; SDRAM by single writes
 * (the D-cache doesn't allocate on a write miss) read back by line fills, then by a cleaned line's
 * burst write; the guard lines around them unchanged. */
static HAL_ALWAYS_INLINE uint32_t check(uint32_t seed, unsigned first_word) {
	uint32_t fault = 0;
	for (unsigned l = 0; l < FLASH_LINES; l++) {
		line_invalidate(sw.flash[l]);
		for (unsigned j = 0; j < 8; j++) {
			unsigned i = (first_word + j) & 7;
			uint32_t got = sw.flash[l][i];
			if (got == sw.want[l][i])
				continue;
			if (!(fault & HAL_CLOCK_FAULT_FLASH) && !sw.bus.nor[sw.bus.profile].addr) {
				sw.bus.nor[sw.bus.profile].addr = (uint32_t)(uintptr_t)&sw.flash[l][i];
				sw.bus.nor[sw.bus.profile].want = sw.want[l][i];
				sw.bus.nor[sw.bus.profile].got = got;
			}
			fault |= HAL_CLOCK_FAULT_FLASH;
		}
	}
	volatile uint32_t *t = &probe[8];
	line_invalidate(t);
	line_invalidate(t + 8);
	for (unsigned i = 0; i < 16; i++)
		t[i] = seed ^ (i * 0x9E3779B9u);
	drain();
	for (unsigned i = 0; i < 16; i++)
		if (t[i] != (seed ^ (i * 0x9E3779B9u)))
			fault |= HAL_CLOCK_FAULT_SDRAM_WORD;
	for (unsigned i = 0; i < 16; i++)
		t[i] = ~(seed ^ (i * 0x9E3779B9u));
	line_clean(t);
	line_clean(t + 8);
	drain();
	line_invalidate(t);
	line_invalidate(t + 8);
	for (unsigned i = 0; i < 16; i++)
		if (t[i] != ~(seed ^ (i * 0x9E3779B9u)))
			fault |= HAL_CLOCK_FAULT_SDRAM_LINE;
	volatile uint32_t *g = probe;
	line_invalidate(g);
	line_invalidate(g + 24);
	for (unsigned i = 0; i < 8; i++)
		if (g[i] != GUARD || g[24 + i] != GUARD)
			fault |= HAL_CLOCK_FAULT_GUARD;
	return fault;
}

/* SDRMOD with the burst length the patches use beside SDCMSEL clear: one (C75v22 20, CX75v25 30,
 * sgold-208-evidence.md). The write runs the controller's mode set; SDRM_BUSY covers it. */
static HAL_RAMFUNC bool sdram_mode(unsigned n, uint32_t mode) {
	if (EBU_SDRMOD(n) == mode)
		return true;
	EBU_SDRMOD(n) = mode;
	for (unsigned k = 100000; EBU_SDRSTAT(n) & EBU_SDRSTAT_SDRM_BUSY; k--)
		if (!k)
			return false;
	return true;
}

/* Profile 1's burst flash clock, before the AHB doubles: LMB/2 -> LMB/4 (LMB -> LMB/2), and the
   clock feedback's read latency with it where it is the field's 2 * (EXTCLOCK + 1). */
static HAL_RAMFUNC uint32_t nor_slow(void) {
	uint32_t v = sw.bfcon;
	unsigned ext = (v & EBU_BFCON_EXTCLOCK) >> EBU_BFCON_EXTCLOCK_SHIFT, slow = ext ? 3u : 1u;
	if (ext == 3)
		return HAL_CLOCK_FAULT_EBU;
	v = (v & ~EBU_BFCON_EXTCLOCK) | slow << EBU_BFCON_EXTCLOCK_SHIFT;
	if ((sw.bfcon & EBU_BFCON_DTALTNCY) >> EBU_BFCON_DTALTNCY_SHIFT == 2 * (ext + 1))
		v = (v & ~EBU_BFCON_DTALTNCY) | 2 * (slow + 1) << EBU_BFCON_DTALTNCY_SHIFT;
	EBU_BFCON = v;
	return 0;
}

/*
 * The AHB to phase shifter 2 or back to the PLL, in the patches' order: the EBU's clock handshake
 * once (SCU_EBUCLC2, as the SGOLD2 stock before its 208 MHz), EBU_CON's SDCMSEL cleared under the
 * EBUCLC1 handshake and SDRMOD's burst length 1 (all three PMB8875 patches), phase 2 set to 208 MHz
 * and powered, the CPU undivided, then the AHB selector; profile 1 also slows the burst flash
 * clock (nor_slow). Back: the AHB on the PLL, BFCON, phase 2 off, SDRMOD and SDCMSEL as they were.
 */
static HAL_RAMFUNC uint32_t ahb_select_phase2(bool on, unsigned profile) {
	drain();
	if (!on) {
		uint32_t fault = 0;
		CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PLL;
		if ((CGU_CON1 & CGU_CON1_AHB_CLKSEL) != CGU_CON1_AHB_CLKSEL_PLL)
			return HAL_CLOCK_FAULT_CGU;
		if (profile)
			EBU_BFCON = sw.bfcon;
		if (profile >= 2)
			EBU_BUSAP(0) = sw.busap0;
		if (profile == 3)
			EBU_BUSCON(0) = sw.buscon0;
		if (EBU_BUSCON(0) != sw.buscon0 || EBU_BUSAP(0) != sw.busap0 || EBU_BFCON != sw.bfcon)
			fault |= HAL_CLOCK_FAULT_EBU;
		CGU_OSC &= ~OSC_PHASE2;
		for (unsigned n = 0; n < 2; n++)
			if (!sdram_mode(n, sw.sdrmod[n]))
				fault |= HAL_CLOCK_FAULT_EBU;
		if (sw.sdcmsel && !(EBU_CON & EBU_CON_SDCMSEL) && !sdram_clock_mode(true))
			fault |= HAL_CLOCK_FAULT_EBU;
		return fault;
	}
	/* Before anything can fail: the way back after a failure writes them. */
	sw.bfcon = EBU_BFCON;
	sw.busap0 = EBU_BUSAP(0);
	sw.buscon0 = EBU_BUSCON(0);
	sw.sdcmsel = (EBU_CON & EBU_CON_SDCMSEL) != 0;
	sw.sdrmod[0] = EBU_SDRMOD(0);
	sw.sdrmod[1] = EBU_SDRMOD(1);
	/* After a deep sleep it follows the AHB (hal_sgold_ebu_follow_ahb()). */
	if ((CGU_CON2 & CGU_CON2_EBU_CLKSEL) == CGU_CON2_EBU_CLKSEL_AHB)
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_EBU_CLKSEL) | CGU_CON2_EBU_CLKSEL_PLL;
	if (!(CGU_OSC & CGU_OSC_PLL_BYPASS_N) || !(CGU_STAT & CGU_STAT_LOCK) ||
	        (CGU_CON1 & CGU_CON1_AHB_CLKSEL) != CGU_CON1_AHB_CLKSEL_PLL ||
	        (CGU_CON2 & CGU_CON2_EBU_CLKSEL) != CGU_CON2_EBU_CLKSEL_PLL)
		return HAL_CLOCK_FAULT_CGU;
	if (!(SCU_EBUCLC2 & EBUCLC2_RDY)) {
		SCU_EBUCLC2 |= EBUCLC2_REQ;
		for (unsigned n = 100000; !(SCU_EBUCLC2 & EBUCLC2_RDY); n--)
			if (!n)
				return HAL_CLOCK_FAULT_EBU;
	}
	if (sw.sdcmsel && !sdram_clock_mode(false))
		return HAL_CLOCK_FAULT_EBU;
	for (unsigned n = 0; n < 2; n++)
		if (!sdram_mode(n, (sw.sdrmod[n] & ~EBU_SDRMOD_BURSTL) | EBU_SDRMOD_BURSTL_1))
			return HAL_CLOCK_FAULT_EBU;
	if (sw.s66_intel && profile >= 2) {
		/* On the S66, extending the read strobes shifted the first bad word
		 * earlier. First try linear bursts at the original latency. If the
		 * second burst still fails, use the protected CS4 read timing on
		 * CS0. No write to the die or change to the command window. */
		if (profile == 2) {
			EBU_BFCON = sw.bfcon | EBU_BFCON_DBA0;
		} else {
			if (EBU_BUSCON(4) != 0x80520600 || EBU_BUSAP(4) != 0x89725220)
				return HAL_CLOCK_FAULT_EBU;
			EBU_BUSAP(0) = 0x89725220;
			EBU_BUSCON(0) = 0x80520600;
			if (EBU_BUSCON(0) != 0x80520600 || EBU_BUSAP(0) != 0x89725220)
				return HAL_CLOCK_FAULT_EBU;
		}
	} else if (profile) {
		uint32_t fault = nor_slow();
		if (fault)
			return fault;
		/* Other burst banks: extend CS0 address, read and recovery times. */
		if (profile >= 2)
			EBU_BUSAP(0) = sw.busap0 | EBU_BUSAP_ADDRC | EBU_BUSAP_AHOLDC |
			                EBU_BUSAP_WAITRDC | EBU_BUSAP_BURSTC | EBU_BUSAP_RDRECOVC;
	}
	uint32_t con0 = (CGU_CON0 & ~CGU_CON0_PHASE2_CONFIG) | PHASE2_208;
	if ((CGU_OSC & OSC_PHASE2) && CGU_CON0 != con0)
		CGU_OSC &= ~OSC_PHASE2;
	CGU_CON0 = con0;
	if ((CGU_OSC & OSC_PHASE2) != OSC_PHASE2) {
		CGU_OSC |= OSC_PHASE2;
		/* The SGOLD2 stock's PLL_Enable waits one STM tick for the new output. */
		uint32_t start = STM_TIM0;
		for (unsigned n = 100000; STM_TIM0 - start < 2; n--)
			if (!n)
				return HAL_CLOCK_FAULT_CGU;
	}
	CGU_CON2 = (CGU_CON2 & ~CON2_CPU) | 0x0100u;
	CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PHASE2;
	return (CGU_CON1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PHASE2 && CGU_CON0 == con0
	               ? 0
	               : HAL_CLOCK_FAULT_CGU;
}

/* On the SRAM stack: the switch and its checks; a failed switch to 208 MHz goes back at once and
 * checks again, and HAL_CLOCK_FAULT_BACK says the memory still failed at 104. A NOR failure alone
 * tries the next EBU profile; the one that worked is tried first next time. */
static HAL_RAMFUNC uint32_t switch_phase2(uint32_t on) {
	dcache_clean();
	uint32_t fault = 0;
	if (!on) {
		fault = ahb_select_phase2(false, sw.profile);
		bus_read(&sw.bus);
		return fault ? fault : check(0x10400001u, 0);
	}
	for (unsigned l = 0; l < FLASH_LINES; l++) {
		line_invalidate(sw.flash[l]);
		for (unsigned i = 0; i < 8; i++)
			sw.want[l][i] = sw.flash[l][i];
	}
	sw.bus.profile = 0;
	sw.bus.tried = 0;
	for (unsigned i = 0; i < EBU_PROFILES; i++)
		sw.bus.nor[i].addr = sw.bus.nor[i].want = sw.bus.nor[i].got = 0;
	fault = check(0x10400000u, 0);
	if (fault) {
		bus_read(&sw.bus);
		return fault | HAL_CLOCK_FAULT_BEFORE;
	}
	uint32_t tried = 0;
	for (unsigned p = sw.first; p < EBU_PROFILES; p++) {
		fault = ahb_select_phase2(true, p);
		bus_read(&sw.bus);
		sw.bus.profile = (uint8_t)p;
		/* A line fill can start in either half of a burst. Exercise every
		 * starting word before running code from a new read profile. */
		unsigned starts = sw.s66_intel ? 8 : 1;
		for (unsigned i = 0; !fault && i < starts; i++)
			fault = check(0x20800000u + p + 16 * i, i);
		if (!fault) {
			sw.profile = (uint8_t)p;
			sw.first = (uint8_t)p;
			sw.bus.tried = tried;
			return 0;
		}
		tried |= fault << (8 * p);
		uint32_t back = ahb_select_phase2(false, p);
		if (back || check(0x10400002u, 0))
			return fault | HAL_CLOCK_FAULT_BACK;
		if (fault != HAL_CLOCK_FAULT_FLASH)
			break;
		if (p == 2 && !sw.s66_intel)
			break;
		if (p >= 1 && (sw.bfcon != 0x4b43 || sw.busap0 != 0x89321220 || EBU_BUSCON(0) != 0xa2520e00))
			break;
	}
	sw.bus.tried = tried;
	return fault;
}

static HAL_RAMFUNC __attribute__((naked)) uint32_t on_sram_stack(
        uint32_t arg, uint32_t (*fn)(uint32_t), uint32_t *top) {
	__asm__ volatile("push {r4, lr}\n\t"
	                 "mov r4, sp\n\t"
	                 "mov sp, r2\n\t"
	                 "blx r1\n\t"
	                 "mov sp, r4\n\t"
	                 "pop {r4, pc}");
}

static uint32_t run_phase2(bool on) {
	uint32_t channels = hal_dma_halt();
	if (on) {
		/* Code, read-only data and the vectors' neighbourhood: lines the flash serves. */
		sw.flash[0] = (const volatile uint32_t *)((uintptr_t)hal_clock_run & ~31u);
		sw.flash[1] = (const volatile uint32_t *)((uintptr_t)level_mhz & ~31u);
		sw.flash[2] = (const volatile uint32_t *)((uintptr_t)hal_clock_wait & ~31u);
		sw.flash[3] = (const volatile uint32_t *)((uintptr_t)hal_clock_cpu_hz & ~31u);
		for (unsigned i = 0; i < 32; i++)
			probe[i] = GUARD;
		const struct hal_boot_flash_id *die = &hal_board_facts()->die[0];
		sw.s66_intel = fw89_board()->phone == FW89_PHONE_S66 &&
		        die->vendor == 0x89 && die->device == 0x880d;
		if (!switched)
			sw.first = sw.profile = 0;
	}
	uint32_t fault = on_sram_stack(on, switch_phase2, sw_stack + SW_STACK);
	hal_dma_resume(channels);
	switched = true;
	return fault;
}

/* The stock's domain 1 configurations (A0839768) below 208 MHz: the AHB on the PLL, CGU_CON2's
 * divider picks the CPU clock. Read back; the old clocks come back when the readback differs. */
bool hal_clock_run(enum hal_clock_level level) {
	uint32_t psr = irq_mask();
	uint32_t want = level_mhz[level < HAL_CLOCK_LEVELS ? level : HAL_CLOCK_208M];
	uint32_t con2 = CGU_CON2;

	run_fault = 0;
	if (want == 208) {
		if (!ahb_on_phase2())
			run_fault = run_phase2(true);
		/* Back on the PLL after a failed switch: the divider it had. */
		if (run_fault && !ahb_on_phase2())
			CGU_CON2 = con2;
	} else {
		if (ahb_on_phase2())
			run_fault = run_phase2(false);
		if (!ahb_on_phase2()) {
			uint32_t next = con2_with(CGU_CON2, 104 / want);
			drain();
			CGU_CON2 = next;
			if (CGU_CON2 != next)
				run_fault |= HAL_CLOCK_FAULT_CGU;
		}
	}
	if (!run_fault && hal_clock_cpu_hz() != want * 1000000u)
		run_fault = HAL_CLOCK_FAULT_CGU;
	irq_restore(psr);
	return run_fault == 0;
}

uint32_t hal_clock_run_fault(void) {
	return run_fault;
}

void hal_clock_run_bus(struct hal_clock_bus *now, struct hal_clock_bus *at_switch) {
	uint32_t psr = irq_mask();
	if (now)
		bus_read(now);
	if (at_switch && switched)
		*at_switch = sw.bus;
	else if (at_switch)
		*at_switch = (struct hal_clock_bus){0};
	irq_restore(psr);
}

uint32_t hal_clock_level_hz(enum hal_clock_level level) {
	return level_mhz[level < HAL_CLOCK_LEVELS ? level : HAL_CLOCK_208M] * 1000000u;
}
#endif

#ifdef FW89_S66_RAM_104
/* The S66 cable preloader uses controller 0 at CAS3. The cold-start pass
 * (hal_sgold_start) changes controllers and mode and would destroy the payload.
 * Preserve the BSP layout and use its live-SDRAM handshake. See sgold-startup.md. */
static HAL_ALWAYS_INLINE bool s66_ram_layout(uint32_t expected) {
	return s66_ram_window(EBU_ADDRSEL(1)) && EBU_BUSCON(1) == 0x30700200 &&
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
	/* The hardware ID is 0 on a board that is told by its straps and model name. */
	bool ok = report_reg(" hwid", board->hardware_id, !hal_sgold_generic());
	ok &= report_reg(" ram", board->ram_size, board->ram_size == (8u << 20) || board->ram_size == (16u << 20));
	ok &= report_reg(" cpu_hz", cpu_hz, cpu_hz == 26000000);
	ok &= report_reg("\r\nS66 chip", chip, (chip & SCU_CHIPID_CHIPD) == board->chip);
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
	ok &= report_reg("\r\nS66 cs1", cs1,
	        cs1 == (board->ram_size > FW89_BOARD_RAM_SIZE ? S66_RAM_WINDOW_16M : S66_RAM_WINDOW_8M));
	ok &= report_reg(" bus1", bus1, bus1 == 0x30700200);
	ok &= report_reg(" cs5", cs5, !(cs5 & 1));
	ok &= report_reg("\r\nS66 timing", timing, s66_loader_timing(timing, cs1));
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
