/* SPDX-License-Identifier: MIT */
/*
 * NOR flash with the Intel/ST command sets, 0x0001 (Intel extended, the S75's Intel chips) and
 * 0x0200 (Intel performance, the EL71's ST M58PR512LE), and AMD's, 0x0002 (the Spansion S29WS256N
 * of the owner's S75). Facts and sources: doc/hw/nor-flash.md.
 *
 * Every function that sends commands to the flash runs from SRAM (.ramfunc) and masks IRQ only
 * while it writes a command sequence. While a program or erase runs, the target's partition
 * reads status, not data: code and anything an interrupt handler touches must live in another
 * read-while-write partition (doc/architecture.md section 4). Waits poll with IRQ enabled.
 *
 * Addresses are CPU addresses inside the chip's window; program and erase take the address of
 * any byte in the block they work on. The caller decides which addresses may be written
 * (platform/flashmap). This driver refuses, as a last line, any program, erase or lock outside
 * hal_cfi_writable(): the data region in a flash image, the stock FFS volumes in a RAM boot
 * (doc/decisions.md D38, amended 2026-12-11), and the EEPROM window while one is open (D130,
 * amended 2026-12-18).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HAL_CFI_MAX_REGIONS 4

/* The functions live in SRAM, too far from flash for BL. */
#ifdef __arm__
#define HAL_CFI_FN __attribute__((long_call))
#else
#define HAL_CFI_FN
#endif

/* Return values: 0 or one of these. */
#define HAL_CFI_ERR_PARAM    (-1)  /* address, length or alignment */
#define HAL_CFI_ERR_NOCHIP   (-2)  /* no CFI answer, or an unknown command set */
#define HAL_CFI_ERR_LOCKED   (-3)  /* SR1, or an AMD sector protected (DYB or PPB) */
#define HAL_CFI_ERR_VPP      (-4)  /* SR3: program/erase voltage low */
#define HAL_CFI_ERR_PROGRAM  (-5)  /* SR4, or AMD DQ5 in a program */
#define HAL_CFI_ERR_ERASE    (-6)  /* SR5, or AMD DQ5 in an erase */
#define HAL_CFI_ERR_SEQUENCE (-7)  /* SR4 and SR5, or AMD DQ1: a sequence the chip refused */
#define HAL_CFI_ERR_REGION   (-8)  /* SR8/SR9: programming-region violation (0x0200 chips) */
#define HAL_CFI_ERR_TIMEOUT  (-9)  /* not ready within the CFI maximum time (hal_cfi_settle()) */
#define HAL_CFI_ERR_VERIFY   (-10) /* read back differs after a successful program */
#define HAL_CFI_ERR_REFUSED  (-11) /* outside hal_cfi_writable(): nothing was sent */
#define HAL_CFI_ERR_BUSY     (-12) /* an operation that timed out may still run, or, for the crash
                                    * writer, another one didn't end in time */
#define HAL_CFI_ERR_DIRTY    (-13) /* the crash writer: the range isn't blank (or only clears bits) */

/* Status register bits. */
#define HAL_CFI_SR_READY         (1u << 7)
#define HAL_CFI_SR_ERASE_SUSPEND (1u << 6)
#define HAL_CFI_SR_ERASE_ERR     (1u << 5)
#define HAL_CFI_SR_PROGRAM_ERR   (1u << 4)
#define HAL_CFI_SR_VPP_ERR       (1u << 3)
#define HAL_CFI_SR_PROG_SUSPEND  (1u << 2)
#define HAL_CFI_SR_LOCKED        (1u << 1)
#define HAL_CFI_SR_REGION_ERR    (3u << 8)

/* PRI feature bits (CFI primary extended query, offset 5). */
#define HAL_CFI_FEAT_ERASE_SUSPEND   (1u << 1)
#define HAL_CFI_FEAT_PROGRAM_SUSPEND (1u << 2)
#define HAL_CFI_FEAT_PROTECTION      (1u << 6)
#define HAL_CFI_FEAT_PARTITIONS      (1u << 9)

#define HAL_CFI_CMDSET_INTEL_EXT  0x0001u
#define HAL_CFI_CMDSET_INTEL_PERF 0x0200u
#define HAL_CFI_CMDSET_AMD        0x0002u

