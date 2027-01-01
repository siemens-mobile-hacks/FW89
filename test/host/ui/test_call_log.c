/* SPDX-License-Identifier: MIT */
/* The call lists' files (ui/sdk/call_log.c): the order, one entry for a number, the oldest going,
 * deleting, and a file that a cut or a bad sector spoiled. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/calls.h>

const char *sdk_port_apps_dir(void);
static const char *work;

const char *sdk_port_apps_dir(void) {
	return work;
}
bool sdk_port_card_is_mounted(void);
bool sdk_port_card_is_mounted(void) {
	return false;
}
const char *sdk_port_card_apps_dir(void);
const char *sdk_port_card_apps_dir(void) {
	return NULL;
}

static struct calls_entry e[CALLS_MAX];

static void file(char *buf, size_t len, const char *tail) {
	snprintf(buf, len, "%s/calls/1%s", work, tail);
}

int main(int argc, char *argv[]) {
	char path[300], tmp[300], number[40];

	assert(argc == 2);
	work = argv[1];
	mkdir(work, 0777);
	for (int i = 0; i < CALLS_LISTS; i++) {
		snprintf(path, sizeof(path), "%s/calls/%d", work, i);
		unlink(path);
	}
	assert(calls_read(CALLS_MISSED, e) == 0);
	assert(calls_delete(CALLS_MISSED, 0) == -ENOENT);

	assert(!calls_add(CALLS_MISSED, "100", 1000, 0));
	assert(!calls_add(CALLS_MISSED, "", 2000, 0));
	assert(!calls_add(CALLS_MISSED, "100", 3000, 0));
	assert(calls_read(CALLS_MISSED, e) == 2);
	assert(!strcmp(e[0].number, "100") && e[0].times == 2 && e[0].when == 3000);
	assert(!e[1].number[0] && e[1].times == 1);
	assert(calls_read(CALLS_DIALLED, e) == 0 && calls_read(CALLS_RECEIVED, e) == 0);

	/* A full list loses its oldest; a number at its end comes back to the top. */
	for (unsigned i = 0; i < CALLS_MAX; i++) {
		snprintf(number, sizeof(number), "+%031u", i);
		assert(!calls_add(CALLS_MISSED, number, 4000 + i, i));
	}
	assert(calls_read(CALLS_MISSED, e) == CALLS_MAX);
	assert(e[0].when == 4000 + CALLS_MAX - 1 && e[CALLS_MAX - 1].when == 4000);
	assert(strlen(e[0].number) == FW89_PHONE_NUMBER_MAX);
	assert(!calls_add(CALLS_MISSED, e[CALLS_MAX - 1].number, 5000, 7));
	assert(calls_read(CALLS_MISSED, e) == CALLS_MAX);
	assert(e[0].when == 5000 && e[0].times == 2 && e[0].seconds == 7);
	assert(e[CALLS_MAX - 1].when == 4001);

	assert(!calls_delete(CALLS_MISSED, 0));
	assert(calls_read(CALLS_MISSED, e) == CALLS_MAX - 1 && e[0].when == 4000 + CALLS_MAX - 1);
	assert(calls_delete(CALLS_MISSED, CALLS_MAX) == -ENOENT);

	/* The power went between the removal of the old file and the rename of the new one. */
	file(path, sizeof(path), "");
	file(tmp, sizeof(tmp), ".tmp");
	assert(!rename(path, tmp));
	assert(calls_read(CALLS_MISSED, e) == CALLS_MAX - 1);

	/* A damaged one says so, and the next call starts it again. */
	FILE *f = fopen(path, "r+b");
	assert(f && !fseek(f, 60, SEEK_SET) && fputc('x', f) == 'x' && !fclose(f));
	assert(calls_read(CALLS_MISSED, e) == -EBADMSG);
	assert(!calls_add(CALLS_MISSED, "7", 6000, 0));
	assert(calls_read(CALLS_MISSED, e) == 1 && !strcmp(e[0].number, "7"));

	assert(!truncate(path, 5));
	assert(calls_read(CALLS_MISSED, e) == -EBADMSG);
	assert(!calls_delete(CALLS_MISSED, -1));
	assert(calls_read(CALLS_MISSED, e) == 0);
	puts("call lists: ok");
	return 0;
}
