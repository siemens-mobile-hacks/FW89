/* SPDX-License-Identifier: MIT */
/*
 * FW89's crash and turn-off log in the stock's EXIT region (doc/decisions.md D101,
 * doc/hw/exit-crashlog.md), through siesexit (third_party/siesexit). Flash images only: a RAM boot
 * has no writer (tools/ramboot/check_flash_writes.py).
 *
 * exitlog_*: the policy over any siesexit_flash (host-tested, test_exitlog). exitflash_*: the
 * flash under it, through the NOR driver's SRAM routines (hal_cfi_crash_*).
 *
 * At a panic: firmware info if FW89's strings changed, an exit record (type 7 for a CPU fault, 2
 * otherwise), then the report as records of kind EXITLOG_KIND; only the exit record when the
 * report doesn't fit; nothing when the region is damaged. Always at least SIESEXIT_BOOT_RESERVE
 * stays free, so the stock never compacts or erases the region because of FW89.
 * At the next start: every unchecked report is copied, then marked checked (F8 -> F0, as the
 * stock's ChkExit); when less than the reserve and one whole crash is free, the region is compacted
 * to its newest EXITLOG_KEEP bytes, read or not; FW89's firmware info and a turn-off record with the PMIC's reason follow.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <siesexit.h>

#define EXITLOG_KIND    0x89u
#define EXITLOG_RESERVE SIESEXIT_BOOT_RESERVE
#define EXITLOG_KEEP    0x6000u /* two crashes with their reports and the turn-offs around them */
#define EXITLOG_BUF     SIESEXIT_COMPACT_SIZE(EXITLOG_KEEP)

/* FW89's firmware info: version, git id, build time, project "FW89", board (the stock's order:
 * build id, type, time, project, hardware id). */
#define EXITLOG_PROJECT "FW89"

/* What one crash with a report of len bytes takes: firmware info, exit record, report. */
uint32_t exitlog_crash_space(uint32_t len);

/* The exit record of a turn-off with the stock's reason code (enum pmic_turnoff), as the stock. */
void exitlog_turnoff(struct siesexit_exit *e, uint8_t reason, uint32_t time);
/* The stock's text for a reason, "Undefined" for an unknown one. */
const char *exitlog_turnoff_text(uint8_t reason);

/* A crash's exit record. log: the log text before it, where a CPU fault's NuttX message tells its
 * kind (type 7, ExitCode 0x203/0x205/0x206, FILE "Data_Abort!" etc.); without one, type 2 with
 * the task as FILE and where as ExitString. regs: r0-r15; stack: up to 16 words for the context. */
struct exitlog_fault {
	const uint8_t *log;
	size_t log_len;
	const uint32_t *regs;
	uint32_t cpsr;
	uint32_t time, counter;
	const char *task, *where;
	uint16_t pid;
	const uint32_t *stack;
	uint32_t stack_words;
};
void exitlog_fault(struct siesexit_exit *e, const struct exitlog_fault *in);

struct exitlog_crash {
	int err;            /* 0, or the SIESEXIT_ERR_* that stopped it */
	const char *step;   /* "scan", "damaged", "header", "info", "exit", "report" */
	uint16_t seq;       /* the exit record's sequence, 0 none */
	bool report;        /* the report was written */
	uint32_t free;      /* left afterwards */
};
/* At a panic. 0 when at least the exit record was written. */
int exitlog_write_crash(siesexit_flash *f, const char *const info[SIESEXIT_INFO_STRINGS],
        const struct siesexit_exit *e, const void *report, uint32_t len, struct exitlog_crash *out);

/* At start, first: scans; a region the stock would erase or that has no block header is erased
 * and formatted (*formatted). */
int exitlog_boot_open(siesexit_flash *f, struct siesexit_scan *s, bool *formatted);
/* The next unchecked exit record after *pos (0 at first), its offset and sequence: 1, or 0 at
 * the end. */
int exitlog_next_unchecked(siesexit_flash *f, const struct siesexit_scan *s, uint32_t *pos,
        uint32_t *off, uint16_t *seq, struct siesexit_exit *e);

struct exitlog_boot {
	int compacted;   /* 0 no, 1 yes, or the error */
	uint32_t free;   /* afterwards */
	int info;        /* 0 written, 1 unchanged, or the error */
	int turnoff;     /* 0 written, 1 none given, or the error */
	uint16_t turnoff_seq;
};
/* At start, last: compaction if needed (buf: EXITLOG_BUF bytes), the firmware info,
 * the turn-off record (turnoff NULL: none). report_len: the size of one report. */
int exitlog_boot_finish(siesexit_flash *f, struct siesexit_scan *s,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *turnoff,
        uint32_t report_len, uint8_t *buf, uint32_t buf_size, struct exitlog_boot *out);

/* --- Reading it (Developer > Restarts and crashes) -------------------------------------------- */

/* The offsets of the newest max exit records, newest first: their count, or SIESEXIT_ERR_IO. What
 * is before a damaged place still counts. */
int exitlog_newest(siesexit_flash *f, uint32_t *offs, unsigned max);
/* A record in a few words: the turn-off's reason, a CPU fault and its address, or another crash's
 * file and text. */
void exitlog_name(const struct siesexit_exit *e, char *buf, size_t size);
/* All of the record at off in few lines, registers two a line, with the firmware that wrote it: the
 * length (cut to size - 1), or a negative SIESEXIT_ERR_*. */
int exitlog_text(siesexit_flash *f, uint32_t off, char *buf, size_t size);

/* --- The flash (exitflash.c; flash images only) ----------------------------------------------- */

struct exitflash {
	siesexit_flash f;
	const void *chip;
	uint32_t start;
	bool panic;
	/* Outside a panic: keeps every other reader and writer of EXIT's flash partition out while
	   on (the /data volume's lock); an erase without it is refused. */
	void (*hold)(bool on);
	/* The last failure of the NOR routines and the totals */
	int err;
	const char *step;
	uint16_t sr;
	uint32_t addr;
	uint32_t wait_us, write_us, toggles, programs;
};
/* How long a panic waits for a /data operation it interrupted. */
#define EXITFLASH_BUSY_US 1000000u
/* The board's EXIT region on an Intel/ST chip known from /data's probe (flashmap_init()):
 * 0, or HAL_CFI_ERR_NOCHIP. panic: the flash is first made readable (an interrupted /data
 * operation waited out); outside a panic every access waits for the NOR driver to be idle. */
int exitflash_open(struct exitflash *x, bool panic);
