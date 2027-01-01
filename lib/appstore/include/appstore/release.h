/* SPDX-License-Identifier: MIT */
#pragma once
#include <appstore/appstore.h>
#include <elfload/elfload.h>

enum release_mode {
	RELEASE_SYSTEM,
	RELEASE_CORE,
	RELEASE_APPS
};
struct release_item {
	struct appstore_part part;
	char *low, *high, *deps, *root, *index;
	uint32_t bytes;
	bool install;
	int old;
};
enum release_storage {
	DIRECT,
	PHONE_DISK,
	CARD_DISK
};
struct deferred_record {
	uint32_t seq, crc;
};
struct release_state {
	char pending[65], channel[8];
	uint8_t mode, storage;
	struct deferred_record defer[APPSTORE_MAX];
	char omitted[APPSTORE_MAX * 32 + 1];
};
struct release {
	struct release_state state;
	char *platform, *channel, *commit, *sdk, *core, *export_hash;
	uint32_t core_bytes;
	struct release_item items[APPSTORE_MAX];
	struct {
		char *from, *to;
	} rules[APPSTORE_MAX];
	unsigned count, nrules;
	struct elfload_abi abi[64];
	unsigned nabi;
	struct {
		char *name;
		uint32_t addr, console;
		uint64_t mask;
		bool internal;
	} exports[1536];
	unsigned nexports;
	/* Recalculated for every preflight. */
	unsigned storage;
	bool firmware, remove[APPSTORE_MAX], resume, reclaim;
	unsigned mode, changes, removals;
	uint32_t bytes, workspace, block_workspace, sequence;
	char digest[65], removed[256];
	char blocked[48]; /* the app that would stop working, after -EPROTO */
};
int release_plan(struct release *r, struct appstore *s, const char *commit, unsigned mode);
int release_reclaim(struct release *r, struct appstore *s);
int release_finish(struct release *r, struct appstore *s);
int release_space(struct appstore *s, struct release *r, const struct appstore_env *target);
int release_remove(struct appstore *s, unsigned index);
/* The packages that are there, each once, in OUT (room for APPSTORE_MAX): how many. */
unsigned release_bundles(const struct appstore *s, char (*out)[APPSTORE_NAME_MAX + 1]);
/* Keeps in BUNDLES those of the N that have no record any more: how many. */
unsigned release_gone(const struct appstore *s, char (*bundles)[APPSTORE_NAME_MAX + 1], unsigned n);