/* Images with a phone whose Spansion flash FW89 writes: the S75 and C81, and of the SGOLD phones the
 * CF75. */
#define HAL_CFI_DYB (FW89_IMAGE_HAS_S75 || FW89_IMAGE_HAS_C81 || FW89_IMAGE_HAS_CF75)

/* count blocks of size bytes each, from offset (within the chip). */
struct hal_cfi_region {
	uint32_t offset;
	uint32_t count;
	uint32_t size;
};

struct hal_cfi_chip {
	uint32_t base; /* CPU address of the chip's first byte */
	uint32_t size;
	uint16_t vendor;
	uint16_t device;
	uint16_t device2; /* AMD: autoselect word 0x0E (the S29WS256N's 0x2230); else 0 */
	uint16_t cmdset;
	uint16_t buffer_size; /* write buffer, bytes */
	uint32_t features;    /* Intel/ST PRI bits, or equivalent AMD suspend bits */
	bool program_in_erase; /* PRI explicitly permits programs during erase suspend */
	uint8_t nregions;
	struct hal_cfi_region region[HAL_CFI_MAX_REGIONS]; /* erase blocks */
	uint8_t nparts;
	struct hal_cfi_region part[HAL_CFI_MAX_REGIONS]; /* read-while-write partitions (AMD banks) */
	/* CFI typical times and the maximum the chip may take (CFI 0x1F-0x26). */
	uint32_t word_us, buffer_us, erase_ms;
	uint32_t word_max_us, buffer_max_us, erase_max_ms;
};

/*
 * Reads the CFI and identifier data through the partition at query (64 KiB aligned) of a chip,
 * whose base is query rounded down to the chip size. Fills *chip.
 */
HAL_CFI_FN int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *chip);

/* Erase block or partition containing addr: start and size, or HAL_CFI_ERR_PARAM. */
HAL_CFI_FN int hal_cfi_block(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size);
HAL_CFI_FN int hal_cfi_partition(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size);

/*
 * Block lock state from the identifier space: bit 0 locked, bit 1 locked down; or an error. AMD:
 * 1 when the sector is protected (autoselect sector protection: DYB or PPB), else 0.
 *
 * hal_cfi_unlock and hal_cfi_lock work on an Intel/ST block's lock bits. On an AMD chip they send
 * no protection command (hal_cfi_clear_stock_dyb and hal_cfi_apps_dyb do): unlock reads the sector's
 * protection and returns HAL_CFI_ERR_LOCKED for a protected one, lock does nothing.
 */
HAL_CFI_FN int hal_cfi_lock_state(const struct hal_cfi_chip *chip, uint32_t addr);
/* At mount, as the stocks: clears the volatile DYB of a sector of a stock volume (on SGOLD also of
 * FW89's own disk) of a Spansion part and checks the combined protection again. */
HAL_CFI_FN int hal_cfi_clear_stock_dyb(const struct hal_cfi_chip *chip, uint32_t sector);
/* Flash images with HAL_CFI_DYB, but not the SGOLD's: clears or sets the volatile DYB of a sector
 * of the region FW89's own disk has or is about to get (hal_cfi_data_open()), and checks the combined
 * protection. HAL_CFI_ERR_LOCKED as hal_cfi_apps_dyb(). */
HAL_CFI_FN int hal_cfi_disk_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect);
/* Whether *chip is a Spansion part whose DYBs FW89 may write on this phone. */
bool hal_cfi_has_dyb(const struct hal_cfi_chip *chip);
/* Flash images, Spansion parts only: clears or sets the volatile DYB of the sector that
 * hal_cfi_apps_open() has open, and checks the combined protection. HAL_CFI_ERR_LOCKED when the
 * sector does not end up as asked (a PPB keeps it protected). */
