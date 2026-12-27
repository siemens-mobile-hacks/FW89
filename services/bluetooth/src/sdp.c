/* SPDX-License-Identifier: MIT */
/* Bluetooth Core Vol 3 B. Expose only the selected service. */
#include "sdp.h"
#include "rfcomm.h"
#include <bluetooth/service.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>

static unsigned be(const uint8_t *p) {
	return (p[0] << 8) | p[1];
}

static void store(uint8_t *p, unsigned v) {
	p[0] = v >> 8;
	p[1] = v;
}

struct bytes {
	const uint8_t *p;
	size_t len;
};

static bool sequence(struct bytes *in, struct bytes *seq) {
	if (in->len < 2 || (in->p[0] != 0x35 && in->p[0] != 0x36))
		return false;
	unsigned h = in->p[0] == 0x35 ? 2 : 3;
	if (in->len < h)
		return false;
	unsigned len = h == 2 ? in->p[1] : be(in->p + 1);
	if (!len || len > in->len - h)
		return false;
	*seq = (struct bytes){in->p + h, len};
	in->p += h + len;
	in->len -= h + len;
	return true;
}

/* The records: 1 files, 2 and 3 the network's two sides, 4 the gamepad, 5 music, 6 and 8 the remote
 * control's target and controller, 7 the inbox, 9 the audio sink. */
enum { TARGET = 6, CONTROLLER = 8, SINK = 9, RECORDS = SINK };
#define BIT(channel) (1 << ((channel) - 1))

static int matches(struct bytes uuids) {
	int mask = BIT(RECORDS + 1) - 1;
	static const uint8_t base[12] = {0,0,0x10,0,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};
	while (uuids.len) {
		const uint8_t *p = uuids.p;
		unsigned n = *p == 0x19 ? 2 : *p == 0x1a ? 4 : *p == 0x1c ? 16 : 0;
		if (!n || uuids.len <= n)
			return -1;
		p++;
		if ((n == 16 && memcmp(p + 4, base, 12)) || (n > 2 && be(p)))
			mask = 0;
		else {
			unsigned id = be(p + (n == 2 ? 0 : 2));
			if (id == 0x110a)
				mask &= BIT(5);
			else if (id == 0x110b)
				mask &= BIT(SINK);
			else if (id == 0x19 || id == 0x110d)
				mask &= BIT(5) | BIT(SINK);
			else if (id == 0x110c)
				mask &= BIT(TARGET);
			else if (id == 0x110f)
				mask &= BIT(CONTROLLER);
			else if (id == 0x110e || id == 0x17)
				mask &= BIT(TARGET) | BIT(CONTROLLER);
			else if (id == 0x1124 || id == 0x11)
				mask &= 8;
			else if (id == 0x000f)
				mask &= 2 | 4;
			else if (id == 0x1115)
				mask &= 2;
			else if (id == 0x1116)
				mask &= 4;
			else if (id == 0x1106)
				mask &= 1;
			else if (id == 0x1105)
				mask &= 64;
			else if (id == 3 || id == 8)
				mask &= 1 | 64;
			else if (id != 0x1002 && id != 0x100)
				mask = 0;
		}
		uuids.p += n + 1;
		uuids.len -= n + 1;
	}
	return mask;
}

static int requested(struct bytes attrs, unsigned id) {
	int found = 0;
	while (attrs.len) {
		unsigned n = *attrs.p == 9 ? 3 : *attrs.p == 10 ? 5 : 0;
		if (!n || attrs.len < n)
			return -1;
		if (be(attrs.p + 1) <= id && id <= be(attrs.p + n - 2))
			found = 1;
		attrs.p += n;
		attrs.len -= n;
	}
	return found;
}

