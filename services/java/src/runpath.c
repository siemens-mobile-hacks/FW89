/* SPDX-License-Identifier: MIT */
/*
 * The staged path of a jar outside JAVA_DIR (java/java.h): set by the SDK on the caller's
 * thread, taken by javad when the JAVA_REQ_RUN with the matching ID arrives. And the path of
 * the jar that runs, and what its program wants opened.
 */
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "java/java.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char staged[JAVA_PATH_MAX + 1];
static char staged_id[sizeof("/0123456789abcdef")];
static uint64_t next_id;
static char running[JAVA_PATH_MAX + 1];
static char wanted[JAVA_PATH_MAX + 1];

/* ";" separates the VM's classpath entries: a path with one cannot be run. */
int java_run_path_set(const char *path, struct java_req *req) {
	if (!path || path[0] != '/' || strlen(path) > JAVA_PATH_MAX || strchr(path, ';'))
		return -EINVAL;
	pthread_mutex_lock(&lock);
	if (staged[0]) {
		pthread_mutex_unlock(&lock);
		return -EBUSY;
	}
	strcpy(staged, path);
	snprintf(staged_id, sizeof(staged_id), "/%" PRIx64, ++next_id);
	strcpy(req->path, staged_id);
	pthread_mutex_unlock(&lock);
	return 0;
}

bool java_run_path_take(const char *id, char *out, size_t len) {
	pthread_mutex_lock(&lock);
	size_t n = strlen(staged);
	bool ok = n > 0 && n < len && strcmp(id, staged_id) == 0;
	if (ok) {
		memcpy(out, staged, n + 1);
		staged[0] = 0;
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

void java_run_path_clear(const char *id) {
	pthread_mutex_lock(&lock);
	if (strcmp(id, staged_id) == 0)
		staged[0] = 0;
	pthread_mutex_unlock(&lock);
}

void java_run_jar_set(const char *path) {
	pthread_mutex_lock(&lock);
	strcpy(running, path);
	if (path[0]) /* one that ends may have asked just before */
		wanted[0] = 0;
	pthread_mutex_unlock(&lock);
}

bool java_run_jar_get(char *out, size_t len) {
	pthread_mutex_lock(&lock);
	size_t n = strlen(running);
	bool ok = n > 0 && n < len;
	if (ok)
		memcpy(out, running, n + 1);
	pthread_mutex_unlock(&lock);
	return ok;
}

static struct java_locale locale;

void java_locale_set(struct java_locale l) {
	pthread_mutex_lock(&lock);
	locale = l;
	pthread_mutex_unlock(&lock);
}

struct java_locale java_locale_get(void) {
	pthread_mutex_lock(&lock);
	struct java_locale l = locale;
	pthread_mutex_unlock(&lock);
	return l;
}

/* The characters of a "tel:" address that are dialled, or false. Its parameters are left out. */
static bool dialled(const char *tel, char *out) {
	size_t n = 0;
	for (; *tel && *tel != ';'; tel++) {
		if (strchr("0123456789*#pw", *tel) || (*tel == '+' && !n))
			out[n++] = *tel;
		else if (!strchr(" -.()", *tel))
			return false;
	}
	out[n] = 0;
	return n > 0;
}

int java_link_set(const char *url) {
	char out[sizeof(wanted)] = "tel:";
	if (strlen(url) >= sizeof(wanted))
		return -EINVAL;
	if (strncasecmp(url, out, 4) == 0) {
		if (!dialled(url + 4, out + 4))
			return -EINVAL;
	} else {
		const char *host = strncasecmp(url, "http://", 7) == 0    ? url + 7
		                   : strncasecmp(url, "https://", 8) == 0 ? url + 8
		                                                          : "";
		for (const char *c = url; *c; c++)
			if ((unsigned char)*c <= ' ' || *c == 0x7f)
				return -EINVAL;
		if (!*host || !java_locale_get().browser)
			return -EINVAL;
		strcpy(out, url);
	}
	pthread_mutex_lock(&lock);
	strcpy(wanted, out);
	pthread_mutex_unlock(&lock);
	return 0;
}

bool java_link_take(char *out, size_t len) {
	pthread_mutex_lock(&lock);
	size_t n = strlen(wanted);
	bool ok = n > 0 && n < len;
	if (ok)
		memcpy(out, wanted, n + 1);
	wanted[0] = 0;
	pthread_mutex_unlock(&lock);
	return ok;
}

const struct java_library_ops *java_library;

void java_set_library_ops(const struct java_library_ops *ops) {
	java_library = ops;
}
