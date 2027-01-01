/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <siegsm/l23/osmo_l23_sms.h>
#include <siegsm/l23/osmo_l23_waiting.h>
#include <siegsm/l23/osmo_l23_sim.h>
#include <siegsm/sms.h>
#include <telephony/sms.h>
#include "sms_internal.h"
#include "sms_book.h"
#include "status.h"

static l23_sms_receive_fn receive;
static l23_sms_result_fn result;
static unsigned submitted, room_notices, held_notices, lost_notices;
static bool tx, radio;
static struct siegsm_sms_data last;

static uint8_t sim_slot[SMS_DAT_RECORD], card_slots[5][SMS_DAT_RECORD];
static unsigned card_count;
static uint8_t copied[2][SMS_DAT_RECORD] = {{0x11, 0x11}, {0x11, 0x11}};
static unsigned copied_count;
int osmo_l23_sim_sms_append(uint8_t *data, unsigned count, uint32_t *ticket) {
	assert(count && count <= 2);
	copied_count = count;
	for (unsigned i = 0; i < count; i++)
		memcpy(copied[i] + 2, data + i * L23_SIM_SMS_SIZE, L23_SIM_SMS_SIZE);
	free(data);
	*ticket = 42;
	return 0;
}
int osmo_l23_sim_sms_result(uint32_t ticket) {
	return ticket == 42 ? 4 : -ECANCELED;
}
int osmo_l23_sim_sms_start(unsigned record, uint32_t *ticket) {
	*ticket = record;
	return 0;
}

int osmo_l23_sim_sms_poll(uint32_t ticket, uint8_t record[L23_SIM_SMS_SIZE], unsigned *count) {
	if (count) {
		assert(ticket && ticket <= 5);
		*count = card_count;
		memcpy(record, card_slots[ticket - 1] + 2, L23_SIM_SMS_SIZE);
		return 0;
	}
	if (ticket != 20)
		return -EAGAIN;
	memcpy(record, sim_slot + 2, L23_SIM_SMS_SIZE);
	return 0;
}

static void card(void) {
	uint32_t ticket;
	struct telephony_sms out, msg = {.state = TELEPHONY_SMS_INBOX, .unread = true,
	        .number = "+1000", .text = "Привет", .time = 1234};
	assert(!telephony_sms_sim_start(20, &ticket));
	assert(telephony_sms_sim_poll(1, &out) == -EAGAIN);
	assert(telephony_sms_sim_poll(ticket, &out) == -ENOENT);
	assert(!sms_dat_encode(sim_slot, &msg));
	assert(!telephony_sms_sim_poll(ticket, &out) && out.unread && !out.id);
	assert(!strcmp(out.number, msg.number) && !strcmp(out.text, msg.text));
	assert(sim_slot[2] == 3);
	sim_slot[3] = 250;
	assert(telephony_sms_sim_poll(ticket, &out) == -ENOTSUP);
}

static int next_card(struct telephony_sms_reader **r, struct telephony_sms *m) {
	for (unsigned i = 0; i < 8; i++) {
		int rc = telephony_sms_sim_next(r, m);
		if (rc != -EAGAIN)
			return rc;
	}
	abort();
}

static void card_parts(void) {
	struct telephony_sms msg;
	struct telephony_sms_reader *r = NULL;
	struct sms_parts parts;
	uint8_t sca[] = {0x91, 0x21};
	uint8_t pdu[] = {0x40, 4, 0x81, 1, 0, 0, 8, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                 8, 5, 0, 3, 7, 2, 2, 0, 'B'};
	card_count = 5;
	assert(!sms_dat_deliver(card_slots[0], sca, sizeof(sca), pdu, sizeof(pdu), &msg, &parts));
	pdu[20] = 1;
	pdu[22] = 'A';
	assert(!sms_dat_deliver(card_slots[3], sca, sizeof(sca), pdu, sizeof(pdu), &msg, &parts));
	card_slots[3][2] = 1;
	assert(next_card(&r, &msg) == 4 && !strcmp(msg.text, "AB") && msg.unread && !msg.id);
	assert(next_card(&r, &msg) == -ENOENT && card_slots[3][2] == 1);
	telephony_sms_sim_close(r);
	r = NULL;
	memcpy(card_slots[4], card_slots[0], SMS_DAT_RECORD);
	assert(next_card(&r, &msg) == 1 && !strcmp(msg.text, "B"));
	assert(next_card(&r, &msg) == 4 && !strcmp(msg.text, "A") && !msg.unread);
	assert(next_card(&r, &msg) == 5 && !strcmp(msg.text, "B"));
	assert(next_card(&r, &msg) == -ENOENT);
	telephony_sms_sim_close(r);
	r = NULL;
	card_slots[4][2] = 0;
	card_slots[0][5] ^= 1; /* different service centre */
	assert(next_card(&r, &msg) == 1 && !strcmp(msg.text, "B"));
	assert(next_card(&r, &msg) == 4 && !strcmp(msg.text, "A"));
	telephony_sms_sim_close(r);
	r = NULL;
	assert(telephony_sms_sim_next(&r, &msg) == -EAGAIN);
	assert(telephony_sms_sim_next(&r, &msg) == -EAGAIN);
	card_count--;
	assert(next_card(&r, &msg) == -EIO && next_card(&r, &msg) == -EIO);
	telephony_sms_sim_close(r);
}

static int deliver_text(const char *text, unsigned stamp) {
	struct telephony_sms msg = {.state = TELEPHONY_SMS_INBOX, .time = stamp, .number = "1000"};
	uint8_t slot[SMS_DAT_RECORD];
	strcpy(msg.text, text);
	assert(!sms_dat_encode(slot, &msg));
	unsigned bytes = slot[11] ? slot[19] : (slot[19] * 7u + 7) / 8;
	return receive(slot + 4, 1, slot + 5, 15 + bytes);
}

static unsigned notifications, announced;

