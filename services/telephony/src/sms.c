/* SPDX-License-Identifier: MIT */
/* Keep legacy FW89 files readable alongside the stock SMS.dat mailbox.
 * All access is serialized, including callbacks from layer23. Never retry a submission
 * on restart: the network may have accepted it before we saved the result. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <siegsm/l23/osmo_l23_fdn.h>
#include <siegsm/l23/osmo_l23_sms.h>
#include <siegsm/l23/osmo_l23_sim.h>
#include <siegsm/l23/osmo_l23_waiting.h>
#include <safefile/safefile.h>
#include <siegsm/sms.h>
#include <telephony/sms.h>

#include "sms_book.h"
#include "sms_internal.h"
#include "sms_sort.h"
#include "diag.h"
#include "status.h"

#define LEGACY 64u
#define SLOTS (LEGACY + SMS_DAT_SLOTS)

struct record {
	uint32_t version;
	struct telephony_sms msg;
	uint32_t checksum;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t ids[SLOTS];
static bool unread_valid;
static unsigned unread_cached;
static uint32_t changed[SLOTS];
static uint32_t newest;
static uint32_t sending;
static struct siegsm_sms_data outgoing[SIEGSM_SMS_PARTS];
static unsigned sent_parts, total_parts;
static char destination[21];
static bool ready;
/* The network holds messages back once one was refused for lack of memory, until it hears
 * that there is room again (RP-SMMA, TS 23.040 10.4). */
static bool refused, room;
/* TELEPHONY_EVT_SMS with id 0 tells of these: one was refused and nothing was deleted since, what
 * the network's mailboxes hold, and the last class 0 message. */
static bool held, beside_changed;
/* A message couldn't be saved for another reason: told once, until one is saved again. */
static bool unsaved, unsaved_due;
static uint8_t waiting[TELEPHONY_SMS_WAITING_KINDS];
static unsigned waiting_told;
static struct telephony_sms flash;

/* A long message is told once it is whole, and one whose rest doesn't come after this time without
 * another part. Its parts follow each other within some 10 s, also on a call's slow channel; when
 * the network has to send one again it takes minutes, too long to say nothing. */
#define LATE_S 60
/* The parts not told yet, by digest, for the next start. */
#define UNTOLD SMS_DIR "/untold"
static uint32_t late[SMS_DAT_SLOTS]; /* when, in seconds() */
static bool untold;                  /* the file is there */

/* The parts of a long class 0 message, only in memory. */
#define FLASH_PARTS 8u
static struct flash_part {
	struct telephony_sms msg;
	struct sms_parts parts; /* total 0: not here */
} *flash_parts;
static uint32_t flash_late;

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
		return -EBADMSG;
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
		unread_valid = false;
		changed[slot] = msg->id;
	}
	return rc;
}

/* Never 0. */
static uint32_t seconds(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec + 1;
}

static void untold_save(void) {
	uint32_t digests[SMS_DAT_SLOTS];
	unsigned n = 0;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		if (late[i])
			digests[n++] = sms_book_digest(i);
	int rc = 0;
	if (n)
		rc = safefile_replace(UNTOLD, digests, n * sizeof(digests[0]));
	else if (untold && unlink(UNTOLD) < 0 && errno != ENOENT)
		rc = -errno;
	if (rc)
		printf("telephony: untold SMS parts not kept, error %d\n", rc);
	else
		untold = n != 0;
}

static bool untold_valid(const char *path, void *ctx) {
	struct stat st;
	(void)ctx;
	return !stat(path, &st) && st.st_size && st.st_size <= (off_t)sizeof(late) &&
	        st.st_size % (off_t)sizeof(late[0]) == 0;
}

