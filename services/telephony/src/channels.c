/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <safefile/safefile.h>
#include <siegsm/l23/osmo_l23_channels.h>

#include "channels.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t now[L23_CHANNELS_MAX], old[L23_CHANNELS_MAX + 1];

static size_t load(const char *path) {
	int fd = open(path, O_RDONLY);
	ssize_t n = fd < 0 ? 0 : read(fd, old, sizeof(old));
	if (fd >= 0)
		close(fd);
	return n > 0 ? (size_t)n : 0;
}

static bool valid(const char *path, void *ctx) {
	(void)ctx;
	return osmo_l23_channels_valid(old, load(path));
}

void telephony_channels_recover(const char *path) {
	pthread_mutex_lock(&lock);
	(void)safefile_recover(path, valid, NULL);
	pthread_mutex_unlock(&lock);
}

int telephony_channels_save(const char *path) {
	int ret = 0;
	pthread_mutex_lock(&lock);
	size_t n = osmo_l23_channels(now, sizeof(now));
	if (n && (load(path) != n || memcmp(now, old, n) != 0)) {
		ret = safefile_replace(path, now, n);
		printf("telephony: channel list saved %d\n", ret);
		ret = ret ? ret : 1;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
