/* SPDX-License-Identifier: MIT */
/*
 * The flash map at run time (doc/architecture.md section 4): the board's regions from boardgen's
 * tables, and the only way to write the NOR. It hands out the data region and nothing else:
 * every program and erase is checked against the map, and an address outside the data region
 * (fw, apps, spare or a kept region) is a bug that panics.
 *
 * Offsets are relative to the start of the data region. A data block is the board's erase block
 * (fw89_board()->flash_block); where the chip has smaller parameter blocks inside one data block
 * (S75), an erase erases all of them.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct flashmap_data {
	uint32_t start; /* CPU address */
	uint32_t size;
	uint32_t block;  /* erase unit of the data region, bytes */
	uint32_t blocks; /* size / block */
	uint32_t buffer; /* the smallest chip write buffer in the region, bytes */
};

/*
 * Probes the chips under the data region, finds where this phone's data region starts (D154: the
 * user may have moved the border between the apps area and /data), checks the geometry and opens
 * the NOR driver's guard for that region only. Until then, or when it fails, nothing of the
 * region can be written. 0 or a HAL_CFI_ERR_*.
 */
int flashmap_init(void);
/* The places the border may be moved to on this chip, ascending: how many, at most MAX. */
unsigned flashmap_borders(uint32_t *out, unsigned max);
/* Moves the border to START, one of flashmap_borders(). Destructive for what then lies on the other
 * side: only for fw89_storage_reset() and fw89_storage_resize(). */
int flashmap_move_border(uint32_t start);
/* The data region for reading only, without a probe: for a chip FW89 can't drive (a command
 * set other than Intel's, as AMD's 0002). No chip is known, so every program and erase fails. */
int flashmap_init_readonly(void);
/* The probed chip under addr, or NULL (none probed, or flashmap_init_readonly()): the crash
 * writer's chip (platform/exitlog.h), the one under EXIT. */
struct hal_cfi_chip;
const struct hal_cfi_chip *flashmap_chip(uint32_t addr);
/* The data region; valid after flashmap_init() succeeded. */
const struct flashmap_data *flashmap_data(void);

/* Installed SGOLD2 phones. Inspect before registering the MTD. Only a fully
 * erased region may be formatted automatically. */
enum flashmap_layout {
	FLASHMAP_UNKNOWN,
	FLASHMAP_STOCK,
	FLASHMAP_SINGLE,
	FLASHMAP_LEGACY_FFS,
	FLASHMAP_ERASED
};
enum flashmap_layout flashmap_identify(void);
/* Whether the data block at OFF is all erased. */
bool flashmap_block_erased(uint32_t off);
/* Why the last flashmap_identify() found no stock volumes: the first block that broke the rule
 * (its address, label and state word; volume NULL with addr 0 if none did), and how many blocks
 * of the region the single and legacy layouts found labelled. */
struct flashmap_verdict {
	const char *volume;
	const char *check;
	uint32_t addr;
	char name[9];
	uint32_t state;
	uint32_t single, legacy, blocks;
	uint32_t not_blank;
};
const struct flashmap_verdict *flashmap_identify_verdict(void);

/* The flash address of the byte at OFF of the data region; on SGOLD of the disk /data is on. */
uint32_t flashmap_data_address(uint32_t off);
int flashmap_read(uint32_t off, void *buf, size_t len);
/* off and len even; the range lies in one data block. */
int flashmap_program(uint32_t off, const void *src, size_t len);
/* Erases the data block that starts at off. */
int flashmap_erase(uint32_t off);
/*
 * For a thread that finds the data region held: copies [off, off + len) beside a program or
 * erase. The target block is excluded. Reads in the same partition need suspend support.
 * On false the caller waits for the lock and discards the contents of buf.
 */
bool flashmap_read_beside(uint32_t off, void *buf, size_t len);
/* Try one buffer in another block during a suspendable erase. On true, *err
 * holds the final result. On false, take the normal writer lock and retry. */
