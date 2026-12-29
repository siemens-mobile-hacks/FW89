// SPDX-License-Identifier: MIT
/*
 * A bus-level model of the EL71's ST M58PR512LE (doc/hw/nor-flash.md): 8 partitions of 8 MiB, 256
 * blocks of 256 KiB, one operation at a time, and its partition out of read-array mode until a
 * command ends that. It counts what a driver must not do: a read of a busy partition as data, a
 * command the busy chip doesn't take.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CHIP_BASE  0xA0000000u
#define CHIP_SIZE  0x04000000u
#define CHIP_PART  0x00800000u
#define CHIP_BLOCK 0x00040000u

extern uint32_t intel_ebu_buscon[8];
/* The time the chip lives by, advanced by the clock and by every read. */
extern uint64_t intel_now;
extern uint32_t intel_erase_us, intel_program_us, intel_suspend_us;
extern uint32_t intel_irq_after_busy_us;
/* The next operation never ends by itself (intel_release()), or never gives a write buffer. */
extern bool intel_stuck_next, intel_no_buffer;
extern unsigned intel_buffer_words, intel_bad, intel_erases, intel_programs, intel_suspends, intel_resumes, intel_commands;
extern char intel_bad_what[160];

void intel_init(void);
uint8_t *intel_mem(uint32_t addr);
/* A stuck operation ends now. */
void intel_release(void);
bool intel_busy(void);
/* Whether the open program or erase is suspended. */
bool intel_suspended(void);
/* What a memcpy() of the CPU would get; reads of status or half-erased cells count as bad. */
const void *intel_ptr(uint32_t addr);
/* Takes the place of intel_ptr() if set: for a copy that other threads may interrupt. */
extern const void *(*intel_racy)(uint32_t addr);
/* What the bus gives at addr, status and half-erased cells included, without the count. */
uint16_t intel_peek(uint32_t addr);
uint16_t intel_read(uint32_t addr);
void intel_write(uint32_t addr, uint16_t value);
