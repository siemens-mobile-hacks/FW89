/* SPDX-License-Identifier: MIT */
/*
 * A scripted memory card behind a fake hal/mmci (and the hal/os calls platform/sd makes), for
 * running platform/sd on the host: SD 1.x, SDHC and MMC cards (byte or sector mode, with or
 * without EXT_CSD) with the state machine, addressing and responses of the SD Physical Layer
 * specification and JEDEC JESD84. Every command is logged with the bus clock it ran at, and
 * protocol mistakes by the host are counted as violations.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

extern const void *fake_paged_start;
extern size_t fake_paged_len;

enum fc_kind {
	FC_SD1,
	FC_SDHC,
	FC_MMC
};

struct fc_spec {
	enum fc_kind kind;
	uint32_t voltage;    /* OCR voltage window bits the card supports */
	bool sector;         /* SDHC, or MMC in sector mode (OCR access mode 10b) */
	uint32_t blocks;     /* capacity in 512-byte blocks */
	unsigned int busy;   /* ACMD41/CMD1 answers busy this many times after CMD0 */
	bool never_ready;    /* ...or for ever */
	unsigned int init_ms; /* ...or for this long after CMD0 */
	unsigned int program_ms; /* after a write: the programming state for this long */
	uint8_t structure;   /* CSD_STRUCTURE */
	uint8_t spec_vers;   /* MMC SPEC_VERS (4: EXT_CSD) */
	uint8_t tran_speed;  /* the CSD's TRAN_SPEED byte */
	uint8_t read_bl_len; /* byte-mode cards: READ_BL_LEN (9-11) */
	bool tmp_write_protect;
	bool corrupt_fast_read; /* wrong data at MCLK without a reported error */
	bool fail_program;      /* transfer accepted, programming failed */
	bool fail_fast_read;    /* data CRC error at MCLK */
	bool stop_out_of_range; /* CMD12 after a CMD18 to the last block answers OUT_OF_RANGE */
	uint32_t stop_errors;   /* R1 bits every CMD12 answer has */
};

struct fc_cmd {
	uint8_t index;
	bool app; /* sent after CMD55 */
	uint32_t arg;
	uint32_t clock_hz;
};

#define FC_LOG_MAX 4096

struct fc_state {
	struct fc_spec spec;
	bool present;
	struct fc_cmd log[FC_LOG_MAX];
	unsigned int n_log;
	unsigned int violations; /* host mistakes, each also printed */
	uint32_t max_data_clock;
	uint32_t max_id_clock; /* highest clock of a command outside the data-transfer states */
	unsigned int blocks_written;
};

extern struct fc_state fc;
/* Every hal_log line since the test last cleared it (fc_log_text[0] = 0). */
extern char fc_log_text[4096];

/* Inserts a card with this spec (and forgets what an earlier card stored); NULL removes it. */
void fc_insert(const struct fc_spec *spec);
/* Runs the driver's timer if it is due by now; false if none is set. */
bool fc_timer(void);
/* Whether the bus clock runs. */
bool fc_running(void);
/* Clears the command log and the counters, keeping the card and its contents. */
void fc_clear_log(void);
/* The block's content: what was written, or a pattern derived from its number. */
void fc_block(uint32_t lba, uint8_t out[512]);
void fc_pattern(uint32_t lba, uint8_t out[512]);
/* Number of logged commands with this index (app: ACMD), and the first one's argument. */
unsigned int fc_count(unsigned int index, bool app);
uint32_t fc_arg(unsigned int index, bool app);
