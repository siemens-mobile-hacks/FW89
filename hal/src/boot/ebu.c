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
 * - Step 4, the probe for more flash on CS2/CS6 and CS3/CSEMU, is left out: FW89's own ID probe
 *   (below) has found the dies. The slow timing the probe leaves in the aliases CS6 and CSEMU is
 *   written where the stock later enables them (steps 7 and 9). The EL71 therefore ends with CS2
 *   and CS6 cleared instead of the probe's disabled 0x90000000
 *   windows.
 * - SDRMREF0 is written as 0x19 rather than 0xA19 (fact 6a).
 *
 * RAM-boot images (FW89_RAMBOOT, doc/ramboot.md) run from SDRAM that the bsp's preloader set up, so
 * they use hal_boot_ebu_ram() instead: the SDRAM controller keeps the preloader's settings, as the
 * bsp's hardware-validated flasher89 does after the same clock switch, and the flash is mapped
 * write-protected with the stock's asynchronous timing, CS4 as CS0's alias for the NOR driver's
 * commands to the stock FFS volumes and to EEFULL's two fields (D38, D130, D137).
 *
 * Every image first runs hal_boot_flash_probe_ids(), for the board detection (D84), before the
 * clock switch and before any board-specific write: the stock's read-only ID probe on CS0, CS2 and
 * CS3 (doc/hw/nor-flash.md facts 22-26; D38) and CS0's OTP read for the IMEI (D38). The board's
 * values below are chosen by the descriptor it finds (hal_boot_ebu_for()).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/board.h>
#include <hal/boot.h>
#include <hal/cfi.h>
#include <hal/sgold.h>
#include <pmb887x.h>

#include "boot-internal.h"
#include "s66_sdram.h"
#include "sgold_flash.h"

/* CS0 as the bootcore leaves it: 0xA0000000, 64 MiB (boot-handover.md fact 18), disabled. */
#define BOOT_WINDOW 0xA0000010u

/* Slowest asynchronous timing, write-protected (fact 11). */
#define SLOW_BUSCON 0x80520637u
#define SLOW_BUSAP  0xFFFFFFFFu

/* The stock's restart (doc/hw/watchdog.md fact 29, its SRAM routine 0x8AA88). */
#define RESET_BUSAP_SLOWEST 0xFFFFFFFFu

/* Facts 12, 14, 15. */
static const struct hal_boot_ebu ebu_el71 = {
        .flash_window = 0xA0000010u, /* 64 MiB, disabled */
        .async_buscon = 0x00522600u,
        .async_busap = 0x44D15211u,
        .burst_step1 = 0xA0522600u,
        .burst_step2 = 0xA0522E00u,
        .burst_busap = 0x8CE11222u,
        .bfcon_step = 0x00004403u,
        .bfcon = 0x00004D03u,
        .rcr = 0x5003u,
        .reset_busap = RESET_BUSAP_SLOWEST,
};

/* The EL71's sequence with the S68's burst timing (doc/hw/board-s68.md fact 2). */
static const struct hal_boot_ebu ebu_s68 = {
        .flash_window = 0xA0000010u,
        .async_buscon = 0x00522600u,
        .async_busap = 0x44D15211u,
        .burst_step1 = 0xA0522600u,
        .burst_step2 = 0xA0522E00u,
        .burst_busap = 0x8D221222u,
        .bfcon_step = 0x00004403u,
        .bfcon = 0x00004D43u,
        .rcr = 0x2803u,
        .reset_busap = RESET_BUSAP_SLOWEST,
};

/* Facts 13, 14, 16; the window shrinks to the first 32 MiB chip. Fact 18: the second flash chip
 * on CS2, with CS6 as its slow alias. */
static const struct hal_boot_ebu ebu_intel_pair = {
        .flash_window = 0xA0000020u,
        .async_buscon = 0x00520600u,
        .async_busap = 0x45F15222u,
        .burst_step1 = 0xA0520600u,
        .burst_step2 = 0xA0520E00u,
        .burst_busap = 0x89221222u,
        .bfcon_step = 0x00004603u,
        .bfcon = 0x00004F43u,
        .rcr = 0x20C3u,
        .flash2_window = 0xA2000020u,
        .flash2_buscon = 0x00522601u,
        .flash2_busap = 0x48D05211u,
        .reset_busap = 0x88F21000u,
};

