/* SPDX-License-Identifier: MIT */
/*
 * sdk/src/tls.c short of memory: each allocation of a new session fails in turn (the link's
 * --wrap=calloc). A session either opens with every root or is refused with ENOMEM; the next one
 * has every root. A root the user trusts is kept or refused.
 */
#include <stdio.h>
#include <stdlib.h>

static long fail_at = -1, calls;
void *__real_calloc(size_t n, size_t size);
void *__wrap_calloc(size_t n, size_t size);
void *__wrap_calloc(size_t n, size_t size) {
	return calls++ == fail_at ? NULL : __real_calloc(n, size);
}

#include "../../../sdk/src/tls.c"

static int failures;

#define CHECK(c, k)                                                                        \
	do {                                                                                   \
		if (!(c) && failures++ < 10)                                                       \
			fprintf(stderr, "%s:%d: allocation %ld: CHECK failed: %s\n", __FILE__, __LINE__, \
			        (long)(k), #c);                                                        \
	} while (0)

enum rtc_state rtc_state(void) {
	return RTC_STATE_OK;
}

static unsigned roots(void) {
	unsigned n = 0;
	for (const mbedtls_x509_crt *c = g_roots ? &g_roots->chain : NULL; c; c = c->next)
		n += c->version != 0;
	return n;
}

static void drop_roots(void) {
	roots_put(g_roots);
	g_roots = NULL;
}

static fw89_tls *open_failing(long k) {
	calls = 0;
	fail_at = k;
	errno = 0;
	fw89_tls *t;
	int status = fw89_tls_create("example.com", &t);
	CHECK(status == (t ? 0 : -ENOMEM), k);
	fail_at = -1;
	return t;
}

int main(void) {
	fw89_tls *t = open_failing(-1);
	long total = calls;
	CHECK(t && roots() == fw89_tls_roots_count, -1);
	fw89_tls_destroy(t);
	drop_roots();

	long refused = 0;
	for (long k = 0; k < total; k++) {
		t = open_failing(k);
		if (t) {
			CHECK(roots() == fw89_tls_roots_count, k);
		} else {
			refused++;
			CHECK(fw89_tls_create("example.com", &t) == 0, k);
			CHECK(t && roots() == fw89_tls_roots_count, k);
		}
		fw89_tls_destroy(t);
		drop_roots();
	}
	CHECK(refused > 0, total);

	/* A key's failed allocation can't be told from a bad key (Mbed TLS drops the cause). */
	int ret = -ENOMEM;
	for (long k = 0; ret; k++) {
		calls = 0;
		fail_at = k;
		ret = fw89_tls_add_trusted_root(fw89_tls_roots_der, fw89_tls_roots_len[0]);
		fail_at = -1;
		CHECK(!ret || ret == -ENOMEM || ret == -EINVAL, k);
		CHECK(trusted_n == (ret ? 0 : 1), k);
	}
	while (trusted_n)
		free(trusted[--trusted_n].der);
	if (failures) {
		fprintf(stderr, "test_tls_memory: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_tls_memory: OK\n");
	return 0;
}
