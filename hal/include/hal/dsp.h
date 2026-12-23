/* SPDX-License-Identifier: MIT */
/*
 * The TeakLite DSP's ARM side (doc/hw/dsp-boot.md): its clock, reset and boot pipe, the shared
 * RAM, the communication flags, the ARM-to-DSP interrupt lines and the DSP-to-ARM interrupts.
 * What the DSP does with commands is platform/dsp's business.
 *
 * One user: platform/dsp. Functions return 0 or a negative errno where they can fail.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/os.h>

/* Shared RAM: words 0..HAL_DSP_SHARED_WORDS-1, the DSP's D:D000-DBFF (dsp-boot.md fact 6). */
#define HAL_DSP_SHARED_WORDS 0xC00u
#define HAL_DSP_SHARED_DSP   0xD000u

/* Boot pipe record types (doc/hw/dsp-boot.md, "Boot records and commands"; mask ROM P:2040-2086). */
enum hal_dsp_boot {
	HAL_DSP_PLOAD = 0,
	HAL_DSP_DLOAD = 1,
	HAL_DSP_BRANCH = 2,
	HAL_DSP_PREAD = 3,
	HAL_DSP_DREAD = 4,
	HAL_DSP_FAST = 5,
};

/* The most words one boot record carries (shared words 5..0x1FF; dsp-boot.md fact 9). */
#define HAL_DSP_BOOT_MAX_WORDS 507u

/* DSP-to-ARM interrupt lines (INT_TOMCU0-3, SCU_DSP_SRC0-3, VIC 57-60). */
#define HAL_DSP_IRQ_LINES 4u

/*
 * The stock start (dsp-boot.md facts 3-5): enables the DSP module, powers PHASE1 and clocks the
 * DSP and the mixed-signal domain from it, then waits for the mask ROM's boot loop and returns
 * the mask ID from shared word 0. -ETIMEDOUT if the mask ROM doesn't answer.
 */
int hal_dsp_start(uint16_t *mask);

/*
 * Resets a running DSP back into the mask ROM's boot loop (SCU_RST_REQ, as the bsp's validated
 * tests do) and returns the mask ID. Needed to boot again or to wake up after PW_DOWN.
 */
int hal_dsp_reset(uint16_t *mask);

/*
 * The DSP's I2S2 pins (clock, RX, TX, word select and the second clock pair) handed to the
 * peripheral, as the stock firmware does at each audio start (dsp-audio-el71.md fact 37).
 */
void hal_dsp_i2s_pins(void);
/*
 * At each audio stop, before the PMIC gains are muted, the stock S75 (v47) takes the I2S2 pins back
 * as GPIOs: the clocks and TX driven low, the word selects high, RX an input (doc/hw/w2182.md fact
 * 61). Nothing on the other boards, whose stop wasn't traced doing it.
 */
void hal_dsp_i2s_park(void);

/* Clock gating between jobs (dsp-boot.md fact 13): on = PHASE1, off = DSP_CLKSEL disabled. */
void hal_dsp_clock(bool on);
/* The DSP core is running (not idle in a wait for an interrupt). */
bool hal_dsp_active(void);

/*
 * One boot record: PLOAD or DLOAD of n words (n <= HAL_DSP_BOOT_MAX_WORDS) to address, then the
 * handshake on flag 0 (dsp-boot.md fact 7). -ETIMEDOUT if the DSP doesn't take it.
 */
int hal_dsp_boot_write(enum hal_dsp_boot type, uint16_t address, const uint16_t *words, size_t n);
/* PREAD or DREAD of n words from address. */
int hal_dsp_boot_read(enum hal_dsp_boot type, uint16_t address, uint16_t *words, size_t n);
/* BRANCH to address: the loaded code runs. */
int hal_dsp_boot_branch(uint16_t address);
/* FAST: restore the state PW_DOWN saved (bsp rom/dsp/0801.md, boot record 5). */
int hal_dsp_boot_fast(void);

/* Shared RAM by word index (16-bit accesses only). */
uint16_t hal_dsp_shared_get(unsigned int word);
void hal_dsp_shared_set(unsigned int word, uint16_t value);
void hal_dsp_shared_read(unsigned int word, uint16_t *dst, size_t n);
/* Copy one channel directly into interleaved output, stride in words. */
void hal_dsp_shared_read_stride(unsigned int word, uint16_t *dst, size_t n, unsigned int stride);
void hal_dsp_shared_write(unsigned int word, const uint16_t *src, size_t n);
/* Write six most-recent-first rows of 32 signed 32-bit values. src points
 * at the newest in column zero. stride is the source column pitch. */
void hal_dsp_shared_transpose6(unsigned word, const int32_t *src, unsigned stride);
/* Split n signed 32-bit samples into low then high words. */
void hal_dsp_shared_write_s32(unsigned int word, const int32_t *src, size_t n);
/* Pack unaligned bytes into big-endian words, padding a final odd byte with zero. */
void hal_dsp_shared_write_be(unsigned int word, const uint8_t *src, size_t bytes);
void hal_dsp_shared_fill(unsigned int word, uint16_t value, size_t n);

/* Communication flags 0-15: set, clear, and their current state. */
void hal_dsp_flags_set(uint16_t flags);
void hal_dsp_flags_clear(uint16_t flags);
uint16_t hal_dsp_flags(void);

/* Pulses the ARM-to-DSP interrupt lines in mask (bits 0-2). */
void hal_dsp_signal(uint16_t lines);

/*
 * Attaches handler to DSP-to-ARM line 0..3 and enables it (SRC enable and VIC). The request is
 * cleared in the SRC before handler runs, as the stock firmware does (dsp-audio-el71.md fact 31).
 */
int hal_dsp_irq_attach(unsigned int line, hal_irq_handler_t handler, void *arg);
void hal_dsp_irq_enable(unsigned int line, bool enable);
