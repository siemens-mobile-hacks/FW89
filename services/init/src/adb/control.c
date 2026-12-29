// SPDX-License-Identifier: MIT
// A raw shell owns its contacts. The same timing engine as the keypad runs
// even while the PC is reading a large frame on a slow serial connection.
#include "adb.h"
#include <errno.h>
#include <fcntl.h>
#include <platform/input_core.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <ui/ui.h>
#include <unistd.h>

static unsigned key_code(const char *name) {
	static const struct {
		const char *alias, *key;
	} aliases[] = {
	        {"BACK", "SOFT_RIGHT"}, {"4", "SOFT_RIGHT"}, {"CALL", "SEND"},
	        {"ENDCALL", "END_CALL"}, {"POWER", "END_CALL"}, {"POUND", "HASH"},
	        {"DEL", "CLEAR"}, {"MEDIA_PLAY_PAUSE", "PLAY_PAUSE"}, {"EXPLORER", "BROWSER"},
	        {"19", "UP"}, {"20", "DOWN"}, {"21", "LEFT"}, {"22", "RIGHT"}, {"23", "CENTER"},
	};
	if (!strncasecmp(name, "KEYCODE_", 8))
		name += 8;
	if (!strncasecmp(name, "DPAD_", 5))
		name += 5;
	for (unsigned i = 0; i < sizeof aliases / sizeof *aliases; i++)
		if (!strcasecmp(name, aliases[i].alias))
			name = aliases[i].key;
	unsigned limit = input_key_limit();
	for (unsigned i = 1; i < limit; i++) {
		unsigned role = input_core_role(i);
		if (!strcasecmp(input_key_name(i), name) ||
		        (role && !strcasecmp(input_role_name(role), name)))
			return i;
	}
	return 0;
}

int adb_keyevent(const char *name) {
	if (!strcmp(name, "--list")) {
		unsigned limit = input_key_limit();
		for (unsigned i = 1; i < limit; i++)
			puts(input_key_name(i));
		return 0;
	}
	bool hold = !strncmp(name, "--longpress ", 12);
	unsigned key = key_code(hold ? name + 12 : name);
	if (!key)
		return 2;
	struct input_event ev = {.key = key, .role = input_core_role(key), .type = INPUT_PRESS};
	if (ui_adb_event(&ev))
		return 1;
	if (hold) {
		struct timespec t = {.tv_nsec = INPUT_LONG_MS * 1000000L};
		while (nanosleep(&t, &t) < 0 && errno == EINTR) {}
		ev.type = INPUT_LONG;
		ui_adb_event(&ev);
	}
	ev.type = INPUT_RELEASE;
	return ui_adb_event(&ev);
}

static uint64_t now_us(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void drain(struct input_core *c) {
	struct input_event ev;
	while (input_core_pop(c, &ev))
		ui_adb_event(&ev);
}

static void release(struct input_core *c) {
	for (unsigned i = 0; i < INPUT_CORE_HELD; i++)
		if (c->held[i].key)
			input_core_contact(c, c->held[i].key, false, now_us());
	drain(c);
}

struct display {
	uint16_t *pixels;
	uint16_t header[4]; // LE width, height, first changed row, row count
	size_t sent, bytes;
};

static bool capture(struct display *d) {
	if (d->sent < d->bytes)
		return false;
	unsigned w, h;
	uint16_t *px = ui_adb_frame(&w, &h);
	if (!px)
		return false;
	unsigned top = 0, bottom = h;
	if (d->pixels && w == d->header[0] && h == d->header[1]) {
		while (top < h && !memcmp(px + w * top, d->pixels + w * top, w * 2))
			top++;
		while (bottom > top && !memcmp(px + w * (bottom - 1),
		                               d->pixels + w * (bottom - 1), w * 2))
			bottom--;
	}
	free(d->pixels);
	*d = (struct display){.pixels = px, .header = {w, h, top, bottom - top},
	        .bytes = sizeof d->header + 2 * w * (bottom - top)};
	return true;
}

static bool transmit(struct display *d) {
	const uint8_t *p;
	size_t n;
	if (d->sent < sizeof d->header) {
		p = (uint8_t *)d->header + d->sent;
		n = sizeof d->header - d->sent;
	} else {
		p = (uint8_t *)(d->pixels + d->header[0] * d->header[2]) + (d->sent - sizeof d->header);
		n = d->bytes - d->sent;
	}
	ssize_t wrote = write(1, p, n > ADB_MAX ? ADB_MAX : n);
	if (wrote < 0)
		return errno == EAGAIN || errno == EINTR;
	d->sent += wrote;
	return wrote > 0;
}

static bool command(struct input_core *c, struct display *d, const char *line) {
	if (!strcmp(line, "frame"))
		return capture(d);
	if (!strcmp(line, "release")) {
		release(c);
		return true;
	}
	bool down = !strncmp(line, "down ", 5);
	if (!down && strncmp(line, "up ", 3))
		return false;
	unsigned key = key_code(line + (down ? 5 : 3));
	if (!key)
		return false;
	bool held = false, room = false;
	for (unsigned i = 0; i < INPUT_CORE_HELD; i++) {
		held |= c->held[i].key == key;
		room |= !c->held[i].key;
	}
	if (held != down && (!down || room)) {
		input_core_contact(c, key, down, now_us());
		drain(c);
	}
	return true;
}

int adb_display(void) {
	struct input_core keys;
	const struct input_timing timing = {INPUT_REPEAT_DELAY_MS, INPUT_REPEAT_INTERVAL_MS, INPUT_LONG_MS};
	input_core_init(&keys, &timing, false, 0);
	struct display screen = {0};
	printf("FW89-CONTROL/1");
	unsigned limit = input_key_limit();
	for (unsigned i = 1; i < limit; i++)
		printf(" %s", input_key_name(i));
	if (puts("") < 0 || fflush(stdout) || fcntl(1, F_SETFL, O_NONBLOCK) < 0)
		return 1;

	char line[48];
	unsigned used = 0;
	uint64_t last = now_us();
	int rc = 1;
	for (;;) {
		uint64_t now = now_us();
		if (now - last >= 15000000)
			break;
		input_core_tick(&keys, now);
		drain(&keys);
		uint64_t due = input_core_deadline(&keys);
		if (due > last + 15000000)
			due = last + 15000000;
		struct pollfd fds[] = {
		        {.fd = 0, .events = POLLIN},
		        {.fd = screen.sent < screen.bytes ? 1 : -1, .events = POLLOUT},
		};
		if (poll(fds, 2, (due - now + 999) / 1000) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL)) {
			rc = 0;
			break;
		}
		if (fds[0].revents & POLLIN) {
			char buf[128];
			ssize_t n = read(0, buf, sizeof buf);
			if (n <= 0) {
				rc = n < 0;
				break;
			}
			for (int i = 0; i < n; i++) {
				if (buf[i] == '\n') {
					line[used] = 0;
					if (!command(&keys, &screen, line))
						goto out;
					used = 0;
					last = now_us();
				} else if (used < sizeof line - 1 && buf[i] >= ' ') {
					line[used++] = buf[i];
				} else {
					goto out;
				}
			}
		}
		if ((fds[1].revents & POLLOUT) && !transmit(&screen))
			break;
	}
out:
	release(&keys);
	free(screen.pixels);
	return rc;
}
