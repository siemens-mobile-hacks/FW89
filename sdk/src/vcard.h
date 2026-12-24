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

struct vcard_reader {
	int fd, err;
	uint32_t pos, crc;       /* of the next byte */
	uint32_t line_pos, line_crc; /* of the current line */
	uint32_t start;          /* the last card's place, its end is pos */
	bool begun, cut_line, cut;   /* cut: the last card had numbers that were left out */
	uint16_t at, have;
	char line[1024];
	uint8_t buf[512];
};

/* fd is read from where it is, which is offset pos. */
void vcard_reader_init(struct vcard_reader *r, int fd, uint32_t pos);
/* 1: a contact (id 0). 0: the end of the file, or the line with VCARD_END_MARK, which is then in
   r->line. -EBADMSG: a card that can't be used; the next call goes on after it. Otherwise the
   error of the read. */
int vcard_next(struct vcard_reader *r, struct fw89_contact *out);

/* The card's length in buf, or -E2BIG. */
int vcard_write(const struct fw89_contact *c, char *buf, size_t cap);

/* The number without its formatting; false if it isn't one. */
bool vcard_number(const char *text, char out[FW89_NUMBER_MAX + 1]);

uint32_t vcard_crc32(uint32_t crc, const void *data, size_t len);