static void multipart(void) {
	struct telephony_sms msg;
	uint8_t sca[] = {0x91, 0x21};
	uint8_t pdu[] = {0x40, 4, 0x81, 1, 0, 0, 8, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                 8, 5, 0, 3, 7, 2, 2, 0, 'B'};
	for (size_t n = 0; n < 15; n++)
		assert(receive(sca, sizeof(sca), pdu, n) == -EINVAL);
	/* Cut off in the text, and in its header: that is no part of anything, and is told at once. */
	telephony_sms_publish((struct bus *)&msg);
	for (size_t n = 15; n < sizeof(pdu); n++) {
		announced = 0;
		assert(!receive(sca, sizeof(sca), pdu, n));
		telephony_sms_publish((struct bus *)&msg);
		assert(announced == (n < 21));
		assert(!telephony_sms_get(0, &msg) && !msg.text[0] && msg.unread);
		assert(!telephony_sms_delete(msg.id) && telephony_sms_get(0, &msg) == -ENOENT);
	}
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu)));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "B"));
	uint32_t ticket;
	assert(telephony_sms_sim_copy(msg.id, &ticket) == -ENOTSUP);
	pdu[20] = 1;
	pdu[22] = 'A';
	sca[1]++;
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu)));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "A"));
	uint32_t other = msg.id;
	sca[1]--;
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu)));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "AB") && msg.unread);
	assert(!telephony_sms_sim_copy(msg.id, &ticket) && copied_count == 2);
	for (unsigned i = 0; i < copied_count; i++) {
		struct sms_parts meta;
		struct telephony_sms part;
		assert(!sms_dat_decode(copied[i], &part, &meta));
		assert(meta.part == i + 1 && meta.total == 2 && !strcmp(part.text, i ? "B" : "A"));
	}
	assert(!telephony_sms_read(msg.id));
	assert(!telephony_sms_get(0, &msg) && !msg.unread);
	assert(!telephony_sms_delete(msg.id));
	assert(!telephony_sms_get(0, &msg) && msg.id == other);
	assert(!telephony_sms_delete(other));
	assert(telephony_sms_get(0, &msg) == -ENOENT);
}
/* Emoji cut at the end of a part, in both orders of arrival, and one part without text. */
static void split_pair(void) {
	struct telephony_sms msg;
	const uint8_t sca[] = {0x91, 0x21};
	uint8_t pdu[2][25] = {
	        {0x40, 4, 0x81, 1, 0, 0, 8, 0x62, 0x21, 0x61, 0, 0, 0, 0, 10, 5, 0, 3, 9, 2, 1,
	         0, 'A', 0xd8, 0x3d},
	        {0x40, 4, 0x81, 1, 0, 0, 8, 0x62, 0x21, 0x61, 0, 0, 0, 0, 10, 5, 0, 3, 9, 2, 2,
	         0xde, 0x00, 0, 'B'}};
	for (unsigned order = 0; order < 2; order++) {
		assert(!receive(sca, sizeof(sca), pdu[order], 25));
		assert(!receive(sca, sizeof(sca), pdu[!order], 25));
		assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "A😀B"));
		assert(telephony_sms_get(1, &msg) == -ENOENT);
		assert(!telephony_sms_get(0, &msg) && !telephony_sms_delete(msg.id));
	}
	pdu[1][14] = 6;
	assert(!receive(sca, sizeof(sca), pdu[0], 25));
	assert(!receive(sca, sizeof(sca), pdu[1], 21));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "A\xef\xbf\xbd"));
	assert(!telephony_sms_delete(msg.id) && telephony_sms_get(0, &msg) == -ENOENT);
	/* The type 0 message is acknowledged and leaves nothing. */
	pdu[0][5] = 0x40;
	assert(!receive(sca, sizeof(sca), pdu[0], 25));
	assert(telephony_sms_get(0, &msg) == -ENOENT);
}

/* SMS.dat replaced or removed behind the service: the next message still arrives, and the one
 * being sent keeps its id for the result. */
static void outside(void) {
	uint32_t id;
	struct telephony_sms m;
	assert(!deliver_text("old", 1));
	tx = radio = true;
	assert(!telephony_sms_submit("+1001", "going", 1, &id));
	FILE *f = fopen(SMS_DAT_PATH, "r+b");
	assert(f);
	uint8_t slot[SMS_DAT_RECORD];
	struct telephony_sms copied_in = {.number = "77", .text = "copied in", .time = 5};
	assert(!sms_dat_encode(slot, &copied_in));
	assert(!fseek(f, 2 + 50 * SMS_DAT_RECORD, SEEK_SET) && fwrite(slot, sizeof(slot), 1, f) == 1);
	assert(!fclose(f));
	assert(!deliver_text("new", 2));
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "new"));
	bool in = false, old = false;
	for (unsigned i = 1; i < 4; i++) {
		assert(!telephony_sms_get(i, &m));
		in |= !strcmp(m.text, "copied in");
		old |= !strcmp(m.text, "old");
	}
	assert(in && old && telephony_sms_get(4, &m) == -ENOENT);
	result(id, 0);
	unsigned sent = 0;
	for (unsigned i = 0; i < 4; i++)
		sent += !telephony_sms_get(i, &m) && m.id == id && m.state == TELEPHONY_SMS_SENT;
	assert(sent == 1);
	assert(!unlink(SMS_DAT_PATH));
	assert(!deliver_text("alone", 3));
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "alone"));
	assert(telephony_sms_get(1, &m) == -ENOENT && !telephony_sms_delete(m.id));
	telephony_sms_publish((struct bus *)&m); /* the open lists read it again */
	assert(held_notices == 1);
	held_notices = 0;
}

static void packed_sender(void) {
	struct telephony_sms msg;
	struct siegsm_sms_data sender;
	assert(!siegsm_sms_encode("BANK", &sender));
	uint8_t sca[] = {0x91, 0x21};
	uint8_t pdu[] = {0x40, 7, 0xd0, 0, 0, 0, 0, 0, 0, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                 8, 5, 0, 3, 7, 2, 2, 'B' << 1, 0};
	memcpy(pdu + 3, sender.data, 4);
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu) - 1));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.number, "BANK") && !strcmp(msg.text, "B"));
	pdu[22] = 1;
	pdu[23] = 'A' << 1;
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu) - 1));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "AB"));
	assert(!telephony_sms_delete(msg.id));

	/* An alphanumeric sender consisting of four digits is still a distinct
	 * address from those digits sent with a national phone number TON. */
	assert(!siegsm_sms_encode("1000", &sender));
	memcpy(pdu + 3, sender.data, 4);
	memcpy(pdu + 16, (uint8_t[]){9, 6, 8, 4, 0, 7, 2, 1, 'X'}, 9);
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu)));
	uint8_t numeric[] = {0x40, 4, 0xa1, 1, 0, 0, 0, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                     9, 6, 8, 4, 0, 7, 2, 2, 'Z'};
	assert(!receive(sca, sizeof(sca), numeric, sizeof(numeric)));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "Z"));
	uint32_t other = msg.id;
	assert(telephony_sms_named(other) == 0);
	pdu[23] = 2;
	pdu[24] = 'Y';
	assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu)));
	assert(!telephony_sms_get(0, &msg) && !strcmp(msg.text, "XY") && !strcmp(msg.number, "1000"));
	assert(telephony_sms_named(msg.id) == 1);
	assert(!telephony_sms_delete(msg.id));
	assert(telephony_sms_named(msg.id) == -ENOENT);
	assert(!telephony_sms_delete(other));
}
static uint32_t announced_id;
static time_t now_s = 1000;
int __wrap_clock_gettime(clockid_t clock, struct timespec *t);
int __wrap_clock_gettime(clockid_t clock, struct timespec *t) {
	assert(clock == CLOCK_MONOTONIC);
	*t = (struct timespec){.tv_sec = now_s};
	return 0;
}
static l23_waiting_fn waiting_read;
static uint8_t kept[L23_WAITING_KINDS];