static void untold_load(void) {
	uint32_t digests[SMS_DAT_SLOTS];
	memset(late, 0, sizeof(late));
	int fd = safefile_open(UNTOLD, untold_valid, NULL);
	if (fd < 0)
		return;
	ssize_t n = read(fd, digests, sizeof(digests));
	close(fd);
	untold = true;
	unsigned found = 0;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		for (ssize_t k = 0; ids[LEGACY + i] && k < n / (ssize_t)sizeof(digests[0]); k++)
			if (sms_book_digest(i) == digests[k]) {
				late[i] = seconds() + LATE_S;
				found++;
				break;
			}
	if (!found)
		untold_save();
}

/* A message was stored in slot, or a part of one. */
static void arrived(unsigned slot, bool part) {
	uint8_t set[SMS_DAT_SLOTS];
	bool dirty = late[slot], told = false;
	changed[LEGACY + slot] = ids[LEGACY + slot];
	late[slot] = 0;
	if (part && !sms_book_whole(slot) && !sms_book_loose(set) && set[slot]) {
		changed[LEGACY + slot] = 0;
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
			told |= i != slot && set[i] == set[slot] && !late[i];
		for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
			if (!told && set[i] == set[slot])
				late[i] = seconds() + LATE_S;
		dirty |= !told;
	}
	/* What is joined now has no id of its own. */
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		if (late[i] && !ids[LEGACY + i]) {
			late[i] = 0;
			dirty = true;
		}
	if (dirty)
		untold_save();
}

/* Announces one part of each message whose rest didn't come. */
static bool late_tell(void) {
	uint8_t set[SMS_DAT_SLOTS];
	uint32_t now = 0;
	bool looked = false;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		if (!late[i] || late[i] > (now ? now : (now = seconds())))
			continue;
		if (!looked && sms_book_loose(set))
			for (unsigned k = 0; k < SMS_DAT_SLOTS; k++)
				set[k] = (uint8_t)(k + 1);
		looked = true;
		late[i] = 0;
		if (!set[i])
			continue; /* read meanwhile */
		unsigned top = i;
		for (unsigned k = i + 1; k < SMS_DAT_SLOTS; k++)
			if (set[k] == set[i]) {
				late[k] = 0;
				if (ids[LEGACY + k] > ids[LEGACY + top])
					top = k;
			}
		changed[LEGACY + top] = ids[LEGACY + top];
	}
	return looked;
}

static void flash_show(const struct telephony_sms *msg) {
	uint32_t id = flash.id + 1;
	flash = *msg;
	flash.id = id;
	beside_changed = true;
}

/* Shows the parts that are here, in their order, with "…" for what is missing. */
static void flash_join(void) {
	struct sms_parts before = {0};
	const struct flash_part *any = flash_parts;
	while (!any->parts.total)
		any++;
	const unsigned total = any->parts.total;
	flash_show(&any->msg);
	flash.text[0] = 0;
	for (unsigned i = 0; i < total; i++) {
		static const struct sms_parts none;
		const struct flash_part *p = &flash_parts[i];
		bool here = p->parts.total;
		if (!here && i && !flash_parts[i - 1].parts.total)
			continue;
		if (!sms_dat_append(flash.text, sizeof(flash.text), &before, here ? p->msg.text : "…",
		            here ? &p->parts : &none))
			break;
	}
	free(flash_parts);
	flash_parts = NULL;
}

static void flash_arrived(const struct telephony_sms *msg, const struct sms_parts *parts) {
	const struct flash_part *any = NULL;
	for (unsigned i = 0; flash_parts && i < FLASH_PARTS && !any; i++)
		any = flash_parts[i].parts.total ? &flash_parts[i] : NULL;
	if (any && (any->parts.ref != parts->ref || any->parts.total != parts->total ||
	        any->parts.wide != parts->wide || strcmp(any->msg.number, msg->number)))
		flash_join();
	bool part = parts->total > 1 && parts->total <= FLASH_PARTS && parts->part &&
	        parts->part <= parts->total;
	if (part && !flash_parts)
		flash_parts = calloc(FLASH_PARTS, sizeof(*flash_parts));
	if (!part || !flash_parts) {
		flash_show(msg);
		return;
	}
	flash_parts[parts->part - 1] = (struct flash_part){*msg, *parts};
	flash_late = seconds() + LATE_S;
	for (unsigned i = 0; i < parts->total; i++)
		if (!flash_parts[i].parts.total)
			return;
	flash_join();
}

