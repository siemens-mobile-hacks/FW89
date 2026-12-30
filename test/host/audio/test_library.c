/* SPDX-License-Identifier: MIT */
/* Music's file proxies with the split and combined versions of the codecs package. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

static bool combined;
static int fail_open, fail_backend;
static unsigned held, attempts;

static int start(void *state, const struct dec_reader *rd, const struct dec_probe *probe) {
	(void)rd;
	(void)probe;
	assert(*(int *)state == 0);
	*(int *)state = 1;
	return fail_backend;
}

static void stop(void *state) {
	assert(*(int *)state == 1);
}

static const struct dec_backend backend = {.state_size = sizeof(int), .open = start, .close = stop};

static int load(
        const char *name, const char *const *names, unsigned n, void **addrs, const void **handle) {
	assert(n == 1);
	attempts++;
	if (fail_open)
		return fail_open;
	if (!strcmp(name, "vorbisdec")) {
		assert(!strcmp(*names, "dec_backend_vorbis"));
		if (combined)
			return -ENOPKG;
	} else {
		assert(!strcmp(name, "codecs"));
		assert(!strcmp(*names, "dec_backend_amr_wb") ||
		        (combined && !strcmp(*names, "dec_backend_vorbis")));
	}
	*addrs = (void *)&backend;
	*handle = &backend;
	held++;
	return 0;
}

static void unload(const void *handle) {
	assert(handle == &backend && held);
	held--;
}

static void streams(void) {
	const struct dec_backend *v = &dec_backend_vorbis, *a = &dec_backend_amr_wb;
	void *s = calloc(1, v->state_size), *t = calloc(1, v->state_size);
	void *u = calloc(1, a->state_size);
	assert(v->open(s, NULL, NULL) == DEC_OK);
	assert(v->open(t, NULL, NULL) == DEC_OK);
	assert(held == 1);
	assert(a->open(u, NULL, NULL) == DEC_OK && held == 2);
	v->close(t);
	assert(held == 2);
	a->close(u);
	assert(held == 1);
	v->close(s);
	assert(!held);
	free(s);
	free(t);
	free(u);
}

int main(void) {
	static const struct dec_library_ops ops = {.open = load, .close = unload};
	const struct dec_backend *v = &dec_backend_vorbis;
	void *s = calloc(1, v->state_size);

	dec_set_library_ops(&ops);
	streams();
	combined = true;
	streams();
	combined = false;
	fail_open = -ENOPKG;
	assert(v->open(s, NULL, NULL) == DEC_ERR_UNSUPPORTED && !held);
	fail_open = -ENOMEM;
	attempts = 0;
	assert(v->open(s, NULL, NULL) == DEC_ERR_NOMEM && !held && attempts == 1);
	fail_open = 0;
	fail_backend = DEC_ERR_UNSUPPORTED;
	attempts = 0;
	assert(v->open(s, NULL, NULL) == DEC_ERR_UNSUPPORTED && !held && attempts == 1);
	free(s);
	return 0;
}