void osmo_l23_waiting_callback(l23_waiting_fn fn) { waiting_read = fn; }
void osmo_l23_waiting_keep(const uint8_t count[L23_WAITING_KINDS]) {
	memcpy(kept, count, sizeof(kept));
}

bool telephony_transmit_on(void) { return tx; }
void telephony_diag_event(int kind, const char *fmt, ...) {
	(void)kind;
	(void)fmt;
}
bool telephony_radio_on(void) { return radio; }

int telephony_status(struct telephony_status *s) {
	s->registration = TELEPHONY_REGISTERED;
	return 0;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	assert(b && topic == BUS_TOPIC_TELEPHONY);
	if (type == TELEPHONY_EVT_SMS_LOST) {
		assert(!data && !len);
		lost_notices++;
		return 0;
	}
	assert(type == TELEPHONY_EVT_SMS && data && len == 4);
	notifications++;
	held_notices += !*(const uint32_t *)data;
	if (*(const uint32_t *)data) {
		announced++;
		announced_id = *(const uint32_t *)data;
	}
	return 0;
}

void osmo_l23_sms_callbacks(l23_sms_receive_fn rx, l23_sms_result_fn done,
        l23_sms_allowed_fn allowed) {
	(void)allowed;
	receive = rx;
	result = done;
}

void telephony_status_wake(void) {}

int osmo_l23_sms_memory_available(void) {
	room_notices++;
	return 0;
}

static int fdn;
int osmo_l23_fdn_check(const char *number) {
	assert(number);
	return fdn;
}

/* The references: the card's, or the settings'. */
static int card_reference = -1, own_reference = -1;
int osmo_l23_sms_last_reference(void) { return card_reference; }
uint8_t osmo_l23_sms_validity(void) { return 0xad; }
int telephony_sms_reference(void) { return own_reference; }
int telephony_sms_reference_keep(uint8_t last) {
	own_reference = last;
	return 0;
}

int osmo_l23_sms_send(uint32_t id, const char *number, const struct siegsm_sms_data *data) {
	assert(id && !strcmp(number, "+1001"));
	submitted++;
	last = *data;
	return 0;
}

/* Create a v1 file as left by a cut between unlink and rename. */
static void legacy(void) {
	struct v1 {
		uint32_t version;
		struct telephony_sms msg;
		uint32_t checksum;
	} rec = {.version = 1, .msg = {.id = 17, .unread = true, .number = "1000", .text = "old"}};
	const unsigned char *bytes = (const unsigned char *)&rec;
	uint32_t sum = 2166136261u;
	for (size_t i = 0; i < offsetof(struct v1, checksum); i++)
		sum = (sum ^ bytes[i]) * 16777619u;
	rec.checksum = sum;
	assert(!mkdir(SMS_DIR, 0700));
	FILE *f = fopen(SMS_DIR "/01.msg", "wb");
	assert(f && fputs("broken", f) >= 0 && !fclose(f));
	f = fopen(SMS_DIR "/00.msg.tmp", "wb");
	assert(f && fwrite(&rec, sizeof(rec), 1, f) == 1 && !fclose(f));
}

static void first(void) {
	telephony_sms_start();
	uint32_t id;
	assert(telephony_sms_send("++", "test", &id) == -EINVAL);
	assert(telephony_sms_send("+1001", "test", &id) == -EPERM);
	tx = true;
	assert(telephony_sms_send("+1001", "test", &id) == -ENETDOWN);
	radio = true;
	/* Refused by the SIM's list: nothing is stored, the text stays with the app. */
	struct telephony_sms none;
	int stored = 0;
	while (telephony_sms_get(stored, &none) == 0)
		stored++;
	fdn = -EACCES;
	assert(telephony_sms_send("+1001", "test", &id) == -EACCES);
	assert(submitted == 0 && telephony_sms_get(stored, &none) == -ENOENT);
	fdn = 0;
	assert(telephony_sms_send("+1001", "test", &id) == 0);
	assert(telephony_sms_send("+1001", "test", &id) == -EBUSY);
	assert(telephony_sms_delete(id) == -EBUSY);
	uint32_t ticket;
	assert(telephony_sms_sim_copy(id, &ticket) == -EBUSY);
	assert(telephony_sms_sim_copy(17, &ticket) == -ENOTSUP);
	result(id, 0);
	assert(!telephony_sms_sim_copy(id, &ticket) && telephony_sms_sim_result(ticket) == 4);
	struct telephony_sms copy;
	struct sms_parts meta;
	assert(copied_count == 1 && !sms_dat_decode(copied[0], &copy, &meta));
	assert(copy.state == TELEPHONY_SMS_SENT && !strcmp(copy.text, "test"));
	struct siegsm_sms_data payload;
	assert(siegsm_sms_encode("Привет", &payload) == 0);
	assert(deliver_text("Привет", 1234) == 0);
	struct telephony_sms msg;
	assert(telephony_sms_get(0, &msg) == 0 && msg.unread && msg.state == TELEPHONY_SMS_INBOX);
	assert(telephony_sms_read(msg.id) == 0);
	assert(telephony_sms_send("+1001", "test", &id) == 0);
	result(id, 22);
	char long_text[162];
	memset(long_text, 'z', 161);
	long_text[161] = 0;
	assert(!telephony_sms_submit("+1001", long_text, 2, &id));
	result(id, 0);
	assert(last.data[6] == 2); /* reboot before the second ACK */
	telephony_sms_publish((struct bus *)&id);
	assert(notifications == 4);
	const uint8_t sca[] = {0x91, 0x21};
	const uint8_t report[] = {2, 255, 4, 0x91, 0x01, 0x10,
	        0x62, 0x21, 0x61, 0x21, 0x30, 0x40, 0,
	        0x62, 0x21, 0x61, 0x21, 0x30, 0x50, 0, 0,
	        7, 0, 4, 2, 0xab, 0xcd}; /* TP-PI, PID, DCS, UDL, two bytes */
	assert(receive(sca, sizeof(sca), report, 20) == -EINVAL);
	assert(!receive(sca, sizeof(sca), report, sizeof(report)));
	assert(rename(SMS_DAT_PATH, SMS_DAT_PATH ".tmp") == 0);
}

