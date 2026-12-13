/* SPDX-License-Identifier: MIT */
/* SMS.dat is authoritative. FW89-only ordering, submit time and errors live
 * separately and apply only to matching records. Never resubmit an unsent PDU. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <safefile/safefile.h>
#include "sms_book.h"

struct entry {
	uint32_t hash;
	uint8_t next; /* one-based slot, zero ends the message */
	bool free;
};

struct hint {
	uint32_t hash, order, time;
	int32_t error;
	uint32_t checksum;
};

struct item {
	struct sms_parts parts;
	uint32_t time, order;
	unsigned len;
	uint8_t state;
	char number[33];
};

static struct entry entries[SMS_DAT_SLOTS];
static bool exists;
static uint32_t fingerprint;

static uint32_t hash(const void *data, size_t size) {
	uint32_t sum = 2166136261u;
	const uint8_t *b = data;
	for (size_t i = 0; i < size; i++)
		sum = (sum ^ b[i]) * 16777619u;
	return sum;
}

static int read_all(int fd, void *buf, size_t len) {
	uint8_t *p = buf;
	while (len) {
		ssize_t n = read(fd, p, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n ? -errno : -EIO;
		p += n;
		len -= n;
	}
	return 0;
}

static void hint_path(unsigned slot, char *buf) {
	snprintf(buf, sizeof(SMS_DIR) + 16, SMS_DIR "/%02u.idx", slot);
}

static bool load_hint(unsigned slot, struct hint *hint) {
	char path[sizeof(SMS_DIR) + 16];
	hint_path(slot, path);
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	int rc = read_all(fd, hint, sizeof(*hint));
	close(fd);
	return !rc && hint->hash == entries[slot].hash &&
	        hint->checksum == hash(hint, offsetof(struct hint, checksum));
}

static void save_hint(unsigned slot, uint32_t digest, uint32_t id, uint32_t time, int error) {
	char path[sizeof(SMS_DIR) + 16];
	hint_path(slot, path);
	struct hint hint = {digest, id, time, error, 0};
	hint.checksum = hash(&hint, offsetof(struct hint, checksum));
	/* Loss of optional metadata cannot negate a committed SMS. */
	(void)safefile_replace(path, &hint, sizeof(hint));
}

static bool whole(const char *tmp, void *ctx) {
	struct stat st;
	(void)ctx;
	return !stat(tmp, &st) && st.st_size == sizeof(struct sms_dat);
}

/* Read the current file before every edit. Never replace a short read,
 * another layout or a mailbox changed externally since the last scan. */
static int snapshot(struct sms_dat *dat, bool initial) {
	int rc = safefile_recover(SMS_DAT_PATH, whole, NULL);
	if (rc == -ENOENT) {
		if (!initial && exists)
			return -ESTALE;
		memset(dat, 0xff, sizeof(*dat));
		exists = false;
		return 0;
	}
	if (rc < 0)
		return rc;
	int fd = open(SMS_DAT_PATH, O_RDONLY);
	if (fd < 0)
		return -errno;
	struct stat st;
	rc = fstat(fd, &st) < 0 ? -errno : 0;
	if (!rc)
		rc = st.st_size == sizeof(*dat) ? read_all(fd, dat, sizeof(*dat)) : -EIO;
	close(fd);
	if (rc)
		return rc;
	if (dat->reserved[0] != 0xff || dat->reserved[1] != 0xff)
		return -ENOTSUP;
	uint32_t now = hash(dat, sizeof(*dat));
	if (!initial && (!exists || now != fingerprint))
		return -ESTALE;
	exists = true;
	fingerprint = now;
	return 0;
}

/* Join complete and unambiguous concatenations only. Incomplete, oversized
 * or reused references stay accessible as separate segments. */
static void join(struct item *items, unsigned first) {
	const struct item *head = items + first;
	unsigned total = head->parts.total;
	if (head->parts.part != 1 || total < 2 || total > SMS_DAT_SLOTS)
		return;
	uint8_t slots[SMS_DAT_SLOTS] = {0};
	unsigned size = 0;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		struct item *p = items + i;
		if (!p->len || p->parts.total != total || p->parts.ref != head->parts.ref ||
		        p->state != head->state || strcmp(p->number, head->number))
			continue;
		unsigned n = p->parts.part - 1;
		if (slots[n])
			return;
		slots[n] = i + 1;
		size += p->len;
	}
	if (size >= sizeof(((struct telephony_sms *)0)->text))
		return;
	for (unsigned i = 0; i < total; i++)
		if (!slots[i])
			return;
	for (unsigned i = 1; i < total; i++) {
		entries[slots[i - 1] - 1].next = slots[i];
		items[slots[i] - 1].len = 0;
	}
}

static void index_book(const struct sms_dat *dat, struct item *items, uint32_t *ids,
        uint32_t *newest) {
	memset(entries, 0, sizeof(entries));
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		const uint8_t *slot = dat->slots[i];
		entries[i].free = sms_dat_empty(slot);
		if (entries[i].free)
			continue;
		struct item *p = items + i;
		struct telephony_sms msg;
		if (sms_dat_decode(slot, &msg, &p->parts) || !msg.text[0])
			continue;
		entries[i].hash = hash(slot, SMS_DAT_RECORD);
		strcpy(p->number, msg.number);
		p->len = strlen(msg.text);
		p->time = msg.time;
		p->state = msg.state;
		struct hint hint;
		if (load_hint(i, &hint))
			p->order = hint.order;
	}
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		join(items, i);
	/* The stock slot number is not chronological. Prefer incoming timestamps
	 * for imported records, then the persisted order of FW89 additions. */
	uint32_t previous = 0;
	for (;;) {
		struct item *best = NULL;
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
			struct item *p = items + i;
			if (p->len && (!best || p->order < best->order ||
			        (p->order == best->order && p->time < best->time)))
				best = p;
		}
		if (!best)
			break;
		ids[best - items] = ++*newest;
		previous = best->order;
		best->len = 0;
	}
	if (previous > *newest)
		*newest = previous;
}