static int init(void) {
	if (ready)
		return 0;
	memset(ids, 0, sizeof(ids));
	newest = 0;
	for (unsigned slot = 0; slot < LEGACY; slot++) {
		char path[sizeof(SMS_DIR) + 16];
		path_for(path, slot);
		int rc = safefile_recover(path, valid, NULL);
		if (rc == -ENOENT)
			continue;
		if (rc < 0)
			return rc;
		struct telephony_sms msg;
		rc = load(path, &msg);
		/* New messages use SMS.dat. Preserve an invalid legacy file for recovery. */
		if (rc == -EBADMSG)
			continue;
		if (rc < 0)
			return rc;
		ids[slot] = msg.id;
		unread_valid = false;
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
	if (newest > UINT32_MAX - SMS_DAT_SLOTS)
		return -EOVERFLOW;
	int rc = sms_book_init(ids + LEGACY, &newest);
	if (rc < 0)
		return rc;
	ready = true;
	untold_load();
	return 0;
}

static int reindex(void);

/* After reindex(): the same message, by its contents, in its slot or in another one. */
static int find_again(unsigned slot) {
	uint32_t digest = sms_book_digest(slot - LEGACY);
	int rc = reindex();
	if (rc < 0)
		return rc;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++) {
		unsigned at = LEGACY + (slot - LEGACY + i) % SMS_DAT_SLOTS;
		if (ids[at] && sms_book_digest(at - LEGACY) == digest)
			return (int)at;
	}
	return -ENOENT;
}

static int insert(struct telephony_sms *msg, unsigned max_parts, bool report) {
	int rc = init();
	if (rc < 0)
		return rc;
	if (newest == UINT32_MAX)
		return -EOVERFLOW;
	msg->id = newest + 1;
	rc = siegsm_sms_split(msg->text, (uint16_t)msg->id, outgoing);
	if (rc < 0)
		return rc;
	if ((unsigned)rc > max_parts)
		return -E2BIG;
	total_parts = rc;
	sent_parts = 0;
	strcpy(destination, msg->number);
	/* TS 23.040 9.2.3.6: the last one used, also by the SIM's phones before, plus one. */
	int last = osmo_l23_sms_last_reference();
	bool own = last < 0;
	if (own)
		last = telephony_sms_reference();
	for (unsigned i = 0; i < total_parts; i++) {
		outgoing[i].reference = last + 1 + i;
		outgoing[i].request_report = report;
		outgoing[i].validity = osmo_l23_sms_validity();
	}
	rc = sms_book_submit(msg, outgoing, total_parts);
	if (rc == -ESTALE && (rc = reindex()) == 0) {
		msg->id = newest + 1;
		rc = sms_book_submit(msg, outgoing, total_parts);
	}
	if (rc < 0)
		return rc;
	newest = msg->id;
	if (own && telephony_sms_reference_keep(last + total_parts) < 0)
		printf("telephony: SMS reference not kept\n");
	ids[LEGACY + rc] = changed[LEGACY + rc] = msg->id;
	unread_valid = false;
	return 0;
}