static void outgoing_parts(void) {
	uint32_t id;
	struct telephony_sms m;
	char text[241];
	memset(text, 'a', 238);
	strcpy(text + 238, "Ж");
	tx = radio = true;
	assert(telephony_sms_parts(text) == 4);
	assert(telephony_sms_send("+1001", text, &id) == -E2BIG);
	assert(telephony_sms_submit("+1001", text, 3, &id) == -E2BIG);
	assert(!telephony_sms_submit("+1001", text, 4, &id));
	assert(!telephony_sms_get(0, &m) && m.id == id && !strcmp(text, m.text));
	assert(telephony_sms_get(1, &m) == -ENOENT);
	for (unsigned i = 1; i <= 4; i++) {
		assert(!last.request_report);
		assert(last.udhi && last.dcs == 8 && last.data[5] == 4 && last.data[6] == i);
		assert(!telephony_sms_get(0, &m) && m.state == TELEPHONY_SMS_SENDING);
		assert(telephony_sms_delete(id) == -EBUSY);
		result(id, 0);
	}
	assert(!telephony_sms_get(0, &m) && m.state == TELEPHONY_SMS_SENT && !strcmp(text, m.text));
	assert(!telephony_sms_delete(id));
	memset(text, '^', 240);
	text[240] = 0;
	assert(!telephony_sms_submit("+1001", text, 4, &id));
	assert(last.udhi && !last.dcs && last.data[6] == 1);
	result(id, 0);
	assert(last.data[6] == 2);
	unsigned before = submitted;
	result(id, 22);
	assert(submitted == before);
	assert(!telephony_sms_get(0, &m) && m.state == TELEPHONY_SMS_FAILED && m.error == 22);
	assert(!strcmp(text, m.text) && !telephony_sms_delete(id));
}

/* TP-MR goes on from the card's, else from the settings', over restarts. The stored copy has the
 * validity period that is sent. */
static void references(void) {
	uint32_t id, ticket;
	char text[162];
	memset(text, 'r', 161);
	text[161] = 0;
	tx = radio = true;
	own_reference = 254;
	assert(!telephony_sms_submit("+1001", text, 2, &id));
	assert(last.reference == 255 && last.validity == 0xad && own_reference == 0);
	result(id, 0);
	assert(last.reference == 0);
	result(id, 0);
	assert(!telephony_sms_sim_copy(id, &ticket) && copied_count == 2);
	/* marker, status, SCA (length 1), TP-MTI, TP-MR, the address, TP-PID, TP-DCS, TP-VP */
	assert(copied[0][5] == 0x51 && copied[0][6] == 255 && copied[1][6] == 0);
	assert(copied[0][13] == 0xad && copied[1][13] == 0xad);
	assert(!telephony_sms_delete(id));
	card_reference = 41;
	own_reference = 7;
	assert(!telephony_sms_send("+1001", "x", &id));
	assert(last.reference == 42 && own_reference == 7);
	result(id, 0);
	assert(!telephony_sms_delete(id));
	card_reference = -1;
}

static int short_message(uint8_t pid, uint8_t dcs, uint8_t digit, char letter) {
	uint8_t pdu[] = {0, 4, 0x91, 0x21, (uint8_t)(0x40 | digit), pid, dcs, 0x62, 0x21, 0x61, 0, 0,
	                 0, 0, 1, (uint8_t)letter};
	return receive((const uint8_t[]){0x91, 0x21}, 2, pdu, sizeof(pdu));
}

static int part_message(uint8_t pid, uint8_t ref, uint8_t part, char letter) {
	uint8_t pdu[] = {0x40, 4, 0x91, 0x21, 0x43, pid, 4, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                 7, 5, 0, 3, ref, 2, part, (uint8_t)letter};
	return receive((const uint8_t[]){0x91, 0x21}, 2, pdu, sizeof(pdu));
}

static int part_of(uint8_t dcs, uint8_t ref, uint8_t total, uint8_t part, char letter) {
	uint8_t pdu[] = {0x40, 4, 0x91, 0x21, 0x43, 0, dcs, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                 7, 5, 0, 3, ref, total, part, (uint8_t)letter};
	return receive((const uint8_t[]){0x91, 0x21}, 2, pdu, sizeof(pdu));
}

/* The status thread's turn: what it announces. */
static unsigned turn(void) {
	struct telephony_sms m;
	announced = 0;
	telephony_sms_publish((struct bus *)&m);
	return announced;
}

static unsigned messages(void) {
	struct telephony_sms m;
	unsigned n = 0;
	while (!telephony_sms_get(n, &m))
		n++;
	return n;
}

/* The replace types take the place of the same sender's last one of the same type. */
static void replacing(void) {
	struct telephony_sms m;
	unsigned before = messages();
	assert(!short_message(0x41, 0, 3, 'A') && !telephony_sms_get(0, &m));
	uint32_t old = m.id;
	assert(!telephony_sms_read(old));
	assert(!short_message(0x42, 0, 3, 'B') && !short_message(0x41, 0, 5, 'C'));
	assert(!short_message(0, 0, 3, 'D') && !short_message(0, 0, 3, 'E'));
	assert(messages() == before + 5);
	assert(!short_message(0x41, 0, 3, 'F') && messages() == before + 5);
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "F") && m.unread && m.id != old);
	assert(telephony_sms_read(old) == -ENOENT);

	/* A long one replaces it whole, whatever the order of its parts, and is replaced whole. */
	assert(!part_message(0x41, 9, 2, 'Y') && !part_message(0x41, 9, 1, 'X'));
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "XY") && messages() == before + 5);
	assert(!part_message(0x41, 9, 2, 'Z')); /* the same part again */
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "XZ") && messages() == before + 5);
	assert(!part_message(0x41, 10, 1, 'P') && messages() == before + 5);
	assert(!part_message(0x41, 10, 2, 'Q') && messages() == before + 5);
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "PQ"));
	assert(!short_message(0x41, 0, 3, 'G') && messages() == before + 5);
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "G"));
	for (unsigned i = 0; i < 5; i++)
		assert(!telephony_sms_get(0, &m) && !telephony_sms_delete(m.id));
	assert(messages() == before);
}

