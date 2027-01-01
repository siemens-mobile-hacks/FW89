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
#include <siegsm/sms.h>
#include "sms_book.h"

struct hint {
	uint32_t hash, order, time;
	int32_t error;
	uint32_t checksum;
};

struct item {
	struct sms_parts parts;
	uint32_t time, order;
	unsigned len;
	bool live; /* a message that starts here, possibly without text */
	uint8_t state;
	char number[33];
};

static struct sms_book_entry entries[SMS_DAT_SLOTS];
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

/* A numeric-looking alphanumeric address and a telephone number can display
 * identically. Include the TP address type and numbering plan in the key. */
static uint8_t address_type(const uint8_t *slot) {
	return slot[4u + slot[3] + 2u + (slot[2] >= 5)];
}

bool sms_book_named(unsigned slot) {
	return slot < SMS_DAT_SLOTS && entries[slot].named;
}

bool sms_book_full(void) {
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		if (entries[i].free)
			return false;
	return true;
}

uint32_t sms_book_digest(unsigned slot) {
	return entries[slot].hash;
}

static bool same_set(const uint8_t *records, const struct item *items, unsigned a, unsigned b) {
	const struct item *x = &items[a], *y = &items[b];
	const uint8_t *left = records + a * SMS_DAT_RECORD;
	const uint8_t *right = records + b * SMS_DAT_RECORD;
	return x->live && y->live && x->parts.total == y->parts.total &&
	        x->parts.ref == y->parts.ref && x->parts.wide == y->parts.wide &&
	        x->parts.dcs == y->parts.dcs && x->state == y->state &&
	        !strcmp(x->number, y->number) && address_type(left) == address_type(right) &&
	        !memcmp(left + 3, right + 3, 1u + left[3]);
}

static bool describe(const uint8_t *slot, struct item *item) {
	struct telephony_sms msg;
	if (sms_dat_decode(slot, &msg, &item->parts))
		return false;
	item->live = true;
	strcpy(item->number, msg.number);
	item->len = strlen(msg.text);
	item->time = msg.time;
	item->state = msg.state;
	return true;
}

static uint32_t set_of(const uint8_t *slot, const struct item *item) {
	if (item->parts.total < 2)
		return 0;
	const uint8_t how[] = {item->parts.total, item->parts.wide, item->parts.ref >> 8,
	        (uint8_t)item->parts.ref, item->parts.dcs, item->state, address_type(slot)};
	const uint32_t key[] = {hash(how, sizeof(how)), hash(slot + 3, 1u + slot[3]),
	        hash(item->number, strlen(item->number))};
	return hash(key, sizeof(key)) | 1;
}

/* Join complete and unambiguous concatenations only. Incomplete, oversized
 * (room) or reused references stay accessible as separate segments. */
