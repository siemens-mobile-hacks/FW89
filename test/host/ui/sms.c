/* SPDX-License-Identifier: MIT */
/* A mailbox in memory for the contacts walk: the host SDK has no SMS service. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/sms.h>

uint32_t sms_arrive(const char *number, const char *text);

static struct fw89_sms box[16];
static unsigned count;
static uint32_t last;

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
	box[0] = (struct fw89_sms){.id = ++last, .state = state, .unread = state == FW89_SMS_INBOX};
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
	*id = add(number, text, FW89_SMS_SENT);
	return 0;
}
