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
	raw[24] = 0; /* TS 23.040 9.2.3.24.1: part 0, the element is ignored */
	assert(!sms_dat_decode(raw, &out, &parts) && !parts.total && !strcmp(out.text, "B"));
	raw[5] = 2;
	assert(sms_dat_decode(raw, &out, &parts) < 0);
}

/* number and text of one DELIVER from "1000", with the given PID, DCS and user data. */
static int deliver(uint8_t pid, uint8_t dcs, uint8_t udl, const void *data, size_t n, bool udhi,
        struct telephony_sms *out, struct sms_parts *parts) {
	const uint8_t sca[] = {0x91, 0x21};
	uint8_t raw[SMS_DAT_RECORD], pdu[160] = {udhi ? 0x40 : 0, 4, 0x81, 1, 0, pid, dcs,
	        0x62, 0x21, 0x61, 0, 0, 0, 0, udl};
	memcpy(pdu + 15, data, n);
	int rc = sms_dat_deliver(raw, sca, sizeof(sca), pdu, 15 + n, out, parts);
	if (!rc)
		assert(raw[2] == 3 && !memcmp(raw + 6, pdu, 15 + n)); /* stored as it came */
	return rc;
}

/* The service centre gives up a refused message, so all of these must be taken. */
static void accepted(void) {
	struct telephony_sms m;
	struct sms_parts parts;
	const uint8_t emoji[] = {0xd8, 0x3d, 0xde, 0x00};
	assert(!deliver(0, 8, 4, emoji, 4, false, &m, &parts) && !strcmp(m.text, "😀"));
	const uint8_t pids[] = {0x32, 0x3f, 0x41, 0x47, 0x7f, 0xff};
	for (unsigned i = 0; i < sizeof(pids); i++)
		assert(!deliver(pids[i], 0, 1, "A", 1, false, &m, &parts) && !strcmp(m.text, "A"));
	assert(deliver(0x40, 0, 1, "A", 1, false, &m, &parts) == SMS_DAT_DROP);
	assert(!deliver(0, 4, 3, "a\0b", 3, false, &m, &parts) && !strcmp(m.text, "a.b"));
	assert(!deliver(0, 0, 0, "", 0, false, &m, &parts) && !m.text[0]);
	/* A WAP push: port addressing, then binary data. */
	const uint8_t push[] = {6, 5, 4, 0x0b, 0x84, 0x23, 0xf0, 1, 'x'};
	assert(!deliver(0, 4, 9, push, 9, true, &m, &parts) && !strcmp(m.text, ".x"));
	/* The user data header alone. */
	assert(!deliver(0, 4, 7, push, 7, true, &m, &parts) && !m.text[0]);
	/* Malformed ones stay refused. */
	assert(deliver(0, 8, 5, emoji, 4, false, &m, &parts) == -EINVAL);
	assert(deliver(0, 4, 5, push, 5, true, &m, &parts) == -EINVAL);

	/* The sender's * # a b c, and no sender at all. */
	const uint8_t sca[] = {0x91, 0x21};
	const uint8_t star[] = {0, 5, 0x81, 0xb1, 0xca, 0xf0, 0, 0,
	        0x62, 0x21, 0x61, 0, 0, 0, 0, 1, 'A'};
	uint8_t raw[SMS_DAT_RECORD];
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), star, sizeof(star), &m, &parts));
	assert(!strcmp(m.number, "1#*a0"));
	const uint8_t hidden[] = {0, 0, 0x80, 0, 0, 0x62, 0x21, 0x61, 0, 0, 0, 0, 1, 'A'};
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), hidden, sizeof(hidden), &m, &parts));
	assert(!m.number[0] && !strcmp(m.text, "A"));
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
	accepted();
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