/* The other die combinations every SGOLD2 stock times alike (doc/hw/flash-chips.md facts 6-7). */
static const struct hal_boot_ebu ebu_intel_pair_burst = {
        .flash_window = 0xA0000020u,
        .async_buscon = 0x00520600u,
        .async_busap = 0x45F15222u,
        .burst_step1 = 0xA0520600u,
        .burst_step2 = 0xA0520E00u,
        .burst_busap = 0x89221222u,
        .bfcon_step = 0x00004603u,
        .bfcon = 0x00004F43u,
        .rcr = 0x20C3u,
        .cs2_burst = true,
        .flash2_window = 0xA2000020u,
        .flash2_buscon = 0x00520600u,
        .flash2_busap = 0x45F15222u,
        .reset_busap = 0x88F21000u,
};

static const struct hal_boot_ebu ebu_spansion_pair = {
        .flash_window = 0xA0000020u,
        .async_buscon = 0x00520600u,
        .async_busap = 0x85B15222u,
        .burst_step1 = 0xA0520600u,
        .burst_step2 = 0xA0520E00u,
        .burst_busap = 0x875A1222u,
        .bfcon_step = 0x00004603u,
        .bfcon = 0x00004F43u,
        .rcr = 0x1FCBu,
        .spansion = true,
        .cs2_burst = true,
        .flash2_window = 0xA2000020u,
        .flash2_buscon = 0x00520600u,
        .flash2_busap = 0x85B15222u,
        .reset_busap = 0x88F21000u,
};

/* Any other die FW89 drives (D84 amendment 2026-12-16): the probe's timing, write protected. */
static const struct hal_boot_ebu ebu_async_single = {
        .flash_window = 0xA0000010u,
        .async_buscon = SLOW_BUSCON,
        .async_busap = SLOW_BUSAP,
        .async_only = true,
        .reset_busap = RESET_BUSAP_SLOWEST,
};

static const struct hal_boot_ebu ebu_async_pair = {
        .flash_window = 0xA0000020u,
        .async_buscon = SLOW_BUSCON,
        .async_busap = SLOW_BUSAP,
        .async_only = true,
        .flash2_window = 0xA2000020u,
        .flash2_buscon = SLOW_BUSCON,
        .flash2_busap = SLOW_BUSAP,
        .reset_busap = RESET_BUSAP_SLOWEST,
};

const struct hal_boot_ebu *hal_boot_ebu_select(const struct fw89_board *board,
                                               const struct hal_board_facts *facts) {
	switch (hal_board_flash_timing(facts)) {
	case HAL_FLASH_SINGLE_BURST:
		/* Each stock writes its own (flash-chips.md fact 5); the S75's and C81's have none, so
		 * the EL71's. */
		return board->phone == FW89_PHONE_S68 ? &ebu_s68 : &ebu_el71;
	case HAL_FLASH_INTEL_PAIR:
		return &ebu_intel_pair;
	case HAL_FLASH_INTEL_PAIR_BURST:
		return &ebu_intel_pair_burst;
	case HAL_FLASH_SPANSION_PAIR:
		return &ebu_spansion_pair;
	default:
		return facts->die[1].size_log2 ? &ebu_async_pair : &ebu_async_single;
	}
}

#if !defined(FW89_UPDATER)
/* C81 and S68 use the same restart timing even with two dies (board-c81.md fact 36). */
static uint32_t reset_busap(const struct hal_boot_ebu *ebu) {
	if (fw89_board_is(FW89_PHONE_C81) || fw89_board_is(FW89_PHONE_S68))
		return RESET_BUSAP_SLOWEST;
	return ebu->reset_busap;
}
#endif

uint32_t hal_boot_ebu_reset_busap(void) {
#ifdef FW89_UPDATER
	extern uint32_t updater_reset_busap; /* os/updater/main.c */
	return updater_reset_busap;
#elif defined(FW89_RAMBOOT)
	return reset_busap(hal_boot_ebu_for(fw89_board()));
#else
	return reset_busap(hal_boot_ebu_select(fw89_board(), hal_board_facts()));
#endif
}