HAL_CFI_FN int hal_cfi_apps_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect);
HAL_CFI_FN int hal_cfi_unlock(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_lock(const struct hal_cfi_chip *chip, uint32_t addr);

/*
 * Programs len bytes from src at addr (both even) with buffered programs that never cross a
 * write-buffer boundary. A buffer that already matches is skipped. Changed buffers are
 * compared after programming. src may be anywhere except this chip.
 */
HAL_CFI_FN int hal_cfi_program(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len);
/* One word with the single-word program command. */
HAL_CFI_FN int hal_cfi_program_word(const struct hal_cfi_chip *chip, uint32_t addr, uint16_t value);

/*
 * Disk program in one erase block. Start and next launch one changed buffer or word (1),
 * finish the range (0), or fail (<0). Keep src and the writer lock until the range ends.
 * Between launches poll until it returns 0 (call next to verify and advance) or <0 (stop).
 * A poll that returns 1 leaves the chip busy. A paused erase may admit one writer
 * in a different block of the same partition if program_in_erase is set.
 */
int hal_cfi_program_start(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len);
int hal_cfi_program_poll(void);
int hal_cfi_program_next(void);
/* Serialize with poll. After SUSPENDED copy once and resume before letting the writer run.
 * An unconfirmed suspend leaves the writer polling for completion or a late suspend. */
enum hal_cfi_access {
	HAL_CFI_WAIT, HAL_CFI_READ, HAL_CFI_SUSPENDED, HAL_CFI_SUSPEND_TIMEOUT
};
enum hal_cfi_access hal_cfi_program_access(uint32_t addr, uint32_t len, bool suspend);
void hal_cfi_program_resume(void);

/* Erases the block containing addr and waits for it; an AMD sector is read back blank. */
HAL_CFI_FN int hal_cfi_erase(const struct hal_cfi_chip *chip, uint32_t addr);

/*
 * The chip's blank check of the block containing addr (Intel/ST performance command set 0x0200:
 * 0xBC, 0xD0, SR5; the M58PR512LE's "checks whether a main array block has been completely
 * erased", doc/hw/nor-flash.md fact 38): 1 blank, 0 not, HAL_CFI_ERR_PARAM on a chip without
 * it, or another error. Writable blocks only, as an erase.
 */
HAL_CFI_FN int hal_cfi_blank_check(const struct hal_cfi_chip *chip, uint32_t addr);

/*
 * Erase in steps: start, then poll until it returns 0 (done) or an error; 1 means busy. After
 * HAL_CFI_ERR_TIMEOUT, which counts only the time the erase ran, the chip may still be busy
 * (hal_cfi_settle()).
 * hal_cfi_suspend stops a running erase so that the partition can be read: 1 means suspended,
 * 0 means finished, HAL_CFI_ERR_BUSY leaves AMD blank verification to the next poll,
 * and HAL_CFI_ERR_TIMEOUT means the chip didn't confirm suspension
 * in 10 ms: go on polling, a suspend that comes late is resumed there. hal_cfi_resume continues a
 * suspended erase. Between suspend and resume the partition reads array data, except the block
 * itself. Requires PRI erase suspend and a supported command set.
 */
HAL_CFI_FN int hal_cfi_erase_start(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_poll(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_suspend(const struct hal_cfi_chip *chip, uint32_t addr);
HAL_CFI_FN int hal_cfi_resume(const struct hal_cfi_chip *chip, uint32_t addr);

/* Installed SGOLD images only: FW89's own disk's runs ({start, end} addresses, D116) once the
 * storage found the disk or confirmed Erase drives; NULL, 0 to close them. While they are open the
 * stock's volumes are not writable. Writable except where the phone's layout keeps its bootcore, EEPROM, partition table or FW89's windows. A RAM
 * boot ignores it (the disk's sectors hold the running stock firmware). */
HAL_CFI_FN void hal_cfi_sgold_disk(const uint32_t (*runs)[2], unsigned n);
/* A 32 MiB SGOLD die FW89 writes (doc/hw/sgold-flash.md): 0089:880D or S29WS256N on
 * either chip select, 0089:881C or 0089:8819 only as the second die at 0xA2000000. */
bool hal_cfi_sgold_die(const struct hal_cfi_chip *chip);
/* Whether the storage found layout A's volumes (the S66's map), writable from then on. */
HAL_CFI_FN void hal_cfi_sgold_layout_a(bool found);
/* The stock volume runs ({start, end} addresses) of the map a layout B stock keeps them in:
 * writable too, except where a layout B stock keeps its bootcore, EEPROM or table. */
HAL_CFI_FN void hal_cfi_sgold_volumes(const uint32_t (*runs)[2], unsigned n);
/* Flash images but the SGOLD's: the data region is [start, the board's end of it) and writable from
 * now on; 0 closes it, as it is at start. Only platform/flashmap calls it, once it has found the
 * phone's border (D154). HAL_CFI_ERR_REFUSED outside the board's apps_min to apps_max. */
int hal_cfi_data_open(uint32_t start);
/* Opens [start, start + size) of the apps area to programs and erases until it is closed (size
 * 0): the installer's one block at a time (D111). Refused (HAL_CFI_ERR_REFUSED) in a RAM boot,
 * and for a range in the fw region, the data region or EXIT (on the SGOLD: any stock's bootcore
 * or EEPROM, or a stock volume). The updater (os/updater, FW89_UPDATER) opens blocks of the fw
 * region too, and nothing else is writable in it: on an SGOLD only once hal_cfi_sgold_update()
 * said which layout the phone has, A or a B, and only in FW89's windows and that layout's apps area. */
void hal_cfi_sgold_update(bool layout_a);
HAL_CFI_FN int hal_cfi_apps_open(uint32_t start, uint32_t size);
/* Whether [addr, addr + len) may be programmed, erased or (un)locked. */
HAL_CFI_FN bool hal_cfi_writable(uint32_t addr, uint32_t len);
/*
 * The EEPROM window (D130, amended 2026-12-18): the ranges of one new EEFULL block copy
 * (platform/flashmap flashmap_eeprom_open(): ELKA the record and the old copy's state word, SG the
 * data, the entry and the old copy's state word) are writable while it is open, every image; size
 * 0 closes a range. Nothing else of BCORE, EELITE or EEFULL ever is. The erase of a block is
 * refused inside it whatever the window says.
 */
#define HAL_CFI_EEPROM_RANGES 3
HAL_CFI_FN void hal_cfi_eeprom_window(unsigned i, uint32_t start, uint32_t size);
/* Writes one word to the flash with its window's write protection lifted for it: the driver's
 * only write. A command that changes the chip outside hal_cfi_writable() panics, and on an AMD
 * chip so does any cycle outside a program, erase, reset or identification sequence. */
HAL_CFI_FN void hal_cfi_put(uint32_t addr, uint16_t value);
/* Writes a command word to addr as a sequence would (for tests of the error paths). */
HAL_CFI_FN void hal_cfi_command(uint32_t addr, uint16_t cmd);
/* The status register of the partition at addr; the partition is left in read-array mode. */
HAL_CFI_FN uint16_t hal_cfi_status(uint32_t addr);

/* Maps a status register value to 0 or a HAL_CFI_ERR_* code. */
HAL_CFI_FN int hal_cfi_decode_status(uint16_t sr);
const char *hal_cfi_strerror(int err);

enum { HAL_CFI_PHASE_BUFFER_SETUP = 1, HAL_CFI_PHASE_BUFFER = 2, HAL_CFI_PHASE_WORD = 3 };
/* The last Intel/ST program's phase, its last status register read and the microseconds it
 * had waited then: what a failure log reports. */
void hal_cfi_last_status(uint8_t *phase, uint16_t *sr, uint32_t *us);

/* Since the start: the longest time a buffer's load kept IRQ masked, and how many loads were
 * broken off and started again for a waiting interrupt. */
void hal_cfi_load_stats(uint32_t *longest_us, uint32_t *restarts);

/*
 * Keeps every program and erase in status mode for at least us microseconds after its command
 * (0, the default, waits only for the chip). Used by the read-while-write proof so that timer
 * interrupts land while a data partition is busy, independent of the chip's real timing.
 */
HAL_CFI_FN void hal_cfi_set_min_busy(uint32_t us);
/*
 * The crash writer's flash side (doc/decisions.md D101; flash images only, never a RAM boot):
 * programs or erases inside the phone's EXIT region (fw89_board()->exit_start and exit_size, on the
 * SGOLD hal_cfi_exit_region(); doc/hw/exit-crashlog.md) and refuses any other address itself, whatever
 * hal_cfi_writable() says. Intel/ST chips, and the S75's Spansion dies (hal_cfi_exit_known()).
 *
 * Each call runs entirely from SRAM: IRQ and FIQ masked, the D-cache cleaned and the MMU and
 * D-cache off, no call into flash, the PMIC watchdog served under its lease
 * (hal_pmic_wdt_poll_sram()). It first waits up to busy_us for every partition of the chip to be
 * ready. panic true: a command sequence of the NOR driver the panic came out of is ended without
 * changing a cell, and an operation of the /data writer it interrupted waited out; false (a thread at run
 * time): an operation of the NOR driver in progress is refused with HAL_CFI_ERR_BUSY (its thread
 * polls the status, which this would end), so the caller tries again later. It unlocks only the
 * EXIT block it works on and locks it again (Spansion: its DYB, if it was set), and leaves every
 * partition in read-array mode.
 *
 * hal_cfi_crash_ready: only the waiting, so that EXIT can be read.
 * hal_cfi_crash_program: [addr, addr + len) in one erase block. words false: the range must be
 * blank; addr is aligned to the write buffer and every buffer is programmed whole in one buffered
 * program, src's tail padded with 0xFF (on the EL71 a buffer is a 1 KiB program region, fact 16).
 * words true: single-word programs of the words that change, which may only clear bits. Then the
 * range is read back and compared with src. Spansion: words only.
 *
 * hal_cfi_exit_erase is not one of them: it erases the board's EXIT blocks through the ordinary
 * driver (hal_cfi_erase(), IRQs on, the thread sleeps), for a thread at run time only. EXIT shares
 * a read-while-write partition with the end of /data (and EEFULL), so the caller must keep every
 * other reader of that partition out meanwhile (fw89_data_hold()). Never at a panic.
 */
enum {
	HAL_CFI_CRASH_CHECK = 1,
	HAL_CFI_CRASH_WAIT,
	HAL_CFI_CRASH_UNLOCK,
	HAL_CFI_CRASH_PROGRAM,
	HAL_CFI_CRASH_LOCK,
	HAL_CFI_CRASH_VERIFY,
};
struct hal_cfi_crash {
	uint8_t step;     /* HAL_CFI_CRASH_*: where it stopped */
	uint16_t sr;      /* the last status register read */
	uint32_t addr;    /* the address of the step that failed */
	uint32_t wait_us; /* waiting for other operations */
	uint32_t op_us;   /* the whole call */
	uint32_t toggles; /* PMIC watchdog toggles meanwhile */
	bool recovered;   /* the NOR driver had been stopped inside a command sequence */
};
HAL_CFI_FN bool hal_cfi_exit_known(const struct hal_cfi_chip *chip);
HAL_CFI_FN int hal_cfi_crash_ready(
        const struct hal_cfi_chip *chip, uint32_t busy_us, bool panic, struct hal_cfi_crash *out);
HAL_CFI_FN int hal_cfi_crash_program(const struct hal_cfi_chip *chip, uint32_t addr,
        const void *src, uint32_t len, bool words, uint32_t busy_us, bool panic,
        struct hal_cfi_crash *out);
HAL_CFI_FN int hal_cfi_exit_erase(const struct hal_cfi_chip *chip);
/*
 * SGOLD flash images: where EXIT is depends on the phone's flash map, so the storage arms it once it
 * has checked the stock's table; the crash writer above works there and nowhere else. A chip
 * that isn't Intel/ST, or a range outside it, disarms it. hal_cfi_exit_chip() gives the region
 * (NULL and 0 while disarmed).
 */
HAL_CFI_FN void hal_cfi_exit_region(const struct hal_cfi_chip *chip, uint32_t start, uint32_t size);
HAL_CFI_FN const struct hal_cfi_chip *hal_cfi_exit_chip(uint32_t *start, uint32_t *size);

/* Number of operations so far during which a partition was out of read-array mode. */
HAL_CFI_FN uint32_t hal_cfi_busy_count(void);
/* Non-zero while an operation keeps a partition out of read-array mode: also after one timed out,
 * until hal_cfi_settle() finds it ended. */
HAL_CFI_FN int hal_cfi_busy(void);
/*
 * After HAL_CFI_ERR_TIMEOUT the chip may still be working: its reads would give status words, not
 * data. Every command of this driver is then refused with HAL_CFI_ERR_BUSY until the operation has
 * ended or the phone restarts. One look: 0 the flash can be used (and reads array data),
 * HAL_CFI_ERR_BUSY it cannot. Under the lock that serializes the flash's writers.
 */
HAL_CFI_FN int hal_cfi_settle(void);
