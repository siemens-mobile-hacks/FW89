/* SPDX-License-Identifier: MIT */
/* SMS.dat holds 176-byte SIM-style SMS records with a two-byte slot marker.
 * Only touch known text messages. Other records may belong to stock applications. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <siegsm/sms.h>
#include "sms_dat.h"

_Static_assert(sizeof(struct sms_dat) == 17802, "SMS.dat layout");

bool sms_dat_empty(const uint8_t *slot) {
	unsigned start = slot[0] == 0x11 && slot[1] == 0x11 && !slot[2] ? 3 : 0;
	for (unsigned i = start; i < SMS_DAT_RECORD; i++)
		if (slot[i] != 0xff)
			return false;
	return true;
}

void sms_dat_clear(uint8_t *slot) {
	memset(slot, 0xff, SMS_DAT_RECORD);
	slot[0] = slot[1] = 0x11;
	slot[2] = 0;
}

static int decimal(unsigned b) {
	unsigned lo = b & 15, hi = b >> 4;
	return lo > 9 || hi > 9 ? -1 : (int)(lo * 10 + hi);
}

static uint32_t timestamp(const uint8_t *s) {
	static const unsigned days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
	int year = decimal(s[0]), month = decimal(s[1]), day = decimal(s[2]);
	int hour = decimal(s[3]), min = decimal(s[4]), sec = decimal(s[5]);
	int zone = decimal(s[6] & 0xf7);
	if (year < 0 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 ||
	        min < 0 || min > 59 || sec < 0 || sec > 59 || zone < 0)
		return 0;
	year += year < 70 ? 2000 : 1900;
	if ((unsigned)day > days[month - 1] + (month == 2 && year % 4 == 0))
		return 0;
	/* The only century in 1970..2069 is a leap year. */
	int n = day - 1;
	for (int y = 1970; y < year; y++)
		n += 365 + (y % 4 == 0);
	for (int m = 1; m < month; m++)
		n += days[m - 1] + (m == 2 && year % 4 == 0);
	int64_t stamp = (((int64_t)n * 24 + hour) * 60 + min) * 60 + sec;
	stamp += (s[6] & 8 ? 1 : -1) * zone * 900;
	return stamp > 0 ? (uint32_t)stamp : 0;
}

static uint8_t swapped(unsigned value) {
	return (uint8_t)(value % 10 * 16 + value / 10);
}

static int address(const uint8_t *src, struct telephony_sms *out) {
	unsigned digits = src[0], ton = (src[1] >> 4) & 7;
	if (!digits || digits > 20)
		return -EINVAL;
	if (ton == 5) {
		/* Alphanumeric TP addresses count useful semi-octets. */
		int rc = siegsm_sms_decode(0, digits * 4 / 7, src + 2, (digits + 1) / 2, out->text);
		if (rc || !*out->text || strlen(out->text) >= sizeof(out->number))
			return -EINVAL;
		strcpy(out->number, out->text);
		return 0;
	}
	char *p = out->number;
	if (ton == 1)
		*p++ = '+';
	for (unsigned i = 0; i < digits; i++) {
		unsigned d = (src[2 + i / 2] >> (4 * (i % 2))) & 15;
		if (d > 9)
			return -EINVAL;
		*p++ = (char)('0' + d);
	}
	*p = 0;
	return 0;
}

static int body(const uint8_t *p, unsigned available, unsigned udl, uint8_t dcs, bool udhi,
        struct telephony_sms *out, struct sms_parts *parts) {
	/* Without a class indication the low two DCS bits are reserved. */
	if (dcs < 16)
		dcs &= 0xfc;
	bool ucs = dcs == 8 || (dcs & 0xfc) == 0x18 || (dcs & 0xf0) == 0xe0;
	unsigned bytes = ucs ? udl : (udl * 7 + 7) / 8;
	if (bytes > 140 || bytes > available)
		return -EINVAL;
	uint8_t shifted[140];
	if (udhi) {
		if (!bytes || p[0] >= bytes)
			return -EINVAL;
		unsigned header = 1 + p[0];
		for (unsigned j = 1; j < header;) {
			if (header - j < 2 || p[j + 1] > header - j - 2)
				return -EINVAL;
			unsigned type = p[j], len = p[j + 1];
			j += 2;
			if (type == 0 || type == 8) {
				if (parts->total || len != (type ? 4u : 3u))
					return -EINVAL;
				parts->wide = type == 8;
				parts->dcs = dcs;
				parts->ref = type ? (p[j] << 8) | p[j + 1] : p[j];
				parts->total = p[j + len - 2];
				parts->part = p[j + len - 1];
				if (!parts->part || parts->part > parts->total)
					return -EINVAL;
			} else if (type == 4 || type == 5 || type == 0x24 || type == 0x25) {
				return -ENOTSUP; /* application data or national language shift */
			}
			j += len;
		}
		unsigned skip = ucs ? header : (header * 8 + 6) / 7;
		if (skip > udl)
			return -EINVAL;
		udl -= skip;
		p += header;
		bytes -= header;
		if (!ucs && skip * 7 > header * 8) {
			unsigned shift = skip * 7 - header * 8;
			for (unsigned i = 0; i < bytes; i++) {
				unsigned next = i + 1 < bytes ? p[i + 1] : 0;
				shifted[i] = (p[i] >> shift) | (next << (8 - shift));
			}
			p = shifted;
		}
	}
	return siegsm_sms_decode(dcs, udl, p, bytes, out->text);
}