bool flashmap_program_beside(uint32_t off, const void *src, size_t len, int *err);
/* Counts since flashmap_reset_stats(). A suspend timeout disables further attempts until boot. */
struct flashmap_program_stats {
	uint32_t commands, yields, parallel, suspends, longest_us;
	uint32_t nested, nested_suspends;
	bool suspend_failed;
};
void flashmap_get_program_stats(struct flashmap_program_stats *stats);
/* Allow reads and short writes to suspend an erase on capable dies. Initially off. */
void flashmap_set_erase_suspend(bool on);
/* The last erase: how long it took, how often a reader or writer paused it, and whether the chip
 * didn't confirm a suspend since the start, after which none is tried any more. */
struct flashmap_erase_stats {
	uint32_t ms;
	unsigned suspends;
	bool suspend_failed;
};
void flashmap_get_erase_stats(struct flashmap_erase_stats *stats);
/* The chip's blank check of every erase block of the data block that starts at off
 * (hal_cfi_blank_check()): 1 when each is completely erased, 0 when one is not, or an error
 * (HAL_CFI_ERR_PARAM on a chip without the check). */
int flashmap_blank_check(uint32_t off);
/*
 * Before the power goes: waits for the erase or program under way (up to timeout_ms), then
 * refuses every later one with FLASHMAP_ERR_REFUSED. A cut between two operations leaves what
 * sieffs's mount finishes; a cut inside an erase leaves a block half erased. Returns the ms
 * waited, or -1 if the operation was still running at the timeout.
 */
int flashmap_freeze(uint32_t timeout_ms);

/* Serialize one apps-area block with freeze. Refused after it, and while an operation that timed out
 * may still run (hal_cfi_settle()). A refused acquire holds nothing. */
bool flashmap_apps_hold(bool on);

/*
 * Program and erase operations so far, the time they took, the lowest and highest CPU address
 * they touched (0 if none) and the current time (STM).
 */
struct flashmap_stats {
	uint32_t ops;
	uint64_t busy_us;
	uint32_t lo, hi;
	uint64_t now_us;
};

void flashmap_get_stats(struct flashmap_stats *stats);
/* Zeroes the operation counters, time and address range. */
void flashmap_reset_stats(void);
/*
 * Keeps each program and erase in status mode for at least us microseconds (0: as long as the
 * chip needs). For the read-while-write proof (hal_cfi_set_min_busy).
 */
void flashmap_set_min_busy(uint32_t us);
/* The same for the erases of the data region alone, for the proof of the reads beside them. */
void flashmap_set_min_erase(uint32_t us);

/*
 * Panics unless [addr, addr + len) may be written (hal_cfi_writable: the data region, or a RAM
 * boot's stock FFS volumes); the message names the region the range touches. flashmap_program
 * and flashmap_erase call it before every chip operation.
 */
void flashmap_check(uint32_t addr, uint32_t len);
/*
 * The board region FW89 reads while it runs (EELITE, fw, stock) that shares a read-while-write
 * partition with [addr, addr + len), or NULL: a program or erase there would make that region
 * read status. After flashmap_init().
 */
const char *flashmap_shares_partition(uint32_t addr, uint32_t len);
/*
 * The erase blocks of [addr, addr + len) that the chip itself protects, which no program or erase
 * changes: AMD sectors protected by their DYB or PPB (read-only check). Intel/ST blocks count as
 * unprotected: the driver unlocks each for its operation. After flashmap_init().
 */
unsigned flashmap_protected(uint32_t addr, uint32_t len);
/* Those of them that stay protected as far as is known: not the ones whose volatile DYB FW89 may
 * clear and hasn't tried to (flashmap_prepare_disk()). */
unsigned flashmap_held(uint32_t addr, uint32_t len);
/*
 * The lowest block, at LOWEST or above it, from which on to the data region's end no block is
 * held (flashmap_held()); the region's end if its last one is. Asking an AMD chip takes stores to
 * the sector, and the apps area is mapped read-only: OPEN maps a block of it for them (0, or it counts as
 * protected), CLOSE maps it back (platform/memprot.h). The caller keeps programs and erases out
 * meanwhile (the chip takes no autoselect during one in another bank). After flashmap_init().
 */
uint32_t flashmap_unprotected_from(uint32_t lowest, int (*open)(uint32_t block, size_t size),
        void (*close)(uint32_t block, size_t size));
