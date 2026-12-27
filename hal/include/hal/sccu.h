/* SPDX-License-Identifier: MIT */
/*
 * The SCCU's sleep (doc/hw/clocks.md "SCCU sleep", facts 27-45; D86): the oscillator and the PLL
 * off, the CPU stopped and the GSM timer frozen, the SCCU counting TDMA frames on the 32 kHz
 * crystal. The stock's sequence step for step; on the SGOLD the phone's own (doc/hw/sgold-sleep.md).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The stock's limits (fact 29): no sleep below 8 frames, none above 0x21D. The SGOLD's asks for 16 with
   the one that hal_sccu_sleep() consumes (sgold-sleep.md fact 3). */
#ifdef FW89_SGOLD_FULL
#define HAL_SCCU_MIN_FRAMES 15u
#else
#define HAL_SCCU_MIN_FRAMES 8u
#endif
#define HAL_SCCU_MAX_FRAMES 0x21Du
/* One TDMA frame: 120/26 ms. */
#define HAL_SCCU_FRAME_NS 4615385u

/* The stock's one-time set-up (fact 34), per phone. Once, before the first sleep. False: no sleep on
   this phone, the SGOLD's routine doesn't read back from the ITCM. */
bool hal_sccu_init(void);
/* The SGOLD's routine for this phone: its order "A", "B" or "C", "B2" and "C2" the variant that the RF
   strap selects (sgold-sleep.md fact 6). "-" on the SGOLD2. */
const char *hal_sccu_routine(void);
/*
 * SGOLD: what runs on a clock that the sleep would stop (sgold-sleep.md fact 4), read from the registers:
 * no sleep while any bit is set. The SGOLD2's users hold cpu_request()s and OS timers instead.
 */
#define HAL_SCCU_BUSY_DSP    (1u << 0) /* its clock is on: sound, the microphone, layer 1 */
#define HAL_SCCU_BUSY_CHARGE (1u << 1) /* GPTU1 runs: the charging tick */
#define HAL_SCCU_BUSY_FAST   (1u << 2) /* 208 MHz: the AHB isn't on the PLL's own output */
#ifdef FW89_SGOLD_FULL
uint32_t hal_sccu_busy(void);
#endif
/* Logs and counts a loss of the PLL's lock from now on. Once, at the start: it needs no hal_sccu_init(). */
void hal_sccu_lock_watch(void);
/* How often the PLL lost its lock since then (the log has the first four). */
uint32_t hal_sccu_lock_lost(void);

/*
 * The reference measurement of the 32 kHz crystal (facts 28, 41): started by the stock while
 * layer 1 searches and synchronises, checked once before the first sleep.
 */
void hal_sccu_ref_start(void);
uint32_t hal_sccu_ref_out(void);
enum hal_sccu_ref {
	HAL_SCCU_REF_RUNNING,
	HAL_SCCU_REF_VALID,
	HAL_SCCU_REF_FAILED,
};
enum hal_sccu_ref hal_sccu_ref_state(void);

/*
 * Where a sleep's routine stopped for good: a bit it waits for didn't come. Every wait but the one for
 * the wake-up itself has a limit, about a second; then the step goes into the RTC's mark
 * (hal/rtc.h), if the caller set one, and the phone waits for the PMIC to switch it off.
 */
enum hal_sccu_step {
	HAL_SCCU_STEP_ASLEEP, /* none: it never woke, or died on the way */
	HAL_SCCU_STEP_SDRAM_IN,
	HAL_SCCU_STEP_GSM_STOP,
	HAL_SCCU_STEP_CPU_CLOCK,
	HAL_SCCU_STEP_PLL_LOCK,
	HAL_SCCU_STEP_GSM_EARLY,
	HAL_SCCU_STEP_CPU_ABANDONED,
	HAL_SCCU_STEP_SDRAM_OUT,
	HAL_SCCU_STEP_GSM_ABANDONED
};

enum hal_sccu_end {
	/* No frame interrupt ended the 6.5 MHz wait: no sleep (fact 29 step 4). */
	HAL_SCCU_NOT_ALIGNED,
	/* A DMA channel ran, so the wait wasn't at 6.5 MHz (hal_clock_wait()): no sleep. */
	HAL_SCCU_DMA,
	/* The SCCU's pre-wake-up, then the TPU's frame interrupt: the whole sleep. */
	HAL_SCCU_FULL,
	/* Another interrupt (a key, a timer): SLPSTP, the sleep ends at the next frame boundary. */
	HAL_SCCU_EARLY,
	/* The CPU clock didn't stop in 10 000 polls: abandoned (fact 33). */
	HAL_SCCU_ABANDONED,
};

struct hal_sccu_sleep {
	enum hal_sccu_end end;
	/* The frame interrupts skipped: the consumed one and TDMOUT + 1 (fact 29 step 6). */
	uint32_t frames;
	/* Real time from the consumed frame interrupt's start to the return, from the frames and the
	 * TPU's counter, and what the STM counted meanwhile (facts 43-44). */
	uint32_t real_us;
	uint32_t stm_us;
};

/*
 * With IRQ and FIQ masked, from the idle thread: TPU INT1 off, one 6.5 MHz wait (hal_clock_wait),
 * and if it ended on the TPU's frame interrupt, that interrupt consumed and a sleep of `frames`
 * frames (HAL_SCCU_MIN_FRAMES .. HAL_SCCU_MAX_FRAMES, TDMINI + 1); TPU INT1 restored. The caller has
 * checked that no DMA channel runs and that SDRAM may self-refresh. The frame interrupt that ends
 * the sleep is left pending for layer 1. *out says how it went.
 */
void hal_sccu_sleep(uint32_t frames, struct hal_sccu_sleep *out);

/* For the test of the mark: the next sleep stops as if the PLL didn't lock (HAL_SCCU_STEP_PLL_LOCK). */
void hal_sccu_sleep_stick(void);
