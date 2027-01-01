/* SPDX-License-Identifier: MIT */
/* The files a Bluetooth device sends, for the walkthroughs ("inbox" lines). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <bluetooth/service.h>

void runner_note(const char *text);
bool inbox_command(int argc, char *argv[]);

static struct bluetooth_inbox inbox;
static void (*listener)(void);

void bluetooth_set_listener(void (*changed)(void)) {
	listener = changed;
}

static void tell(void) {
	if (listener)
		listener();
}

void bluetooth_inbox(struct bluetooth_inbox *out) {
	*out = inbox;
}

void bluetooth_inbox_cancel(void) {
	inbox.active = false;
	runner_note("inbox cancel");
}

/* inbox start LENGTH NAME... (LENGTH 0: not told) | at BYTES | done |
 * lost|space|aborted|unsaved NAME... */
bool inbox_command(int argc, char *argv[]) {
	static const char *const ends[] = {"lost", "space", "aborted", "unsaved"};
	char name[sizeof(inbox.name)] = "";
	bool start = !strcmp(argv[1], "start");

	for (int i = start ? 3 : 2; i < argc; i++)
		snprintf(name + strlen(name), sizeof(name) - strlen(name), "%s%s", *name ? " " : "", argv[i]);
	if (start && argc > 3) {
		inbox.active = true;
		inbox.got = 0;
		inbox.length = (uint32_t)strtoul(argv[2], NULL, 10);
		snprintf(inbox.name, sizeof(inbox.name), "%s", name);
		tell();
		return true;
	}
	if (!strcmp(argv[1], "at") && argc == 3) {
		inbox.got = (uint32_t)strtoul(argv[2], NULL, 10);
		return inbox.active;
	}
	if (!strcmp(argv[1], "done")) {
		inbox.active = false;
		inbox.received++;
		snprintf(inbox.path, sizeof(inbox.path), "/card/Bluetooth/%s", inbox.name);
		tell();
		return true;
	}
	for (int i = 0; i < 4; i++) {
		if (strcmp(argv[1], ends[i]))
			continue;
		inbox.active = false;
		inbox.failed++;
		inbox.why = -1 - i;
		snprintf(inbox.lost, sizeof(inbox.lost), "%s", name);
		tell();
		return true;
	}
	return false;
}
