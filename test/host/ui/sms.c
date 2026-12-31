/* SPDX-License-Identifier: MIT */
/* A mailbox in memory for the contacts walk: the host SDK has no SMS service. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/sms.h>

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
		box[i].time -= 3600;
	box[0] = (struct fw89_sms){.id = ++last, .time = 1796724480, .state = state, .unread = state == FW89_SMS_INBOX};
	snprintf(box[0].number, sizeof(box[0].number), "%s", number);
	snprintf(box[0].text, sizeof(box[0].text), "%s", text);
	return last;
}

uint32_t sms_arrive(const char *number, const char *text) {
	return add(number, text, FW89_SMS_INBOX);
}

int __wrap_fw89_sms_get(unsigned index, struct fw89_sms *out) {
	if (index >= count)
		return -ENOENT;
	*out = box[index];
	return 0;
}

int __wrap_fw89_sms_named(uint32_t id) {
	const struct fw89_sms *m = by_id(id);
	return !m ? -ENOENT : m->number[strspn(m->number, "+0123456789")] != 0;
}

int __wrap_fw89_sms_read(uint32_t id) {
	struct fw89_sms *m = by_id(id);
	if (!m)
		return -ENOENT;
	m->unread = false;
	return 0;
}

int __wrap_fw89_sms_length(const char *text, unsigned *used, unsigned *limit) {
	*used = (unsigned)strlen(text);
	*limit = 160;
	return 0;
}

int __wrap_fw89_sms_parts(const char *text) {
	(void)text;
	return 1;
}

int __wrap_fw89_sms_submit_report(
        const char *number, const char *text, unsigned max_parts, bool report, uint32_t *id) {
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

bool __wrap_fw89_sms_held(void) {
	return held;
}

unsigned __wrap_fw89_sms_waiting(uint8_t count[FW89_SMS_WAITING_KINDS]) {
	memcpy(count, waiting, sizeof(waiting));
	return told;
}

int __wrap_fw89_sms_flash(struct fw89_sms *out) {
	*out = flash;
	return flash.id ? 0 : -ENOENT;
}

/* "sending", then "failed" or "accepted"; "interrupted". "newest": its event again. "offline": no send is
   taken. "full", "room": the mailbox. "fail",
   "work": the next sends. "flash:TEXT": a class 0 message. "waiting:V,F,E,O": the network's
   mailboxes. */
uint32_t sms_command(const char *what) {
	/* A part of a long message came after it, and isn't told yet. */
	if (!strcmp(what, "behind")) {
		uint32_t id = add("1003", "Whole", FW89_SMS_INBOX);
		add("1004", "Part", FW89_SMS_INBOX);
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
	} else if (!strcmp(what, "offline")) {
		offline = true;
	} else if (!strcmp(what, "full") || !strcmp(what, "room"))
		held = what[0] == 'f';
	else
		fail = what[0] == 'f';
	return 0;
}