static size_t record(uint8_t *out, unsigned channel, struct bytes attrs, bool speaker) {
	uint8_t handle[] = {10,0,1,0,channel};
	uint8_t standard[] = {0x35,3,0x19,0x11,6};
	uint8_t protocol[] = {0x35,17,0x35,3,0x19,1,0,0x35,5,0x19,0,3,8,channel,0x35,3,0x19,0,8};
	uint8_t browse[] = {0x35,3,0x19,0x10,2};
	uint8_t profile[] = {0x35,8,0x35,6,0x19,0x11,6,9,1,0};
	uint8_t name[] = "\x25\x0a" "FW89 Files";
	uint8_t text[] = {0x35,9,9,'e','n',9,0,106,9,1,0}; /* the texts from 0x100 are English in UTF-8 */
	uint8_t network[] = {0x35,24,0x35,6,0x19,1,0,9,0,15,
	                     0x35,14,0x19,0,15,9,1,0,0x35,6,9,8,0,9,8,6};
	uint8_t security[] = {9,0,1}, access[] = {9,0xff,0xfe}, speed[] = {10,0,0,0,0};
	bool pan = channel == 2 || channel == 3, push = channel == INBOX_CHANNEL;
	uint8_t formats[] = {0x35,2,8,0xff}; /* any type */
	if (push) {
		standard[4] = profile[6] = 5;
		memcpy(name + 2, "FW89 Inbox", 10);
	}
	if (pan) {
		standard[4] = profile[6] = channel == 2 ? 0x15 : 0x16;
		memcpy(name + 2, "FW89 PAN  ", 10);
	}
	/* Generic Desktop gamepad with two signed axes and eight buttons. */
	uint8_t hid[] = {0x35,13,0x35,6,0x19,1,0,9,0,0x11,0x35,3,0x19,0,0x11};
	uint8_t interrupt[] = {0x35,15,0x35,13,0x35,6,0x19,1,0,9,0,0x13,0x35,3,0x19,0,0x11};
	uint8_t descriptor[] = {0x35,0,0x35,0,8,0x22,0x25,0,
		0x05,1,0x09,5,0xa1,1,0x09,0x30,0x09,0x31,0x15,0xff,0x25,1,0x75,8,0x95,2,0x81,2,
		0x05,9,0x19,1,0x29,8,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0xc0};
	descriptor[1] = sizeof(descriptor) - 2;
	descriptor[3] = sizeof(descriptor) - 4;
	descriptor[7] = sizeof(descriptor) - 8;
	uint8_t version[] = {9,1,0x11}, subclass[] = {8,8}, country[] = {8,0};
	uint8_t no[] = {0x28,0}, yes[] = {0x28,1}, language[] = {0x35,8,0x35,6,9,4,9,9,1,0};
	bool pad = channel == 4;
	uint8_t audio[] = {0x35,16,0x35,6,0x19,1,0,9,0,0x19,0x35,6,0x19,0,0x19,9,1,2};
	uint8_t player[] = {9,0,1};
	uint8_t controller[] = {0x35,6,0x19,0x11,0x0e,0x19,0x11,0x0f};
	bool avrcp = channel == TARGET || channel == CONTROLLER;
	if (avrcp) {
		/* Target for the player's keys, controller for the headset's absolute volume; a speaker the
		 * other way round. The volume needs AVRCP 1.4, which goes with AVCTP 1.3. Android looks for it
		 * in both records, but takes no remote control without a controller's. */
		standard[4] = 0x0c;
		profile[9] = 4;
		/* The feature bits are categories: 1 a player, 2 an amplifier. */
		player[2] = (channel == TARGET) != speaker ? 1 : 2;
		profile[6] = 0x0e;
		audio[9] = audio[14] = 0x17;
		audio[17] = 3;
		memcpy(name + 2, "FW89 Media", 10);
	}
	if (channel == 5 || channel == SINK) {
		standard[4] = channel == SINK ? 0x0b : 0x0a;
		player[2] = channel == SINK ? 2 : 1;
		profile[6] = 0x0d;
		profile[9] = 2;
		memcpy(name + 2, "FW89 Audio", 10);
	}
	if (pad) {
		standard[4] = profile[6] = 0x24;
		memcpy(name + 2, "FW89 Pad  ", 10);
	}
	struct attribute {
		unsigned id;
		const uint8_t *value;
		size_t len;
	} table[] = {
		{0,handle,sizeof(handle)},
		{1,channel == CONTROLLER ? controller : standard,channel == CONTROLLER ? sizeof(controller) : sizeof(standard)},
		{4,push ? protocol : channel >= 5 ? audio : pad ? hid : pan ? network : protocol,push ? sizeof(protocol) : channel >= 5 ? sizeof(audio) : pad ? sizeof(hid) : pan ? sizeof(network) : sizeof(protocol)}, {5,browse,sizeof(browse)},
		{6,text,sizeof(text)}, {9,profile,sizeof(profile)}, {0x0d,interrupt,pad ? sizeof(interrupt) : 0},
		{0x100,name,sizeof(name)-1},
		{0x201,version,pad ? 3 : 0}, {0x202,subclass,pad ? 2 : 0}, {0x203,country,pad ? 2 : 0},
		{0x204,yes,pad ? 2 : 0}, {0x205,no,pad ? 2 : 0},
		{0x206,descriptor,pad ? sizeof(descriptor) : 0}, {0x207,language,pad ? sizeof(language) : 0},
		{0x209,yes,pad ? 2 : 0}, {0x20d,no,pad ? 2 : 0}, {0x20e,no,pad ? 2 : 0},
		{0x303,formats,push ? sizeof(formats) : 0},
		{0x311,player,channel == 5 || channel == SINK || avrcp ? sizeof(player) : 0},
		{0x30a,security,pan ? sizeof(security) : 0},
		{0x30b,access,channel == 3 ? sizeof(access) : 0},
		{0x30c,speed,channel == 3 ? sizeof(speed) : 0},
	};
	size_t len = 2;
	for (size_t i = 0; i < sizeof(table)/sizeof(table[0]); i++) {
		const struct attribute *a = table + i;
		if (!a->len || !requested(attrs, a->id))
			continue;
		out[len++] = 9;
		store(out + len, a->id);
		memcpy(out + len + 2, a->value, a->len);
		len += 2 + a->len;
	}
	out[0] = 0x35;
	out[1] = len - 2;
	return len;
}