/* One notice for a whole message; what stays incomplete is told once, also after a restart. */
static void late_parts(unsigned run) {
	struct telephony_sms m;
	telephony_sms_start();
	if (run == 0) {
		assert(!turn());
		assert(!part_of(4, 1, 3, 2, 'B') && !turn());
		now_s += 50;
		assert(!part_of(4, 1, 3, 1, 'A') && !turn());
		now_s += 50;
		assert(!turn());
		assert(!part_of(4, 1, 3, 3, 'C') && turn() == 1);
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "ABC") && m.id == announced_id);
		now_s += 100;
		assert(!turn() && !telephony_sms_delete(m.id) && turn() == 1 && !messages());

		/* Told once after a minute, and not again for another part. The rest makes a new message. */
		assert(!part_of(4, 2, 4, 1, 'A') && !part_of(4, 2, 4, 3, 'C') && !turn());
		now_s += 59;
		assert(!turn() && messages() == 2);
		now_s += 1;
		assert(turn() == 1 && !turn());
		assert(!telephony_sms_get(1, &m) && m.id == announced_id && m.unread && !strcmp(m.text, "C"));
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "A"));
		assert(!part_of(4, 2, 4, 2, 'B'));
		now_s += 100;
		assert(!turn() && messages() == 3);
		assert(!part_of(4, 2, 4, 4, 'D') && turn() == 1 && messages() == 1);
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "ABCD") && !telephony_sms_delete(m.id));
		turn();

		/* A message in between is told at once; one that was read before its minute isn't told. */
		assert(!part_of(4, 3, 2, 1, 'A') && !turn());
		assert(!short_message(0, 0, 3, 'S') && turn() == 1);
		assert(!telephony_sms_get(1, &m) && !strcmp(m.text, "A") && !telephony_sms_read(m.id));
		turn();
		now_s += 100;
		assert(!turn());
		/* The same reference again belongs to another message. */
		assert(!part_of(4, 3, 2, 1, 'X') && !turn());
		now_s += 60;
		assert(turn() == 1);
		while (!telephony_sms_get(0, &m))
			assert(!telephony_sms_delete(m.id));
		turn();
		assert(!part_of(4, 5, 2, 1, 'A') && !part_of(4, 6, 2, 1, 'P') && !turn());
	} else if (run == 1) {
		/* The phone went off before their minute was over. */
		assert(!turn() && messages() == 2);
		assert(!part_of(4, 6, 2, 2, 'Q') && turn() == 1);
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "PQ") && m.id == announced_id);
		now_s += 60;
		assert(turn() == 1 && !turn());
	} else {
		now_s += 100;
		assert(!turn() && messages() == 2);
		now_s += 100;
		assert(!turn());
		assert(!part_of(4, 5, 2, 2, 'B') && turn() == 1 && messages() == 2);
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "AB"));
		while (!telephony_sms_get(0, &m))
			assert(!telephony_sms_delete(m.id));
		assert(!unlink(SMS_DAT_PATH) && !rmdir(SMS_FOLDER) && !rmdir(SMS_SYSTEM));
		assert(!rmdir(SMS_DIR));
	}
}

/* A full part: 67 times the same letter, in UCS-2. */
static int letters_part(uint8_t ref, uint8_t total, uint8_t part, uint16_t letter) {
	uint8_t pdu[14 + 1 + 6 + 134] = {0x40, 4, 0x91, 0x21, 0x43, 0, 8, 0x62, 0x21, 0x61, 0, 0, 0, 0,
	                                 140, 5, 0, 3, ref, total, part};
	for (unsigned i = 21; i < sizeof(pdu); i += 2) {
		pdu[i] = letter >> 8;
		pdu[i + 1] = (uint8_t)letter;
	}
	return receive((const uint8_t[]){0x91, 0x21}, 2, pdu, sizeof(pdu));
}

/* The list has the parts of a message too long to join in reading order, from row on. */
static void in_order(unsigned row, unsigned parts, uint16_t letter) {
	struct telephony_sms m;
	for (unsigned i = 1; i <= parts; i++) {
		const unsigned c = letter + i;
		const char utf8[] = {(char)(0xe0 | c >> 12), (char)(0x80 | (c >> 6 & 63)), (char)(0x80 | (c & 63)), 0};
		assert(!telephony_sms_get(row + i - 1, &m) && !strncmp(m.text, utf8, 3));
	}
}

static void long_messages(unsigned run) {
	static const uint8_t order[] = {3, 1, 2, 10, 4, 5, 9, 6, 8, 7, 11};
	struct telephony_sms m;
	char text[TELEPHONY_SMS_TEXT];
	telephony_sms_start();
	if (run == 0) {
		/* Ten parts of Cyrillic are one message. A list gets its beginning, a reader all of it. */
		for (unsigned i = 0; i < 10; i++)
			assert(messages() == i && !letters_part(1, 10, order[i], 0x42f + order[i]));
		assert(messages() == 1 && !telephony_sms_get(0, &m));
		assert(strlen(m.text) == 480 && !strncmp(m.text, "аа", 4) && !strcmp(m.text + 478, "г"));
		assert(!telephony_sms_text(m.id, text, sizeof(text)) && strlen(text) == 10 * 67 * 2);
		assert(!strncmp(text, m.text, 480) && !strcmp(text + strlen(text) - 4, "йй"));
		assert(telephony_sms_text(m.id, text, 1340) == -ENOSPC);
		assert(!telephony_sms_text(m.id, text, 1341) && telephony_sms_text(m.id + 1, text, 9) == -ENOENT);
		assert(!telephony_sms_read(m.id) && !telephony_sms_get(0, &m) && !m.unread);
		assert(!telephony_sms_delete(m.id) && !messages());
		assert(!deliver_text("short", 1) && !telephony_sms_get(0, &m));
		assert(!telephony_sms_text(m.id, text, sizeof(text)) && !strcmp(text, "short"));
		assert(!telephony_sms_delete(m.id));

		/* Eleven parts of three-byte letters are too long, here twice with the same reference. */
		for (unsigned twice = 0; twice < 2; twice++)
			for (unsigned i = 0; i < 11; i++)
				assert(!letters_part(2, 11, order[i], (twice ? 0x5000 : 0x4e00) + order[i]));
		assert(!deliver_text("after", 2) && messages() == 23);
		assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "after"));
		in_order(1, 11, 0x5000);
		in_order(12, 11, 0x4e00);
	} else {
		/* As the stock's own, which have no place of arrival. */
		for (unsigned i = 0; run == 2 && i < SMS_DAT_SLOTS; i++) {
			char hint[sizeof(SMS_DIR) + 16];
			snprintf(hint, sizeof(hint), SMS_DIR "/%02u.idx", i);
			unlink(hint);
		}
		assert(messages() == 23);
		if (run == 1) {
			in_order(1, 11, 0x5000);
			in_order(12, 11, 0x4e00);
			return;
		}
		unsigned row = 0;
		assert(!telephony_sms_get(row, &m));
		if (!strcmp(m.text, "after"))
			row = 1;
		in_order(row, 11, 0x5000);
		while (!telephony_sms_get(0, &m))
			assert(!telephony_sms_delete(m.id));
		assert(!unlink(SMS_DAT_PATH) && !rmdir(SMS_FOLDER) && !rmdir(SMS_SYSTEM));
		unlink(SMS_DIR "/untold");
		assert(!rmdir(SMS_DIR));
	}
}