static void join(const uint8_t *records, struct item *items,
        struct sms_book_entry *links, unsigned count, unsigned first, size_t room) {
	const struct item *head = items + first;
	unsigned total = head->parts.total;
	if (head->parts.part != 1 || total < 2 || total > count)
		return;
	uint8_t slots[254] = {0};
	size_t size = 0;
	for (unsigned i = 0; i < count; i++) {
		struct item *p = items + i;
		if (!same_set(records, items, first, i))
			continue;
		unsigned n = p->parts.part - 1;
		if (slots[n])
			return;
		slots[n] = i + 1;
		size += p->len;
	}
	if (size >= room)
		return;
	for (unsigned i = 0; i < total; i++)
		if (!slots[i])
			return;
	for (unsigned i = 1; i < total; i++) {
		links[slots[i - 1] - 1].next = slots[i];
		items[slots[i] - 1].live = false;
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
		if (!describe(slot, p))
			continue;
		entries[i].hash = hash(slot, SMS_DAT_RECORD);
		entries[i].named = (address_type(slot) & 0x70) == 0x50;
		entries[i].set = set_of(slot, p);
		entries[i].part = p->parts.part;
		struct hint hint;
		if (load_hint(i, &hint))
			p->order = hint.order;
	}
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		join(dat->slots[0], items, entries, SMS_DAT_SLOTS, i, TELEPHONY_SMS_TEXT);
	/* The stock slot number is not chronological. Prefer incoming timestamps
	 * for imported records, then the persisted order of FW89 additions. */
	uint32_t previous = 0;
	for (;;) {
		struct item *best = NULL;
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
			struct item *p = items + i;
			if (p->live && (!best || p->order < best->order ||
			        (p->order == best->order && p->time < best->time)))
				best = p;
		}
		if (!best)
			break;
		ids[best - items] = ++*newest;
		previous = best->order;
		best->live = false;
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

bool sms_book_whole(unsigned slot) {
	return entries[slot].next != 0;
}

static bool loose_with(const uint8_t *records, const struct item *items, const uint8_t *set,
        unsigned first, unsigned i) {
	if (set[first] != first + 1 || !same_set(records, items, first, i))
		return false;
	/* The same part twice: the sender used the reference again for another message. */
	for (unsigned k = first; k < i; k++)
		if (set[k] == first + 1 && items[k].parts.part == items[i].parts.part)
			return false;
	return true;
}

int sms_book_loose(uint8_t set[SMS_DAT_SLOTS]) {
	memset(set, 0, SMS_DAT_SLOTS);
	struct sms_dat *dat = malloc(sizeof(*dat));
	struct item *items = calloc(SMS_DAT_SLOTS, sizeof(*items));
	int rc = dat && items ? snapshot(dat, false) : -ENOMEM;
	if (!rc) {
		bool joined[SMS_DAT_SLOTS] = {false};
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
			if (entries[i].next)
				joined[i] = joined[entries[i].next - 1] = true;
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
			if (joined[i] || dat->slots[i][2] != 3 || !describe(dat->slots[i], &items[i]) ||
			        items[i].parts.total < 2)
				continue;
			unsigned first = 0;
			while (first < i && !loose_with(dat->slots[0], items, set, first, i))
				first++;
			set[i] = (uint8_t)(first + 1);
		}
	}
	free(items);
	free(dat);
	return rc;
}

void sms_book_gather(uint8_t *list, unsigned n, unsigned first) {
	for (unsigned i = 0; i < n; i++) {
		if (list[i] < first || !entries[list[i] - first].set || entries[list[i] - first].next)
			continue;
		const uint32_t set = entries[list[i] - first].set;
		unsigned end = i + 1;
		for (unsigned j = end; j < n; j++) {
			uint8_t slot = list[j];
			if (slot < first || entries[slot - first].set != set || entries[slot - first].next)
				continue;
			unsigned at = end, part = entries[slot - first].part;
			while (at > i && entries[list[at - 1] - first].part > part)
				at--;
			if (at > i && entries[list[at - 1] - first].part == part)
				break; /* of an older message with the same reference */
			memmove(list + at + 1, list + at, j - at);
			list[at] = slot;
			end++;
		}
		i = end - 1;
	}
}

/* Returns 1 when the text was cut. */
static int get_record(unsigned slot, struct telephony_sms *msg, char *text, size_t size,
        uint8_t *copy, unsigned count) {
	int fd = open(SMS_DAT_PATH, O_RDONLY);
	if (fd < 0)
		return -errno;
	int rc = 0;
	bool cut = false;
	struct sms_parts last = {0};
	for (unsigned i = slot, n = 0;; i = entries[i].next - 1, n++) {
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
		if (copy) {
			if (part.state >= TELEPHONY_SMS_DELIVERED ||
			        (parts.total ? parts.total : 1u) != count ||
			        (parts.total && parts.part != n + 1)) {
				rc = -ENOTSUP;
				break;
			}
			memcpy(copy + n * (SMS_DAT_RECORD - 2), record + 2, SMS_DAT_RECORD - 2);
			if (!entries[i].next)
				break;
			continue;
		}
		if (i == slot) {
			*msg = part;
			*text = 0;
			struct hint hint;
			if (load_hint(slot, &hint)) {
				msg->time = hint.time;
				msg->error = hint.error;
			}
		}
		msg->unread |= part.unread;
		cut = cut || !sms_dat_append(text, size, &last, part.text, &parts);
		if (!entries[i].next)
			break;
	}
	close(fd);
	return rc ? rc : cut;
}

