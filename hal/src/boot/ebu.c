/* SPDX-License-Identifier: MIT */
/*
 * Flash timings and SDRAM: the stock firmware's sequence from doc/hw/ebu-sdram.md, written as
 * the register values recorded in doc/hw/boot-handover.assets/ebu-writes-{el71,s75}.txt (D19).
 * Runs from SRAM after hal_boot_clocks(), with the EBU at its final 104 MHz.
 *
 * Differences from the recorded writes, all on chip selects that are disabled at the time:
 * - Where the stock builds a BUSCON value field by field while its chip select is disabled, only
 *   the last value is written, and repeated writes of the value a register already holds are left
 *   out (ebu-sdram.md fact 23).
 * - Step 4, the probe for more flash on CS2/CS6 and CS3/CSEMU, is left out: its result is known
 *   (nothing on the EL71; the S75's second chip is CS2, step 7). The slow timing the probe leaves
 *   in the aliases CS6 and CSEMU is written where the stock later enables them (steps 7 and 9).
 *   The EL71 therefore ends with CS2 and CS6 cleared instead of the probe's disabled 0x90000000
 *   windows.
 * - SDRMREF0 is written as 0x19 rather than 0xA19 (fact 6a).
 *
 * RAM-boot images (FW89_RAMBOOT, doc/ramboot.md) run from SDRAM that the bsp's preloader set up,
 * so they use hal_boot_ebu_ram() instead: the SDRAM controller keeps the preloader's settings, as
 * the bsp's hardware-validated flasher89 does after the same clock switch, and the flash is mapped
 * write-protected with the stock's asynchronous timing, CS4 as CS0's alias for the NOR driver's
 * commands to the stock FFS volumes (D38 amended 2026-12-11). Here, the only flash commands are
 * the read-only ID probe's (flash_id.S, D38 amended 2026-12-10) and CS0's OTP read for the IMEI
 * (D38 amended 2026-12-11, the IMEI); no burst mode, so no read configuration register write.
 * Flash images read CS0's ID and OTP too, in step 2a.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/boot.h>
#include <pmb887x.h>

#include "boot-internal.h"

/* CS0 as the bootcore leaves it: 0xA0000000, 64 MiB (boot-handover.md fact 18), disabled. */
#define BOOT_WINDOW 0xA0000010u

/* Slowest asynchronous timing, write-protected (fact 11). */
#define SLOW_BUSCON 0x80520637u
#define SLOW_BUSAP  0xFFFFFFFFu

#if defined(FW89_BOARD_EL71)
/* Facts 12, 14, 15. */
#define FLASH_WINDOW       0xA0000010u /* 64 MiB, disabled */
#define FLASH_ASYNC_BUSCON 0x00522600u
#define FLASH_ASYNC_BUSAP  0x44D15211u
#define FLASH_BURST_STEP1  0xA0522600u
#define FLASH_BURST_STEP2  0xA0522E00u
#define FLASH_BURST_BUSAP  0x8CE11222u
#define FLASH_BFCON_STEP   0x00004403u
#define FLASH_BFCON        0x00004D03u
#define FLASH_RCR          0x5003u
#elif defined(FW89_BOARD_S68)
/* The EL71's sequence with the S68's burst timing (doc/hw/board-s68.md fact 2). */
#define FLASH_WINDOW       0xA0000010u
#define FLASH_ASYNC_BUSCON 0x00522600u
#define FLASH_ASYNC_BUSAP  0x44D15211u
#define FLASH_BURST_STEP1  0xA0522600u
#define FLASH_BURST_STEP2  0xA0522E00u
#define FLASH_BURST_BUSAP  0x8D221222u
#define FLASH_BFCON_STEP   0x00004403u
#define FLASH_BFCON        0x00004D43u
#define FLASH_RCR          0x2803u
#elif defined(FW89_BOARD_S75)
/* Facts 13, 14, 16; the window shrinks to the first 32 MiB chip. */
#define FLASH_WINDOW       0xA0000020u
#define FLASH_ASYNC_BUSCON 0x00520600u
#define FLASH_ASYNC_BUSAP  0x45F15222u
#define FLASH_BURST_STEP1  0xA0520600u
#define FLASH_BURST_STEP2  0xA0520E00u
#define FLASH_BURST_BUSAP  0x89221222u
#define FLASH_BFCON_STEP   0x00004603u
#define FLASH_BFCON        0x00004F43u
#define FLASH_RCR          0x20C3u
/* Fact 18: the second flash chip on CS2, with CS6 as its slow alias. */
#define FLASH2_WINDOW      0xA2000020u
#define FLASH2_BUSCON      0x00522601u
#define FLASH2_BUSAP       0x48D05211u
#else
#error "no EBU sequence for this board"
#endif