/* TS 23.040 9.2.2.3. TP-MR can wrap or be reused after reboot.
 * Keep the report independent, including the exact status and discharge time. */
static int status_report(const uint8_t *p, size_t len, bool padded, struct telephony_sms *out) {
	if (len < 4 || !p[2] || p[2] > 20 || (p[0] & 0x20)) /* SMS-COMMAND report */
		return -EINVAL;
	size_t addr_end = 4 + (p[2] + 1u) / 2;
	size_t end = addr_end + 15; /* TP-SCTS, TP-DT and TP-ST */
	if (len < end || address(p + 2, out))
		return -EINVAL;
	out->time = timestamp(p + addr_end + 7);
	uint8_t st = p[end - 1];
	if (len > end && !(padded && p[end] == 0xff)) {
		uint8_t pi = p[end++], dcs = 0;
		if (pi & 0xf8)
			return -ENOTSUP;
		if (pi & 1)
			end++;
		if (pi & 2) {
			if (end >= len)
				return -EINVAL;
			dcs = p[end++];
		}
		if (pi & 4) {
			if (end >= len)
				return -EINVAL;
			unsigned udl = p[end++];
			if (dcs != 0 && dcs != 4 && dcs != 8)
				return -ENOTSUP;
			size_t bytes = dcs ? udl : (udl * 7 + 7) / 8;
			if (bytes > 140)
				return -EINVAL;
			end += bytes;
		}
	}
	if (end > len || (!padded && end != len))
		return -EINVAL;
	out->state = st == 0 ? TELEPHONY_SMS_DELIVERED :
	        st >= 0x20 && st < 0x40 ? TELEPHONY_SMS_REPORT_PENDING :
	        st >= 0x40 && st < 0x80 ? TELEPHONY_SMS_REPORT_FAILED : TELEPHONY_SMS_REPORT_OTHER;
	snprintf(out->text, sizeof(out->text), "TP-MR %u  TP-ST %02X", p[1], st);
	return 0;
}

int sms_dat_decode(const uint8_t *slot, struct telephony_sms *out, struct sms_parts *parts) {
	*out = (struct telephony_sms){0};
	*parts = (struct sms_parts){0};
	if (slot[0] != 0x11 || slot[1] != 0x11 || slot[3] > 12)
		return -ENOTSUP;
	uint8_t flag = slot[2];
	if (flag != 1 && flag != 3 && flag != 5 && flag != 7)
		return -ENOTSUP;
	bool submit = flag >= 5;
	const uint8_t *p = slot + 4 + slot[3];
	uint8_t first = *p++;
	if (!submit && (first & 3) == 2) {
		out->unread = flag == 3;
		return status_report(p - 1, slot + SMS_DAT_RECORD - (p - 1), true, out);
	}
	if ((first & 3) != (unsigned)submit)
		return -ENOTSUP;
	if (submit)
		p++; /* TP-MR */
	if (address(p, out))
		return -EINVAL;
	p += 2 + (p[0] + 1) / 2;
	p++; /* TP-PID */
	uint8_t dcs = *p++;
	if (submit) {
		static const uint8_t lengths[] = {0, 7, 1, 7};
		p += lengths[(first >> 3) & 3];
		out->state = flag == 5 ? TELEPHONY_SMS_SENT : TELEPHONY_SMS_FAILED;
	} else {
		out->state = TELEPHONY_SMS_INBOX;
		out->unread = flag == 3;
		out->time = timestamp(p);
		p += 7;
	}
	uint8_t udl = *p++;
	return body(p, (unsigned)(slot + SMS_DAT_RECORD - p), udl, dcs, first & 64, out, parts);
}

