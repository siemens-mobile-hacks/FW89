/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdatomic.h>
#include <appstore/release.h>
#include <fw89/system/fetch.h>
#include <fw89/system/release.h>

struct fw89_release {
	struct release r;
	char *body, *original, *exports;
	size_t len;
	struct url endpoint;
	char commit[16];
	void (*received)(unsigned bytes);
	void (*cached)(unsigned bytes); /* instead, for a package that was there already */
	const atomic_bool *stop;        /* NULL, or true once its packages aren't wanted any more */
	int (*writing)(void);           /* NULL, or called once before the first change of the flash */
	struct fetch_result fault;      /* the transfer that failed, without its body */
};
/* One package, written to the apps area while it is received. The caller holds the store from
 * WRITING's success on. */
struct sdk_package_stream {
	struct url url;
	char sha[65];
	uint32_t bytes;
	const atomic_bool *stop;
	void (*received)(unsigned bytes);
	int (*accept)(const char *manifest, uint32_t len); /* before anything else: 0, or why not */
	int (*writing)(void);                              /* once, before the first change of the flash */
	unsigned parts;                                    /* records it has: set before writing() */
	struct fetch_result fault;                         /* as in struct fw89_release */
	char last[APPSTORE_NAME_MAX + 1];                  /* the last module that is installed now */
};
int sdk_package_stream(struct appstore *s, struct sdk_package_stream *p);
void sdk_clear_packages(unsigned storage);
size_t sdk_consent_size(void);
void sdk_clear_manifest(void);
int sdk_cache_manifest(const struct fw89_release *u);
int sdk_cached_body(char **body, size_t *len);
bool sdk_deferred(const struct appstore *s, bool *skip);
int sdk_release_parse(struct release *r, char *body, size_t len, bool exports);
int sdk_release_check(struct fw89_release *update, unsigned mode);
int sdk_release_apply(struct appstore *s, struct fw89_release *update);
int sdk_state_load(struct release_state *state);
/* 1 with the approved update, 2 if its packages go to a drive first, 0 without one, or -errno: the
 * files can't tell. */
int sdk_state_approval(char digest[65], char channel[8], unsigned *mode);
/* This and sdk_cache_manifest: -EDQUOT when the phone's disk is full. */
int sdk_pending(const struct release *r, bool probe);
int sdk_preference(const char *bundle, bool omit);
unsigned sdk_release_workspace(void);