static int change(uint32_t id, bool remove, bool report, int result) {
	unread_valid = false;
	int rc = init();
	if (rc < 0)
		return rc;
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		if (!id || ids[slot] != id)
			continue;
		if (slot >= LEGACY) {
			if (remove && sending == id)
				return -EBUSY;
			bool full = sms_book_full();
			rc = sms_book_change(slot - LEGACY, remove, report, result);
			if (rc == -ESTALE) {
				rc = find_again(slot);
				if (rc < 0)
					return rc;
				slot = (unsigned)rc;
				full = sms_book_full();
				rc = sms_book_change(slot - LEGACY, remove, report, result);
			}
			/* A full mailbox may have refused one before the last start. */
			if (!rc && remove && full)
				refused = true;
			if (!rc) {
				if (remove)
					ids[slot] = 0;
				changed[slot] = id;
				if (late[slot - LEGACY]) {
					late[slot - LEGACY] = 0;
					untold_save();
				}
			}
			return rc;
		}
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

/* SMS.dat was changed from outside (Files, OBEX, USB). Index it again: the ids of its messages
 * are new, except for the one being sent, whose result is still to come. */
static int reindex(void) {
	unread_valid = false;
	unsigned slot = LEGACY;
	while (slot < SLOTS && (!sending || ids[slot] != sending))
		slot++;
	uint32_t digest = slot < SLOTS ? sms_book_digest(slot - LEGACY) : 0;
	uint32_t fresh[SMS_DAT_SLOTS] = {0};
	if (newest > UINT32_MAX - 2 * SMS_DAT_SLOTS)
		return -EOVERFLOW;
	int rc = sms_book_init(fresh, &newest);
	if (rc < 0)
		return rc;
	if (slot < SLOTS && fresh[slot - LEGACY] && sms_book_digest(slot - LEGACY) == digest)
		fresh[slot - LEGACY] = sending;
	memcpy(ids + LEGACY, fresh, sizeof(fresh));
	memset(changed + LEGACY, 0, sizeof(fresh));
	beside_changed = true;
	untold_load();
	printf("telephony: SMS.dat changed outside, indexed again\n");
	return 0;
}

static int store(struct telephony_sms *msg, const uint8_t *record, bool part) {
	if (newest == UINT32_MAX)
		return -EOVERFLOW;
	msg->id = newest + 1;
	return sms_book_receive(msg, record, part ? ids + LEGACY : NULL);
}

static int put(struct telephony_sms *msg, const uint8_t *record, bool part, bool replace) {
	if (replace && newest < UINT32_MAX) {
		msg->id = newest + 1;
		int rc = sms_book_replace(msg, record, ids + LEGACY);
		if (rc != -ENOENT)
			return rc;
	}
	return store(msg, record, part);
}

_Static_assert((int)TELEPHONY_SMS_WAITING_KINDS == L23_WAITING_KINDS, "mailbox kinds");

static void waiting_changed(const struct sms_sort *sort) {
	uint8_t now[TELEPHONY_SMS_WAITING_KINDS];
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < TELEPHONY_SMS_WAITING_KINDS; i++)
		if (sort->kinds >> i & 1)
			waiting[i] = sort->count[i];
	memcpy(now, waiting, sizeof(now));
	waiting_told++;
	beside_changed = true;
	pthread_mutex_unlock(&lock);
	osmo_l23_waiting_keep(now);
}

/* What the SIM still had: told for the status bar's icon, with waiting_told left alone, which is the
 * notice's. */
static void waiting_read(const uint8_t count[L23_WAITING_KINDS]) {
	pthread_mutex_lock(&lock);
	beside_changed |= memcmp(waiting, count, sizeof(waiting)) != 0;
	memcpy(waiting, count, sizeof(waiting));
	pthread_mutex_unlock(&lock);
	telephony_status_wake();
}

unsigned telephony_sms_waiting(uint8_t count[TELEPHONY_SMS_WAITING_KINDS]) {
	pthread_mutex_lock(&lock);
	memcpy(count, waiting, sizeof(waiting));
	unsigned told = waiting_told;
	pthread_mutex_unlock(&lock);
	return told;
}

int telephony_sms_flash(struct telephony_sms *out) {
	if (!out)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	*out = flash;
	pthread_mutex_unlock(&lock);
	return out->id ? 0 : -ENOENT;
}

void telephony_sms_card_text(const char *text) {
	size_t n = strlen(text);

	if (n >= sizeof(flash.text)) {
		n = sizeof(flash.text) - 1;
		while (n && ((unsigned char)text[n] & 0xc0) == 0x80)
			n--;
	}
	pthread_mutex_lock(&lock);
	flash = (struct telephony_sms){.id = flash.id + 1, .number = "SIM"};
	memcpy(flash.text, text, n);
	beside_changed = true;
	pthread_mutex_unlock(&lock);
	telephony_status_wake();
}