/* SMS-DELIVER on the wire has no slot padding. Validate the actual TPDU
 * extent before decoding, including the header septets counted in TP-UDL. */
int sms_dat_deliver(uint8_t *slot, const uint8_t *sca, size_t sca_len, const uint8_t *tpdu,
        size_t len, struct telephony_sms *msg, struct sms_parts *parts) {
	if (!sca || !sca_len || sca_len > 12 || !tpdu || len < 3 ||
	        len > SMS_DAT_RECORD - 4 - sca_len)
		return -EINVAL;
	if ((tpdu[0] & 3) == 2) {
		*msg = (struct telephony_sms){.unread = true};
		*parts = (struct sms_parts){0};
		int rc = status_report(tpdu, len, false, msg);
		if (rc)
			return rc;
		sms_dat_clear(slot);
		slot[2] = 3;
		slot[3] = sca_len;
		memcpy(slot + 4, sca, sca_len);
		memcpy(slot + 4 + sca_len, tpdu, len);
		return 0;
	}
	if (!tpdu[1] || tpdu[1] > 20)
		return -EINVAL;
	size_t pid = 3 + (tpdu[1] + 1) / 2;
	if (len < pid + 10)
		return -EINVAL;
	if ((tpdu[0] & 3) != 0 || tpdu[pid] != 0)
		return -ENOTSUP;
	uint8_t dcs = tpdu[pid + 1], udl = tpdu[pid + 9];
	bool ucs = (dcs & 0xfc) == 8 || (dcs & 0xfc) == 0x18 || (dcs & 0xf0) == 0xe0;
	size_t bytes = ucs ? udl : (udl * 7 + 7) / 8;
	if (bytes > 140 || bytes != len - pid - 10)
		return -EINVAL;
	sms_dat_clear(slot);
	slot[2] = 3;
	slot[3] = sca_len;
	memcpy(slot + 4, sca, sca_len);
	memcpy(slot + 4 + sca_len, tpdu, len);
	int rc = sms_dat_decode(slot, msg, parts);
	return !rc && !msg->text[0] ? -EINVAL : rc;
}

int sms_dat_encode(uint8_t *slot, const struct telephony_sms *msg) {
	struct siegsm_sms_data data;
	int rc = siegsm_sms_encode(msg->text, &data);
	return rc ? rc : sms_dat_part(slot, msg, &data);
}

int sms_dat_part(uint8_t *slot, const struct telephony_sms *msg, const struct siegsm_sms_data *data) {
	bool submit = msg->state != TELEPHONY_SMS_INBOX;
	bool international = msg->number[0] == '+';
	const char *number = msg->number + international;
	size_t digits = strlen(number);
	if (!digits || digits > 20)
		return -EINVAL;
	sms_dat_clear(slot);
	slot[2] = submit ? (msg->state == TELEPHONY_SMS_SENT ? 5 : 7) : (msg->unread ? 3 : 1);
	uint8_t *p = slot + 3;
	*p++ = 1; /* no SMSC supplied for a locally encoded record */
	*p++ = 0x81;
	*p++ = (submit ? (data->request_report ? 0x31 : 0x11) : 4) | (data->udhi ? 0x40 : 0);
	if (submit)
		*p++ = data->reference;
	*p++ = (uint8_t)digits;
	*p++ = international ? 0x91 : 0x81;
	for (unsigned i = 0; i < digits; i++) {
		if (number[i] < '0' || number[i] > '9')
			return -EINVAL;
		if (i % 2)
			*p = (*p & 15) | ((number[i] - '0') << 4);
		else
			*p = 0xf0 | (number[i] - '0');
		if (i % 2 || i + 1 == digits)
			p++;
	}
	*p++ = 0;
	*p++ = data->dcs;
	if (submit) {
		*p++ = 0xa7;
	} else {
		time_t t = msg->time;
		struct tm tm;
		if (!gmtime_r(&t, &tm))
			return -ERANGE;
		*p++ = swapped(tm.tm_year % 100);
		*p++ = swapped(tm.tm_mon + 1);
		*p++ = swapped(tm.tm_mday);
		*p++ = swapped(tm.tm_hour);
		*p++ = swapped(tm.tm_min);
		*p++ = swapped(tm.tm_sec);
		*p++ = 0;
	}
	*p++ = data->udl;
	memcpy(p, data->data, data->dcs ? data->udl : (7 * data->udl + 7) / 8);
	return 0;
}
