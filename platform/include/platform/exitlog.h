/* SPDX-License-Identifier: MIT */
/*
 * FW89's crash and turn-off log in the stock's EXIT region (doc/decisions.md D101,
 * doc/hw/exit-crashlog.md), through siesexit (third_party/siesexit). Flash images only: a RAM boot
 * has no writer (tools/ramboot/check_flash_writes.py).
 *
 * exitlog_*: the policy over any siesexit_flash (host-tested, test_exitlog). exitflash_*: the
 * flash under it, through the NOR driver's SRAM routines (hal_cfi_crash_*).
 *
 * At a panic or a hang: firmware info if FW89's strings changed, an exit record (type 7 for a CPU
 * fault, 2 otherwise), then the report's text as it is made, in parts of kind EXITLOG_KIND that are
 * each whole on their own; what doesn't fit is cut at the end and the report says so; nothing when
 * the region is damaged. Always at least SIESEXIT_BOOT_RESERVE stays free, so the stock never
 * compacts or erases the region because of FW89.
 * At the next start: every unchecked report is copied, then marked checked (F8 -> F0, as the
 * stock's ChkExit). A region that is damaged or filling up is rewritten with its newest records;
 * FW89's firmware info and, after a fault, a turn-off record with the PMIC's reason follow. In this order:
 *  1. The longest report fits after every start, whatever /data and the heap do.
 *  2. Unread crashes stay before read ones, new before old.
 *  3. A power cut loses nothing: the records are in a file from before the erase until they are back.
 * Without that file, or with a crash that couldn't be copied, the rewrite waits until the longest
 * report no longer fits, then goes without 3, from RAM alone.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <siesexit.h>

#define EXITLOG_KIND    0x89u
#define EXITLOG_RESERVE SIESEXIT_BOOT_RESERVE
#define EXITLOG_KEEP    0x6000u /* what a rewrite keeps at most, a third of the region at most */
#define EXITLOG_UNREAD  0xD800u /* and with unread crashes: two with the longest report */
#define EXITLOG_REPORT  0x6000u /* the longest report, but a quarter of the region at most */
#define EXITLOG_PART    (8u * SIESEXIT_PART_DATA) /* what is written, and checked, at once */
#define EXITLOG_NOTE    0xFFFEu /* the number of the part that says what was cut */
/* The buffer for a rewrite: for all it may keep, the least that works with the file, and the least that
 * keeps the newest crash's record. */
#define EXITLOG_BUF       (16u + EXITLOG_UNREAD)
#define EXITLOG_BUF_FILE  (16u + EXITLOG_KEEP)
#define EXITLOG_BUF_LEAST 1024u

/* FW89's firmware info: version, git id, build time, project "FW89", board (the stock's order:
 * build id, type, time, project, hardware id). */
#define EXITLOG_PROJECT "FW89"

/* The longest report in this region, and what one crash with a report of len bytes takes: firmware
 * info, exit record, report. */
uint32_t exitlog_report_max(siesexit_flash *f);
uint32_t exitlog_crash_space(uint32_t len);

/* The exit record of a turn-off with the stock's reason code (enum pmic_turnoff), as the stock. */
void exitlog_turnoff(struct siesexit_exit *e, uint8_t reason, uint32_t time);
/* What the phone was doing when it went off, by the mark its run left (hal/rtc.h), into the turn-off
 * record's context, which the stock leaves empty; 0: none. exitlog_text() shows it. */
void exitlog_turnoff_mark(struct siesexit_exit *e, uint32_t mark);
/* Whether a turn-off's record tells of a fault: the watchdog, a regulator, too high a voltage, or a
 * mark of a run that went on after POWEROFF. Not one as asked, an empty battery or one taken out. */
bool exitlog_turnoff_fault(const struct siesexit_exit *e);
/* That in words, "" for no mark: at most EXITLOG_MARK_TEXT characters with the NUL. */
#define EXITLOG_MARK_TEXT 120
const char *exitlog_mark_text(uint32_t mark, char *buf, size_t size);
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

/* A record made by the two above, as the stock with this record version writes it: the SGOLD's has an
 * abort as type 2 and a 1 in a turn-off's field_0e. The version is fw89_board()->exit_version. */
#define EXITLOG_VERSION_SGOLD 3u
void exitlog_as_stock(struct siesexit_exit *e, uint8_t version);

