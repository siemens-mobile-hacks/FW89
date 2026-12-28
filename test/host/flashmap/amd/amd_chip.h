// SPDX-License-Identifier: MIT
/*
 * A bus-level model of the owner's S75 flash: two Spansion S29WS256N dies (0001:227E:2230:2200),
 * 32 MiB each, at 0xA0000000 (CS0, written through CS4) and 0xA2000000 (CS2). Geometry, banks,
 * CFI and the command sequences as the datasheet has them (doc/hw/nor-flash.md, "The AMD command
 * set"): autoselect, CFI query, word and write-buffer program, sector erase, the DQ7/DQ6/DQ5/DQ1
 * status of the bank that is busy, program suspend and resume, the DYB of each sector.
 * Every cycle that is not part of those sequences (protection, lock register, configuration,
 * Secured Silicon, chip erase, unlock bypass, erase suspend) counts in amd_bad, as does
 * a cycle that reaches a window whose write protection is not lifted.
 */
#pragma once

#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>

#define AMD_BASE      0xA0000000u
#define AMD_DIE_SIZE  0x02000000u
#define AMD_DIES      2
#define AMD_SECTORS   262
#define AMD_BANK_SIZE 0x00200000u
#define AMD_PAGE      64u

extern uint32_t amd_ebu_addrsel[8], amd_ebu_buscon[8];

struct amd_cycle {
	uint32_t addr;
	uint16_t value;
};

#define AMD_LOG_MAX 4096
extern struct amd_cycle amd_log[AMD_LOG_MAX];
extern unsigned amd_nlog;      /* cycles since amd_log_clear() (the log keeps the first ones) */
extern unsigned amd_bad;       /* cycles the model refused or that came with the window protected */
extern char amd_bad_what[160]; /* the first of them */
extern unsigned amd_word_programs, amd_buffer_programs, amd_erases;

/* Force an error or race in the next operation, or a missing or unsupported query reply. */
enum amd_inject {
	AMD_OK, AMD_DQ5, AMD_ABORT, AMD_STUCK, AMD_FINISH_ON_SUSPEND, AMD_LATE_SUSPEND,
	AMD_NO_QUERY, AMD_UNKNOWN_CMDSET
};
extern enum amd_inject amd_inject_next;

/* The cycle after this many is a data abort (longjmp 2 to amd_panic_jmp), before it reaches the chip
 * or, with amd_fault_after, once it has. */
extern unsigned amd_fault_in;
extern bool amd_fault_after;
/* The chip takes any cycle, as the datasheet says: a wrong one in a write-buffer load aborts it,
 * others end the sequence or, while busy, do nothing. */
extern bool amd_any_cycle;

/* The status of a buffer program or an erase shows this long after its last cycle (the stock waits
 * 4 us before it looks); a read before that gives array data and counts in amd_early. */
#define AMD_STATUS_US 4u
extern uint32_t (*amd_clock_us)(void); /* unset: at once */
extern unsigned amd_early;

extern jmp_buf amd_panic_jmp;
extern char amd_panic_msg[256];

void amd_init(bool dyb_all);
void amd_log_clear(void);
void amd_set_dyb(uint32_t addr, bool protected);
void amd_set_ppb(uint32_t addr);
bool amd_busy(uint32_t addr);
void amd_complete(uint32_t addr); /* the busy operation ends now, as a stuck one never would */
uint8_t *amd_mem(uint32_t addr);
uint32_t amd_sector_start(uint32_t addr);
uint32_t amd_sector_size(uint32_t addr);

uint16_t amd_chip_read(uint32_t addr);
void amd_chip_write(uint32_t addr, uint16_t value);