#define FLASH_BURST_BUSCON 0xA2520E00u
#define FLASH_BFCON_INIT   0x00000403u

/* Facts 1-4, 6, 8. */
#define SDRAM_WINDOW      0xA8000030u /* 16 MiB, disabled */
#define SDRAM_BUSCON_INIT 0x30000000u
#define SDRAM_BUSCON      0x30720200u
#define SDRAM_VIEW_BUSCON 0x30420200u /* CS5, set up but never enabled */
#define SDRAM_SDRMOD      0x00000033u
#define SDRAM_SDRMCON     0x00D7A870u
#define SDRAM_SDRMREF     0x00000019u
#define EBU_CON_SDCMSEL   BIT(26)

/* Fact 21. */
#define CS3_WINDOW 0xC0000040u
#define CS3_BUSCON 0x00422670u
#define CS3_BUSAP  0x41F8FF00u

#define ENABLE EBU_ADDRSEL_REGENAB
#define WP     EBU_BUSCON_WRITE

/* hal_boot_flash_id()'s answer (flash_id.S). */
#define ID_ANSWERED 0x80000000u
#define ID_AMD      0x40000000u /* command set 0x0002; bits 0-15 the third device word */
#define CMDSET_AMD  0x0002u
#define PSR_IRQ_FIQ 0xC0u

/* Set before .bss is cleared, so it lives in SRAM. */
static struct hal_boot_otp boot_otp HAL_SRAM_NOINIT;

const struct hal_boot_otp *hal_boot_otp(void) {
	return &boot_otp;
}

/*
 * The IMEI's OTP bytes of CS0's die (doc/hw/imei.md fact 13), after its ID probe gave answer:
 * through base, mapped writable by the caller, from SRAM with IRQ and FIQ masked and nothing
 * else reading the flash.
 */
static HAL_RAMFUNC void read_otp(uint32_t base, uint64_t answer) {
	uint32_t cfi = (uint32_t)answer;
	uint16_t cmdset = cfi & ID_AMD ? CMDSET_AMD : (uint16_t)cfi;
	bool intel = cmdset == 0x0001u || cmdset == 0x0003u || cmdset == 0x0200u;

	boot_otp.source = HAL_BOOT_OTP_NOT_READ;
	boot_otp.cmdset = cfi & ID_ANSWERED ? cmdset : 0;
	for (unsigned i = 0; i < sizeof(boot_otp.bytes); i++)
		boot_otp.bytes[i] = 0xFF;
	if (!(cfi & ID_ANSWERED) || (!intel && cmdset != CMDSET_AMD))
		return;
	uint64_t v = hal_boot_flash_otp(base, cmdset == CMDSET_AMD);
	for (unsigned i = 0; i < sizeof(boot_otp.bytes); i++)
		boot_otp.bytes[i] = (uint8_t)(v >> (8 * i));
	boot_otp.source = cmdset == CMDSET_AMD ? HAL_BOOT_OTP_AMD : HAL_BOOT_OTP_INTEL;
}

#ifndef FW89_RAMBOOT
/* Fact 5. */
static HAL_ALWAYS_INLINE void sdram_set_mode(void) {
	EBU_SDRMOD(0) = SDRAM_SDRMOD;
	while (EBU_SDRSTAT(0) & EBU_SDRSTAT_SDRM_BUSY)
		;
}

/* The part both SDRAM blocks share (write list lines 46-56 and 129-139). */
static HAL_ALWAYS_INLINE void sdram_program(void) {
	EBU_BUSCON(1) = SDRAM_BUSCON;
	EBU_BUSAP(1) = 0;
	EBU_ADDRSEL(1) = SDRAM_WINDOW | ENABLE;
	sdram_set_mode();
	EBU_SDRMCON(0) = SDRAM_SDRMCON;
	EBU_BUSCON(1) = SDRAM_BUSCON;
	EBU_BUSAP(1) = 0;
	EBU_SDRMCON(0) = SDRAM_SDRMCON;
	sdram_set_mode();
	EBU_CON = EBU_CON_SDCMSEL;
	EBU_SDRMREF(0) = SDRAM_SDRMREF;
}