int bt_sdp(const uint8_t *p, size_t n, uint8_t *out, size_t mtu, int mode) {
	if (n < 5 || mtu < 48)
		return -EINVAL;
	memcpy(out + 1, p + 1, 2);
	int error = 3, mask;
	struct bytes in = {p + 5, n - 5}, seq, attrs = {0};
	unsigned op = *p;
	bool pairing = mode == BT_PAIR_ONLY || mode == BT_PROFILES, speaker = pairing || mode == BT_SPEAKER;
	int enabled = mode == BT_RECEIVE ? 0 : speaker ? pairing | BIT(SINK) | BIT(TARGET) | BIT(CONTROLLER) :
	              mode >= BT_AUDIO ? BIT(5) | BIT(TARGET) | BIT(CONTROLLER) : mode == BT_GAMEPAD ? 8 : mode >= BT_LOCAL ? 4 : mode == BT_JOIN ? 2 : 1;
	/* Whatever the peer was let in for, it can send a file (link.c). */
	if (mode != BT_JOIN && mode != BT_HEADPHONES)
		enabled |= 64;
	if (be(p + 3) != n - 5) {
		error = 4;
		goto fail;
	}
	if (op == 4) {
		if (in.len < 4 || be(in.p) != 1 || be(in.p + 2) < 1 || be(in.p + 2) > RECORDS || !(enabled & (1 << (be(in.p + 2) - 1)))) {
			error = 2;
			goto fail;
		}
		mask = 1 << (be(in.p + 2) - 1);
		in.p += 4;
		in.len -= 4;
	} else if ((op != 2 && op != 6) || !sequence(&in,&seq) || (mask = matches(seq)) < 0)
		goto fail;
	mask &= enabled;
	if (in.len < 3)
		goto fail;
	unsigned limit = be(in.p);
	in.p += 2;
	in.len -= 2;
	if (!limit || (op != 2 && (limit < 7 || !sequence(&in,&attrs) || requested(attrs,0) < 0)))
		goto fail;
	error = 5;
	unsigned offset = 0;
	if (in.len == 3 && *in.p == 2)
		offset = be(in.p + 1);
	else if (in.len != 1 || *in.p)
		goto fail;
	out[0] = op + 1;
	if (op == 2) {
		if (offset)
			goto fail;
		unsigned count = 0;
		for (unsigned ch = 1; ch <= RECORDS && count < limit; ch++) {
			if (!(mask & (1 << (ch - 1))))
				continue;
			store(out + 9 + count*4, 1);
			store(out + 11 + count*4, ch);
			count++;
		}
		store(out + 5, count);
		store(out + 7, count);
		out[9 + count*4] = 0;
		store(out + 3, 5 + count*4);
		return 10 + count*4;
	}
	uint8_t data[640];
	size_t len = op == 6 ? 3 : 0;
	for (unsigned ch = 1; ch <= RECORDS; ch++)
		if (mask & (1 << (ch - 1)))
			len += record(data + len, ch, attrs, speaker);
	if (op == 6) {
		data[0] = 0x36;
		store(data + 1, len - 3);
	}
	if (offset >= len)
		goto fail;
	size_t count = len - offset;
	if (count > limit)
		count = limit;
	if (count > mtu - 10)
		count = mtu - 10;
	store(out + 5, count);
	memcpy(out + 7, data + offset, count);
	bool more = offset + count < len;
	out[7 + count] = more ? 2 : 0;
	if (more)
		store(out + 8 + count, offset + count);
	store(out + 3, count + (more ? 5 : 3));
	return count + (more ? 10 : 8);
fail:
	out[0] = 1;
	store(out + 3, 2);
	store(out + 5, error);
	return 7;
}