int sms_book_get(unsigned slot, struct telephony_sms *msg) {
	int rc = get_record(slot, msg, msg->text, sizeof(msg->text), NULL, 0);
	return rc > 0 ? 0 : rc;
}

int sms_book_text(unsigned slot, char *text, size_t size) {
	struct telephony_sms msg;
	int rc = get_record(slot, &msg, text, size, NULL, 0);
	return rc > 0 ? -ENOSPC : rc;
}

int sms_book_export(unsigned slot, uint8_t **copy) {
	unsigned count = 0;
	for (unsigned i = slot;; i = entries[i].next - 1) {
		if (i >= SMS_DAT_SLOTS || ++count > SMS_DAT_SLOTS)
			return -EINVAL;
		if (!entries[i].next)
			break;
	}
	uint8_t *data = malloc(count * (SMS_DAT_RECORD - 2));
	if (!data)
		return -ENOMEM;
	int rc = get_record(slot, NULL, NULL, 0, data, count);
	if (rc) {
		free(data);
		return rc;
	}
	*copy = data;
	return (int)count;
}

static int commit(struct sms_dat *dat) {
	int rc = safefile_replace(SMS_DAT_PATH, dat, sizeof(*dat));
	if (!rc) {
		exists = true;
		fingerprint = hash(dat, sizeof(*dat));
	}
	return rc;
}

static int store(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids,
        const struct siegsm_sms_data *parts, unsigned count) {
	unsigned slots[SIEGSM_SMS_PARTS];
	unsigned i = 0;
	while (i < SMS_DAT_SLOTS && !entries[i].free)
		i++;
	if (i == SMS_DAT_SLOTS)
		return -ENOSPC;
	int made = safefile_mkdirs(SMS_DIR);
	if (made < 0)
		return made;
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
	struct item *items = NULL;
	if (!rc && record) {
		memcpy(dat->slots[i], record, SMS_DAT_RECORD);
		if (ids) {
			items = calloc(SMS_DAT_SLOTS, sizeof(*items));
			if (!items)
				rc = -ENOMEM;
		}
	} else if (!rc) {
		/* Write the complete sequence in one SMS.dat replacement. */
		unsigned at = i;
		for (unsigned k = 0; k < count && !rc; k++) {
			while (at < SMS_DAT_SLOTS && !entries[at].free)
				at++;
			if (at == SMS_DAT_SLOTS) {
				rc = -ENOSPC;
				break;
			}
			slots[k] = at;
			rc = sms_dat_part(dat->slots[at++], msg, parts + k);
		}
	}
	if (!rc)
		rc = commit(dat);
	if (!rc) {
		entries[i] = (struct sms_book_entry){.hash = hash(dat->slots[i], SMS_DAT_RECORD),
		        .named = (address_type(dat->slots[i]) & 0x70) == 0x50};
		for (unsigned k = 1; k < count; k++) {
			entries[slots[k - 1]].next = slots[k] + 1;
			entries[slots[k]] = (struct sms_book_entry){.hash = hash(dat->slots[slots[k]], SMS_DAT_RECORD)};
		}
		if (items) {
			/* Reconsider only this incoming set. Published ids of unrelated
			 * messages, including pending submissions, must stay stable. */
			for (unsigned j = 0; j < SMS_DAT_SLOTS; j++)
				if (j == i || ids[j])
					describe(dat->slots[j], &items[j]);
			entries[i].set = set_of(dat->slots[i], &items[i]);
			entries[i].part = items[i].parts.part;
			for (unsigned j = 0; j < SMS_DAT_SLOTS; j++) {
				if (items[j].parts.part != 1 || entries[j].next ||
				        !same_set(dat->slots[0], items, i, j))
					continue;
				join(dat->slots[0], items, entries, SMS_DAT_SLOTS, j, TELEPHONY_SMS_TEXT);
				if (entries[j].next) {
					for (unsigned k = j; entries[k].next; k = entries[k].next - 1)
						ids[entries[k].next - 1] = 0;
					i = j;
				}
				break;
			}
		}
		save_hint(i, entries[i].hash, msg->id, items ? items[i].time : msg->time,
		        msg->state == TELEPHONY_SMS_SENDING ? -EINTR : 0);
	}
	free(items);
	free(dat);
	return rc ? rc : (int)i;
}