/*
 * The flash's read configuration register: command 0x60, then 0x03, both at the address that
 * carries the RCR value on A1-A16 (the stock's routine at SRAM 0x8A938, ebu-sdram.md fact 14).
 * It goes through CS4, the writable asynchronous alias.
 */
static HAL_ALWAYS_INLINE void flash_set_rcr(void) {
	volatile uint16_t *cmd = (volatile uint16_t *)(0xA0000000u | (FLASH_RCR << 1));

	*cmd = 0x60;
	*cmd = 0x03;
}

HAL_RAMFUNC void hal_boot_ebu(void) {
	/* 1. Clear CS1-CS6 and CSEMU. */
	for (unsigned n = 1; n <= 6; n++) {
		EBU_BUSCON(n) = 0;
		EBU_ADDRSEL(n) = 0;
		EBU_BUSAP(n) = 0;
	}
	EBU_EMUBC = 0;
	EBU_EMUAS = 0;
	EBU_EMUBAP = 0;

	/* 2. Fetch the flash through the slowest alias, CS4. */
	EBU_ADDRSEL(4) = BOOT_WINDOW;
	EBU_BUSCON(4) = SLOW_BUSCON;
	EBU_BUSAP(4) = SLOW_BUSAP;
	EBU_ADDRSEL(4) = BOOT_WINDOW | ENABLE;
	EBU_ADDRSEL(0) = BOOT_WINDOW;

	/* 2a. CS0's ID and its IMEI's OTP bytes through CS4, writable for the moment (doc/hw/imei.md
	 * fact 13). hal_boot_early() runs with IRQ and FIQ masked; nothing fetches from the flash. */
	EBU_BUSCON(4) = SLOW_BUSCON & ~WP;
	read_otp(BOOT_WINDOW & 0xFFFFF000u, hal_boot_flash_id(BOOT_WINDOW & 0xFFFFF000u));
	EBU_BUSCON(4) = SLOW_BUSCON;

	/* 3. SDRAM on CS1 (CS5 is a second view, left disabled). */
	EBU_BUSCON(1) = SDRAM_BUSCON_INIT;
	EBU_BUSCON(5) = SDRAM_BUSCON_INIT;
	EBU_CON = EBU_CON_SDCMSEL;
	EBU_ADDRSEL(1) = SDRAM_WINDOW;
	EBU_ADDRSEL(5) = SDRAM_WINDOW;
	EBU_BUSCON(5) = SDRAM_VIEW_BUSCON;
	sdram_program();

	/* 5. CS0 asynchronous with the intermediate timing; CS4 off. */
#if defined(FW89_BOARD_S75)
	EBU_ADDRSEL(4) = FLASH_WINDOW | ENABLE;
#endif
	EBU_BUSCON(0) = FLASH_ASYNC_BUSCON;
	EBU_BUSAP(0) = FLASH_ASYNC_BUSAP;
	EBU_ADDRSEL(0) = FLASH_WINDOW | ENABLE;
	EBU_ADDRSEL(4) = FLASH_WINDOW;

	/* 6. CS4 takes over again while CS0 becomes a burst flash window. */
	EBU_BUSCON(4) = FLASH_ASYNC_BUSCON;
	EBU_BUSAP(4) = FLASH_ASYNC_BUSAP;
	EBU_ADDRSEL(4) = FLASH_WINDOW | ENABLE;
	EBU_ADDRSEL(0) = FLASH_WINDOW;
	EBU_BUSCON(0) = FLASH_ASYNC_BUSCON | WP;
	EBU_BUSCON(0) = FLASH_BURST_STEP1;
	EBU_BUSCON(0) = FLASH_BURST_STEP2;
	EBU_BFCON = FLASH_BFCON_INIT;
	EBU_BUSCON(0) = FLASH_BURST_BUSCON;
	EBU_BUSAP(0) = FLASH_BURST_BUSAP;
	EBU_BUSCON(4) = FLASH_ASYNC_BUSCON;
	EBU_BUSAP(4) = FLASH_ASYNC_BUSAP;
	EBU_BFCON = FLASH_BFCON_STEP;
	EBU_BFCON = FLASH_BFCON;
	flash_set_rcr();
	EBU_ADDRSEL(0) = FLASH_WINDOW | ENABLE;
	EBU_BUSCON(4) = FLASH_ASYNC_BUSCON | WP;

	/* 8. The SDRAM block again, with CS1 still enabled (write list lines 118-139). */
	EBU_BUSCON(1) = SDRAM_BUSCON;
	EBU_BUSCON(5) = SDRAM_VIEW_BUSCON;
	EBU_CON = EBU_CON_SDCMSEL;
	EBU_ADDRSEL(1) = SDRAM_WINDOW | ENABLE;
	EBU_ADDRSEL(5) = SDRAM_WINDOW;
	sdram_program();

#if defined(FW89_BOARD_S75)
	/* 7. The second flash chip; the stock does this after the second SDRAM block. */
	EBU_BUSCON(6) = SLOW_BUSCON;
	EBU_BUSAP(6) = SLOW_BUSAP;
	EBU_ADDRSEL(2) = FLASH2_WINDOW;
	EBU_ADDRSEL(6) = FLASH2_WINDOW | ENABLE;
	EBU_BUSCON(2) = FLASH2_BUSCON;
	EBU_BUSAP(2) = FLASH2_BUSAP;
	EBU_ADDRSEL(6) = FLASH2_WINDOW;
	EBU_ADDRSEL(2) = FLASH2_WINDOW | ENABLE;
#endif

	/* 9. CS3 at 0xC0000000, with CSEMU as its slow alias while it is set up. */
	EBU_EMUBC = SLOW_BUSCON;
	EBU_EMUBAP = SLOW_BUSAP;
	EBU_ADDRSEL(3) = CS3_WINDOW;
	EBU_EMUAS = CS3_WINDOW | ENABLE;
	EBU_BUSCON(3) = CS3_BUSCON;
	EBU_BUSAP(3) = CS3_BUSAP;
	EBU_EMUAS = CS3_WINDOW;
	EBU_ADDRSEL(3) = CS3_WINDOW | ENABLE;
}
#else /* FW89_RAMBOOT */

