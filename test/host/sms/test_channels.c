/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <siegsm/l23/osmo_l23_channels.h>

#include "channels.h"

#define FILE_NAME "1.ba"

static uint8_t list[L23_CHANNELS_MAX];
static size_t list_n;

size_t osmo_l23_channels(uint8_t *out, size_t size) {
	assert(size >= list_n);
	memcpy(out, list, list_n);
	return list_n;
}

bool osmo_l23_channels_valid(const uint8_t *file, size_t bytes) {
	return bytes == 184 && file[0] == 'o';
}

static bool holds(const char *path) {
	uint8_t data[sizeof(list)];
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	size_t n = fread(data, 1, sizeof(data), f);
	fclose(f);
	return n == list_n && !memcmp(data, list, n);
}

int main(void) {
	char dir[] = "ba-XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	telephony_channels_recover(FILE_NAME);
	assert(!telephony_channels_save(FILE_NAME) && access(FILE_NAME, F_OK) != 0);

	/* Written when it differs, and only then. */
	memset(list, 'o', list_n = 184);
	assert(telephony_channels_save(FILE_NAME) == 1 && holds(FILE_NAME));
	assert(!telephony_channels_save(FILE_NAME));
	list[100] = 1;
	assert(telephony_channels_save(FILE_NAME) == 1 && holds(FILE_NAME));

	/* A cut between the two steps of the replacement, and in its first one. */
	assert(!rename(FILE_NAME, FILE_NAME ".tmp"));
	telephony_channels_recover(FILE_NAME);
	assert(holds(FILE_NAME) && !telephony_channels_save(FILE_NAME));
	assert(!rename(FILE_NAME, FILE_NAME ".tmp") && !truncate(FILE_NAME ".tmp", 100));
	telephony_channels_recover(FILE_NAME);
	assert(access(FILE_NAME, F_OK) != 0 && access(FILE_NAME ".tmp", F_OK) != 0);
	assert(telephony_channels_save(FILE_NAME) == 1);

	assert(!unlink(FILE_NAME) && !chdir("..") && !rmdir(dir));
	return 0;
}