const struct hal_boot_ebu *hal_boot_ebu_for(const struct fw89_board *board) {
	switch (board->phone) {
	case FW89_PHONE_EL71:
	case FW89_PHONE_E71:
		return &ebu_el71;
	case FW89_PHONE_S68:
		return &ebu_s68;
	case FW89_PHONE_S75:
	case FW89_PHONE_C81:
		return &ebu_intel_pair;
	default:
		return NULL;
	}
}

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

/* --- The ID probe (D84, doc/hw/nor-flash.md facts 22-26) ------------------------------------- */

#ifdef FW89_RAMBOOT
static struct hal_boot_flash_probe flash_probe HAL_SRAM_NOINIT;

const struct hal_boot_flash_probe *hal_boot_flash_probe(void) {
	return &flash_probe;
}
#endif

/* The stock's probe windows: 64 MiB each with the slowest timing, the window's WRITE bit cleared
 * only around hal_boot_flash_id(). */
#define PROBE_CS0_BASE 0xA0000000u
#define PROBE_CS2_BASE 0x90000000u
#define PROBE_CS3_BASE 0x80000000u
#define PROBE_WINDOW   0x00000010u /* 64 MiB */

/* The bootcore's name and version (tools/fw89img/src/flash.ts), in an older and a newer place;
 * immediates, as .rodata may be in the flash being probed. */
#define BOOTCORE_NAME_AT(i)    ((i) ? 0xC70u : 0x870u)
#define BOOTCORE_VERSION_AT(i) ((i) ? 0x1200u : 0x200u)

struct cs_regs {
	uint32_t addrsel, buscon, busap;
};

static HAL_RAMFUNC void cs_save(unsigned n, struct cs_regs *r) {
	r->addrsel = EBU_ADDRSEL(n);
	r->buscon = EBU_BUSCON(n);
	r->busap = EBU_BUSAP(n);
}

static HAL_RAMFUNC void cs_restore(unsigned n, const struct cs_regs *r) {
	EBU_ADDRSEL(n) = r->addrsel & ~ENABLE;
	EBU_BUSCON(n) = r->buscon;
	EBU_BUSAP(n) = r->busap;
	EBU_ADDRSEL(n) = r->addrsel;
}

static HAL_RAMFUNC void read_id(struct hal_boot_flash_id *out, unsigned cs, uint32_t base) {
	uint32_t cpsr;

	EBU_BUSCON(cs) = SLOW_BUSCON;
	EBU_BUSAP(cs) = SLOW_BUSAP;
	EBU_ADDRSEL(cs) = base | PROBE_WINDOW | ENABLE;
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | PSR_IRQ_FIQ) : "memory");
	EBU_BUSCON(cs) = SLOW_BUSCON & ~WP;
	uint64_t answer = hal_boot_flash_id(base);
	if (base == PROBE_CS0_BASE)
		read_otp(base, answer);
	EBU_BUSCON(cs) = SLOW_BUSCON;
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");

	uint32_t cfi = (uint32_t)answer, id = (uint32_t)(answer >> 32);
	if (!(cfi & ID_ANSWERED))
		cfi = id = 0;
	out->vendor = (uint16_t)(id >> 16);
	out->device = (uint16_t)id;
	out->device2 = cfi & ID_AMD ? (uint16_t)cfi : 0;
	out->cmdset = cfi & ID_AMD ? CMDSET_AMD : (uint16_t)cfi;
	out->size_log2 = (uint8_t)(cfi >> 16);
}

static HAL_RAMFUNC void copy_flash(uint8_t *dst, uint32_t at, unsigned bytes) {
	for (unsigned i = 0; i < bytes; i += 2) {
		uint16_t v = *(const volatile uint16_t *)(PROBE_CS0_BASE + at + i);

		dst[i] = (uint8_t)v;
		dst[i + 1] = (uint8_t)(v >> 8);
	}
}

#ifdef FW89_RAMBOOT
/* Field by field: a struct copy may become a call of memcpy, in the flash. */
static HAL_RAMFUNC void copy_id(struct hal_boot_flash_id *to, const struct hal_boot_flash_id *from) {
	to->vendor = from->vendor;
	to->device = from->device;
	to->device2 = from->device2;
	to->cmdset = from->cmdset;
	to->size_log2 = from->size_log2;
}
#endif

