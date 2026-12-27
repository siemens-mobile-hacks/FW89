/* SPDX-License-Identifier: MIT */
/*
 * The memory card (doc/hw/mmci.md): SD 1.x, SD 2.0 standard and high capacity cards, and MMC,
 * RS-MMC and MMCmobile cards (byte and sector addressing) on the MMCI's 1-bit bus, 512-byte
 * blocks. Presence is decided by probing the card, at boot and after every card detect edge,
 * never by the detect pin's level (D25); the level is only reported.
 *
 * Threads: every call but sd_wait_event is serialised by one lock; sd_wait_event is for one
 * thread (storaged). Errors are negative errno values: -ENODEV (no card, or the card went
 * away), -EMEDIUMTYPE (a card FW89 does not support: SDUC, wrong voltage), -EIO,
 * -ETIMEDOUT, -EINVAL, -ERANGE (blocks past the end).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK 512u

/* Fields of the CID register (SD Physical Layer 5.2; MMC: JESD84 7.2). */
struct sd_cid {
	uint8_t mid;   /* manufacturer */
	char oid[3];   /* OEM/application: SD 2 characters; MMC 2 hex digits of its 8-bit OID */
	char pnm[7];   /* product name: SD 5 characters, MMC 6 */
	uint8_t prv;   /* revision, BCD n.m */
	uint32_t psn;  /* serial number */
	uint16_t year; /* manufacturing date */
	uint8_t month;
};

/* Fields of the CSD register (SD Physical Layer 5.3, versions 1.0 and 2.0; MMC: JESD84 7.3). */
struct sd_csd {
	uint8_t structure;   /* SD: 0 version 1.0, 1 version 2.0; MMC: CSD_STRUCTURE 0-3 */
	uint8_t spec_vers;   /* MMC only: SPEC_VERS (4: MMC 4.x, which has an EXT_CSD) */
	uint32_t blocks;     /* capacity in 512-byte blocks (MMC in sector mode: from EXT_CSD) */
	uint32_t tran_speed; /* maximum bus clock, Hz */
	uint16_t ccc;        /* command classes */
	bool write_protected;
};

/* Bits lsb..lsb+width-1 (width <= 32) of a 128-bit register, r[0] holding bits 127..96. */
uint32_t sd_bits(const uint32_t r[4], unsigned int lsb, unsigned int width);
void sd_parse_cid(const uint32_t r[4], struct sd_cid *cid);
/* 0, or -EMEDIUMTYPE for unsupported structure, block length or sector count. */
int sd_parse_csd(const uint32_t r[4], struct sd_csd *csd);
/* The TRAN_SPEED byte's rate in Hz; 0 for a reserved code. */
uint32_t sd_tran_speed_hz(uint8_t code);

void mmc_parse_cid(const uint32_t r[4], struct sd_cid *cid);
/*
 * An MMC CSD (any CSD_STRUCTURE). blocks comes from C_SIZE, which a sector-mode card sets to
 * 0xFFF; its capacity is mmc_ext_csd_blocks(). 0, or -EMEDIUMTYPE for an impossible block length.
 */
int mmc_parse_csd(const uint32_t r[4], struct sd_csd *csd);
/* MMC's TRAN_SPEED: the same units as SD, its own multipliers (2.6, 5.2). */
uint32_t mmc_tran_speed_hz(uint8_t code);
/* SEC_COUNT of an EXT_CSD (512 bytes): the capacity of a sector-mode card in 512-byte blocks. */
uint32_t mmc_ext_csd_blocks(const uint8_t ext_csd[512]);

/* EXT_CSD bytes (JESD84 7.4) FW89 reads. */
#define MMC_EXT_CSD_REV       192
#define MMC_EXT_CSD_CARD_TYPE 196
#define MMC_EXT_CSD_SEC_COUNT 212

struct sd_info {
	bool present;
	bool mmc;            /* an MMC card (identified with CMD1) */
	bool high_capacity;  /* SDHC or MMC in sector mode: block addressing */
	bool v2;             /* SD only: answered CMD8 */
	uint32_t generation; /* counts successful probes; a new card gets a new number */
	uint32_t ocr;
	uint16_t rca;
	uint32_t clock_hz; /* bus clock in use */
	bool write_protected; /* by the card's CSD, or by sd_refuse_writes */
	struct sd_cid cid;
	struct sd_csd csd;
};

struct sd_stats {
	uint32_t probes;
	uint32_t blocks_read;
	uint32_t blocks_written;
	uint64_t read_us; /* time in sd_read */
	uint64_t write_us;
	uint32_t retries;
	uint32_t errors; /* transfers that failed after their retries */
	uint32_t cd_events;
};

#ifdef FW89_SGOLD_FULL
/* A card operation runs: no deep sleep (platform/cpu). Any context. */
bool sd_busy(void);
#endif
/* Sets up the MMCI and the detect interrupt. Leaves the card unpowered until sd_probe. */
int sd_init(void);

/*
 * Power-cycles and identifies the card. 0: a card is ready (sd_get_info has its data);
 * -ENODEV: no card; -EMEDIUMTYPE: a card FW89 does not support; other errors: a card that
 * failed. Without a usable card the slot is powered down, except MMC_VCC_EN on boards whose
 * detect needs it (fw89_board()->card_cd_needs_power), so that an insertion still gives an edge.
 */
int sd_probe(void);
/*
 * True once after a transfer found the card no longer answering (it then counts as gone until
 * the next probe); sd_wait_event returns for it as for a detect edge.
 */
bool sd_take_lost(void);
/* Tests: the next n transfer commands and CMD13s time out without reaching the card. */
void sd_inject_silence(unsigned int n);
/* sd_probe with commands sent even when the detect says the slot is empty (hal_mmci_ignore_cd). */
int sd_probe_forced(void);

/* True if the card probed last still answers (CMD13 in a data-transfer state). */
bool sd_alive(void);

/* Forgets the card and powers the slot down (as after a failed probe). */
void sd_release(void);

void sd_get_info(struct sd_info *info);

/* From now on sd_write returns -EROFS: a host whose write path hasn't been tried on hardware. */
void sd_refuse_writes(void);

/* SGOLD2: switch phase 4 between card commands, even on a phone without a slot. */
void sd_usb_clock(bool on);
/* "sdsc", "sdhc", "mmc" or "mmchc" (sector mode). */
const char *sd_type_name(const struct sd_info *info);
void sd_get_stats(struct sd_stats *stats);

/* MMC_CD's level, for logs only (true = high). */
bool sd_cd_level(void);

/* hal_mmci_pins (storaged's S65/S66 card watch); 0 on a board without a card. */
unsigned int sd_pins(uint16_t *regs, uint16_t *values, unsigned int max);

/*
 * Waits up to timeout_ms (< 0: forever) for a card detect edge, then until the line has been
 * quiet for 100 ms. True if an edge came.
 */
bool sd_wait_event(int timeout_ms);

/*
 * Any buffer alignment; count >= 1. A buffer in paged memory (hal_dma_reachable()) is refused for
 * reads (-EFAULT: it is read-only) and copied to the heap first for writes.
 */
int sd_read(uint32_t lba, void *buf, uint32_t count);
int sd_write(uint32_t lba, const void *buf, uint32_t count);
/* sd_read without log lines on retries: the pager's page fills (D89), which take no other lock. */
int sd_read_quiet(uint32_t lba, void *buf, uint32_t count);
