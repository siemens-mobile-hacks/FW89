/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <osmo_l23_sms.h>
#include <siegsm/sms.h>
#include <telephony/sms.h>
#include "sms_internal.h"
#include "status.h"

static l23_sms_receive_fn receive;
static l23_sms_result_fn result;
static bool tx, radio;
static unsigned notifications;

bool telephony_transmit_on(void) { return tx; }
bool telephony_radio_on(void) { return radio; }

int telephony_status(struct telephony_status *s) {
	s->registration = TELEPHONY_REGISTERED;
	return 0;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	assert(b && topic == BUS_TOPIC_TELEPHONY && type == TELEPHONY_EVT_SMS && data && len == 4);
	notifications++;
	return 0;
}

void osmo_l23_sms_callbacks(l23_sms_receive_fn rx, l23_sms_result_fn done) {
	receive = rx;
	result = done;
}

int osmo_l23_sms_send(uint32_t id, const char *number, const struct siegsm_sms_data *data) {
	assert(id && !strcmp(number, "+1001") && data->dcs == 0);
	return 0;
}

static void first(void) {
	telephony_sms_start();
	uint32_t id;
	assert(telephony_sms_send("++", "test", &id) == -EINVAL);
	assert(telephony_sms_send("+1001", "test", &id) == -EPERM);
	tx = true;
	assert(telephony_sms_send("+1001", "test", &id) == -ENETDOWN);
	radio = true;
	assert(telephony_sms_send("+1001", "test", &id) == 0);
	assert(telephony_sms_send("+1001", "test", &id) == -EBUSY);
	assert(telephony_sms_delete(id) == -EBUSY);
	result(id, 0);
	struct siegsm_sms_data payload;
	assert(siegsm_sms_encode("Привет", &payload) == 0);
	assert(receive("1000", 1234, 8, payload.udl, payload.data, payload.udl) == 0);
	struct telephony_sms msg;
	assert(telephony_sms_get(0, &msg) == 0 && msg.unread && msg.state == TELEPHONY_SMS_INBOX);
	assert(telephony_sms_read(msg.id) == 0);
	assert(telephony_sms_send("+1001", "test", &id) == 0);
	result(id, 22);
	assert(telephony_sms_send("+1001", "test", &id) == 0);
	telephony_sms_publish((struct bus *)&id);
	assert(notifications == 4);
	assert(rename("sms-test/00.msg", "sms-test/00.msg.tmp") == 0);
}

int main(void) {
	char path[] = "store-XXXXXX";
	assert(mkdtemp(path) && chdir(path) == 0);
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		first();
		_exit(0);
	}
	int status;
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
	struct telephony_sms m;
	assert(telephony_sms_get(0, &m) == 0 && m.state == TELEPHONY_SMS_FAILED && m.error == -EINTR);
	assert(telephony_sms_get(1, &m) == 0 && m.state == TELEPHONY_SMS_FAILED && m.error == 22);
	assert(telephony_sms_get(2, &m) == 0 && !m.unread && !strcmp(m.text, "Привет") && m.time == 1234);
	assert(telephony_sms_get(3, &m) == 0 && m.state == TELEPHONY_SMS_SENT);
	for (unsigned i = 0; i < 4; i++) {
		assert(telephony_sms_get(0, &m) == 0);
		assert(telephony_sms_delete(m.id) == 0);
		assert(telephony_sms_delete(m.id) == -ENOENT);
	}
	assert(telephony_sms_get(0, &m) == -ENOENT);
	telephony_sms_start();
	struct siegsm_sms_data payload;
	assert(siegsm_sms_encode("full", &payload) == 0);
	for (unsigned i = 0; i < 64; i++)
		assert(receive("1000", i + 1, 0, payload.udl, payload.data, sizeof(payload.data)) == 0);
	assert(receive("1000", 65, 0, payload.udl, payload.data, sizeof(payload.data)) == -ENOSPC);
	assert(telephony_sms_get(0, &m) == 0 && m.time == 64);
	assert(telephony_sms_get(63, &m) == 0 && m.time == 1);
	assert(telephony_sms_delete(m.id) == 0);
	assert(receive("1000", 66, 0, payload.udl, payload.data, sizeof(payload.data)) == 0);
	assert(telephony_sms_get(0, &m) == 0 && m.time == 66);
	for (unsigned i = 0; i < 64; i++) {
		assert(telephony_sms_get(0, &m) == 0);
		assert(telephony_sms_delete(m.id) == 0);
	}
	assert(!rmdir("sms-test") && !chdir("..") && !rmdir(path));
	return 0;
}