int sms_book_init(uint32_t *ids, uint32_t *newest) {
	struct sms_dat *dat = malloc(sizeof(*dat));
	if (!dat)
		return -ENOMEM;
	int rc = snapshot(dat, true);
	if (!rc) {
		struct item *items = calloc(SMS_DAT_SLOTS, sizeof(*items));
		if (items) {
			index_book(dat, items, ids, newest);
			free(items);
		} else {
			rc = -ENOMEM;
		}
	}
	free(dat);
	return rc;
}

int sms_book_get(unsigned slot, struct telephony_sms *msg) {
	int fd = open(SMS_DAT_PATH, O_RDONLY);
	if (fd < 0)
		return -errno;
	int rc = 0;
	for (unsigned i = slot;; i = entries[i].next - 1) {
		uint8_t record[SMS_DAT_RECORD];
		off_t offset = 2 + i * SMS_DAT_RECORD;
		if (lseek(fd, offset, SEEK_SET) != offset) {
			rc = -EIO;
			break;
		}
		if ((rc = read_all(fd, record, sizeof(record))))
			break;
		if (hash(record, sizeof(record)) != entries[i].hash) {
			rc = -ESTALE;
			break;
		}
		struct sms_parts parts;
		struct telephony_sms part;
		if ((rc = sms_dat_decode(record, &part, &parts)))
			break;
		if (i == slot) {
			*msg = part;
			struct hint hint;
			if (load_hint(slot, &hint)) {
				msg->time = hint.time;
				msg->error = hint.error;
			}
		} else {
			if (strlen(msg->text) + strlen(part.text) >= sizeof(msg->text)) {
				rc = -EOVERFLOW;
				break;
			}
			strcat(msg->text, part.text);
			msg->unread |= part.unread;
		}
		if (!entries[i].next)
			break;
	}
	close(fd);
	return rc;
}

static int commit(struct sms_dat *dat) {
	int rc = safefile_replace(SMS_DAT_PATH, dat, sizeof(*dat));
	if (!rc) {
		exists = true;
		fingerprint = hash(dat, sizeof(*dat));
	}
	return rc;
}

int sms_book_insert(const struct telephony_sms *msg) {
	unsigned i = 0;
	while (i < SMS_DAT_SLOTS && !entries[i].free)
		i++;
	if (i == SMS_DAT_SLOTS)
		return -ENOSPC;
	if (mkdir(SMS_DIR, 0700) < 0 && errno != EEXIST)
		return -errno;
	if (!exists) {
		if (mkdir(SMS_SYSTEM, 0700) < 0 && errno != EEXIST)
			return -errno;
		if (mkdir(SMS_FOLDER, 0700) < 0 && errno != EEXIST)
			return -errno;
	}
	struct sms_dat *dat = malloc(sizeof(*dat));
	if (!dat)
		return -ENOMEM;
	int rc = snapshot(dat, false);
	if (!rc && !sms_dat_empty(dat->slots[i]))
		rc = -ESTALE;
	if (!rc)
		rc = sms_dat_encode(dat->slots[i], msg);
	if (!rc)
		rc = commit(dat);
	if (!rc) {
		entries[i] = (struct entry){.hash = hash(dat->slots[i], SMS_DAT_RECORD)};
		save_hint(i, entries[i].hash, msg->id, msg->time,
		        msg->state == TELEPHONY_SMS_SENDING ? -EINTR : 0);
	}
	free(dat);
	return rc ? rc : (int)i;
}

int sms_book_change(unsigned slot, bool remove, bool report, int result) {
	struct sms_dat *dat = malloc(sizeof(*dat));
	if (!dat)
		return -ENOMEM;
	int rc = snapshot(dat, false);
	bool dirty = false;
	if (!rc) {
		for (unsigned i = slot;; i = entries[i].next - 1) {
			uint8_t *p = dat->slots[i];
			if (entries[i].hash != hash(p, SMS_DAT_RECORD)) {
				rc = -ESTALE;
				break;
			}
			if (remove) {
				sms_dat_clear(p);
				dirty = true;
			} else if (report && !result) {
				p[2] = 5;
				dirty = true;
			} else if (!report && p[2] == 3) {
				p[2] = 1;
				dirty = true;
			}
			if (!entries[i].next)
				break;
		}
		if (!rc && dirty)
			rc = commit(dat);
	}
	if (!rc) {
		for (unsigned i = slot;;) {
			unsigned next = entries[i].next;
			struct hint hint;
			if (remove) {
				char path[sizeof(SMS_DIR) + 16];
				hint_path(i, path);
				unlink(path);
				entries[i] = (struct entry){.free = true};
			} else {
				bool known = load_hint(i, &hint);
				entries[i].hash = hash(dat->slots[i], SMS_DAT_RECORD);
				if (known && (dirty || report))
					save_hint(i, entries[i].hash, hint.order, hint.time, report ? result : hint.error);
			}
			if (!next)
				break;
			i = next - 1;
		}
	}
	free(dat);
	return rc;
}
