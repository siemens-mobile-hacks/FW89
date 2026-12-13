/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sms_book.h"

static struct sms_dat original, result;

static void store(const struct sms_dat *dat) {
	FILE *f = fopen(SMS_DAT_PATH, "wb");
	assert(f && fwrite(dat, sizeof(*dat), 1, f) == 1 && !fclose(f));
}

static void unchanged(const struct sms_dat *expected) {
	FILE *f = fopen(SMS_DAT_PATH, "rb");
	assert(f && fread(&result, sizeof(result), 1, f) == 1 && fgetc(f) == EOF && !fclose(f));
	assert(!memcmp(&result, expected, sizeof(result)));
}

static void codec(void) {
	uint8_t raw[SMS_DAT_RECORD];
	struct sms_parts parts;
	struct telephony_sms out;
	struct telephony_sms msg = {.time = 1700000000, .number = "+15550101", .text = "Привет"};
	for (unsigned state = 0; state <= TELEPHONY_SMS_FAILED; state++) {
		msg.state = state;
		msg.unread = state == TELEPHONY_SMS_INBOX;
		assert(!sms_dat_encode(raw, &msg));
		assert(!sms_dat_decode(raw, &out, &parts));
		assert(!strcmp(msg.number, out.number) && !strcmp(msg.text, out.text));
		assert(out.state == (state == TELEPHONY_SMS_SENDING ? TELEPHONY_SMS_FAILED : state));
		assert(msg.unread == out.unread && (state || out.time == msg.time));
	}
	strcpy(msg.number, "1234567890123456789");
	memset(msg.text, 'A', 160);
	msg.text[160] = 0;
	assert(!sms_dat_encode(raw, &msg) && !sms_dat_decode(raw, &out, &parts));
	assert(!strcmp(out.text, msg.text) && !strcmp(out.number, msg.number));
	raw[3] = 0xff;
	assert(sms_dat_decode(raw, &out, &parts) < 0);
	sms_dat_clear(raw);
	assert(sms_dat_empty(raw));
	raw[177] = 0;
	assert(!sms_dat_empty(raw));
	/* Decode an alphanumeric address, a seven-bit UDH with one fill bit,
	 * and a positive timezone offset. */
	memset(raw, 0xff, sizeof(raw));
	const uint8_t record[] = {0x11, 0x11, 3, 1, 0x81, 0x40, 2, 0xd0, 65, 0, 0,
		0x32, 0x11, 0x41, 0x22, 0x31, 0x02, 0x40, 8, 5, 0, 3, 22, 2, 1, 0x84};
	memcpy(raw, record, sizeof(record));
	assert(!sms_dat_decode(raw, &out, &parts));
	assert(!strcmp(out.number, "A") && !strcmp(out.text, "B") && parts.total == 2);
	assert(out.time == 1700000000 - 3600);
	raw[19] = 140;
	assert(sms_dat_decode(raw, &out, &parts) < 0);
	raw[19] = 5;
	raw[24] = 0;
	assert(sms_dat_decode(raw, &out, &parts) < 0);
	raw[5] = 2;
	assert(sms_dat_decode(raw, &out, &parts) < 0);
}

static void segment(uint8_t *slot, unsigned part) {
	struct telephony_sms msg = {.number = "42", .text = "Я", .time = 1700000000, .unread = true};
	assert(!sms_dat_encode(slot, &msg));
	slot[5] |= 0x40;
	slot[18] = 8;
	const uint8_t payload[] = {5, 0, 3, 42, 2, part, 4, 0x10 + part};
	memcpy(slot + 19, payload, sizeof(payload));
}

int main(void) {
	codec();
	char path[] = "dat-XXXXXX";
	assert(mkdtemp(path) && !chdir(path));
	assert(!mkdir(SMS_SYSTEM, 0700) && !mkdir(SMS_FOLDER, 0700));
	memset(&original, 0xff, sizeof(original));
	segment(original.slots[1], 2);
	segment(original.slots[7], 1);
	/* Unsupported folder, deleted slot with data and damaged marker are opaque. */
	original.slots[0][0] = 0x12;
	memcpy(original.slots[2], original.slots[1], SMS_DAT_RECORD);
	original.slots[2][2] = 9;
	original.slots[3][177] = 0;
	memcpy(original.slots[4], original.slots[1], SMS_DAT_RECORD);
	original.slots[4][2] = 0;
	store(&original);
	uint32_t ids[SMS_DAT_SLOTS] = {0}, newest = 0;
	assert(!sms_book_init(ids, &newest) && newest == 1 && ids[7] == 1);
	struct telephony_sms m;
	assert(!sms_book_get(7, &m) && !strcmp(m.text, "БВ") && m.unread);
	assert(!sms_book_change(7, false, false, 0));
	original.slots[1][2] = original.slots[7][2] = 1;
	unchanged(&original);
	assert(!sms_book_get(7, &m) && !m.unread);
	strcpy(m.text, "a^{}[]");
	m.id = 2;
	assert(sms_book_insert(&m) == 5);
	assert(!sms_dat_encode(original.slots[5], &m));
	unchanged(&original);
	assert(!sms_book_change(7, true, false, 0));
	sms_dat_clear(original.slots[1]);
	sms_dat_clear(original.slots[7]);
	unchanged(&original);
	assert(!sms_book_change(5, true, false, 0));
	sms_dat_clear(original.slots[5]);
	unchanged(&original);
	original.slots[70][10] = 42;
	store(&original);
	assert(sms_book_insert(&m) == -ESTALE);
	unchanged(&original);
	original.reserved[1] = 1;
	store(&original);
	assert(sms_book_init(ids, &newest) == -ENOTSUP);
	unchanged(&original);
	assert(!truncate(SMS_DAT_PATH, 177));
	assert(sms_book_init(ids, &newest) == -EIO);
	assert(!unlink(SMS_DAT_PATH) && !rmdir(SMS_FOLDER) && !rmdir(SMS_SYSTEM));
	assert(!rmdir(SMS_DIR) && !chdir("..") && !rmdir(path));
	return 0;
}
