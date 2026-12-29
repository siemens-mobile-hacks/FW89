/* SPDX-License-Identifier: MIT */
/* The CPU clock while waiting for an interrupt (doc/hw/clocks.md facts 13-19). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef FW89_S66_RAM_104
/* Fixed S66 bus. Caller holds the CPU settings lock (IRQ masked). */
bool hal_s66_set_cpu_mhz(unsigned mhz);
#endif

/*
 * On SGOLD flash images (FW89_SGOLD_FULL) HAL_CLOCK_6M5 is 26 MHz: 104, 52 and 26 are the CPU
 * divider on the PLL, as on the stock S65/S66; 208 is the AHB on phase shifter 2. The EBU, and
 * with it SDRAM and NOR, stays on the PLL's 104 MHz at every level (doc/hw/sgold-s66-clocks.md).
 */
enum hal_clock_level {
	/* AHB on the oscillator, CPU / 4, the EBU on the AHB, SDRAM in self-refresh (the stock's). */
	HAL_CLOCK_6M5,
	/* The CPU divider on the AHB: / 4 of 208 MHz, / 2 of 104; the AHB, the EBU and SDRAM stay. */
	HAL_CLOCK_52M,
	/* / 2 of 208 MHz; the AHB itself at 104. */
	HAL_CLOCK_104M,
	/* The AHB on phase shifter 2 (D65). */
	HAL_CLOCK_208M,
	HAL_CLOCK_LEVELS
};

struct hal_clock_wait {
	/* The level used: HAL_CLOCK_6M5 becomes HAL_CLOCK_52M while a DMA channel runs. */
	enum hal_clock_level level;
	/* STM microseconds: from the call to the wait, the wait, and from the wake to the running
	   clock (hal_clock_run()). */
	uint32_t down_us;
	uint32_t wait_us;
	uint32_t up_us;
};

/*
 * Lowers the CPU clock to `level`, waits for an interrupt and restores the clock, with IRQ and
 * FIQ masked throughout: the interrupt is taken at the running clock (hal_clock_run()'s) once the
 * caller unmasks. A level at or above the running clock is a plain wait (out->level says which
 * level was used). For the idle thread, called with IRQ masked.
 */
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out);

/*
 * The running clock, the stock's settings (clocks.md "The running clock"): HAL_CLOCK_208M the AHB
 * on phase shifter 2 (D65); HAL_CLOCK_104M the AHB on the PLL, PHASE2 off, the stock S68/S75's;
 * HAL_CLOCK_52M (and HAL_CLOCK_6M5, not a running level) that with the CPU divider / 2. The EBU
 * stays at 104 MHz and every peripheral clock (fSYS, FPI1, FPI2, AHB_PER, the DSP's, the MMCI's) as
 * it is. hal_clock_wait() restores it after each wait. Any thread; IRQ and FIQ masked inside.
 * False when the CPU doesn't run at the level afterwards (hal_clock_run_fault()).
 */
bool hal_clock_run(enum hal_clock_level level);

/*
 * Why the last hal_clock_run() returned false, 0 after a good one. On SGOLD flash images the switch
 * to or from 208 MHz checks NOR and SDRAM right after it, from SRAM, and a failed switch to 208 MHz
 * goes back to the clocks it had (doc/hw/sgold-s66-clocks.md "208 MHz"). SGOLD2: always 0.
 */
#define HAL_CLOCK_FAULT_CGU        0x01u /* a clock register didn't take its value */
#define HAL_CLOCK_FAULT_EBU        0x02u /* an EBU handshake or SDRAM mode set timed out */
#define HAL_CLOCK_FAULT_FLASH      0x04u /* a NOR line read back different */
#define HAL_CLOCK_FAULT_SDRAM_WORD 0x08u /* SDRAM single writes read back different */
#define HAL_CLOCK_FAULT_SDRAM_LINE 0x10u /* an SDRAM line written back read back different */
#define HAL_CLOCK_FAULT_GUARD      0x20u /* SDRAM next to the written lines changed */
#define HAL_CLOCK_FAULT_BEFORE     0x40u /* the check failed before the switch: nothing changed */
#define HAL_CLOCK_FAULT_BACK       0x80u /* failed again back at 104 MHz */
uint32_t hal_clock_run_fault(void);

/* The external bus and clock registers, for the log. */
struct hal_clock_bus {
	uint32_t ebu_con, bfcon, buscon0, sdrmod[2], sdrmcon[2];
	uint32_t con0, con1, con2, osc, ebuclc1, ebuclc2;
	/* The switch's: its EBU profile, the faults of the profiles tried before it (a byte each),
	   and the first NOR mismatch for each profile. */
	uint8_t profile;
	uint32_t tried;
	struct {
		uint32_t addr, want, got;
	} nor[4];
};
/* now: as they are; at_switch: right after the last switch to or from 208 MHz, before its check
   (zeros on SGOLD2 and before any). Either may be NULL. */
void hal_clock_run_bus(struct hal_clock_bus *now, struct hal_clock_bus *at_switch);

/* The CPU clock of a level in Hz, nominal (from the PLL and CGU_CON0). */
uint32_t hal_clock_level_hz(enum hal_clock_level level);

struct hal_clock_measured {
	uint32_t cpu_khz;       /* a loop of known cycles in the I-cache, timed by the STM */
	uint32_t flash_line_ns; /* the average cold D-cache line fill from `flash` */
	uint32_t sdram_line_ns; /* the same from `sdram` */
};

/*
 * Measures what hal_clock_cpu_hz() only decodes, and the memory behind it: `bytes` each of the
 * cached, read-only `flash` and of unused, cached `sdram` are read one word per cache line, more
 * than the D-cache holds. With IRQ masked, the MMU and caches on.
 */
void hal_clock_measure(uintptr_t flash, uintptr_t sdram, uint32_t bytes,
                       struct hal_clock_measured *out);
/* hal_clock_measure()'s CPU loop alone, IRQ masked for it (2 ms at 208 MHz, 14 at 26). */
uint32_t hal_clock_measure_cpu_khz(void);