int bt_sdp_query(uint8_t out[36], const uint8_t *continuation, unsigned len) {
	static const uint8_t query[] = {6,0,1,0,13, 0x35,3,0x19,0x10,2, 0xff,0xff,0x35,3,9,0,1,0};
	if (len > 16)
		return -EPROTO;
	memcpy(out, query, sizeof(query));
	out[4] += len;
	out[17] = len;
	if (len)
		memcpy(out + 18, continuation, len);
	return 18 + len;
}

int bt_sdp_profiles(const uint8_t *attributes, unsigned len) {
	struct bytes input = {attributes, len}, records;
	if ((len == 2 && attributes[0] == 0x35 && !attributes[1]) ||
	    (len == 3 && attributes[0] == 0x36 && !be(attributes + 1)))
		return 0;
	if (!sequence(&input, &records) || input.len)
		return -EPROTO;
	unsigned mask = 0;
	while (records.len) {
		struct bytes record, classes;
		if (!sequence(&records, &record) || record.len < 3 || record.p[0] != 9 || be(record.p + 1) != 1)
			return -EPROTO;
		record.p += 3;
		record.len -= 3;
		if (!sequence(&record, &classes) || record.len)
			return -EPROTO;
		while (classes.len) {
			const uint8_t *p = classes.p;
			unsigned size = *p == 0x19 ? 2 : *p == 0x1a ? 4 : *p == 0x1c ? 16 : 0;
			if (!size || classes.len <= size)
				return -EPROTO;
			classes.p += size + 1;
			classes.len -= size + 1;
			static const uint8_t base[] = {0,0,0x10,0,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};
			if ((size == 16 && memcmp(p + 5, base, 12)) || (size > 2 && be(p + 1)))
				continue;
			switch (be(p + (size == 2 ? 1 : 3))) {
			case 0x1105: mask |= BT_HAS_PUSH; break;
			case 0x1116: mask |= 1u << BT_JOIN; break;
			case 0x1115: mask |= (1u << BT_LOCAL) | (1u << BT_REVERSE); break;
			case 0x110a: mask |= 1u << BT_SPEAKER; break;
			case 0x110b: mask |= (1u << BT_HEADPHONES) | (1u << BT_AUDIO); break;
			}
		}
	}
	return mask;
}

/* ProtocolDescriptorList in the Object Push service record. */
int bt_sdp_push_channel(const uint8_t *attributes, unsigned len) {
	struct bytes input = {attributes, len}, records;
	if ((len == 2 && attributes[0] == 0x35 && !attributes[1]) ||
	    (len == 3 && attributes[0] == 0x36 && !be(attributes + 1)))
		return -ENOTSUP;
	if (!sequence(&input, &records) || input.len)
		return -EPROTO;
	while (records.len) {
		struct bytes record, protocols;
		if (!sequence(&records, &record) || record.len < 3 || record.p[0] != 9 || be(record.p + 1) != 4)
			return -EPROTO;
		record.p += 3;
		record.len -= 3;
		if (!sequence(&record, &protocols) || record.len)
			return -EPROTO;
		unsigned channel = 0;
		bool obex = false;
		while (protocols.len) {
			struct bytes proto;
			if (!sequence(&protocols, &proto))
				return -EPROTO;
			if (proto.len == 5 && !memcmp(proto.p, (uint8_t[]){0x19,0,3,8}, 4))
				channel = proto.p[4];
			if (proto.len >= 3 && !memcmp(proto.p, (uint8_t[]){0x19,0,8}, 3))
				obex = true;
		}
		if (obex && channel && channel <= 30)
			return channel;
	}
	return -ENOTSUP;
}