/* The sender and the TP-PID after it are octet for octet the same in two SMS-DELIVER. */
static bool same_origin(const uint8_t *a, const uint8_t *b) {
	const uint8_t *x = a + 4 + a[3], *y = b + 4 + b[3];
	return a[2] <= 3 && !(x[0] & 3) && !memcmp(x + 1, y + 1, 3u + (y[1] + 1u) / 2);
}

static unsigned first_of(unsigned slot) {
	unsigned i = 0;
	while (i < SMS_DAT_SLOTS)
		if (entries[i].next == slot + 1) {
			slot = i;
			i = 0;
		} else {
			i++;
		}
	return slot;
}

/* The record to overwrite. A part only replaces the same part of its own message; when another
 * part of that is here already, it takes nobody's place. */
static int older(const struct sms_dat *dat, const uint8_t *record, const uint32_t *ids,
        bool *part) {
	struct item fresh = {0};
	int found = -ENOENT, sibling = 0;
	describe(record, &fresh);
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		struct item old = {0};
		if (entries[i].free || !describe(dat->slots[i], &old) || !same_origin(dat->slots[i], record))
			continue;
		if (fresh.parts.total > 1 && fresh.parts.total == old.parts.total &&
		        fresh.parts.ref == old.parts.ref && fresh.parts.wide == old.parts.wide) {
			*part = fresh.parts.part == old.parts.part;
			if (*part)
				return (int)i;
			sibling = -ENOENT;
		} else if (found < 0 && ids[i]) {
			found = (int)i;
		}
	}
	return sibling ? sibling : found;
}

int sms_book_replace(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids) {
	struct sms_dat *dat = malloc(sizeof(*dat));
	if (!dat)
		return -ENOMEM;
	bool part = false;
	int rc = snapshot(dat, false);
	int i = rc ? rc : older(dat, record, ids, &part);
	if (i < 0) {
		free(dat);
		return i;
	}
	unsigned rest = part ? 0 : entries[i].next;
	memcpy(dat->slots[i], record, SMS_DAT_RECORD);
	for (unsigned k = rest; k; k = entries[k - 1].next)
		sms_dat_clear(dat->slots[k - 1]);
	rc = commit(dat);
	if (!rc) {
		while (rest) {
			unsigned next = entries[rest - 1].next;
			entries[rest - 1] = (struct sms_book_entry){.free = true};
			rest = next;
		}
		if (!part) {
			struct item fresh = {0};
			describe(record, &fresh);
			entries[i].next = 0;
			entries[i].set = set_of(record, &fresh);
			entries[i].part = fresh.parts.part;
		}
		entries[i].hash = hash(dat->slots[i], SMS_DAT_RECORD);
		i = (int)first_of((unsigned)i);
		save_hint((unsigned)i, entries[i].hash, msg->id, msg->time, 0);
	}
	free(dat);
	return rc ? rc : i;
}

int sms_book_submit(const struct telephony_sms *msg, const struct siegsm_sms_data *parts, unsigned n) {
	if (!parts || !n || n > SIEGSM_SMS_PARTS)
		return -EINVAL;
	return store(msg, NULL, NULL, parts, n);
}

int sms_book_receive(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids) {
	return store(msg, record, ids, NULL, 0);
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
				entries[i] = (struct sms_book_entry){.free = true};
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

int sms_book_index_card(uint8_t records[][SMS_DAT_RECORD], unsigned count,
        struct sms_book_entry *links) {
	if (!count || count > 254)
		return -EINVAL;
	struct item *items = calloc(count, sizeof(*items));
	if (!items)
		return -ENOMEM;
	for (unsigned i = 0; i < count; i++) {
		if (!(records[i][2] & 1))
			links[i].free = true;
		else
			describe(records[i], &items[i]);
	}
	for (unsigned i = 0; i < count; i++)
		join(records[0], items, links, count, i, sizeof(((struct telephony_sms *)0)->text));
	for (unsigned i = 0; i < count; i++)
		if (links[i].next)
			links[links[i].next - 1].free = true;
	free(items);
	return 0;
}