static int receive(const uint8_t *sca, size_t sca_len, const uint8_t *tpdu, size_t bytes) {
	struct telephony_sms msg;
	struct sms_parts parts;
	uint8_t record[SMS_DAT_RECORD];
	int rc = sms_dat_deliver(record, sca, sca_len, tpdu, bytes, &msg, &parts);
	if (rc)
		return rc == SMS_DAT_DROP ? 0 : rc;
	struct sms_sort sort;
	sms_sort(tpdu, bytes, &sort);
	if (sort.kinds)
		waiting_changed(&sort);
	if (sort.drop)
		return 0;
	pthread_mutex_lock(&lock);
	if (sort.flash) {
		flash_arrived(&msg, &parts);
		pthread_mutex_unlock(&lock);
		return 0;
	}
	rc = init();
	if (!rc) {
		rc = put(&msg, record, parts.total > 1, sort.replace);
		if (rc == -ESTALE && (rc = reindex()) == 0)
			rc = put(&msg, record, parts.total > 1, sort.replace);
		if (rc >= 0) {
			ids[LEGACY + rc] = ++newest;
			unread_valid = false;
			arrived(rc, parts.total > 1);
			rc = 0;
		}
	}
	/* -ENOSPC tells the network to hold messages back until one is deleted here. A full /data
	 * says the same, and no deleted message would end it. */
	if (rc == -ENOSPC && !sms_book_full())
		rc = -EIO;
	if (rc == -ENOSPC) {
		refused = true;
		beside_changed |= !held;
		held = true;
	} else if (rc) {
		unsaved_due |= !unsaved;
	}
	unsaved = rc && rc != -ENOSPC;
	pthread_mutex_unlock(&lock);
	return rc;
}

static void result(uint32_t id, int error) {
	pthread_mutex_lock(&lock);
	if (id && id == sending) {
		if (!error && ++sent_parts < total_parts) {
			error = telephony_transmit_on() && telephony_radio_on() ?
			        osmo_l23_sms_send(id, destination, &outgoing[sent_parts]) : -EPERM;
			if (!error) {
				pthread_mutex_unlock(&lock);
				return;
			}
		}
		int rc = change(id, false, true, error);
		if (rc < 0)
			printf("telephony: SMS result storage error %d\n", rc);
		sending = 0;
	}
	pthread_mutex_unlock(&lock);
}

static bool can_submit(void) {
	return telephony_transmit_on() && telephony_radio_on();
}

void telephony_sms_start(void) {
	osmo_l23_waiting_callback(waiting_read);
	osmo_l23_sms_callbacks(receive, result, can_submit);
}

/* At each turn of the status thread, so a delete without service is told later. */
static void tell_room(void) {
	struct telephony_status status;
	pthread_mutex_lock(&lock);
	if (room && !sending && can_submit() && telephony_status(&status) == 0 &&
	        (status.registration == TELEPHONY_REGISTERED ||
	         status.registration == TELEPHONY_ROAMING))
		room = osmo_l23_sms_memory_available() != 0;
	pthread_mutex_unlock(&lock);
}

void telephony_sms_publish(struct bus *bus) {
	tell_room();
	if (!bus)
		return;
	pthread_mutex_lock(&lock);
	static bool looked;
	/* The book is read at once only if a part of the last run waits in it. */
	if (!looked && (!access(UNTOLD, F_OK) || !access(UNTOLD ".tmp", F_OK)))
		(void)init();
	looked = true;
	bool told = late_tell();
	if (flash_parts && flash_late <= seconds())
		flash_join();
	for (unsigned slot = 0; slot < SLOTS; slot++) {
		uint32_t id = changed[slot];
		if (id && bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_SMS, &id, sizeof(id)) >= 0)
			changed[slot] = 0;
	}
	uint32_t none = 0;
	if (beside_changed &&
	        bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_SMS, &none, sizeof(none)) >= 0)
		beside_changed = false;
	if (unsaved_due &&
	        bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_SMS_LOST, NULL, 0) >= 0)
		unsaved_due = false;
	if (told)
		untold_save();
	pthread_mutex_unlock(&lock);
}

