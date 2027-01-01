/* SPDX-License-Identifier: MIT */
/* A mailbox in memory for the contacts walk: the host SDK has no SMS service. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/system/sms.h>

uint32_t sms_arrive(const char *number, const char *text);
uint32_t sms_command(const char *what);
void sdk_ui_sms_queued(uint32_t id);

static struct fw89_sms box[16];
static unsigned count;
static uint32_t last;
static bool held, fail, offline;
static uint8_t waiting[FW89_SMS_WAITING_KINDS];
static unsigned told;
static struct fw89_sms flash;
static char longer[FW89_SMS_TEXT_MAX]; /* the whole text of the last long message, longer_id */
static uint32_t longer_id;

static struct fw89_sms *by_id(uint32_t id) {
	for (unsigned i = 0; i < count; i++)
		if (box[i].id == id)
			return &box[i];
	return NULL;
}

static uint32_t add(const char *number, const char *text, uint8_t state) {
	if (count == sizeof(box) / sizeof(box[0]))
		count--;
	memmove(box + 1, box, count++ * sizeof(box[0]));
	/* The newest at 2026-12-08 10:08, the walk's clock, and an hour less for each one before. */
	for (unsigned i = 1; i < count; i++)
		box[i].unix_time -= 3600;
	box[0] = (struct fw89_sms){.sender_is_name = number[strspn(number, "+0123456789")] != 0, .id = ++last, .unix_time = 1796724480, .state = state, .unread = state == FW89_SMS_RECEIVED};
	snprintf(box[0].number, sizeof(box[0].number), "%s", number);
	snprintf(box[0].text, sizeof(box[0].text), "%s", text);
	return last;
}

uint32_t sms_arrive(const char *number, const char *text) {
	uint32_t id = add(number, text, FW89_SMS_RECEIVED);
	if (strlen(text) > strlen(box[0].text)) {
		longer_id = id;
		snprintf(longer, sizeof(longer), "%s", text);
	}
	return id;
}

int __wrap_fw89_sms_get_text(uint32_t id, char *buf, size_t len) {
	const struct fw89_sms *m = by_id(id);
	if (!m)
		return -ENOENT;
	return (size_t)snprintf(buf, len, "%s", id == longer_id ? longer : m->text) < len ? 0 : -ENOSPC;
}

int __wrap_fw89_sms_get_by_index(unsigned index, struct fw89_sms *out) {
	if (index >= count)
		return -ENOENT;
	*out = box[index];
	return 0;
}

int __wrap_fw89_sms_get_by_id(uint32_t id, struct fw89_sms *out) {
	const struct fw89_sms *m = by_id(id);
	if (!m)
		return -ENOENT;
	*out = *m;
	return 0;
}

int __wrap_fw89_sms_mark_read(uint32_t id) {
	struct fw89_sms *m = by_id(id);
	if (!m)
		return -ENOENT;
	m->unread = false;
	return 0;
}

/* As the SDK's, but only ASCII is of the GSM alphabet. */
int __wrap_fw89_sms_get_length(const char *text, struct fw89_sms_length *out) {
	unsigned n = 0;
	bool gsm = true;
	for (const char *p = text; *p; p++) {
		n += (*p & 0xc0) != 0x80;
		gsm &= !(*p & 0x80);
	}
	unsigned one = gsm ? 160 : 70, more = gsm ? 152 : 66, parts = n <= one ? 1 : (n + more - 1) / more;
	*out = (struct fw89_sms_length){n, parts > 1 ? parts * more : one, parts, gsm};
	return strlen(text) > 480 ? -E2BIG : 0;
}

int __wrap_fw89_sms_submit_parts(
        const char *number, const char *text, unsigned max_parts, uint32_t report, uint32_t *id) {
	(void)max_parts;
	(void)report;
	if (offline)
		return -ENETDOWN;
	*id = add(number, text, fail ? FW89_SMS_FAILED : FW89_SMS_SENT);
	sdk_ui_sms_queued(*id);
	return 0;
}

int __wrap_fw89_sms_delete(uint32_t id) {
	struct fw89_sms *m = by_id(id);
	if (!m)
		return -ENOENT;
	memmove(m, m + 1, (size_t)(box + --count - m) * sizeof(*m));
	return 0;
}

bool __wrap_fw89_sms_is_waiting_for_space(void) {
	return held;
}

unsigned __wrap_fw89_sms_get_mailbox_counts(uint8_t count[FW89_SMS_WAITING_KINDS]) {
	memcpy(count, waiting, sizeof(waiting));
	return told;
}

int __wrap_fw89_sms_get_flash_message(struct fw89_sms *out) {
	*out = flash;
	return flash.id ? 0 : -ENOENT;
}

/* "sending", then "failed" or "accepted"; "interrupted". "newest": its event again. "offline": no send is
   taken. "full", "room": the mailbox. "fail",
   "work": the next sends. "flash:TEXT": a class 0 message. "waiting:V,F,E,O": the network's
   mailboxes, "sim-waiting:V,F,E,O" what the SIM had of them at the start. */
uint32_t sms_command(const char *what) {
	/* A part of a long message came after it, and isn't told yet. */
	if (!strcmp(what, "behind")) {
		uint32_t id = add("1003", "Whole", FW89_SMS_RECEIVED);
		add("1004", "Part", FW89_SMS_RECEIVED);
		return id;
	}
	/* A message goes out ("sending") and fails; "interrupted" failed in the run before. */
	if (!strcmp(what, "sending"))
		return add("+79161234567", "On its way", FW89_SMS_SENDING);
	if (!strcmp(what, "interrupted"))
		return add("1005", "Long ago", FW89_SMS_FAILED);
	if (!strcmp(what, "failed") || !strcmp(what, "accepted")) {
		for (unsigned i = 0; i < count; i++) {
			if (box[i].state != FW89_SMS_SENDING)
				continue;
			box[i].state = what[0] == 'f' ? FW89_SMS_FAILED : FW89_SMS_SENT;
			return box[i].id;
		}
	}
	if (!strcmp(what, "newest"))
		return last;
	if (!strncmp(what, "flash:", 6)) {
		flash.id++;
		snprintf(flash.number, sizeof(flash.number), "+79161234567");
		snprintf(flash.text, sizeof(flash.text), "%s", what + 6);
	} else if (sscanf(what, "waiting:%hhu,%hhu,%hhu,%hhu", &waiting[0], &waiting[1], &waiting[2],
	                   &waiting[3]) == 4) {
		told++;
	} else if (sscanf(what, "sim-waiting:%hhu,%hhu,%hhu,%hhu", &waiting[0], &waiting[1],
	                   &waiting[2], &waiting[3]) == 4) {
		return 0;
	} else if (!strcmp(what, "offline")) {
		offline = true;
	} else if (!strcmp(what, "full") || !strcmp(what, "room"))
		held = what[0] == 'f';
	else
		fail = what[0] == 'f';
	return 0;
}
