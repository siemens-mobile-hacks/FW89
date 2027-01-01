/* SPDX-License-Identifier: MIT */
/*
 * fw89/system/fetch.h in an image without the Store, whose downloader it is (apps/market/fetch.c):
 * no transfer starts.
 */
#include <errno.h>

#include <fw89/system/fetch.h>

fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink) {
	(void)u, (void)prio, (void)sink;
	*err = -ENOSYS;
	return NULL;
}

void fetch_get(fetch *f, struct fetch_progress *out) {
	(void)f;
	*out = (struct fetch_progress){.finished = true};
}

void fetch_cancel(fetch *f) {
	(void)f;
}

int fetch_finish(fetch *f, struct fetch_result *res) {
	(void)f;
	*res = (struct fetch_result){.err = -ENOSYS};
	return -ENOSYS;
}
