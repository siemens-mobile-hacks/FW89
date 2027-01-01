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
	raw[19] = 140; /* a header longer than the text: all of it shows */
	assert(!sms_dat_decode(raw, &out, &parts) && !parts.total && strlen(out.text) >= 8);
	raw[19] = 5;
	raw[24] = 0; /* TS 23.040 9.2.3.24.1: part 0, the element is ignored */
	assert(!sms_dat_decode(raw, &out, &parts) && !parts.total && !strcmp(out.text, "B"));
	raw[5] = 3;
	assert(sms_dat_decode(raw, &out, &parts) < 0);

	/* Seven sender septets and a trailing CR in the spare seven bits. */
	const uint8_t padded[] = {0x11, 0x11, 1, 1, 0x81, 4, 14, 0xd0,
		0xc3, 0xb0, 0x5c, 0x9e, 0x2e, 0xcb, 0x1b, 0, 8,
		0x32, 0x11, 0x41, 0x22, 0x31, 0x02, 0, 2, 0, 'X'};
	memset(raw, 0xff, sizeof(raw));
	memcpy(raw, padded, sizeof(padded));
	assert(!sms_dat_decode(raw, &out, &parts));
	assert(!strcmp(out.number, "Carrier") && !strcmp(out.text, "X"));
	raw[6] = 13; /* Only the useful semi-octets are counted. */
	assert(!sms_dat_decode(raw, &out, &parts));
	assert(!strcmp(out.number, "Carrier") && !strcmp(out.text, "X"));
	raw[6] = 14;
	raw[14] = 0xb1; /* The eighth septet is an actual sender character. */
	assert(!sms_dat_decode(raw, &out, &parts));
	assert(!strcmp(out.number, "CarrierX") && !strcmp(out.text, "X"));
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

/* Stored as far as they can be read (EL71 A0DA5566, A0E3580A, A0E358B0). */
static void irregular(void) {
	struct telephony_sms m;
	struct sms_parts parts;
	uint8_t raw[SMS_DAT_RECORD], long_text[150];
	const uint8_t sca[] = {0x91, 0x21};

	/* Octets after the text, and more of it than a message can have. */
	assert(!deliver(0, 0, 1, "A\x55\xaa", 3, false, &m, &parts) && !strcmp(m.text, "A"));
	memset(long_text, 'z', sizeof(long_text));
	uint8_t pdu[240] = {0, 4, 0x81, 1, 0, 0, 4, 0x62, 0x21, 0x61, 0, 0, 0, 0, 150};
	memcpy(pdu + 15, long_text, sizeof(long_text));
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), pdu, 165, &m, &parts));
	assert(strlen(m.text) == 140 && !strcmp(m.number, "1000"));
	pdu[14] = 140;
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), pdu, sizeof(pdu), &m, &parts));
	assert(strlen(m.text) == 140 && !sms_dat_decode(raw, &m, &parts) && strlen(m.text) == 140);
	/* UCS-2 with half a character. */
	assert(!deliver(0, 8, 3, "\4\x16\4", 3, false, &m, &parts) && !strcmp(m.text, "Ж"));
	assert(!deliver(0, 8, 1, "\4", 1, false, &m, &parts) && !m.text[0]);
	/* The sender's number ends at a filler, or after 20 digits. */
	const uint8_t filler[] = {0, 6, 0x81, 0x21, 0xf3, 0x65, 0, 0, 0x62, 0x21, 0x61, 0, 0, 0, 0, 1, 'A'};
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), filler, sizeof(filler), &m, &parts));
	assert(!strcmp(m.number, "123") && !strcmp(m.text, "A"));
	const uint8_t digits[] = {0, 22, 0x91, 0x21, 0x43, 0x65, 0x87, 0x09, 0x21, 0x43, 0x65, 0x87, 0x09,
	        0x21, 0, 0, 0x62, 0x21, 0x61, 0, 0, 0, 0, 1, 'A'};
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), digits, sizeof(digits), &m, &parts));
	assert(!strcmp(m.number, "+12345678901234567890") && !strcmp(m.text, "A"));
	/* The header: one longer than the text, an element that overruns it, one of a wrong length. */
	const uint8_t over[] = {9, 0, 3, 'a', 'b'};
	assert(!deliver(0, 4, 5, over, 5, true, &m, &parts) && !strcmp(m.text, "...ab") && !parts.total);
	const uint8_t element[] = {7, 0, 3, 1, 2, 1, 5, 9, 'x'};
	assert(!deliver(0, 4, 9, element, 9, true, &m, &parts) && !strcmp(m.text, "x"));
	assert(parts.total == 2 && parts.part == 1);
	const uint8_t size[] = {4, 0, 2, 2, 1, 'x'};
	assert(!deliver(0, 4, 6, size, 6, true, &m, &parts) && !strcmp(m.text, "x") && !parts.total);
	/* Seven-bit text, all of it taken by the header. */
	assert(!deliver(0, 0, 1, "\0", 1, true, &m, &parts) && !m.text[0]);

	/* Delivery reports: reserved bits, a text of another alphabet, one that is cut off. */
	uint8_t report[] = {2, 7, 4, 0x91, 0x01, 0x10, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	        0x62, 0x21, 0x61, 0, 0, 0, 0, 0, 0xfc, 0x11, 9, 'x'};
	assert(!sms_dat_deliver(raw, sca, sizeof(sca), report, sizeof(report), &m, &parts));
	assert(m.state == TELEPHONY_SMS_DELIVERED && !strcmp(m.number, "+1001"));
	assert(!sms_dat_decode(raw, &m, &parts) && m.state == TELEPHONY_SMS_DELIVERED);
	assert(sms_dat_deliver(raw, sca, sizeof(sca), report, 20, &m, &parts) == -EINVAL);
}