/* A long class 0 message is shown whole, or with its gaps after a minute. */
static void late_flash(void) {
	struct telephony_sms m;
	assert(!part_of(0x14, 1, 3, 3, 'C') && !part_of(0x14, 1, 3, 1, 'A'));
	turn();
	assert(telephony_sms_flash(&m) == -ENOENT);
	assert(!part_of(0x14, 1, 3, 2, 'B') && !telephony_sms_flash(&m));
	assert(m.id == 1 && !strcmp(m.text, "ABC") && !strcmp(m.number, "+1234") && !messages());
	assert(!part_of(0x14, 2, 4, 2, 'B') && !part_of(0x14, 2, 4, 4, 'D'));
	turn();
	assert(!telephony_sms_flash(&m) && m.id == 1);
	now_s += 60;
	unsigned told = held_notices;
	turn();
	assert(!telephony_sms_flash(&m) && m.id == 2 && !strcmp(m.text, "…B…D") && held_notices == told + 1);
	/* The next one doesn't wait for the one before it. */
	assert(!part_of(0x14, 3, 2, 1, 'A') && !part_of(0x14, 4, 2, 1, 'P'));
	assert(!telephony_sms_flash(&m) && m.id == 3 && !strcmp(m.text, "A…"));
	assert(!part_of(0x14, 4, 2, 2, 'Q') && !telephony_sms_flash(&m));
	assert(m.id == 4 && !strcmp(m.text, "PQ"));
}

static void in_child(void (*run)(unsigned), unsigned arg) {
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		run(arg);
		_exit(0);
	}
	int status;
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

static void flash_run(unsigned arg) {
	(void)arg;
	telephony_sms_start();
	late_flash();
}

static void beside_the_list(void) {
	struct telephony_sms m;
	uint8_t count[TELEPHONY_SMS_WAITING_KINDS];
	unsigned before = messages(), told = held_notices;
	struct bus *bus = (struct bus *)&m;
	assert(!telephony_sms_waiting(count) && !count[0]);
	/* The SIM's own state at the start: told once, as no new one. */
	for (unsigned i = 0; i < 2; i++) {
		waiting_read((const uint8_t[]){2, 0, 0, 0});
		assert(!telephony_sms_waiting(count) && count[0] == 2);
		telephony_sms_publish(bus);
		assert(held_notices == told + 1);
	}
	held_notices = told;
	assert(!short_message(0, 0xc9, 3, ' ') && messages() == before);
	assert(telephony_sms_waiting(count) == 1 && count[0] == 2 && count[1] == 0xff);
	assert(!memcmp(kept, count, sizeof(count)));
	telephony_sms_publish(bus);
	assert(held_notices == told + 1);
	assert(!short_message(0, 0xd0, 3, 'V') && messages() == before + 1); /* with a text to keep */
	assert(telephony_sms_waiting(count) == 2 && !count[0] && count[1] == 0xff);
	assert(!telephony_sms_get(0, &m) && !telephony_sms_delete(m.id));

	assert(telephony_sms_flash(&m) == -ENOENT);
	assert(!short_message(0, 0x10, 3, 'H') && !telephony_sms_flash(&m));
	assert(m.id == 1 && !strcmp(m.text, "H") && !strcmp(m.number, "+1234"));
	assert(!short_message(0x41, 0xf0, 3, 'I') && !telephony_sms_flash(&m));
	assert(m.id == 2 && !strcmp(m.text, "I") && messages() == before);
	/* The SIM's own texts go the same way, cut at a character. */
	char text[600];
	memset(text, 'x', sizeof(text));
	memcpy(text + 479, "\u0411", 3);
	telephony_sms_card_text(text);
	assert(!telephony_sms_flash(&m) && m.id == 3 && !strcmp(m.number, "SIM") && strlen(m.text) == 479);
	telephony_sms_publish(bus);
	held_notices = told;
}

/* Another program (Files, a PC over USB) changes the file: a slot emptied, one filled. */
static void rewrite(unsigned empty, unsigned fill, const char *text) {
	struct telephony_sms msg = {.state = TELEPHONY_SMS_INBOX, .time = 5, .number = "77"};
	static struct sms_dat dat;
	FILE *f = fopen(SMS_DAT_PATH, "rb+");
	assert(f && fread(&dat, sizeof(dat), 1, f) == 1);
	if (empty < SMS_DAT_SLOTS)
		sms_dat_clear(dat.slots[empty]);
	strcpy(msg.text, text);
	assert(!sms_dat_encode(dat.slots[fill], &msg));
	rewind(f);
	assert(fwrite(&dat, sizeof(dat), 1, f) == 1 && !fclose(f));
}