static struct hal_boot_flash_probe flash_probe HAL_SRAM_NOINIT;

const struct hal_boot_flash_probe *hal_boot_flash_probe(void) {
	return &flash_probe;
}

/*
 * The stock's probe windows (doc/hw/nor-flash.md facts 22-26): CS0's die through its alias CS4,
 * CS2's through its alias CS6 at 0x90000000, both 64 MiB with the slowest timing, and the
 * window's WRITE bit cleared only around hal_boot_flash_id().
 */
#define PROBE_CS0_BASE 0xA0000000u
#define PROBE_CS2_BASE 0x90000000u
#define PROBE_WINDOW   0x00000010u /* 64 MiB */

static HAL_RAMFUNC void read_id(struct hal_boot_flash_id *out, unsigned alias, uint32_t base) {
	uint32_t cpsr;

	EBU_BUSCON(alias) = SLOW_BUSCON;
	EBU_BUSAP(alias) = SLOW_BUSAP;
	EBU_ADDRSEL(alias) = base | PROBE_WINDOW | ENABLE;
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | PSR_IRQ_FIQ) : "memory");
	EBU_BUSCON(alias) = SLOW_BUSCON & ~WP;
	uint64_t answer = hal_boot_flash_id(base);
	if (base == PROBE_CS0_BASE)
		read_otp(base, answer);
	EBU_BUSCON(alias) = SLOW_BUSCON;
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");
	EBU_ADDRSEL(alias) = 0;
	EBU_BUSCON(alias) = 0;
	EBU_BUSAP(alias) = 0;

	uint32_t cfi = (uint32_t)answer, id = (uint32_t)(answer >> 32);
	if (!(cfi & ID_ANSWERED))
		cfi = id = 0;
	out->vendor = (uint16_t)(id >> 16);
	out->device = (uint16_t)id;
	out->device2 = cfi & ID_AMD ? (uint16_t)cfi : 0;
	out->cmdset = cfi & ID_AMD ? CMDSET_AMD : (uint16_t)cfi;
	out->size_log2 = (uint8_t)(cfi >> 16);
}

/* Before anything reads the flash; CS0 is disabled while CS4 serves its die. */
static HAL_RAMFUNC void probe_ids(void) {
	EBU_ADDRSEL(0) = BOOT_WINDOW;
	read_id(&flash_probe.id[0], 4, PROBE_CS0_BASE);
	read_id(&flash_probe.id[1], 6, PROBE_CS2_BASE);
}

