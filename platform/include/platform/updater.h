/* SPDX-License-Identifier: MIT */
/*
 * What FW89 hands to the updater (os/updater, doc/updates.md): the program that writes a firmware
 * update once nothing of FW89 runs any more. The request is one block of memory: this header,
 * then what its offsets (from the header's start) point to.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UPDATER_MAGIC      0x31445055u /* "UPD1" */
#define UPDATER_FILES      16
#define UPDATER_REQUEST_MAX 0x100000u
/* The end of an update file's last record in /data that isn't in one piece (sieffs, ELKA). */
#define UPDATER_TAIL       1024u

enum updater_source {
	UPDATER_SOURCE_FLASH, /* runs are flash addresses: a file in /data */
	UPDATER_SOURCE_CARD,  /* runs start at sectors of the memory card */
	UPDATER_SOURCE_RAM,   /* the aligned payload immediately precedes the request */
};

/* The updater caches a RAM upload before reusing the heap for .bss. */
#ifdef FW89_SGOLD_FULL
#define UPDATER_RAM_RESERVE (384u * 1024u)
#define UPDATER_RAM_LIMIT (6u * 1024u * 1024u)
#else
/* The full screen and six status strips can exceed 384 KiB on 240x320. */
#define UPDATER_RAM_RESERVE UPDATER_REQUEST_MAX
#define UPDATER_RAM_LIMIT (14u * 1024u * 1024u)
#endif
static inline uint32_t updater_ram_span(uint32_t size) {
	return (size + 31u) & ~31u;
}

struct updater_run {
	uint32_t at;  /* address, or sector */
	uint32_t len; /* bytes */
};

/* The update file's bytes in order: the runs, then the tail. */
struct updater_where {
	uint32_t source; /* enum updater_source */
	uint32_t nruns;
	uint32_t tail_len;
	uint8_t tail[UPDATER_TAIL];
};

struct updater_file {
	uint32_t addr, size; /* where in the flash, and how much */
	uint32_t data, packed, crc;
	uint32_t deflated;
};

enum updater_picture_id {
	UPDATER_PICTURE_SCREEN, /* the whole screen; the others replace a part of it */
	UPDATER_PICTURE_READING,
	UPDATER_PICTURE_WRITING,
	UPDATER_PICTURE_CARD,    /* the card is gone: put it back */
	UPDATER_PICTURE_DONE,
	UPDATER_PICTURE_REFUSED, /* stopped before the first write */
	UPDATER_PICTURE_FAILED,  /* stopped after it */
	UPDATER_PICTURES,
};

struct updater_picture {
	uint16_t x, y, w, h; /* w 0: none */
	uint32_t px;         /* offset of w x h RGB565 pixels, 4-byte aligned */
};

/* What the updater counts while it writes, in tenths of a MB. WRITTEN and SAME are on the pictures of
   updater_request.counted only. */
enum updater_number_id {
	UPDATER_NUMBER_CHECKED, /* of the update: written or already there */
	UPDATER_NUMBER_WRITTEN,
	UPDATER_NUMBER_SAME, /* already there */
	UPDATER_NUMBERS,
};

struct updater_number {
	uint16_t x, y, w; /* where it goes, right-aligned */
};

/* 0 to 9 and the decimal point, one below the other: w x h RGB565 pixels each. */
#define UPDATER_GLYPHS 11
struct updater_digits {
	uint16_t w, h; /* w 0: none */
	uint8_t advance[UPDATER_GLYPHS];
	uint32_t px; /* offset, 4-byte aligned */
};

struct updater_request {
	uint32_t magic;
	uint32_t size;  /* of the whole request */
	uint32_t crc;   /* CRC-32 of all that follows this field */
	uint32_t phone; /* enum fw89_phone */
	char layout[8]; /* SGOLD: the flash layout found on the phone (struct fw89_sgold_map) */
	uint32_t panel_strap; /* SGOLD: hal_sgold_display_state() */
	uint32_t reset_busap;  /* hal_boot_ebu_reset_busap() */
	uint32_t reset_record; /* hal_reset_record() */
	uint32_t card_serial; /* the card's CID serial number */
	uint32_t file_size;
	uint32_t runs; /* offset of where.nruns runs */
	struct updater_where where;
	uint32_t nfiles;
	struct updater_file file[UPDATER_FILES];
	struct updater_picture picture[UPDATER_PICTURES];
	uint16_t bar_x, bar_y, bar_w, bar_h;
	uint16_t bar_on, bar_off; /* RGB565 */
	uint16_t number_bg;       /* RGB565 */
	uint16_t counted;         /* pictures with WRITTEN and SAME, bit 0 the first */
	struct updater_number number[UPDATER_NUMBERS];
	struct updater_digits digits;
};

/* What an update may hold on this phone (upd89/upd89.h). */
struct updater_phone {
	char image[9]; /* the board id in the header of its flash image */
	char layout[8]; /* the flash layout found on it, "" for an image with one only */
	uint32_t fw_start, fw_size;
	uint32_t gap_start, gap_end; /* what the image leaves out of it (upd89_phone) */
	uint32_t end; /* of the apps area */
	uint32_t kept[8][2]; /* {start, size} */
	unsigned nkept;
};
/* 0, or -ENOTSUP on a phone FW89 can't update: an SGOLD whose flash or layout it doesn't know. */
int updater_phone(struct updater_phone *out);
#ifdef FW89_SGOLD_FULL
/* Read the header of the installed SGOLD Start for a body-only update. */
void updater_start_header(uint8_t head[256]);
#endif

/*
 * Finds the bytes of the update file open as FD on the media, without a file system: up to MAX
 * runs, and WHERE. Pins a card's file against writes. 0, -E2BIG with where->nruns the runs it
 * needs, -ENOTSUP for a file that isn't in /data or on the card, or another negative errno.
 */
int updater_locate(int fd, struct updater_run *runs, uint32_t max, struct updater_where *where);

/*
 * Leaves FW89 for the updater PROGRAM (its own copy in RAM, word-aligned): flash writes, audio,
 * SIM and charging stopped, the update file located, then interrupts masked for good. REQUEST has
 * CAPACITY bytes, its runs last; where, runs, size and crc are filled in here. Files must be synced
 * and the services stopped before (powerd_update()). Restarts the phone if the file can't be
 * located, and switches an SGOLD off. Never returns.
 */
void updater_run(const void *program, size_t size, struct updater_request *request, size_t capacity,
        int fd) __attribute__((noreturn));