/* What the user does with a message works on, and the lists are told to read it again. */
static void changed_outside(void) {
	struct telephony_sms m;
	unsigned before = messages(), told = held_notices;
	struct bus *bus = (struct bus *)&m;
	uint32_t id, ticket;

	assert(!before);
	assert(!deliver_text("one", 1) && !deliver_text("two", 2) && !deliver_text("three", 3));
	telephony_sms_publish(bus);
	assert(!telephony_sms_get(0, &m) && !strcmp(m.text, "three") && m.unread);
	rewrite(SMS_DAT_SLOTS, 50, "out");
	assert(!telephony_sms_read(m.id) && messages() == 4);
	telephony_sms_publish(bus);
	assert(held_notices == told + 1);

	assert(!telephony_sms_get(0, &m));
	while (strcmp(m.text, "two"))
		assert(!telephony_sms_delete(m.id) && !telephony_sms_get(0, &m));
	id = m.id;
	rewrite(SMS_DAT_SLOTS, 51, "more");
	assert(!telephony_sms_delete(id));
	for (unsigned i = 0; i < messages(); i++)
		assert(!telephony_sms_get(i, &m) && strcmp(m.text, "two"));

	/* The message itself is gone: nothing else is deleted in its place. */
	assert(!deliver_text("mine", 4) && !telephony_sms_get(0, &m) && !strcmp(m.text, "mine"));
	id = m.id;
	unsigned at = 0;
	static struct sms_dat dat;
	FILE *f = fopen(SMS_DAT_PATH, "rb");
	assert(f && fread(&dat, sizeof(dat), 1, f) == 1 && !fclose(f));
	struct sms_parts parts;
	while (sms_dat_decode(dat.slots[at], &m, &parts) || strcmp(m.text, "mine"))
		at++;
	rewrite(at, at, "other");
	unsigned count = messages();
	assert(telephony_sms_delete(id) == -ENOENT && messages() == count);

	/* The list, a copy to the SIM and a new message. */
	rewrite(SMS_DAT_SLOTS, 53, "listed");
	rewrite(at, 54, "listed too");
	assert(messages() == count + 1);
	assert(!deliver_text("card", 9) && !telephony_sms_get(0, &m) && !strcmp(m.text, "card"));
	id = m.id;
	rewrite(SMS_DAT_SLOTS, 55, "again");
	assert(!telephony_sms_sim_copy(id, &ticket));
	tx = radio = true;
	assert(!telephony_sms_send("+1001", "test", &id));
	rewrite(SMS_DAT_SLOTS, 56, "while it is sent");
	result(id, 0);
	assert(!telephony_sms_get(0, &m));
	bool sent = false;
	for (unsigned i = 0; !telephony_sms_get(i, &m); i++)
		sent |= !strcmp(m.text, "test") && m.state == TELEPHONY_SMS_SENT;
	assert(sent);
	rewrite(SMS_DAT_SLOTS, 57, "before a send");
	assert(!telephony_sms_send("+1001", "last", &id));
	result(id, 0);
	assert(!telephony_sms_get(0, &m) && m.id == id && m.state == TELEPHONY_SMS_SENT);
	while (!telephony_sms_get(0, &m))
		assert(!telephony_sms_delete(m.id));
	telephony_sms_publish(bus);
	held_notices = told;
}

/* A passing error: told once, the network isn't told of room, and the next message gets through. */
static void unsaved(void) {
	struct telephony_sms m;
	struct bus *bus = (struct bus *)&m;

	assert(!deliver_text("kept", 1));
	assert(!chmod(SMS_FOLDER, 0500));
	assert(deliver_text("lost", 2) < 0 && deliver_text("lost", 2) != -ENOSPC);
	telephony_sms_publish(bus);
	telephony_sms_publish(bus);
	assert(lost_notices == 1 && !telephony_sms_held());
	assert(!chmod(SMS_FOLDER, 0700));
	assert(!deliver_text("next", 3) && !telephony_sms_get(0, &m) && !strcmp(m.text, "next"));
	unsigned room_before = room_notices;
	while (!telephony_sms_get(0, &m))
		assert(!telephony_sms_delete(m.id));
	telephony_sms_publish(bus);
	assert(room_notices == room_before && lost_notices == 1);
}

static void reports(void) {
	const uint8_t sca[] = {0x91, 0x21, 0x43};
	uint8_t pdu[] = {2, 0, 4, 0x91, 0x01, 0x10,
	        0x62, 0x21, 0x61, 0x21, 0x30, 0x40, 0,
	        0x62, 0x21, 0x61, 0x21, 0x30, 0x50, 0, 0, 0};
	struct telephony_sms m;
	uint32_t id;
	char text[162];
	memset(text, 't', 161);
	text[161] = 0;
	tx = radio = true;
	assert(!telephony_sms_submit_report("+1001", text, 2, true, &id));
	assert(last.request_report);
	pdu[1] = last.reference;
	result(id, 0);
	assert(last.request_report && last.reference == (uint8_t)(pdu[1] + 1));
	result(id, 0);
	uint32_t ticket;
	assert(!telephony_sms_sim_copy(id, &ticket) && copied_count == 2);
	for (unsigned i = 0; i < copied_count; i++) {
		struct sms_parts meta;
		assert(!sms_dat_decode(copied[i], &m, &meta));
		assert(meta.part == i + 1 && meta.total == 2 && m.state == TELEPHONY_SMS_SENT);
	}
	for (unsigned n = 0; n < sizeof(pdu) - 1; n++)
		assert(receive(sca, sizeof(sca), pdu, n) < 0);
	const uint8_t statuses[] = {0, 0x21, 0x40, 0x60, 1, 2};
	const uint8_t states[] = {TELEPHONY_SMS_DELIVERED, TELEPHONY_SMS_REPORT_PENDING,
	        TELEPHONY_SMS_REPORT_FAILED, TELEPHONY_SMS_REPORT_FAILED,
	        TELEPHONY_SMS_REPORT_OTHER, TELEPHONY_SMS_REPORT_OTHER};
	for (unsigned i = 0; i < sizeof(statuses); i++) {
		pdu[20] = statuses[i];
		if (i == 1)
			pdu[1] = last.reference;
		assert(!receive(sca, sizeof(sca), pdu, sizeof(pdu) - (i % 2)));
		assert(!telephony_sms_get(0, &m) && m.state == states[i] && m.unread && m.time);
		assert(!strcmp(m.number, "+1001") && strstr(m.text, "TP-ST"));
		assert(telephony_sms_sim_copy(m.id, &ticket) == -ENOTSUP);
		assert(!telephony_sms_read(m.id));
		assert(!telephony_sms_get(0, &m) && !m.unread);
		assert(!telephony_sms_delete(m.id));
		assert(!telephony_sms_get(0, &m) && m.id == id && m.state == TELEPHONY_SMS_SENT);
	}
	assert(!telephony_sms_delete(id));
}

/* Match the two texts and mailbox orders in gsmnet_sms.py --multipart.
 * A separate process reopens the committed records without the live index. */