HAL_RAMFUNC void hal_boot_flash_probe_ids(struct hal_boot_flash_id id[FW89_BOARD_FLASH_CS],
                                          struct hal_boot_bootcore_raw *bootcore) {
	struct cs_regs cs0, cs2, cs3, cs4, cs6;

	cs_save(0, &cs0);
	cs_save(2, &cs2);
	cs_save(3, &cs3);
	cs_save(4, &cs4);
	cs_save(6, &cs6);

	/* CS0 through CS4 with CS0 disabled, then the bootcore's bytes the same way, read-only. */
	EBU_ADDRSEL(0) = cs0.addrsel & ~ENABLE;
	read_id(&id[0], 4, PROBE_CS0_BASE);
	for (unsigned i = 0; i < HAL_BOOT_BOOTCORE_PLACES; i++) {
		copy_flash(bootcore->name[i], BOOTCORE_NAME_AT(i), sizeof(bootcore->name[i]));
		copy_flash(bootcore->version[i], BOOTCORE_VERSION_AT(i), sizeof(bootcore->version[i]));
	}
	EBU_ADDRSEL(4) = 0;

	/* CS2 through CS6 with CS2 disabled; CS3 only after a die on CS2, as the stock's table
	 * takes a third chip only after a second (fact 24). */
	EBU_ADDRSEL(2) = cs2.addrsel & ~ENABLE;
	read_id(&id[1], 6, PROBE_CS2_BASE);
	EBU_ADDRSEL(6) = 0;
	id[2].vendor = id[2].device = id[2].device2 = id[2].cmdset = 0;
	id[2].size_log2 = 0;
	if (id[1].size_log2) {
		EBU_ADDRSEL(3) = cs3.addrsel & ~ENABLE;
		read_id(&id[2], 3, PROBE_CS3_BASE);
		EBU_ADDRSEL(3) = 0;
	}

	cs_restore(6, &cs6);
	cs_restore(4, &cs4);
	cs_restore(3, &cs3);
	cs_restore(2, &cs2);
	cs_restore(0, &cs0);
#ifdef FW89_RAMBOOT
	copy_id(&flash_probe.id[0], &id[0]);
	copy_id(&flash_probe.id[1], &id[1]);
#endif
}

#ifndef FW89_RAMBOOT
/*
 * The flash's read configuration register: command 0x60, then 0x03, both at the address that
 * carries the RCR value on A1-A16 (the stock's routine at SRAM 0x8A938, ebu-sdram.md fact 14).
 * It goes through CS4, the writable asynchronous alias.
 */
static HAL_ALWAYS_INLINE void flash_set_rcr(uint32_t base, uint32_t rcr) {
	volatile uint16_t *cmd = (volatile uint16_t *)(base | (rcr << 1));

	*cmd = 0x60;
	*cmd = 0x03;
}

/* The paired chip select stays asynchronous for the NOR driver's commands. */
static HAL_ALWAYS_INLINE void flash_burst(const struct hal_boot_ebu *e, unsigned cs,
                                         uint32_t window) {
	EBU_BUSCON(cs + 4) = e->async_buscon;
	EBU_BUSAP(cs + 4) = e->async_busap;
	EBU_ADDRSEL(cs + 4) = window | ENABLE;
	EBU_ADDRSEL(cs) = window;
	EBU_BUSCON(cs) = e->async_buscon | WP;
	EBU_BUSCON(cs) = e->burst_step1;
	EBU_BUSCON(cs) = e->burst_step2;
	if (!cs)
		EBU_BFCON = FLASH_BFCON_INIT;
	EBU_BUSCON(cs) = FLASH_BURST_BUSCON;
	EBU_BUSAP(cs) = e->burst_busap;
	EBU_BUSCON(cs + 4) = e->async_buscon;
	EBU_BUSAP(cs + 4) = e->async_busap;
	if (!cs)
		EBU_BFCON = e->bfcon_step;
	EBU_BFCON = e->bfcon;
	if (e->spansion) {
		/* Type 12, volatile configuration through CS4 or CS6 (s75-flash-boot.md). */
		volatile uint16_t *die = (volatile uint16_t *)(window & 0xFFFFF000u);

		die[0x555] = 0xAA;
		die[0x2AA] = 0x55;
		die[0x555] = 0xD0;
		die[0] = (uint16_t)e->rcr;
		die[0] = 0xF0;
	} else {
		flash_set_rcr(window & 0xFE000000u, e->rcr);
	}
	EBU_ADDRSEL(cs) = window | ENABLE;
	EBU_BUSCON(cs + 4) = e->async_buscon | WP;
}
#endif