/* A DELIVER that ends before its text does: what is there is the text, now and out of SMS.dat. */
static void cut_off(void) {
	static const struct {
		uint8_t dcs, udl, n;
		bool udhi;
		uint8_t data[12];
		const char *text;
		unsigned total;
	} cases[] = {
	        {8, 5, 4, false, {0xd8, 0x3d, 0xde, 0x00}, "😀", 0},
	        {8, 8, 3, false, {4, 0x16, 4}, "Ж", 0},
	        {8, 8, 1, false, {4}, "", 0},
	        {8, 140, 0, false, {0}, "", 0},
	        {4, 9, 2, false, {'a', 'b'}, "ab", 0},
	        {0, 160, 1, false, {'A'}, "A", 0},
	        /* "hellohello": eight characters and then nine fit into what is there. */
	        {0, 10, 7, false, {0xe8, 0x32, 0x9b, 0xfd, 0x46, 0x97, 0xd9}, "hellohel", 0},
	        {0, 10, 8, false, {0xe8, 0x32, 0x9b, 0xfd, 0x46, 0x97, 0xd9, 0x6c}, "hellohell", 0},
	        /* A part's text. */
	        {8, 140, 10, true, {5, 0, 3, 7, 2, 1, 4, 0x16, 4, 0x17}, "ЖЗ", 2},
	        {8, 140, 9, true, {5, 0, 3, 7, 2, 1, 4, 0x16, 4}, "Ж", 2},
	        {4, 140, 6, true, {5, 0, 3, 7, 2, 1}, "", 2},
	        {0, 160, 8, true, {5, 0, 3, 7, 2, 1, 0x84, 0}, "B@", 2},
	        /* The header itself: with the padding, part 255 of 255. */
	        {8, 140, 5, true, {5, 0, 3, 7, 2}, "", 0},
	        {8, 140, 4, true, {5, 0, 3, 7}, "", 0},
	        {0, 160, 4, true, {5, 0, 3, 7}, "", 0},
	        {4, 140, 5, true, {6, 8, 4, 1, 7}, "", 0},
	        {4, 140, 1, true, {5}, "", 0},
	        {4, 140, 0, true, {0}, "", 0},
	};
	const uint8_t sca[] = {0x91, 0x21};

	for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		uint8_t raw[SMS_DAT_RECORD];
		const uint8_t head[] = {cases[i].udhi ? 0x40 : 0, 4, 0x81, 1, 0, 0, cases[i].dcs,
		        0x62, 0x21, 0x61, 0, 0, 0, 0, cases[i].udl};
		size_t n = sizeof(head) + cases[i].n;
		uint8_t *pdu = malloc(n); /* nothing may look past it */
		struct telephony_sms m;
		struct sms_parts parts;

		memcpy(pdu, head, sizeof(head));
		memcpy(pdu + sizeof(head), cases[i].data, cases[i].n);
		assert(!sms_dat_deliver(raw, sca, sizeof(sca), pdu, n, &m, &parts));
		assert(!memcmp(raw + 6, pdu, 14) && !memcmp(raw + 21, pdu + 15, cases[i].n));
		for (unsigned again = 0; again < 2; again++) {
			assert(!strcmp(m.text, cases[i].text) && parts.total == cases[i].total);
			assert(!strcmp(m.number, "1000") && m.unread);
			assert(!sms_dat_decode(raw, &m, &parts));
		}
		/* A mandatory element that isn't there is still a refusal. */
		assert(sms_dat_deliver(raw, sca, sizeof(sca), pdu, 14, &m, &parts) == -EINVAL);
		free(pdu);
	}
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
	irregular();
	cut_off();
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
	uint8_t incoming[SMS_DAT_RECORD];
	assert(!sms_dat_encode(incoming, &m));
	assert(sms_book_receive(&m, incoming, NULL) == 5);
	memcpy(original.slots[5], incoming, sizeof(incoming));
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
	assert(sms_book_receive(&m, incoming, NULL) == -ESTALE);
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
