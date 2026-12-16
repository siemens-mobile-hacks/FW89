/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>

#include <siegsm/cbch.h>
#include <telephony/broadcast.h>

int telephony_broadcast_subscribe(const uint16_t *topics, unsigned count) {
	struct siegsm_cbch_filter filters[TELEPHONY_BROADCAST_TOPICS];
	if (count > TELEPHONY_BROADCAST_TOPICS || (count && !topics))
		return -EINVAL;
	for (unsigned i = 0; i < count; i++)
		filters[i] = (struct siegsm_cbch_filter){.first = topics[i], .last = topics[i],
		        .languages = SIEGSM_CBCH_ALL_LANGUAGES};
	return siegsm_cbch_subscribe(count ? filters : NULL, count);
}

int telephony_broadcast_topics(uint16_t *topics, unsigned capacity) {
	if (!topics)
		return -EINVAL;
	struct siegsm_cbch_filter filters[TELEPHONY_BROADCAST_TOPICS];
	int n = siegsm_cbch_filters(filters, TELEPHONY_BROADCAST_TOPICS);
	if (n < 0)
		return n;
	if ((unsigned)n > capacity)
		return -ENOSPC;
	for (int i = 0; i < n; i++)
		topics[i] = filters[i].first;
	return n;
}

int telephony_broadcast_read(unsigned page, struct telephony_broadcast *out) {
	if (!out)
		return -EINVAL;
	struct siegsm_cbch_page msg;
	int rc = siegsm_cbch_read(page, &msg);
	if (rc)
		return rc;
	size_t n = strlen(msg.text);
	if (n >= sizeof(out->text))
		return -EOVERFLOW;
	out->id = msg.id;
	out->serial = msg.serial;
	out->page = msg.page;
	out->pages = msg.pages;
	out->dcs = msg.dcs;
	memcpy(out->text, msg.text, n + 1);
	return 0;
}
