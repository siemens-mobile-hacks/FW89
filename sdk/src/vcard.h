/* SPDX-License-Identifier: MIT */
/* Reading and writing vCards one contact at a time, in constant memory. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/contacts.h>

#define VCARD_MAX 1536 /* the longest card vcard_write() makes */
/* Follows the last card of the phone's own file: the number of cards and the CRC-32 of every byte
   before this line. */
#define VCARD_END_MARK "X-FW89-END:"

#define VCARD_BLOCK 512 /* a good size for buf */

struct vcard_names {
	char n[97], org[97], nick[97];
};

struct vcard_reader {
	int fd, err;
	bool step;                   /* vcard_next() returns -EAGAIN after each read of a block */
	uint8_t *buf;
	uint32_t size, at, have;
	uint32_t pos, crc;           /* of the next byte; crc: only without step */
	uint32_t line_pos, line_crc; /* of the current line */
	uint32_t start;              /* the last card's place, its end is pos */
	bool cut;                    /* the last card had numbers that were left out */
	/* The line and the card being read. */
	bool in_line, line_end, cr, cut_line, filled;
	bool in_card, begun, agent;
	uint8_t last;
	uint32_t len;
	unsigned nested;
	struct vcard_names names;
	struct fw89_birthday birthday; /* the last card's */
	char line[1024];
};

/* fd is read from where it is, which is offset pos, size bytes at a time into buf. */
void vcard_reader_init(struct vcard_reader *r, int fd, uint32_t pos, uint8_t *buf, uint32_t size);
/* 1: a contact (id 0). 0: the end of the file, or the line with VCARD_END_MARK, which is then in
   r->line. -EBADMSG: a card that can't be used; the next call goes on after it. -EAGAIN, with
   r->step only: call again with the same out. Otherwise the error of the read. */
int vcard_next(struct vcard_reader *r, struct fw89_contact *out);

/* The card's length in buf, or -E2BIG. */
int vcard_write(
        const struct fw89_contact *c, const struct fw89_birthday *b, char *buf, size_t cap);
/* Whether it is a date (month 0: none is fine) with a time that exists. */
bool vcard_birthday_ok(const struct fw89_birthday *b);

/* The number without its formatting, with its tones (fw89_phone_number_dialed_length()); false if it isn't one.
   *cut: its tones were left out, as they are too many or none. */
bool vcard_number(const char *text, char out[FW89_PHONE_NUMBER_MAX + 1], bool *cut);

uint32_t vcard_crc32(uint32_t crc, const void *data, size_t len);