#if !defined(FW89_BOARD_S75)
#define HALF_WINDOW   0x02000000u
#define SAMPLE_FIRST  0x00090000u /* the stock firmware's code, in every version */
#define SAMPLE_STEP   0x0003B000u
#define SAMPLES       64u
#define SAMPLE_WORDS  4u
#define SAMPLES_LIVE  32u /* words of the code that must not read erased */
#define ERASED        0xFFFFFFFFu
#define HALF_CS0      0xA0000020u
#define SECOND_WINDOW 0xA2000020u

enum upper {
	UPPER_OWN,
	UPPER_MIRROR,
	UPPER_FLAT
};

static HAL_RAMFUNC const volatile uint32_t *sample(unsigned i, uint32_t half) {
	return (const volatile uint32_t *)(FW89_FLASH_BASE + half + SAMPLE_FIRST + i * SAMPLE_STEP);
}

/*
 * What the window's upper 32 MiB shows at the samples: the lower half again (a 32 MiB die that
 * ignores A25), one value other than erased everywhere (nothing driving the bus), or data of its
 * own. A lower half without enough live words counts as data of its own: no answer.
 */
static HAL_RAMFUNC enum upper upper_half(void) {
	uint32_t flat = *sample(0, HALF_WINDOW);
	unsigned live = 0;
	bool mirror = true, is_flat = flat != ERASED;

	for (unsigned i = 0; i < SAMPLES; i++) {
		for (unsigned w = 0; w < SAMPLE_WORDS; w++) {
			uint32_t lo = sample(i, 0)[w], hi = sample(i, HALF_WINDOW)[w];

			mirror = mirror && hi == lo;
			is_flat = is_flat && hi == flat;
			live += lo != ERASED && lo != flat;
		}
	}
	if (live < SAMPLES_LIVE)
		return UPPER_OWN;
	return mirror ? UPPER_MIRROR : is_flat ? UPPER_FLAT : UPPER_OWN;
}

/* From the CFI sizes; 0 when they don't decide it (no answer from CS0, or other sizes). */
static HAL_RAMFUNC enum hal_boot_flash_layout layout_by_id(void) {
	unsigned cs0 = flash_probe.id[0].size_log2, cs2 = flash_probe.id[1].size_log2;

	if (cs0 == 26)
		return HAL_FLASH_ONE_64;
	if (cs0 != 25)
		return 0;
	if (cs2 == 25)
		return HAL_FLASH_TWO_32;
	return cs2 == 0 ? HAL_FLASH_CS2_NONE : 0;
}

/*
 * The owner's S68 has two 32 MiB flash dies, the second on CS2 (doc/hw/board-s68.md facts 69,
 * 80-82), as the S75 has two chips (doc/hw/ebu-sdram.md fact 18). The dies' CFI sizes decide;
 * without an answer from CS0 the reads do: in CS0's 64 MiB window a 32 MiB die shows twice, or
 * the upper half reads one value. Then CS0 shrinks to 32 MiB and CS2 is mapped above it,
 * write-protected, with CS0's timing; if CS2 shows no die of its own either, the 64 MiB window
 * comes back.
 */
static HAL_RAMFUNC void map_second_die(void) {
	enum hal_boot_flash_layout by_id = layout_by_id();

	flash_probe.basis = by_id ? HAL_FLASH_BY_ID : HAL_FLASH_BY_READS;
	flash_probe.low = *sample(0, 0);
	flash_probe.high = *sample(0, HALF_WINDOW);
	flash_probe.cs2 = 0;
	if (by_id == HAL_FLASH_ONE_64 || (!by_id && upper_half() == UPPER_OWN)) {
		flash_probe.layout = HAL_FLASH_ONE_64;
		return;
	}
	if (by_id == HAL_FLASH_CS2_NONE) {
		flash_probe.layout = HAL_FLASH_CS2_NONE;
		return;
	}
	EBU_ADDRSEL(0) = HALF_CS0 | ENABLE;
	EBU_BUSCON(2) = FLASH_ASYNC_BUSCON | WP;
	EBU_BUSAP(2) = FLASH_ASYNC_BUSAP;
	EBU_ADDRSEL(2) = SECOND_WINDOW | ENABLE;
	flash_probe.cs2 = *sample(0, HALF_WINDOW);
	if (by_id == HAL_FLASH_TWO_32 || upper_half() == UPPER_OWN) {
		flash_probe.layout = HAL_FLASH_TWO_32;
		return;
	}
	EBU_ADDRSEL(2) = 0;
	EBU_BUSCON(2) = 0;
	EBU_BUSAP(2) = 0;
	EBU_ADDRSEL(0) = FLASH_WINDOW | ENABLE;
	flash_probe.layout = HAL_FLASH_CS2_NONE;
}
#endif