/* The volume mounted at MOUNT: 1 when it reclaimed a block because less than ROOM bytes were left
 * before a write would have had to, 0 when none is due, or -errno. Holds the volume meanwhile. */
int platform_volume_tidy(const char *mount, uint32_t room);
/* Reclaims at most BLOCKS blocks with deleted records of the volume mounted at MOUNT, whether room
 * is short or not: how many it did, or -errno. *LIVE: the bytes its records take up. */
int platform_volume_pack(const char *mount, uint32_t blocks, uint32_t *live);
/*
 * Where the bytes of the file open for reading as FD lie in the data region, in file order: up to
 * MAX pieces {offset in the region, bytes}, and *COUNT how many it has. Its last *TAIL_LEN bytes,
 * at most TAIL_MAX, are copied to TAIL instead where the volume keeps them scattered (ELKA). Valid
 * until something writes to the volume. 0, -E2BIG, -ENOTSUP for a file of another file system or
 * volume layout, or another negative errno.
 */
int platform_volume_extents(int fd, uint32_t (*piece)[2], uint32_t max, uint32_t *count,
        uint8_t *tail, uint32_t tail_max, uint32_t *tail_len);

/* At stock mount only. Return sectors still protected after verified DYB clears (S75, C81). */
unsigned flashmap_prepare_stock(uint32_t addr, uint32_t len, unsigned *cleared);
/* Flash images: the same for FW89's own disk, at its mount and before anything of it is erased. With
 * a sector still protected, those it cleared are protected again. */
unsigned flashmap_prepare_disk(uint32_t addr, uint32_t len, unsigned *cleared);
/* Protects again what the two above cleared in a part the data region is about to lose: how many
 * sectors it couldn't. */
unsigned flashmap_protect_again(uint32_t addr, uint32_t len);

/*
 * The write-refusal test (fw89 flash-refuse): asks the NOR driver to program 0xFFFF words, which
 * change nothing on a NOR flash, where it must refuse: the start of every board region outside
 * the writable flash and, in a RAM boot, around each stock FFS volume's ends (also straddling
 * them). err is the driver's answer, FLASHMAP_ERR_REFUSED when it refused. After
 * flashmap_init(); only addresses of the probed chips, and no range across two of them.
 */
#define FLASHMAP_ERR_REFUSED (-11) /* hal/cfi.h HAL_CFI_ERR_REFUSED */
struct flashmap_refusal {
	uint32_t addr;
	uint32_t len;
	int err;
};
unsigned flashmap_refusals(struct flashmap_refusal *out, unsigned max);
/* The board region containing addr, or NULL. */
const char *flashmap_region_name(uint32_t addr);

/*
 * One new EEFULL block copy (D130, amended 2026-12-18; platform/power/eefull_write.h), the only
 * write into a kept region. flashmap_eeprom_hold(true) takes the data region's lock (the hook
 * flashmap_set_hold() gives: EEFULL shares a read-while-write partition with /data) and then the
 * operation lock, so EEFULL may be read and planned on; flashmap_eeprom_open() opens the HAL's
 * EEPROM window on the new record's ranges and the old copy's state word only (up to
 * HAL_CFI_EEPROM_RANGES, each even and inside one block of EEFULL), and unlocks their blocks; flashmap_eeprom_word() and flashmap_eeprom_program() write
 * inside them; flashmap_eeprom_close() locks the blocks and closes the window; then
 * flashmap_eeprom_hold(false). Thread only; HAL_CFI_ERR_* codes. Without a hold hook, or with
 * the flash frozen for a power off, HAL_CFI_ERR_REFUSED; HAL_CFI_ERR_BUSY while an operation that
 * timed out may still run.
 */
void flashmap_set_hold(void (*hold)(bool on));
int flashmap_eeprom_hold(bool on);
struct flashmap_range {
	uint32_t addr, len;
};
int flashmap_eeprom_open(const struct flashmap_range *r, unsigned n);
int flashmap_eeprom_word(uint32_t addr, uint16_t value);
int flashmap_eeprom_program(uint32_t addr, const void *src, uint32_t len);
int flashmap_eeprom_close(void);
