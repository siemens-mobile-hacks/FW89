/* SPDX-License-Identifier: MIT */
/*
 * The memory card (doc/hw/mmci.md): SD 1.x, SD 2.0 standard and high capacity cards on the
 * MMCI, 512-byte blocks. Presence is decided by probing the card, at boot and after every card
 * detect edge, never by the detect pin's level (D25); the level is only reported.
 *
 * Threads: every call but sd_wait_event is serialised by one lock; sd_wait_event is for one
 * thread (storaged). Errors are negative errno values: -ENODEV (no card, or the card went
 * away), -EMEDIUMTYPE (a card FW89 does not support: MMC, SDUC, wrong voltage), -EIO,
 * -ETIMEDOUT, -EINVAL, -ERANGE (blocks past the end).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK 512u

/* Fields of the CID register (SD Physical Layer 5.2). */
struct sd_cid {
	uint8_t mid;   /* manufacturer */
	char oid[3];   /* OEM/application, 2 characters */
	char pnm[6];   /* product name, 5 characters */
	uint8_t prv;   /* revision, BCD n.m */
	uint32_t psn;  /* serial number */
	uint16_t year; /* manufacturing date */
	uint8_t month;
};

/* Fields of the CSD register (SD Physical Layer 5.3), versions 1.0 and 2.0. */
struct sd_csd {
	uint8_t structure;   /* 0: version 1.0, 1: version 2.0 */
	uint32_t blocks;     /* capacity in 512-byte blocks */
	uint32_t tran_speed; /* maximum bus clock, Hz */
	uint16_t ccc;        /* command classes */
	bool write_protected;
};

/* Bits lsb..lsb+width-1 (width <= 32) of a 128-bit register, r[0] holding bits 127..96. */
uint32_t sd_bits(const uint32_t r[4], unsigned int lsb, unsigned int width);
void sd_parse_cid(const uint32_t r[4], struct sd_cid *cid);
/* 0, or -EMEDIUMTYPE for a structure FW89 doesn't know (SDUC) or an impossible block length. */
int sd_parse_csd(const uint32_t r[4], struct sd_csd *csd);
/* The TRAN_SPEED byte's rate in Hz; 0 for a reserved code. */
uint32_t sd_tran_speed_hz(uint8_t code);

struct sd_info {
	bool present;
	bool high_capacity;  /* SDHC: block addressing */
	bool v2;             /* answered CMD8 */
	uint32_t generation; /* counts successful probes; a new card gets a new number */
	uint32_t ocr;
	uint16_t rca;
	uint32_t clock_hz; /* bus clock in use */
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

/* Sets up the MMCI and the detect interrupt. Leaves the card unpowered until sd_probe. */
int sd_init(void);

/*
 * Power-cycles and identifies the card. 0: a card is ready (sd_get_info has its data);
 * -ENODEV: no card; -EMEDIUMTYPE: a card FW89 does not support; other errors: a card that
 * failed. Without a usable card the slot is powered down, except MMC_VCC_EN on boards whose
 * detect needs it (FW89_BOARD_CARD_CD_NEEDS_POWER), so that an insertion still gives an edge.
 */
int sd_probe(void);

/* True if the card probed last still answers (CMD13 in a data-transfer state). */
bool sd_alive(void);

/* Forgets the card and powers the slot down (as after a failed probe). */
void sd_release(void);

void sd_get_info(struct sd_info *info);
void sd_get_stats(struct sd_stats *stats);

/* MMC_CD's level, for logs only (true = high). */
bool sd_cd_level(void);

/*
 * Waits up to timeout_ms (< 0: forever) for a card detect edge, then until the line has been
 * quiet for 100 ms. True if an edge came.
 */
bool sd_wait_event(int timeout_ms);

/* Any buffer alignment; count >= 1. */
int sd_read(uint32_t lba, void *buf, uint32_t count);
int sd_write(uint32_t lba, const void *buf, uint32_t count);