/*
 * After hal_boot_clocks(), from SRAM. CS1 (SDRAM, already moved to 0xA8000000 by head.S) is left
 * alone. Every flash window is write-protected (BUSCON WRITE, fact 19).
 */
HAL_RAMFUNC void hal_boot_ebu_ram(void) {
	for (unsigned n = 2; n <= 6; n++) {
		EBU_ADDRSEL(n) = 0;
		EBU_BUSCON(n) = 0;
		EBU_BUSAP(n) = 0;
	}
	EBU_EMUAS = 0;
	EBU_EMUBC = 0;
	EBU_EMUBAP = 0;
	probe_ids();

	/* Fact 5's asynchronous CS0, write-protected. */
	EBU_ADDRSEL(0) = FLASH_WINDOW;
	EBU_BUSCON(0) = FLASH_ASYNC_BUSCON | WP;
	EBU_BUSAP(0) = FLASH_ASYNC_BUSAP;
	EBU_ADDRSEL(0) = FLASH_WINDOW | ENABLE;

#if defined(FW89_BOARD_S75)
	/* Fact 18, write-protected. */
	EBU_BUSCON(2) = FLASH2_BUSCON | WP;
	EBU_BUSAP(2) = FLASH2_BUSAP;
	EBU_ADDRSEL(2) = FLASH2_WINDOW | ENABLE;
	flash_probe.layout = HAL_FLASH_TWO_32;
	flash_probe.basis = HAL_FLASH_BY_BOARD;
	flash_probe.low = flash_probe.high = flash_probe.cs2 = 0;
#else
	map_second_die();
#endif

	/* CS4 over CS0's window as the flash image has it: the asynchronous alias the NOR driver's
	 * commands go through, its write protection lifted for each one (hal/src/cfi). */
	EBU_BUSCON(4) = FLASH_ASYNC_BUSCON | WP;
	EBU_BUSAP(4) = FLASH_ASYNC_BUSAP;
	EBU_ADDRSEL(4) = EBU_ADDRSEL(0);

	/* Step 9. */
	EBU_BUSCON(3) = CS3_BUSCON;
	EBU_BUSAP(3) = CS3_BUSAP;
	EBU_ADDRSEL(3) = CS3_WINDOW | ENABLE;
}
#endif /* FW89_RAMBOOT */

/* Puts the SDRAM into self-refresh or takes it out (the bsp's flasher89 clocks.c). */
HAL_RAMFUNC void hal_boot_sdram_self_refresh(bool enter) {
	uint32_t cmd = enter ? EBU_SDRMREF_SELFREN : EBU_SDRMREF_SELFREX;

	EBU_SDRMREF(0) |= cmd;
	EBU_SDRMREF(0) &= ~cmd;
}

/* The stock's restart (doc/hw/watchdog.md fact 29, its SRAM routine 0x8AA88): RF_CLK parked
   around CS0 and CS2 going asynchronous with the slowest timing the stock uses there. */
#define RESET_BUSCON 0x80520600u
#if defined(FW89_BOARD_S75)
#define RESET_BUSAP 0x88F21000u
#else
#define RESET_BUSAP 0xFFFFFFFFu
#endif
#define RF_CLK_IN     GPIO_PS_MANUAL
#define RF_CLK_LOW    (GPIO_PS_MANUAL | GPIO_DIR_OUT)
#define RF_CLK_PULLUP (GPIO_PS_MANUAL | GPIO_PDPU_PULLUP)
#define RF_CLK_SETTLE 100u

HAL_RAMFUNC void hal_boot_ebu_restart(void) {
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_IN;
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_LOW;
	EBU_BUSCON(0) = RESET_BUSCON;
	EBU_BUSAP(0) = RESET_BUSAP;
	EBU_BUSCON(2) = RESET_BUSCON;
	EBU_BUSAP(2) = RESET_BUSAP;
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_PULLUP;
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_IN;
	for (volatile unsigned i = 0; i < RF_CLK_SETTLE; i++)
		;
}