#if !defined(FW89_SGOLD_ONLY) || defined(FW89_RAMBOOT)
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

/* No burst: CS0 write protected, and CS4 its writable alias for the NOR driver's commands. */
static HAL_ALWAYS_INLINE void flash_async(uint32_t window, uint32_t buscon, uint32_t busap) {
	EBU_BUSCON(4) = buscon | WP;
	EBU_BUSAP(4) = busap;
	EBU_ADDRSEL(4) = window | ENABLE;
	EBU_BUSCON(0) = buscon | WP;
}

HAL_RAMFUNC void hal_boot_ebu(const struct hal_boot_ebu *e) {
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

	/* 3. SDRAM on CS1 (CS5 is a second view, left disabled). */
	EBU_BUSCON(1) = SDRAM_BUSCON_INIT;
	EBU_BUSCON(5) = SDRAM_BUSCON_INIT;
	EBU_CON = EBU_CON_SDCMSEL;
	EBU_ADDRSEL(1) = SDRAM_WINDOW;
	EBU_ADDRSEL(5) = SDRAM_WINDOW;
	EBU_BUSCON(5) = SDRAM_VIEW_BUSCON;
	sdram_program();

	/* 5. CS0 asynchronous with the intermediate timing; CS4 off. */
	if (e->flash2_window)
		EBU_ADDRSEL(4) = e->flash_window | ENABLE;
	EBU_BUSCON(0) = e->async_buscon;
	EBU_BUSAP(0) = e->async_busap;
	EBU_ADDRSEL(0) = e->flash_window | ENABLE;
	EBU_ADDRSEL(4) = e->flash_window;

	/* 6. Switch CS0 to burst reads through its asynchronous alias. */
	if (e->async_only)
		flash_async(e->flash_window, e->async_buscon, e->async_busap);
	else
		flash_burst(e, 0, e->flash_window);

	/* 8. The SDRAM block again, with CS1 still enabled (write list lines 118-139). */
	EBU_BUSCON(1) = SDRAM_BUSCON;
	EBU_BUSCON(5) = SDRAM_VIEW_BUSCON;
	EBU_CON = EBU_CON_SDCMSEL;
	EBU_ADDRSEL(1) = SDRAM_WINDOW | ENABLE;
	EBU_ADDRSEL(5) = SDRAM_WINDOW;
	sdram_program();

	if (e->flash2_window) {
		/* 7. The second flash chip; the stock does this after the second SDRAM block. */
		EBU_BUSCON(6) = SLOW_BUSCON;
		EBU_BUSAP(6) = SLOW_BUSAP;
		EBU_ADDRSEL(2) = e->flash2_window;
		EBU_ADDRSEL(6) = e->flash2_window | ENABLE;
		/* Write-protected, unlike the stock's Intel pair: hal_cfi_put() lifts WRITE per store
		 * (ebu-sdram.md, "FW89's implementation"). */
		EBU_BUSCON(2) = e->flash2_buscon | WP;
		EBU_BUSAP(2) = e->flash2_busap;
		EBU_ADDRSEL(6) = e->flash2_window;
		EBU_ADDRSEL(2) = e->flash2_window | ENABLE;
		if (e->cs2_burst)
			flash_burst(e, 2, e->flash2_window);
	}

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
static HAL_RAMFUNC void map_second_die(const struct hal_boot_ebu *e) {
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
	EBU_BUSCON(2) = e->async_buscon | WP;
	EBU_BUSAP(2) = e->async_busap;
	EBU_ADDRSEL(2) = SECOND_WINDOW | ENABLE;
	flash_probe.cs2 = *sample(0, HALF_WINDOW);
	if (by_id == HAL_FLASH_TWO_32 || upper_half() == UPPER_OWN) {
		flash_probe.layout = HAL_FLASH_TWO_32;
		return;
	}
	EBU_ADDRSEL(2) = 0;
	EBU_BUSCON(2) = 0;
	EBU_BUSAP(2) = 0;
	EBU_ADDRSEL(0) = e->flash_window | ENABLE;
	flash_probe.layout = HAL_FLASH_CS2_NONE;
}

/*
 * After hal_boot_clocks(), from SRAM. CS1 (SDRAM, already moved to 0xA8000000 by head.S) is left
 * alone. Every flash window is write-protected (BUSCON WRITE, fact 19). The dies' IDs come from
 * hal_boot_flash_probe_ids(), run before the clock switch.
 */
HAL_RAMFUNC void hal_boot_ebu_ram(const struct hal_boot_ebu *e) {
	for (unsigned n = 2; n <= 6; n++) {
		EBU_ADDRSEL(n) = 0;
		EBU_BUSCON(n) = 0;
		EBU_BUSAP(n) = 0;
	}
	EBU_EMUAS = 0;
	EBU_EMUBC = 0;
	EBU_EMUBAP = 0;

	/* Fact 5's asynchronous CS0, write-protected. */
	EBU_ADDRSEL(0) = e->flash_window;
	EBU_BUSCON(0) = e->async_buscon | WP;
	EBU_BUSAP(0) = e->async_busap;
	EBU_ADDRSEL(0) = e->flash_window | ENABLE;

	if (e->flash2_window) {
		/* Fact 18, write-protected. */
		EBU_BUSCON(2) = e->flash2_buscon | WP;
		EBU_BUSAP(2) = e->flash2_busap;
		EBU_ADDRSEL(2) = e->flash2_window | ENABLE;
		flash_probe.layout = HAL_FLASH_TWO_32;
		flash_probe.basis = HAL_FLASH_BY_BOARD;
		flash_probe.low = flash_probe.high = flash_probe.cs2 = 0;
	} else {
		map_second_die(e);
	}

	/* CS4 over CS0's window as the flash image has it: the asynchronous alias the NOR driver's
	 * commands go through, its write protection lifted for each one (hal/src/cfi). */
	EBU_BUSCON(4) = e->async_buscon | WP;
	EBU_BUSAP(4) = e->async_busap;
	EBU_ADDRSEL(4) = EBU_ADDRSEL(0);

	/* Step 9. */
	EBU_BUSCON(3) = CS3_BUSCON;
	EBU_BUSAP(3) = CS3_BUSAP;
	EBU_ADDRSEL(3) = CS3_WINDOW | ENABLE;
}
#endif /* FW89_RAMBOOT */

/* More polls than the controller can need; past them the clock switch goes on as without them. */
#define SELF_REFRESH_POLLS 10000u

/* Puts the SDRAM into self-refresh or takes it out, and waits until the controller says so, as the
 * stock does (its SRAM routines 0x8A1E4 and 0x8A228). */
HAL_RAMFUNC void hal_boot_sdram_self_refresh(bool enter) {
	uint32_t cmd = enter ? EBU_SDRMREF_SELFREN : EBU_SDRMREF_SELFREX;
	uint32_t done = enter ? EBU_SDRMREF_SELFRENST : EBU_SDRMREF_SELFREXST;

	EBU_SDRMREF(0) |= cmd;
	for (unsigned int n = SELF_REFRESH_POLLS; !(EBU_SDRMREF(0) & done) && n; n--)
		;
	EBU_SDRMREF(0) &= ~cmd;
}

#endif

#if !defined(FW89_SGOLD_ONLY) || !defined(FW89_RAMBOOT)
/* The stock's restart (doc/hw/watchdog.md fact 29, its SRAM routine 0x8AA88): RF_CLK parked
   around CS0 and CS2 going asynchronous with the slowest timing the stock uses there (busap:
   the board's). The SGOLD stocks set CS2 only where they found a second die. */
#define RESET_BUSCON  0x80520600u
#define RF_CLK_IN     GPIO_PS_MANUAL
#define RF_CLK_LOW    (GPIO_PS_MANUAL | GPIO_DIR_OUT)
#define RF_CLK_PULLUP (GPIO_PS_MANUAL | GPIO_PDPU_PULLUP)
#define RF_CLK_SETTLE 100u

HAL_RAMFUNC void hal_boot_ebu_restart(uint32_t busap) {
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_IN;
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_LOW;
	EBU_BUSCON(0) = RESET_BUSCON;
	EBU_BUSAP(0) = busap;
#ifdef FW89_SGOLD_ONLY
	if (EBU_ADDRSEL(2) & ENABLE)
#endif
	{
		EBU_BUSCON(2) = RESET_BUSCON;
		EBU_BUSAP(2) = busap;
	}
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_PULLUP;
	GPIO_PIN(GPIO_RF_CLK) = RF_CLK_IN;
	for (volatile unsigned i = 0; i < RF_CLK_SETTLE; i++)
		;
}
#endif

#ifdef FW89_DIAG_132
/* The stock's asynchronous driver (S66 A11E8B58): writable, its alias off. */
static HAL_ALWAYS_INLINE void sgold_async(const struct sgold_cs *c, unsigned cs) {
	EBU_ADDRSEL(cs) = c->window;
	EBU_BUSCON(cs) = c->async_buscon;
	EBU_BUSAP(cs) = c->async_busap;
	EBU_ADDRSEL(cs + 4) = 0;
	EBU_ADDRSEL(cs) = c->window | ENABLE;
}

static inline struct sgold_found found_of(const struct hal_boot_flash_id *d) {
	return (struct sgold_found){d->vendor, d->device, d->device2, d->cmdset, d->size_log2};
}

#endif

#if defined(FW89_SGOLD_ONLY) && defined(FW89_RAMBOOT)
/* A second die the stocks drive asynchronously (the SK65's), as an installed image sets it up; the
 * loader maps CS0 only. For the 104 MHz bus, so a slower one is safe too. */
void hal_sgold_second_die(const struct hal_board_facts *f) {
	struct sgold_found cs0 = found_of(&f->die[0]), cs2 = found_of(&f->die[1]);
	struct sgold_flash flash;

	if (sgold_flash_of(&cs0, &cs2, sgold_layout(f->model), &flash) && flash.cs[1].kind == SGOLD_ASYNC)
		sgold_async(&flash.cs[1], 2);
}

/* Keep the base fixed, widen only after board identification. */
HAL_RAMFUNC void hal_sgold_expand_ram(void) {
	EBU_ADDRSEL(1) = SDRAM_WINDOW | ENABLE;
}
#endif

#if defined(FW89_DIAG_132) && !defined(FW89_RAMBOOT) && !defined(FW89_UPDATER)
/* The S66 uses the same EBU registers but distinct timings. doc/hw/sgold-startup.md. */
static HAL_ALWAYS_INLINE void set_mode(unsigned bank) {
	EBU_SDRMOD(bank) = 0x23;
	while (EBU_SDRSTAT(bank) & EBU_SDRSTAT_SDRM_BUSY)
		;
}

/* One of the stock's controller passes. */
static HAL_ALWAYS_INLINE void sdram(unsigned bank, struct s66_sdram type) {
	uint32_t bus = bank ? 0x40000000 : 0x30000000;
	EBU_BUSCON(1) = bus;
	EBU_BUSCON(5) = bus;
	EBU_CON = 0x05000000;
	EBU_ADDRSEL(1) = type.addrsel;
	EBU_ADDRSEL(5) = type.addrsel;
	EBU_BUSCON(5) = bus | 0x420200;
	EBU_BUSCON(1) = bus | 0x720200;
	EBU_BUSAP(1) = 0;
	EBU_ADDRSEL(1) = type.addrsel | ENABLE;
	set_mode(bank);
	EBU_SDRMCON(bank) = type.sdrmcon;
	EBU_BUSCON(1) = bus | 0x720200;
	EBU_BUSAP(1) = 0;
	EBU_SDRMCON(bank) = type.sdrmcon;
	set_mode(bank);
	EBU_CON = 0x05000000;
	EBU_SDRMREF(bank) = 0x19;
}

/* The stock's configuration write through the writable alias (sgold_flash.h). */
static HAL_ALWAYS_INLINE void sgold_config(const struct sgold_cs *c) {
	uint32_t base = c->window & 0xFF000000u;
	volatile uint16_t *die = (volatile uint16_t *)base;

	if (c->config_cmd == SGOLD_CONFIG_INTEL) {
		flash_set_rcr(base, c->config);
		return;
	}
	die[0x555] = 0xAA;
	die[0x2AA] = 0x55;
	die[0x555] = 0x90;
	die[0] = 0xF0;
	die[0x555] = 0xAA;
	die[0x2AA] = 0x55;
	if (c->config_cmd == SGOLD_CONFIG_AMD_D0) {
		die[0x555] = 0xD0;
		die[0] = (uint16_t)c->config;
		die[0] = 0xF0;
	} else {
		die[c->config | 0x555u] = 0xC0;
	}
}

/* ebu_configure_burst_flash's writes for chip select cs and its alias cs + 4, in its order
 * (doc/hw/sgold-startup.md facts 9 and 10). */
static HAL_ALWAYS_INLINE void sgold_burst(const struct sgold_cs *c, unsigned cs) {
	EBU_BUSCON(cs) = c->async_buscon;
	EBU_BUSAP(cs) = c->async_busap;
	EBU_ADDRSEL(cs) = c->window | ENABLE;
	EBU_ADDRSEL(cs + 4) = c->window;
	EBU_BUSCON(cs + 4) = c->async_buscon;
	EBU_BUSAP(cs + 4) = c->async_busap;
	EBU_ADDRSEL(cs + 4) = c->window | ENABLE;
	EBU_ADDRSEL(cs) = c->window;
	EBU_BUSCON(cs) = c->async_buscon | WP;
	EBU_BUSCON(cs) = c->step1;
	EBU_BUSCON(cs) = c->step2;
	EBU_BFCON = c->bfcon_init;
	EBU_BUSCON(cs) = c->burst_buscon;
	EBU_BUSAP(cs) = c->burst_busap;
	EBU_BUSCON(cs + 4) = c->async_buscon;
	EBU_BUSAP(cs + 4) = c->async_busap;
	EBU_BFCON = c->bfcon_step;
	EBU_BFCON = c->bfcon;
	sgold_config(c);
	EBU_ADDRSEL(cs) = c->window | ENABLE;
	EBU_BUSCON(cs + 4) = c->async_buscon | WP;
}

static HAL_ALWAYS_INLINE void sgold_cs(const struct sgold_cs *c, unsigned cs) {
	if (c->kind == SGOLD_BURST)
		sgold_burst(c, cs);
	else if (c->kind == SGOLD_ASYNC)
		sgold_async(c, cs);
}

/* Controller 0 with the 16 MiB type for the stock's probe, then CS0, then controller 1 with the
 * type the probe found, then CS2, in the stock's order. Nothing in SDRAM is live yet. Without
 * `flash` (a CS0 die no SGOLD stock bursts) NOR stays on the slowest asynchronous alias. */
static HAL_RAMFUNC __attribute__((noinline)) uint16_t sgold_start(const struct sgold_flash *flash) {
	volatile uint16_t *sdram_base = (volatile uint16_t *)HAL_SDRAM_BASE;
	uint16_t near;

	/* Keep flash on the slow, write-protected alias while changing the bus clock. */
	EBU_BUSCON(4) = SLOW_BUSCON;
	EBU_BUSAP(4) = SLOW_BUSAP;
	EBU_ADDRSEL(4) = 0xA0000011;
	EBU_ADDRSEL(0) = 0xA0000010;
	hal_sgold_clocks();
	sdram(0, s66_sdram_type(S66_PROBE_NEAR));
	sdram_base[0] = S66_PROBE_NEAR;
	sdram_base[S66_PROBE_FAR_AT / 2] = S66_PROBE_FAR;
	if (flash)
		sgold_cs(&flash->cs[0], 0);
	near = sdram_base[0];
	sdram(1, s66_sdram_type(near));
	if (flash)
		sgold_cs(&flash->cs[1], 2);
	return near;
}

void hal_sgold_start(const struct hal_board_facts *f) {
	struct sgold_found cs0 = found_of(&f->die[0]), cs2 = found_of(&f->die[1]);
	struct sgold_flash flash;
	bool burst = sgold_flash_of(&cs0, &cs2, sgold_layout(f->model), &flash);

	/* On the stack, in SRAM: nothing may read the flash during the switch. */
	uint16_t near = sgold_start(burst ? &flash : NULL);
#ifdef FW89_SGOLD_ONLY
	hal_sgold_ram_probed(s66_sdram_type(near).addrsel == S66_ADDRSEL_16M ? 16u << 20 : 8u << 20);
#else
	(void)near;
#endif
}
#endif
