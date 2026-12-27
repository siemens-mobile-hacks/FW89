/* SPDX-License-Identifier: MIT */
#include "bluemoon.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
	EV_COMPLETE = 0x0e, EV_STATUS = 0x0f, EV_VENDOR = 0xff,
	VEN_STARTED = 0x00, VEN_GREETING = 0x05, VEN_UART = 0x12, VEN_CONFIG = 0x19,
	MANUFACTURER_MODE = 0xfc11, UART_CONFIG = 0xfc1e, RADIO_CONFIG = 0xfc1f, CLOSE_VOICE_LOOP = 0xfc26,
	WRITE_REGISTER = 0xfc89, MEMORY = 0xfc8d, SETTING_22 = 0xfc22, SETTING_24 = 0xfc24, READ_VERSION = 0x1001,
	/* The stock's times, its ticks of 4.615 ms rounded up. */
	GREETING_MS = 300, REPLY_MS = 125, CONFIG_MS = 555, RESTART_MS = 900, SETTLE_MS = 600,
	FIRST_VERSION = 0x700, LAST_PATCHED = 0x73a, TUNED_SUBVERSION = 0x750,
	PACKET = 258,
};

static uint32_t now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u;
}

static int bytes(uint8_t *p, size_t size, uint32_t deadline, bool (*stop)(void)) {
	while (size) {
		if (stop())
			return -ECANCELED;
		if ((int32_t)(now() - deadline) >= 0)
			return -ETIMEDOUT;
		int n = platform_bt_read(p, size);
		if (n < 0)
			return n;
		if (!n)
			platform_bt_wait(size, 20);
		p += n;
		size -= (size_t)n;
	}
	return 0;
}

/* The next event into p: code, length, parameters. */
static int event(uint8_t p[PACKET], unsigned ms, bool (*stop)(void)) {
	uint32_t deadline = now() + ms;
	uint8_t type;
	int rc = bytes(&type, 1, deadline, stop);
	if (rc)
		return rc;
	if (type != 4)
		return -EPROTO;
	rc = bytes(p, 2, deadline, stop);
	return rc ? rc : bytes(p + 2, p[1], deadline, stop);
}

static int vendor(uint8_t code, unsigned ms, bool (*stop)(void)) {
	uint8_t p[PACKET];
	int rc = event(p, ms, stop);
	if (rc)
		return rc;
	if (p[0] != EV_VENDOR || p[1] < 1 || p[2] != code)
		return -EPROTO;
	/* The answers to a configuration carry a status. */
	return (code == VEN_UART || code == VEN_CONFIG) && (p[1] != 2 || p[3]) ? -EIO : 0;
}

/* Until the answer of the given kind; p has the event. */
static int command(unsigned op, const uint8_t *params, uint8_t len, uint8_t answer, unsigned ms,
        uint8_t p[PACKET], bool (*stop)(void)) {
	uint8_t out[4 + 32] = {1, op & 255, op >> 8, len};
	if (len > sizeof(out) - 4)
		return -EINVAL;
	if (len)
		memcpy(out + 4, params, len);
	int rc = platform_bt_write(out, 4u + len);
	if (rc)
		return rc;
	rc = event(p, ms, stop);
	if (rc)
		return rc;
	const unsigned at = answer == EV_STATUS ? 4 : 3;
	if (p[0] != answer || p[1] < 4 || (p[at] | p[at + 1] << 8) != (int)op)
		return -EPROTO;
	return p[answer == EV_STATUS ? 2 : 5] ? -EIO : 0;
}

static int complete(unsigned op, const uint8_t *params, uint8_t len, uint8_t p[PACKET],
        bool (*stop)(void)) {
	return command(op, params, len, EV_COMPLETE, REPLY_MS, p, stop);
}

static int read_nibbles(uint8_t address, unsigned *value, bool (*stop)(void)) {
	uint8_t p[PACKET];
	int rc = complete(MEMORY, (const uint8_t[]){0x42, address, 0x80, 0}, 4, p, stop);
	if (!rc && (p[1] < 8 || p[7] != address))
		rc = -EPROTO;
	if (!rc)
		*value = p[9];
	return rc;
}

static int fail(const char *step, int rc) {
	printf("bluetooth: bluemoon step=%s error=%d\n", step, rc);
	return rc;
}

