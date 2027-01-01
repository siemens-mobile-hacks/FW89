/* SPDX-License-Identifier: MIT */
/* SMS.dat holds 176-byte SIM-style SMS records with a two-byte slot marker.
 * Only touch known text messages. Other records may belong to stock applications. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <siegsm/sms.h>
#include "sms_dat.h"

/* TS 23.040 9.2.3.9, Short Message Type 0: acknowledge and discard. */
#define PID_TYPE_0 0x40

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
	unsigned digits = src[0] > 20 ? 20 : src[0], ton = (src[1] >> 4) & 7;
	out->number[0] = 0;
	if (!digits)
		return 0; /* the network withheld it */
	if (ton == 5) {
		/* Alphanumeric TP addresses count useful semi-octets. */
		unsigned septets = digits * 4 / 7, bytes = (digits + 1) / 2;
		/* A stored address can count a CR in the seven spare bits after the name. */
		if (septets && septets % 8 == 0 && (src[1 + bytes] >> 1) == '\r')
			septets--;
		int rc = siegsm_sms_decode(0, septets, src + 2, bytes, out->text);
		if (rc || strlen(out->text) >= sizeof(out->number))
			return -EINVAL;
		strcpy(out->number, out->text);
		return 0;
	}
	char *p = out->number;
	if (ton == 1)
		*p++ = '+';
	for (unsigned i = 0; i < digits; i++) {
		unsigned d = (src[2 + i / 2] >> (4 * (i % 2))) & 15;
		if (d == 15)
			break;
		*p++ = "0123456789*#abc"[d];
	}
	*p = 0;
	return 0;
}

/* Shows what can be read. The caller has made sure that the octets are there. */
static int body(const uint8_t *p, unsigned available, unsigned udl, uint8_t dcs, bool udhi,
        struct telephony_sms *out, struct sms_parts *parts) {
	/* Without a class indication the low two DCS bits are reserved. */
	if (dcs < 16)
		dcs &= 0xfc;
	enum siegsm_sms_coding coding = siegsm_sms_coding(dcs);
	bool octets = coding != SIEGSM_SMS_GSM7;
	unsigned most = available < 140 ? available : 140;
	if (udl > (octets ? most : most * 8 / 7))
		udl = octets ? most : most * 8 / 7;
	unsigned bytes = octets ? udl : (udl * 7 + 7) / 8;
	uint8_t shifted[140];
	if (udhi && bytes && p[0] < bytes) {
		unsigned header = 1 + p[0];
		for (unsigned j = 1; header - j >= 2 && p[j + 1] <= header - j - 2;) {
			unsigned type = p[j], len = p[j + 1];
			j += 2;
			if (len == (type ? 4u : 3u) && (type == 0 || type == 8)) {
				/* TS 23.040 9.2.3.24: the last one counts, one with an
				 * impossible number is ignored. Application data and
				 * national language tables show as they decode. */
				unsigned total = p[j + len - 2], part = p[j + len - 1];
				if (part && part <= total)
					*parts = (struct sms_parts){.wide = type == 8, .dcs = dcs,
					        .ref = type ? (p[j] << 8) | p[j + 1] : p[j],
					        .total = total, .part = part};
			}
			j += len;
		}
		unsigned skip = octets ? header : (header * 8 + 6) / 7;
		udl -= skip < udl ? skip : udl;
		p += header;
		bytes -= header;
		if (!octets && skip * 7 > header * 8) {
			unsigned shift = skip * 7 - header * 8;
			for (unsigned i = 0; i < bytes; i++) {
				unsigned next = i + 1 < bytes ? p[i + 1] : 0;
				shifted[i] = (p[i] >> shift) | (next << (8 - shift));
			}
			p = shifted;
		}
	}
	if (coding == SIEGSM_SMS_UCS2)
		udl &= ~1u;
	if (coding == SIEGSM_SMS_UCS2 && udl >= 2) {
		if ((p[0] & 0xfc) == 0xdc)
			parts->low = p[0] << 8 | p[1];
		if ((p[udl - 2] & 0xfc) == 0xd8)
			parts->high = p[udl - 2] << 8 | p[udl - 1];
	}
	return siegsm_sms_decode(dcs, udl, p, bytes, out->text);
}

/* A sender may cut a surrogate pair at a part's end. Each half decoded to
 * U+FFFD by itself, three bytes. Replace both by the character. */
