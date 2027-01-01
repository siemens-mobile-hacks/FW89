/* SPDX-License-Identifier: MIT */
/* Message waiting by TP-DCS (TS 23.038 section 4), by the user data header (TS 23.040 9.2.3.24.2)
 * and by CPHS's special sender; class 0; and the replace types (TS 23.040 9.2.3.9). */
#include <string.h>

#include <siegsm/sms.h>

#include "sms_sort.h"

#define UNKNOWN 0xff

static void tell(struct sms_sort *out, unsigned kind, uint8_t count) {
	out->kinds |= (uint8_t)(1u << kind);
	out->count[kind] = count;
}

/* True when an element was there; *keep when one asks to store the text. */
static bool header(const uint8_t *ud, size_t n, struct sms_sort *out, bool *keep) {
	bool found = false;
	size_t end = n ? 1u + ud[0] : 0;

	if (end > n)
		return false;
	for (size_t i = 1; i + 2 <= end && i + 2 + ud[i + 1] <= end; i += 2u + ud[i + 1]) {
		if (ud[i] != 1 || ud[i + 1] < 2 || (ud[i + 2] & 0x7f) >= TELEPHONY_SMS_WAITING_KINDS)
			continue;
		tell(out, ud[i + 2] & 0x7f, ud[i + 3]);
		*keep |= ud[i + 2] >> 7;
		found = true;
	}
	return found;
}

static bool class_0(uint8_t dcs) {
	return ((dcs & 0x90) == 0x10 || (dcs & 0xf0) == 0xf0) && !(dcs & 3);
}

void sms_sort(const uint8_t *tpdu, size_t len, struct sms_sort *out) {
	*out = (struct sms_sort){0};
	size_t pid = len < 3 ? len : 3u + (tpdu[1] + 1u) / 2;
	if (len < pid + 10 || (tpdu[0] & 3))
		return;
	const uint8_t *address = tpdu + 1, *ud = tpdu + pid + 10;
	size_t there = len - pid - 10;
	uint8_t dcs = tpdu[pid + 1], udl = there ? tpdu[pid + 9] : 0;
	bool by_dcs = (dcs & 0xf4) == 0xc0 || (dcs & 0xf4) == 0xd0 || (dcs & 0xf4) == 0xe0;
	/* The sender is two octets: on or off, with the line in bit 7, and what it is about. */
	bool by_cphs = address[0] == 4 && address[1] == 0xd0 && (address[2] & 0x7e) == 0x10 &&
	               !(address[3] & 0x3f);
	bool keep_header = false, keep_dcs = by_dcs && (dcs & 0xf0) != 0xc0;

	if (by_dcs)
		tell(out, dcs & 3, dcs & 8 ? UNKNOWN : 0);
	bool by_header = (tpdu[0] & 0x40) && header(ud, there, out, &keep_header);
	if (by_cphs && !(address[2] & 0x80))
		tell(out, TELEPHONY_SMS_WAITING_VOICE, address[2] & 1 ? UNKNOWN : 0);

	if (by_header)
		out->drop = !keep_header && !keep_dcs;
	else if (by_cphs)
		out->drop = !udl || (udl == 1 && siegsm_sms_coding(dcs) != SIEGSM_SMS_UCS2 &&
		                            (ud[0] & 0x7f) == ' ');
	else
		out->drop = by_dcs && !keep_dcs;
	out->flash = class_0(dcs);
	out->replace = (tpdu[pid] >= 0x41 && tpdu[pid] <= 0x47) || tpdu[pid] == 0x5f;
}