int bluemoon_start(const struct platform_bluemoon *config, bool (*stop)(void), struct bluemoon *out) {
	uint8_t p[PACKET];
	unsigned high, low;
	out->version = 0;
	out->baud = 115200;
	int rc = vendor(VEN_GREETING, GREETING_MS, stop);
	if (rc)
		return fail("greeting", rc);
	rc = complete(MANUFACTURER_MODE, (const uint8_t[]){1, 0}, 2, p, stop);
	if (rc)
		return fail("manufacturer-mode", rc);
	rc = read_nibbles(0xeb, &high, stop);
	if (!rc)
		rc = read_nibbles(0xec, &low, stop);
	if (rc)
		return fail("version", rc);
	unsigned version = (high & 15) << 8 | low;
	if (version < FIRST_VERSION)
		return fail("version", -ENOTSUP);

	rc = command(UART_CONFIG, config->uart, sizeof(config->uart), EV_STATUS, CONFIG_MS, p, stop);
	if (!rc && config->baud != 115200)
		rc = platform_bt_set_baud(config->baud);
	if (!rc)
		rc = vendor(VEN_UART, CONFIG_MS, stop);
	if (rc)
		return fail("uart", rc);
	rc = command(RADIO_CONFIG, config->radio, sizeof(config->radio), EV_STATUS, CONFIG_MS, p, stop);
	if (!rc)
		rc = vendor(VEN_CONFIG, CONFIG_MS, stop);
	if (rc)
		return fail("radio", rc);
	if (version <= LAST_PATCHED) {
		rc = complete(WRITE_REGISTER, (const uint8_t[]){0x1a, 0x01, 0x22}, 3, p, stop);
		if (rc)
			return fail("register", rc);
	}
	/* Leaves the manufacturer mode and starts the controller again, with the configuration. */
	rc = complete(MANUFACTURER_MODE, (const uint8_t[]){0, 1}, 2, p, stop);
	if (!rc)
		rc = vendor(VEN_STARTED, RESTART_MS, stop);
	if (rc)
		return fail("restart", rc);
	for (uint32_t since = now(); now() - since < SETTLE_MS;) {
		if (stop())
			return -ECANCELED;
		nanosleep(&(struct timespec){.tv_nsec = 20000000}, NULL);
	}
	out->version = version;
	out->baud = config->baud;
	printf("bluetooth: bluemoon version=0x%03x baud=%u configured\n", version, config->baud);
	return 0;
}

/* HCI Reset starts the controller again, and it says so after its answer: the stock sends nothing
 * before that. One that doesn't is used all the same. */
static int restarted(bool (*stop)(void)) {
	uint8_t p[PACKET];
	const uint32_t since = now();
	int32_t left;
	while ((left = (int32_t)(since + RESTART_MS - now())) > 0) {
		int rc = event(p, (unsigned)left, stop);
		if (rc == -ETIMEDOUT)
			break;
		if (rc)
			return rc;
		if (p[0] == EV_VENDOR && p[1] && (p[2] == VEN_STARTED || p[2] == VEN_GREETING)) {
			printf("bluetooth: bluemoon ready event=%02x after %u ms\n", p[2], (unsigned)(now() - since));
			return 0;
		}
	}
	printf("bluetooth: bluemoon sent no event after its reset\n");
	return 0;
}

struct setting {
	uint16_t op;
	uint8_t len, params[4];
};

/* A refused setting is no reason to do without Bluetooth: counted. */
static int send_settings(const struct setting *s, unsigned count, uint8_t trim, bool (*stop)(void),
        unsigned *refused) {
	uint8_t p[PACKET];
	for (unsigned i = 0; i < count; i++) {
		uint8_t params[4];
		memcpy(params, s[i].params, sizeof(params));
		if (s[i].op == MEMORY)
			params[3] += trim & 0x1f;
		int rc = complete(s[i].op, params, s[i].len, p, stop);
		if (rc == -EIO) {
			++*refused;
		} else if (rc) {
			return rc;
		} else if (s[i].op == MANUFACTURER_MODE && params[1]) {
			rc = vendor(VEN_STARTED, RESTART_MS, stop);
			if (rc && rc != -ETIMEDOUT)
				return rc;
		}
	}
	return 0;
}

int bluemoon_tune(const struct platform_bluemoon *config, bool (*stop)(void)) {
	static const struct setting fc22[] = {
		{MANUFACTURER_MODE, 2, {1, 0}}, {SETTING_22, 1, {0}}, {SETTING_24, 0, {0}}, {MANUFACTURER_MODE, 2, {0, 1}},
	};
	static const struct setting tuned[] = {
		{MANUFACTURER_MODE, 2, {1, 0}},
		{WRITE_REGISTER, 3, {0x1f, 0, 0x0c}}, {WRITE_REGISTER, 3, {0x1a, 0, 0x5b}},
		{WRITE_REGISTER, 3, {0x1b, 0, 0xf6}}, {WRITE_REGISTER, 3, {0x1c, 0, 0xfc}},
		{WRITE_REGISTER, 3, {0x1d, 0, 0x01}}, {WRITE_REGISTER, 3, {0x1e, 0, 0x01}},
		{MANUFACTURER_MODE, 2, {0, 1}}, {MANUFACTURER_MODE, 2, {1, 0}},
		{MEMORY, 4, {0x82, 0xef, 0x80, 0x13}}, {MANUFACTURER_MODE, 2, {0, 0}},
	};
	uint8_t p[PACKET];
	unsigned refused = 0;
	int rc = restarted(stop);
	if (!rc && config->fc22)
		rc = send_settings(fc22, sizeof(fc22) / sizeof(fc22[0]), 0, stop, &refused);
	if (!rc)
		rc = complete(READ_VERSION, NULL, 0, p, stop);
	if (rc)
		return fail("read-version", rc);
	if (p[1] != 12)
		return fail("read-version", -EPROTO);
	unsigned subversion = p[12] | p[13] << 8;
	if (subversion == TUNED_SUBVERSION)
		rc = send_settings(tuned, sizeof(tuned) / sizeof(tuned[0]), config->radio[8], stop, &refused);
	if (rc)
		return fail("tune", rc);
	rc = complete(CLOSE_VOICE_LOOP, (const uint8_t[]){0, 1, 0}, 3, p, stop);
	if (rc && rc != -EIO)
		return fail("tune", rc);
	refused += rc != 0;
	printf("bluetooth: bluemoon subversion=0x%03x refused=%u\n", subversion, refused);
	return 0;
}