struct exitlog_crash {
	siesexit_flash *f;
	struct siesexit_scan s;
	int err;            /* 0, or the SIESEXIT_ERR_* that stopped it */
	const char *step;   /* "scan", "damaged", "header", "info", "exit", "report" */
	uint16_t seq;       /* the exit record's sequence, 0 none */
	uint16_t no;        /* the next part's number */
	uint32_t max;       /* the report's length at most */
	uint32_t written, cut; /* the report's bytes */
	uint32_t n;
	uint8_t part[EXITLOG_PART];
};
/* At a panic: up to the exit record. 0 when it was written. */
int exitlog_crash_begin(struct exitlog_crash *c, siesexit_flash *f,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *e);
/* The report, most useful parts first. */
int exitlog_crash_put(struct exitlog_crash *c, const void *data, uint32_t len);
/* How much more of it fits. */
uint32_t exitlog_crash_room(const struct exitlog_crash *c);
int exitlog_crash_end(struct exitlog_crash *c);
/* After a fault inside one of the above: goes on behind what it was writing. */
int exitlog_crash_resume(struct exitlog_crash *c);
/* The report of the exit record seq, a part at a time (buf: EXITLOG_PART bytes); note: a line about
 * it, not its text. 0, or SIESEXIT_ERR_NOTFOUND: it has none; what emit returns below 0 ends it. */
int exitlog_read_report(siesexit_flash *f, const struct siesexit_scan *s, uint16_t seq, uint8_t *buf,
        int (*emit)(const char *text, uint32_t n, bool note, void *ctx), void *ctx);

/* The file that has the records while the region is rewritten. */
struct exitlog_store {
	void *ctx;
	/* Replaces it; 0 only once the power may go. */
	int (*save)(void *ctx, const void *data, uint32_t len);
	/* Its length, 0: there is none, or a negative value. */
	int (*load)(void *ctx, void *buf, uint32_t size);
	/* Its records are back: it goes; keep: they never will be, it is put aside. */
	int (*done)(void *ctx, bool keep);
};
struct exitlog_open {
	uint32_t damaged; /* the scan's flags the stock would erase the region for, 0: none */
	int saved;        /* 0 no file was left, 1 its records are back, 2 it was put aside: the region
	                   * has newer ones; or it can't be read, and exitlog_boot_finish() gets no store */
};
/* At start, first: finishes a rewrite that the power cut, and scans; an erased region gets its
 * block header, a damaged one stays as it is. buf: up to EXITLOG_BUF bytes; below EXITLOG_BUF_FILE
 * the store isn't looked at. */
int exitlog_boot_open(siesexit_flash *f, struct siesexit_scan *s, const struct exitlog_store *store,
        uint8_t *buf, uint32_t buf_size, struct exitlog_open *out);
/* The next unchecked exit record after *pos (0 at first), its offset and sequence: 1, or 0 at
 * the end or at a damaged place. */
int exitlog_next_unchecked(siesexit_flash *f, const struct siesexit_scan *s, uint32_t *pos,
        uint32_t *off, uint16_t *seq, struct siesexit_exit *e);

enum exitlog_rewrite {
	EXITLOG_NOT_NEEDED,
	EXITLOG_WITH_FILE,
	EXITLOG_FROM_RAM,  /* a cut would have lost it */
	EXITLOG_PUT_OFF,   /* without the file, and the longest report still fits */
};
struct exitlog_boot {
	int rewrite;     /* enum exitlog_rewrite, or the error */
	uint16_t unread; /* crashes that weren't copied, before the rewrite */
	uint16_t dropped; /* of those, the ones the rewrite had no room for */
	uint32_t free;   /* afterwards */
	int info;        /* 0 written, 1 unchanged, or the error */
	int turnoff;     /* 0 written, 1 none given, or the error */
	uint16_t turnoff_seq;
};
/* At start, last: the rewrite if needed, the firmware info, the turn-off record (turnoff NULL: none).
 * store NULL: there is no file. buf: up to EXITLOG_BUF bytes, EXITLOG_BUF_LEAST at least. */
int exitlog_boot_finish(siesexit_flash *f, struct siesexit_scan *s,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *turnoff,
        const struct exitlog_store *store, uint8_t *buf, uint32_t buf_size, struct exitlog_boot *out);

/* --- Reading it (Developer > Restarts and crashes) -------------------------------------------- */

/* The offsets of the newest max exit records, newest first, without the turn-offs that are no fault
 * (the stock records every one): their count, or SIESEXIT_ERR_IO. What is before a damaged place still
 * counts. */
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
	uint32_t opened_us; /* a panic's: nothing is written EXITFLASH_LIMIT_US after it */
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
#define EXITFLASH_BUSY_US  1000000u
#define EXITFLASH_LIMIT_US 8000000u
/* The board's EXIT region on an Intel/ST chip known from /data's probe (flashmap_init()):
 * 0, or HAL_CFI_ERR_NOCHIP. panic: the flash is first made readable (an interrupted /data
 * operation waited out); outside a panic every access waits for the NOR driver to be idle. */
int exitflash_open(struct exitflash *x, bool panic);
