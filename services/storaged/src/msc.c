/* SPDX-License-Identifier: MIT */
/* USB Mass Storage Bulk-Only Transport. All command data is big endian,
 * wrappers are little endian. One outstanding command on the bulk pair. */
#include <string.h>
#include <platform/usb.h>
#include "usb_disk.h"

enum {
	NO_MEDIA = 0x023a00,
	BECOMING_READY = 0x020401,
	READ_ERROR = 0x031100,
	WRITE_ERROR = 0x030c00,
	BAD_COMMAND = 0x052000,
	BAD_ADDRESS = 0x052100,
	BAD_FIELD = 0x052400,
	PROTECTED = 0x072700,
};

struct command {
	uint32_t signature, tag, length;
	uint8_t flags, lun, size, cdb[16];
} __attribute__((packed));

struct status {
	uint32_t signature, tag, residue;
	uint8_t result;
} __attribute__((packed));

static uint8_t buffer[4096] __attribute__((aligned(32)));
static struct command cmd;
static struct status reply;
static uint32_t pending;

static void big32(uint8_t *dst, uint32_t n) {
	for (int i = 3; i >= 0; --i, n >>= 8)
		dst[i] = n;
}

static bool respond(unsigned size) {
	if (cmd.length && !cmd.flags) {
		reply.result = 2;
		return true;
	}
	if (size > cmd.length)
		size = cmd.length;
	reply.residue -= size;
	return !size || usb_send(buffer, size);
}

static bool fail(struct usb_disk *d, unsigned sense) {
	d->sense = sense;
	reply.result = 1;
	return true;
}

static bool synchronize(struct usb_disk *d) {
	if (!d->sync)
		return true;
	/* One save at a time. */
	if (usb_work.step)
		return fail(d, BECOMING_READY);
	return d->sync(d->ctx) || fail(d, WRITE_ERROR);
}

static bool transfer(struct usb_disk *d, bool write) {
	const uint8_t *c = cmd.cdb;
	uint32_t lba = ((uint32_t)c[2] << 24) | (c[3] << 16) | (c[4] << 8) | c[5];
	unsigned blocks = (c[7] << 8) | c[8];
	if (cmd.length != blocks * 512 || (blocks && !!cmd.flags == write)) {
		reply.result = 2;
		return true;
	}
	if (lba > d->sectors || blocks > d->sectors - lba)
		return fail(d, BAD_ADDRESS);
	if (write && !d->writable)
		return fail(d, PROTECTED);
	while (blocks) {
		unsigned n = blocks < sizeof(buffer) / 512 ? blocks : sizeof(buffer) / 512;
		unsigned bytes = n * 512;
		if (write) {
			if (!usb_receive(buffer, bytes))
				return false;
			pending -= bytes;
		}
		if (!d->transfer(d->ctx, write, lba, n, buffer)) {
			if (write && d->sync)
				d->transfer(d->ctx, true, lba, blocks, NULL);
			return fail(d, write ? WRITE_ERROR : READ_ERROR);
		}
		if (!write && !usb_send(buffer, bytes))
			return false;
		reply.residue -= bytes;
		*(write ? &usb_work.written : &usb_work.read) += n;
		lba += n;
		blocks -= n;
	}
	return !write || !(c[1] & 8) || synchronize(d);
}

static bool execute(struct usb_disk *d) {
	const uint8_t *c = cmd.cdb;
	if (cmd.size < (c[0] < 0x20 ? 6 : 10))
		return fail(d, BAD_FIELD);
	memset(buffer, 0, 36);
	if (c[0] == 0x12) { /* INQUIRY */
		if (c[1] & 1)
			return fail(d, BAD_FIELD);
		memcpy(buffer, "\0\x80\x04\x02\x1f\0\0\0FW89                    0001", 36);
		memcpy(buffer + 16, d->label, strlen(d->label));
		return respond(c[4] < 36 ? c[4] : 36);
	}
	if (c[0] == 3) { /* REQUEST SENSE */
		buffer[0] = 0x70;
		buffer[2] = d->sense >> 16;
		buffer[7] = 10;
		buffer[12] = d->sense >> 8;
		buffer[13] = d->sense;
		d->sense = 0;
		return respond(c[4] < 18 ? c[4] : 18);
	}
	if (d->sense >> 16 == 6) /* UNIT ATTENTION until REQUEST SENSE */
		return fail(d, d->sense);
	if (d->opening)
		return fail(d, BECOMING_READY);
	if (!d->sectors || d->ejected)
		return fail(d, NO_MEDIA);
	switch (c[0]) {
		case 0:    /* TEST UNIT READY */
		case 0x1e: /* PREVENT/ALLOW MEDIUM REMOVAL */
			return true;
		case 0x1b: /* START STOP UNIT */
			/* Saving can take longer than the host waits for the answer. */
			if (!(c[4] & 1)) {
				d->flush = true;
				d->ejected = c[4] & 2;
			}
			return true;
		case 0x35: /* SYNCHRONIZE CACHE */
			return synchronize(d);
		case 0x1a: /* MODE SENSE(6) */
			buffer[0] = 3;
			buffer[2] = d->writable ? 0 : 0x80;
			return respond(c[4] < 4 ? c[4] : 4);
		case 0x5a: /* MODE SENSE(10) */
			buffer[1] = 6;
			buffer[3] = d->writable ? 0 : 0x80;
			return respond(!c[7] && c[8] < 8 ? c[8] : 8);
		case 0x23: /* READ FORMAT CAPACITIES */
			buffer[3] = 8;
			big32(buffer + 4, d->sectors);
			buffer[8] = 2;
			buffer[10] = 2;
			return respond(!c[7] && c[8] < 12 ? c[8] : 12);
		case 0x25: /* READ CAPACITY(10) */
			big32(buffer, d->sectors - 1);
			big32(buffer + 4, 512);
			return respond(8);
		case 0x28:
		case 0x2a:
			return transfer(d, c[0] == 0x2a);
		default:
			return fail(d, BAD_COMMAND);
	}
}

bool usb_msc_poll(struct usb_disk *disks, unsigned count) {
	int n = usb_command(&cmd, sizeof(cmd));
	if (!n)
		return false;
	if (n != sizeof(cmd) || cmd.signature != 0x43425355 || cmd.lun >= count || (cmd.flags & 0x7f) ||
	        !cmd.size || cmd.size > 16 || cmd.length > 65535 * 512)
		goto stall;
	reply = (struct status){.signature = 0x53425355, .tag = cmd.tag, .residue = cmd.length};
	pending = cmd.flags ? 0 : cmd.length;
	if (!execute(&disks[cmd.lun]))
		goto stall;
	/* Drain even a rejected write. Terminate short reads before sending status. */
	while (pending) {
		unsigned chunk = pending < sizeof(buffer) ? pending : sizeof(buffer);
		if (!usb_receive(buffer, chunk))
			goto stall;
		pending -= chunk;
	}
	if (cmd.flags && reply.residue && !((cmd.length - reply.residue) % 64) && !usb_send(buffer, 0))
		goto stall;
	if (usb_send(&reply, sizeof(reply)))
		return true;
stall:
	usb_stall();
	return true;
}
