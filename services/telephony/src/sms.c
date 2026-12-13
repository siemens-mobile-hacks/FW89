/* SPDX-License-Identifier: MIT */
/* One recoverable file per text. Keep only the slot ids and one in-flight send in RAM.
 * All access is serialized, including callbacks from layer23. Never retry a submission
 * on restart: the network may have accepted it before we saved the result. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <osmo_l23_sms.h>
#include <safefile/safefile.h>
#include <siegsm/sms.h>
#include <telephony/sms.h>

#include "sms_internal.h"
#include "status.h"

#ifndef SMS_DIR
#define SMS_DIR "/data/sms"
#endif
#define SLOTS 64u

struct record {
	uint32_t version;
	struct telephony_sms msg;
	uint32_t checksum;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t ids[SLOTS];
static uint32_t changed[SLOTS];
static uint32_t newest;
static uint32_t sending;
static bool ready;

static uint32_t digest(const struct record *r) {
	const unsigned char *b = (const unsigned char *)r;
	uint32_t sum = 2166136261u;
	for (size_t i = 0; i < offsetof(struct record, checksum); i++)
		sum = (sum ^ b[i]) * 16777619u;
	return sum;
}

static int load(const char *path, struct telephony_sms *out) {
	struct record r;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	ssize_t n = read(fd, &r, sizeof(r));
	int ret = n < 0 ? -errno : 0;
	close(fd);
	if (ret < 0)
		return ret;
	if (n != sizeof(r) || r.version != 1 || !r.msg.id || digest(&r) != r.checksum ||
	        r.msg.state > TELEPHONY_SMS_FAILED || r.msg.number[sizeof(r.msg.number) - 1] ||
	        r.msg.text[sizeof(r.msg.text) - 1])
		return -EIO;
	*out = r.msg;
	return 0;
}

static bool valid(const char *path, void *ctx) {
	struct telephony_sms msg;
	(void)ctx;
	return load(path, &msg) == 0;
}

static void path_for(char *path, unsigned slot) {
	snprintf(path, sizeof(SMS_DIR) + 16, SMS_DIR "/%02u.msg", slot);
}

static int save(unsigned slot, const struct telephony_sms *msg) {
	char path[sizeof(SMS_DIR) + 16];
	struct record r = {.version = 1, .msg = *msg};
	r.checksum = digest(&r);
	path_for(path, slot);
	int rc = safefile_replace(path, &r, sizeof(r));
	if (rc == 0) {
		ids[slot] = msg->id;
		changed[slot] = msg->id;
	}
	return rc;
}

static int init(void) {
	if (ready)
		return 0;
	if (mkdir(SMS_DIR, 0700) < 0 && errno != EEXIST)
		return -errno;
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		char path[sizeof(SMS_DIR) + 16];
		path_for(path, slot);
		int rc = safefile_recover(path, valid, NULL);
		if (rc == -ENOENT)
			continue;
		if (rc < 0)
			return rc;
		struct telephony_sms msg;
		rc = load(path, &msg);
		if (rc < 0)
			return rc;
		ids[slot] = msg.id;
		if (msg.id > newest)
			newest = msg.id;
		if (msg.state == TELEPHONY_SMS_SENDING) {
			msg.state = TELEPHONY_SMS_FAILED;
			msg.error = -EINTR;
			rc = save(slot, &msg);
			if (rc < 0)
				return rc;
		}
	}
	ready = true;
	return 0;
}

static int insert(struct telephony_sms *msg) {
	int rc = init();
	if (rc < 0)
		return rc;
	if (newest == UINT32_MAX)
		return -EOVERFLOW;
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		if (!ids[slot]) {
			msg->id = ++newest;
			return save(slot, msg);
		}
	}
	return -ENOSPC;
}

static int change(uint32_t id, bool remove, bool report, int result) {
	int rc = init();
	if (rc < 0)
		return rc;
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		if (!id || ids[slot] != id)
			continue;
		char path[sizeof(SMS_DIR) + 16];
		path_for(path, slot);
		if (remove) {
			if (sending == id)
				return -EBUSY;
			if (unlink(path) < 0)
				return -errno;
			ids[slot] = 0;
			changed[slot] = id;
			return 0;
		}
		struct telephony_sms msg;
		rc = load(path, &msg);
		if (rc < 0)
			return rc;
		if (report) {
			msg.state = result ? TELEPHONY_SMS_FAILED : TELEPHONY_SMS_SENT;
			msg.error = result;
		} else if (msg.unread) {
			msg.unread = false;
		} else {
			return 0;
		}
		return save(slot, &msg);
	}
	return -ENOENT;
}

static int receive(const char *number, uint32_t stamp, uint8_t dcs, uint8_t udl,
        const uint8_t *data, size_t bytes) {
	struct telephony_sms msg = {.state = TELEPHONY_SMS_INBOX, .time = stamp, .unread = true};
	if (strlen(number) >= sizeof(msg.number))
		return -EINVAL;
	strcpy(msg.number, number);
	int rc = siegsm_sms_decode(dcs, udl, data, bytes, msg.text);
	if (rc < 0)
		return rc;
	pthread_mutex_lock(&lock);
	rc = insert(&msg);
	pthread_mutex_unlock(&lock);
	return rc;
}

static void result(uint32_t id, int error) {
	pthread_mutex_lock(&lock);
	if (id == sending) {
		int rc = change(id, false, true, error);
		if (rc < 0)
			printf("telephony: SMS result storage error %d\n", rc);
		sending = 0;
	}
	pthread_mutex_unlock(&lock);
}

void telephony_sms_start(void) {
	osmo_l23_sms_callbacks(receive, result);
}

void telephony_sms_publish(struct bus *bus) {
	if (!bus)
		return;
	pthread_mutex_lock(&lock);
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		uint32_t id = changed[slot];
		if (id && bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_SMS, &id, sizeof(id)) >= 0)
			changed[slot] = 0;
	}
	pthread_mutex_unlock(&lock);
}

int telephony_sms_length(const char *text, unsigned *used, unsigned *limit) {
	return siegsm_sms_length(text, used, limit);
}

int telephony_sms_send(const char *number, const char *text, uint32_t *id) {
	struct telephony_sms msg = {.state = TELEPHONY_SMS_SENDING};
	struct siegsm_sms_data data;
	if (!id || !number || !*number || strlen(number) > 20 || !text || !*text)
		return -EINVAL;
	const char *digits = number + (number[0] == '+');
	if (!*digits || digits[strspn(digits, "0123456789")])
		return -EINVAL;
	int rc = siegsm_sms_encode(text, &data);
	if (rc < 0)
		return rc;
	if (!telephony_transmit_on())
		return -EPERM;
	struct telephony_status status;
	if (!telephony_radio_on() || telephony_status(&status) != 0 ||
	        (status.registration != TELEPHONY_REGISTERED && status.registration != TELEPHONY_ROAMING))
		return -ENETDOWN;
	strcpy(msg.number, number);
	strcpy(msg.text, text);
	time_t now = time(NULL);
	msg.time = now > 0 ? (uint32_t)now : 0;
	pthread_mutex_lock(&lock);
	rc = sending ? -EBUSY : insert(&msg);
	if (rc == 0) {
		rc = osmo_l23_sms_send(msg.id, number, &data);
		if (rc < 0) {
			change(msg.id, false, true, rc);
		} else {
			*id = sending = msg.id;
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_get(unsigned index, struct telephony_sms *out) {
	if (!out)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = init();
	if (rc == 0) {
		rc = -ENOENT;
		uint32_t before = 0;
		for (unsigned i = 0; i <= index; i++) {
			unsigned selected = SLOTS;
			uint32_t best = 0;
			for (unsigned j = 0; j < SLOTS; j++) {
				if (ids[j] > best && (!before || ids[j] < before)) {
					selected = j;
					best = ids[j];
				}
			}
			if (selected == SLOTS)
				break;
			before = best;
			if (i == index) {
				char path[sizeof(SMS_DIR) + 16];
				path_for(path, selected);
				rc = load(path, out);
			}
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_read(uint32_t id) {
	pthread_mutex_lock(&lock);
	int rc = change(id, false, false, 0);
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_delete(uint32_t id) {
	pthread_mutex_lock(&lock);
	int rc = change(id, true, false, 0);
	pthread_mutex_unlock(&lock);
	return rc;
}