static void paired_messages(bool reply, bool reboot) {
	char latin[162], cyrillic[160] = "";
	memset(latin, 'A', 146);
	strcpy(latin + 146, "Hello^[]{}~");
	for (unsigned i = 0; i < 12; i++)
		strcat(cyrillic, "Привет");
	const char *texts[] = {latin, cyrillic};
	telephony_sms_start();
	if (!reboot) {
		tx = radio = true;
		for (unsigned i = 0; i < 2; i++) {
			if (i == reply) {
				uint32_t id;
				assert(!telephony_sms_submit("+1001", texts[i], 2, &id));
				assert(last.udhi && last.data[6] == 1 && last.udl == (i ? 139 : 159));
				result(id, 0);
				assert(last.udhi && last.data[6] == 2 && last.udl == (i ? 19 : 20));
				result(id, 0);
				continue;
			}
			struct siegsm_sms_data parts[SIEGSM_SMS_PARTS];
			assert(siegsm_sms_split(texts[i], 0x1234, parts) == 2);
			uint8_t sca[] = {0x91, 0x21};
			uint8_t pdu[155] = {0x40, 4, 0x91, 0x01, 0x10, 0, 0,
			        0x62, 0x21, 0x61, 0, 0, 0, 0};
			for (unsigned j = 0; j < 2; j++) {
				const struct siegsm_sms_data *part = &parts[j];
				pdu[6] = part->dcs;
				pdu[14] = part->udl;
				size_t n = i ? part->udl : (7 * part->udl + 7) / 8;
				memcpy(pdu + 15, part->data, n);
				assert(!receive(sca, sizeof(sca), pdu, 15 + n));
			}
		}
	}
	struct telephony_sms m;
	assert(telephony_sms_get(2, &m) == -ENOENT);
	for (unsigned i = 0; i < 2; i++) {
		assert(!telephony_sms_get(reboot ? 0 : i, &m));
		assert(!strcmp(m.text, texts[1 - i]) && !strcmp(m.number, "+1001"));
		assert(m.state == (i == reply ? TELEPHONY_SMS_INBOX : TELEPHONY_SMS_SENT));
		assert(m.unread == (i == reply));
		if (reboot)
			assert(!telephony_sms_delete(m.id));
	}
	if (reboot) {
		assert(!submitted && telephony_sms_get(0, &m) == -ENOENT);
		assert(!unlink(SMS_DAT_PATH) && !rmdir(SMS_FOLDER) && !rmdir(SMS_SYSTEM));
		assert(!rmdir(SMS_DIR));
	}
}

static void paired_reboot(void) {
	for (unsigned i = 0; i < 4; i++) {
		pid_t child = fork();
		assert(child >= 0);
		if (!child) {
			paired_messages(i / 2, i % 2);
			_exit(0);
		}
		int status;
		assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
	}
}

int main(void) {
	char path[] = "store-XXXXXX";
	assert(mkdtemp(path) && chdir(path) == 0);
	card();
	card_parts();
	paired_reboot();
	for (unsigned i = 0; i < 3; i++)
		in_child(late_parts, i);
	for (unsigned i = 0; i < 3; i++)
		in_child(long_messages, i);
	in_child(flash_run, 0);
	legacy();
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		first();
		_exit(0);
	}
	int status;
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
	struct telephony_sms m;
	assert(!telephony_sms_get(0, &m) && m.state == TELEPHONY_SMS_DELIVERED && m.unread);
	assert(!strcmp(m.number, "+1001") && !strcmp(m.text, "TP-MR 255  TP-ST 00"));
	assert(!telephony_sms_delete(m.id));
	assert(telephony_sms_get(0, &m) == 0 && m.state == TELEPHONY_SMS_FAILED && m.error == -EINTR);
	assert(strlen(m.text) == 161 && strspn(m.text, "z") == 161 && !submitted);
	assert(telephony_sms_get(1, &m) == 0 && m.state == TELEPHONY_SMS_FAILED && m.error == 22);
	assert(telephony_sms_get(2, &m) == 0 && !m.unread && !strcmp(m.text, "Привет") && m.time == 1234);
	assert(telephony_sms_get(3, &m) == 0 && m.state == TELEPHONY_SMS_SENT);
	assert(telephony_sms_get(4, &m) == 0 && m.id == 17 && m.unread && !strcmp(m.text, "old"));
	assert(!telephony_sms_read(m.id));
	for (unsigned i = 0; i < 5; i++) {
		assert(telephony_sms_get(0, &m) == 0);
		assert(telephony_sms_delete(m.id) == 0);
		assert(telephony_sms_delete(m.id) == -ENOENT);
	}
	assert(telephony_sms_get(0, &m) == -ENOENT);
	telephony_sms_start();
	multipart();
	split_pair();
	outside();
	packed_sender();
	outgoing_parts();
	references();
	replacing();
	beside_the_list();
	reports();
	changed_outside();
	if (geteuid()) /* root writes everywhere */
		unsaved();
	struct siegsm_sms_data payload;
	assert(siegsm_sms_encode("full", &payload) == 0);
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		assert(deliver_text("full", i + 1) == 0);
	struct bus *bus = (struct bus *)&m; /* bus_publish() here only counts */
	telephony_sms_publish(bus);
	assert(!telephony_sms_held() && !held_notices);
	/* Refused, and refused again when the network retries: told once. */
	assert(deliver_text("full", 101) == -ENOSPC);
	assert(deliver_text("full", 101) == -ENOSPC);
	telephony_sms_publish(bus);
	telephony_sms_publish(bus);
	assert(telephony_sms_held() && held_notices == 1);
	assert(telephony_sms_get(0, &m) == 0 && m.time == 100);
	assert(telephony_sms_get(99, &m) == 0 && m.time == 1);
	/* The network hears of the room once, when there is service to tell it. */
	telephony_sms_publish(NULL);
	assert(!room_notices);
	radio = false;
	assert(telephony_sms_delete(m.id) == 0);
	telephony_sms_publish(bus);
	assert(!room_notices);
	assert(!telephony_sms_held() && held_notices == 2);
	radio = true;
	telephony_sms_publish(NULL);
	telephony_sms_publish(NULL);
	assert(room_notices == 1);
	uint32_t id;
	char text[162];
	memset(text, 'X', 161);
	text[161] = 0;
	assert(telephony_sms_submit("+1001", text, 2, &id) == -ENOSPC);
	assert(deliver_text("full", 102) == 0);
	assert(telephony_sms_get(0, &m) == 0 && m.time == 102);
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		assert(telephony_sms_get(0, &m) == 0);
		assert(telephony_sms_delete(m.id) == 0);
	}
	assert(!unlink(SMS_DAT_PATH) && !rmdir(SMS_FOLDER) && !rmdir(SMS_SYSTEM));
	FILE *bad = fopen(SMS_DIR "/01.msg", "rb");
	char buf[8];
	assert(bad && fgets(buf, sizeof(buf), bad) && !strcmp(buf, "broken") && !fclose(bad));
	assert(!unlink(SMS_DIR "/01.msg"));
	assert(!rmdir("sms-test") && !chdir("..") && !rmdir(path));
	return 0;
}