bool sms_dat_append(char *text, size_t size, struct sms_parts *last, const char *more,
        const struct sms_parts *parts) {
	size_t len = strlen(text), n = strlen(more);
	char pair[5] = "";
	if (last->high && parts->low && len >= 3 && n >= 3) {
		uint32_t c = 0x10000 + ((last->high & 0x3ffu) << 10 | (parts->low & 0x3ffu));
		pair[0] = (char)(0xf0 | c >> 18);
		pair[1] = (char)(0x80 | (c >> 12 & 63));
		pair[2] = (char)(0x80 | (c >> 6 & 63));
		pair[3] = (char)(0x80 | (c & 63));
		len -= 3;
		more += 3;
		n -= 3;
	}
	size_t at = len + strlen(pair);
	*last = *parts;
	if (at >= size)
		return false;
	bool fits = at + n < size;
	if (!fits) {
		n = size - 1 - at;
		while (n && ((unsigned char)more[n] & 0xc0) == 0x80)
			n--;
	}
	memcpy(text + len, pair, at - len);
	memcpy(text + at, more, n);
	text[at + n] = 0;
	return fits;
}

/* TS 23.040 9.2.2.3. TP-MR can wrap or be reused after reboot.
 * Keep the report independent, including the exact status and discharge time. The optional rest
 * isn't read. */
static int status_report(const uint8_t *p, size_t len, struct telephony_sms *out) {
	if (len < 4)
		return -EINVAL;
	size_t addr_end = 4 + (p[2] + 1u) / 2;
	size_t end = addr_end + 15; /* TP-SCTS, TP-DT and TP-ST */
	if (len < end || address(p + 2, out))
		return -EINVAL;
	out->time = timestamp(p + addr_end + 7);
	uint8_t st = p[end - 1];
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
		return status_report(p - 1, slot + SMS_DAT_RECORD - (p - 1), out);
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

static void fill(uint8_t *slot, const uint8_t *sca, size_t sca_len, const uint8_t *tpdu, size_t len) {
	size_t room = SMS_DAT_RECORD - 4 - sca_len;
	sms_dat_clear(slot);
	slot[2] = 3;
	slot[3] = sca_len;
	memcpy(slot + 4, sca, sca_len);
	memcpy(slot + 4 + sca_len, tpdu, len < room ? len : room);
}

/* TP-UDL of a text that says more than the n octets that are there: what they hold. In a header that
 * is cut off itself nothing is text. */
static uint8_t cut_length(const uint8_t *ud, size_t n, uint8_t dcs, bool udhi) {
	if (!n || (udhi && ud[0] >= n))
		return 0;
	return (uint8_t)(siegsm_sms_coding(dcs) == SIEGSM_SMS_GSM7 ? n * 8 / 7 : n);
}

/* Refuse only what ends inside a mandatory element: the service centre takes that as final. Octets
 * after the text are kept as far as the slot goes. A text that is cut off is stored with the length
 * it has, as the slot's padding would be read as the rest of it. */
int sms_dat_deliver(uint8_t *slot, const uint8_t *sca, size_t sca_len, const uint8_t *tpdu,
        size_t len, struct telephony_sms *msg, struct sms_parts *parts) {
	if (!sca || !sca_len || sca_len > 12 || !tpdu || len < 3)
		return -EINVAL;
	if ((tpdu[0] & 3) == 2) {
		*msg = (struct telephony_sms){.unread = true};
		*parts = (struct sms_parts){0};
		int rc = status_report(tpdu, len, msg);
		if (!rc)
			fill(slot, sca, sca_len, tpdu, len);
		return rc;
	}
	size_t pid = 3 + (tpdu[1] + 1) / 2;
	if (len < pid + 10)
		return -EINVAL;
	if ((tpdu[0] & 3) != 0)
		return -ENOTSUP;
	uint8_t udl = tpdu[pid + 9];
	size_t there = len - pid - 10;
	size_t bytes = siegsm_sms_coding(tpdu[pid + 1]) == SIEGSM_SMS_GSM7 ? (udl * 7u + 7) / 8 : udl;
	fill(slot, sca, sca_len, tpdu, len);
	if (bytes > there)
		slot[4 + sca_len + pid + 9] =
		        cut_length(tpdu + pid + 10, there, tpdu[pid + 1], tpdu[0] & 0x40);
	int rc = sms_dat_decode(slot, msg, parts);
	return !rc && tpdu[pid] == PID_TYPE_0 ? SMS_DAT_DROP : rc;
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
		*p++ = data->validity;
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