int telephony_sms_wait(void) {
	pthread_mutex_lock(&lock);
	uint32_t next = flash_parts ? flash_late : 0;
	for (unsigned i = 0; i < SMS_DAT_SLOTS; i++)
		if (late[i] && (!next || late[i] < next))
			next = late[i];
	uint32_t now = next ? seconds() : 0;
	pthread_mutex_unlock(&lock);
	return !next ? -1 : next > now ? (int)(next - now) * 1000 : 1000;
}

bool telephony_sms_held(void) {
	pthread_mutex_lock(&lock);
	bool now = held;
	pthread_mutex_unlock(&lock);
	return now;
}

int telephony_sms_length(const char *text, unsigned *used, unsigned *limit) {
	return siegsm_sms_length(text, used, limit);
}

int telephony_sms_named(uint32_t id) {
	pthread_mutex_lock(&lock);
	int rc = init();
	if (!rc) {
		rc = -ENOENT;
		for (unsigned i = 0; id && i < SLOTS; i++) {
			if (ids[i] != id)
				continue;
			rc = i >= LEGACY && sms_book_named(i - LEGACY);
			break;
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_parts(const char *text) {
	return siegsm_sms_split(text, 0, NULL);
}

int telephony_sms_send(const char *number, const char *text, uint32_t *id) {
	return telephony_sms_submit(number, text, 1, id);
}

int telephony_sms_submit(const char *number, const char *text, unsigned max_parts, uint32_t *id) {
	return telephony_sms_submit_report(number, text, max_parts, false, id);
}

int telephony_sms_submit_report(const char *number, const char *text, unsigned max_parts,
        bool report, uint32_t *id) {
	struct telephony_sms msg = {.state = TELEPHONY_SMS_SENDING};
	if (!id || !number || !*number || strlen(number) > 20 || !text || !*text)
		return -EINVAL;
	const char *digits = number + (number[0] == '+');
	if (!*digits || digits[strspn(digits, "0123456789")])
		return -EINVAL;
	int rc = telephony_sms_parts(text);
	if (rc < 0)
		return rc;
	if ((unsigned)rc > max_parts)
		return -E2BIG;
	if (!telephony_transmit_on()) {
		telephony_diag_event(DIAG_SMS_REFUSED, "-EPERM (transmit off)");
		return -EPERM;
	}
	struct telephony_status status;
	if (!telephony_radio_on() || telephony_status(&status) != 0 ||
	        (status.registration != TELEPHONY_REGISTERED &&
	         status.registration != TELEPHONY_ROAMING)) {
		telephony_diag_event(DIAG_SMS_REFUSED, "-ENETDOWN (%s)",
		                     telephony_radio_on() ? "not registered" : "radio off");
		return -ENETDOWN;
	}
	rc = osmo_l23_fdn_check(number);
	if (rc) {
		telephony_diag_event(DIAG_SMS_REFUSED, "%d (fixed dialling)", rc);
		return rc;
	}
	strcpy(msg.number, number);
	strcpy(msg.text, text);
	time_t now = time(NULL);
	msg.time = now > 0 ? (uint32_t)now : 0;
	pthread_mutex_lock(&lock);
	rc = sending ? -EBUSY : insert(&msg, max_parts, report);
	if (rc == 0) {
		rc = osmo_l23_sms_send(msg.id, number, outgoing);
		if (rc < 0) {
			change(msg.id, false, true, rc);
		} else {
			*id = sending = msg.id;
		}
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

static int read_slot(unsigned slot, struct telephony_sms *out) {
	if (slot < LEGACY) {
		char path[sizeof(SMS_DIR) + 16];
		path_for(path, slot);
		return load(path, out);
	}
	int rc = sms_book_get(slot - LEGACY, out);
	if (!rc) {
		out->id = ids[slot];
		if (out->id == sending) {
			out->state = TELEPHONY_SMS_SENDING;
			out->error = 0;
		}
	}
	return rc;
}

static int select_slot(unsigned key, bool by_id, struct telephony_sms *out, bool *named) {
	int rc = init();
	if (rc)
		return rc;
	unsigned slot = SLOTS;
	if (by_id) {
		for (unsigned i = 0; key && i < SLOTS; i++)
			if (ids[i] == key) {
				slot = i;
				break;
			}
	} else {
		uint8_t ordered[SLOTS];
		unsigned n = 0;
		for (unsigned j = 0; j < SLOTS; j++) {
			if (!ids[j])
				continue;
			unsigned k = n++;
			while (k && ids[ordered[k - 1]] < ids[j]) {
				ordered[k] = ordered[k - 1];
				k--;
			}
			ordered[k] = j;
		}
		sms_book_gather(ordered, n, LEGACY);
		if (key < n)
			slot = ordered[key];
	}
	if (slot == SLOTS)
		return -ENOENT;
	rc = read_slot(slot, out);
	if (!rc && named)
		*named = slot >= LEGACY && sms_book_named(slot - LEGACY);
	return rc;
}

int telephony_sms_lookup(unsigned key, bool by_id, struct telephony_sms *out, bool *named) {
	if (!out)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = select_slot(key, by_id, out, named);
	if (rc == -ESTALE && (rc = reindex()) == 0)
		rc = select_slot(key, by_id, out, named);
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_get(unsigned index, struct telephony_sms *out) {
	return telephony_sms_lookup(index, false, out, NULL);
}

int telephony_sms_text(uint32_t id, char *text, size_t size) {
	if (!id || !text || !size)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = init();
	unsigned slot = 0;
	while (slot < SLOTS && ids[slot] != id)
		slot++;
	if (!rc && slot == SLOTS)
		rc = -ENOENT;
	if (!rc && slot >= LEGACY) {
		rc = sms_book_text(slot - LEGACY, text, size);
	} else if (!rc) {
		struct telephony_sms msg;
		rc = read_slot(slot, &msg);
		if (!rc && (size_t)snprintf(text, size, "%s", msg.text) >= size)
			rc = -ENOSPC;
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

unsigned telephony_sms_unread_count(void) {
	pthread_mutex_lock(&lock);
	if (!init() && !unread_valid) {
		struct telephony_sms msg;
		unsigned n = 0;
		bool valid = true;
		for (unsigned i = 0; i < SLOTS; i++) {
			if (!ids[i])
				continue;
			if (read_slot(i, &msg)) {
				valid = false;
				break;
			}
			n += msg.unread;
		}
		if (valid) {
			unread_cached = n;
			unread_valid = true;
		}
	}
	unsigned count = unread_cached;
	pthread_mutex_unlock(&lock);
	return count;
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
	if (!rc && refused && !sms_book_full()) {
		refused = false;
		room = true;
		beside_changed |= held;
		held = false;
		telephony_status_wake();
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_sms_sim_copy(uint32_t id, uint32_t *ticket) {
	if (!id || !ticket)
		return -EINVAL;
	_Static_assert(SMS_DAT_RECORD == L23_SIM_SMS_SIZE + 2, "EF-SMS size");
	uint8_t *raw = NULL;
	pthread_mutex_lock(&lock);
	int rc = init();
	if (!rc) {
		rc = -ENOENT;
		for (unsigned i = 0; i < SLOTS; i++) {
			if (ids[i] != id)
				continue;
			if (sending == id)
				rc = -EBUSY;
			else if (i < LEGACY)
				rc = -ENOTSUP;
			else
				rc = sms_book_export(i - LEGACY, &raw);
			if (rc == -ESTALE && (rc = find_again(i)) >= 0)
				rc = sms_book_export((unsigned)rc - LEGACY, &raw);
			break;
		}
	}
	pthread_mutex_unlock(&lock);
	if (rc < 0)
		return rc;
	rc = osmo_l23_sim_sms_append(raw, rc, ticket);
	if (rc)
		free(raw);
	return rc;
}

int telephony_sms_sim_result(uint32_t ticket) {
	return osmo_l23_sim_sms_result(ticket);
}

int telephony_sms_sim_start(unsigned record, uint32_t *ticket) {
	return osmo_l23_sim_sms_start(record, ticket);
}

int telephony_sms_sim_poll(uint32_t ticket, struct telephony_sms *out) {
	if (!out)
		return -EINVAL;
	_Static_assert(SMS_DAT_RECORD == L23_SIM_SMS_SIZE + 2, "SIM record size");
	uint8_t slot[SMS_DAT_RECORD] = {0x11, 0x11};
	int rc = osmo_l23_sim_sms_poll(ticket, slot + 2, NULL);
	if (rc)
		return rc;
	if (!(slot[2] & 1))
		return -ENOENT;
	struct sms_parts parts;
	return sms_dat_decode(slot, out, &parts);
}

/* The SIM list has its own storage and links. Build the index only
 * after reading every slot, since the last can duplicate an earlier part. */
struct telephony_sms_reader {
	uint32_t ticket;
	unsigned count, loaded, cursor;
	int error;
	uint8_t (*slots)[SMS_DAT_RECORD];
	struct sms_book_entry *links;
};

void telephony_sms_sim_close(struct telephony_sms_reader *r) {
	if (!r)
		return;
	free(r->links);
	free(r->slots);
	free(r);
}

static int card_load(struct telephony_sms_reader *r) {
	uint8_t raw[L23_SIM_SMS_SIZE];
	unsigned count;
	if (!r->ticket) {
		int rc = osmo_l23_sim_sms_start(1, &r->ticket);
		return rc ? rc : -EAGAIN;
	}
	int rc = osmo_l23_sim_sms_poll(r->ticket, raw, &count);
	if (rc)
		return rc;
	if (!count || count > 254 || (r->loaded && count != r->count))
		return -EIO;
	if (!r->loaded) {
		r->count = count;
		r->slots = calloc(count, sizeof(*r->slots));
		r->links = calloc(count, sizeof(*r->links));
		if (!r->slots || !r->links)
			return -ENOMEM;
	}
	uint8_t *slot = r->slots[r->loaded++];
	slot[0] = slot[1] = 0x11;
	memcpy(slot + 2, raw, sizeof(raw));
	if (r->loaded == r->count)
		return sms_book_index_card(r->slots, r->count, r->links);
	rc = osmo_l23_sim_sms_start(r->loaded + 1, &r->ticket);
	return rc ? rc : -EAGAIN;
}

int telephony_sms_sim_next(struct telephony_sms_reader **reader, struct telephony_sms *out) {
	if (!reader || !out)
		return -EINVAL;
	if (!*reader) {
		*reader = calloc(1, sizeof(**reader));
		if (!*reader)
			return -ENOMEM;
	}
	struct telephony_sms_reader *r = *reader;
	if (r->error)
		return r->error;
	if (!r->count || r->loaded < r->count) {
		int rc = card_load(r);
		if (rc && rc != -EAGAIN)
			r->error = rc;
		if (rc)
			return rc;
	}
	while (r->cursor < r->count && r->links[r->cursor].free)
		r->cursor++;
	if (r->cursor == r->count)
		return -ENOENT;
	unsigned i = r->cursor++;
	struct sms_parts parts;
	if (sms_dat_decode(r->slots[i], out, &parts))
		return -ENOTSUP;
	struct sms_parts last = parts;
	while (r->links[i].next) {
		struct telephony_sms part;
		i = r->links[i].next - 1;
		if (sms_dat_decode(r->slots[i], &part, &parts) ||
		        !sms_dat_append(out->text, sizeof(out->text), &last, part.text, &parts))
			return -EINVAL;
		out->unread |= part.unread;
	}
	return r->cursor;
}
