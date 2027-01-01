/* SPDX-License-Identifier: MIT */
/* One inventory for fresh installations and skipped releases. Keep strings in that buffer. */
#include "appstore/release.h"
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static int target_export(void *ctx, const char *name, int kind, struct elfload_symbol *sym) {
	struct release *r = ctx;
	for (unsigned i = 0; i < r->nexports; i++) {
		if ((r->exports[i].internal && !(kind & APPSTORE_FIRMWARE)) ||
		        strcmp(r->exports[i].name, name))
			continue;
		sym->addr = (kind & ~APPSTORE_FIRMWARE) == APPSTORE_CONSOLE && r->exports[i].console
		                    ? r->exports[i].console
		                    : r->exports[i].addr;
		sym->structs = r->exports[i].mask;
		return 0;
	}
	return -ENOENT;
}

static size_t omitted(struct release_state *state, const char *name) {
	size_t i = 0;
	while (state->omitted[i]) {
		if (!strcmp(state->omitted + i, name))
			return SIZE_MAX;
		i += strlen(state->omitted + i) + 1;
	}
	return i;
}

static bool skip(struct release *r, struct release_state *state, const char *name) {
	if (omitted(state, name) == SIZE_MAX)
		return true;
	for (unsigned i = 0; i < r->nrules; i++)
		if (!strcmp(r->rules[i].to, name) && omitted(state, r->rules[i].from) == SIZE_MAX)
			return true;
	return false;
}

static bool depends(const char *deps, const char *name) {
	size_t n = strlen(name);
	for (const char *dep = deps; dep; dep = strchr(dep, ',')) {
		dep += *dep == ',';
		if (!strncmp(dep, name, n) && (!dep[n] || dep[n] == ',' || dep[n] == '>'))
			return true;
	}
	return false;
}

/* Whether the phone has BUNDLE or one that it replaces. */
static bool present(const struct release *r, const struct appstore *s, const char *bundle) {
	bool found = appstore_has_package(s, bundle);
	for (unsigned i = 0; i < r->nrules && !found; i++)
		found = !strcmp(r->rules[i].to, bundle) && appstore_has_package(s, r->rules[i].from);
	return found;
}

/* The items that stay out: the packages the user removed, and those that aren't there and need
 * one of them, directly or through others. A package that is there stays in: select_items fails
 * when its new version needs one that was removed. */
static void leave_out(struct release *r, struct appstore *s, struct release_state *state,
        bool out[APPSTORE_MAX]) {
	for (unsigned i = 0; i < r->count; i++)
		out[i] = skip(r, state, r->items[i].part.bundle);
	for (bool again = true; again;) {
		again = false;
		for (unsigned i = 0; i < r->count; i++) {
			const struct release_item *item = &r->items[i];
			bool lacks = false;
			for (unsigned j = 0; j < r->count && !out[i] && !lacks; j++)
				lacks = out[j] && depends(item->deps, r->items[j].part.name) &&
				        !appstore_find(s, r->items[j].part.name);
			if (!lacks || present(r, s, item->part.bundle))
				continue;
			for (unsigned j = 0; j < r->count; j++)
				out[j] |= !strcmp(r->items[j].part.bundle, item->part.bundle);
			again = true;
		}
	}
}

static int select_items(struct release *r, struct appstore *s, struct release_state *state) {
	const char *sdk = r->firmware ? r->sdk : s->e.core_version;
	bool out[APPSTORE_MAX], own[APPSTORE_MAX]; /* own: the user's, which stays as it is */
	leave_out(r, s, state, out);
	for (unsigned j = 0; j < s->n; j++)
		own[j] = s->live[j] && !appstore_replaceable(s, &s->rec[j], sdk);
	for (unsigned i = 0; i < r->count; i++) {
		struct release_item *item = &r->items[i];
		struct appstore_part *p = &item->part;
		if (out[i])
			continue;
		bool keep = false;
		int old = -1;
		for (unsigned j = 0; j < s->n; j++) {
			struct appstore_module *m = &s->rec[j];
			if (!s->live[j])
				continue;
			bool same = !strcmp(m->name, p->name) &&
			            (p->kind == APPSTORE_RESOURCES) == (m->kind == APPSTORE_RESOURCES);
			if (!strcmp(p->bundle, m->bundle) && own[j])
				keep = true;
			if (!same)
				continue;
			old = (int)j;
			if (own[j] || (m->managed && (strcmp(m->bundle, p->bundle) ||
			                                     !memcmp(m->receipt, p->receipt, 16) ||
			                                     elfload_version_cmp(m->version, p->version) > 0)))
				keep = true;
		}
		if (keep)
			continue;
		if (elfload_version_cmp(sdk, item->low) < 0 ||
		        (strcmp(item->high, "-") && elfload_version_cmp(sdk, item->high) > 0))
			return -ENOSYS;
		if (old >= 0)
			r->remove[old] = true;
		item->old = old;
		item->install = true;
		r->changes++;
		bool counted = false;
		for (unsigned k = 0; k < i; k++)
			if (r->items[k].install && !strcmp(r->items[k].root, item->root))
				counted = true;
		if (!counted)
			r->bytes += item->bytes;
		if (p->meta > r->workspace)
			r->workspace = p->meta;
	}
	/* A changed bundle also owns its obsolete parts. Omission of a whole
	 * bundle is never a deletion instruction. */
	for (unsigned j = 0; j < s->n; j++) {
		struct appstore_module *m = &s->rec[j];
		if (!s->live[j] || own[j] || r->remove[j])
			continue;
		bool updating = false, listed = false;
		for (unsigned i = 0; i < r->count; i++) {
			struct release_item *item = &r->items[i];
			if (strcmp(m->bundle, item->part.bundle))
				continue;
			updating |= item->install;
			listed |= !strcmp(m->name, item->part.name) &&
			          (m->kind == APPSTORE_RESOURCES) == (item->part.kind == APPSTORE_RESOURCES);
		}
		if (updating && !listed &&
		        (m->kind != APPSTORE_LIBRARY || !appstore_users(s, m->name, false, NULL, 0))) {
			r->remove[j] = true;
			r->removals++;
		}
	}
	for (unsigned j = 0; j < s->n; j++) {
		struct appstore_module *m = &s->rec[j];
		if (!s->live[j] || !m->managed || r->remove[j])
			continue;
		for (unsigned i = 0; i < r->nrules; i++) {
			if (strcmp(m->bundle, r->rules[i].from))
				continue;
			const char *to = r->rules[i].to;
			if (strcmp(to, "-")) {
				bool ready = false;
				for (unsigned k = 0; k < r->count; k++)
					if (!strcmp(to, r->items[k].part.bundle) && r->items[k].install)
						ready = true;
				for (unsigned k = 0; k < s->n; k++)
					if (s->live[k] && !strcmp(s->rec[k].bundle, to) &&
					        s->rec[k].state == APPSTORE_READY)
						ready = true;
				if (!ready)
					continue;
			}
			if (m->kind == APPSTORE_LIBRARY && appstore_users(s, m->name, false, NULL, 0))
				continue;
			r->remove[j] = true;
			bool listed = false;
			for (unsigned k = 0; k < j; k++)
				if (r->remove[k] && !strcmp(s->rec[k].bundle, m->bundle))
					listed = true;
			if (listed)
				continue;
			size_t len = strlen(r->removed);
			if (len + strlen(m->bundle) + 3 >= sizeof(r->removed))
				return -E2BIG;
			snprintf(
			        r->removed + len, sizeof(r->removed) - len, "%s%s", len ? ", " : "", m->bundle);
			r->removals++;
		}
	}
	for (unsigned i = 0; i < r->count; i++)
		if (r->items[i].install && strcmp(r->items[i].deps, "-")) {
			char deps[768], *rest = NULL;
			if (strlen(r->items[i].deps) >= sizeof(deps))
				return -E2BIG;
			strcpy(deps, r->items[i].deps);
			for (char *dep = strtok_r(deps, ",", &rest); dep; dep = strtok_r(NULL, ",", &rest)) {
				char *min = strstr(dep, ">=");
				if (min) {
					*min = 0;
					min += 2;
				}
				const struct appstore_module *m = appstore_find(s, dep);
				const char *have = m && !r->remove[m - s->rec] && m->state == APPSTORE_READY
				                           ? m->version
				                           : NULL;
				for (unsigned j = 0; j < i; j++)
					if (r->items[j].install && !strcmp(r->items[j].part.name, dep))
						have = r->items[j].part.version;
				if (!have || (min && elfload_version_cmp(have, min) < 0))
					return -ENOENT;
			}
		}
	return 0;
}

/* A smaller allocation can split the only usable run for a large update.
 * Retry with the largest independent, single-record replacement first.
 * Leave multi-record ZIPs intact and keep every dependency ahead of its users. */
static bool largest_first(struct release *r) {
	unsigned best = 0;
	uint32_t size = 0;
	for (unsigned i = 0; i < r->count; i++) {
		struct release_item *item = &r->items[i];
		if (!item->install || item->old < 0 || item->part.size <= size || strcmp(item->deps, "-") ||
		        (i && !strcmp(item->part.bundle, r->items[i - 1].part.bundle)) ||
		        (i + 1 < r->count && !strcmp(item->part.bundle, r->items[i + 1].part.bundle)))
			continue;
		size = item->part.size;
		best = i;
	}
	if (!best)
		return false;
	struct release_item first = r->items[best];
	memmove(r->items + 1, r->items, best * sizeof(first));
	r->items[0] = first;
	return true;
}

int release_plan(struct release *r, struct appstore *s, const char *commit, unsigned mode) {
	struct release_state *state = &r->state;
	if (mode > RELEASE_APPS)
		return -EPERM;
	r->mode = mode;
	r->firmware = mode != RELEASE_APPS && strcmp(r->commit, commit);
	if (r->firmware && !r->nexports)
		return -ENODATA;
	r->resume = *state->pending && !strcmp(r->digest, state->pending) && mode == state->mode;
	if (r->resume)
		r->storage = state->storage;
	if (*state->pending && !r->resume && mode != RELEASE_CORE)
		return -EBUSY;
	if (r->firmware && elfload_version_cmp(r->sdk, s->e.core_version) < 0)
		return -ESTALE;
	r->bytes = r->firmware ? r->core_bytes : 0;
	r->removals = r->changes = r->workspace = 0;
	r->removed[0] = r->blocked[0] = 0;
	memset(r->remove, 0, sizeof(r->remove));
	for (unsigned i = 0; i < r->count; i++)
		r->items[i].install = false;
	int ret = mode == RELEASE_CORE ? 0 : select_items(r, s, state);
	if (ret)
		return ret;
	if (!r->resume && r->firmware) {
		unsigned n = 0;
		memset(state->defer, 0, sizeof(state->defer));
		for (unsigned i = 0; i < s->n; i++)
			if (r->remove[i] && s->live[i] && s->rec[i].managed)
				state->defer[n++] = (struct deferred_record){s->rec[i].seq, s->rec[i].body_crc};
	}
	r->sequence = s->next_seq;
	struct appstore_env target = s->e;
	target.resolve_core = target_export;
	target.ctx = r;
	target.core_version = r->sdk;
	target.abi = r->abi;
	target.abi_count = r->nabi;
	ret = release_space(s, r, &target);
	if (ret == -ENOSPC && largest_first(r))
		ret = release_space(s, r, &target);
	return ret;
}

int release_reclaim(struct release *r, struct appstore *s) {
	int ret = 0;
	/* A package's files first: without its programs they would count as the user's own. */
	for (unsigned programs = 0; r->reclaim && programs < 2; programs++)
		for (unsigned i = 0; i < s->n && !ret; i++)
			if (r->remove[i] && (s->rec[i].kind != APPSTORE_RESOURCES) == programs)
				ret = release_remove(s, i);
	return ret;
}

int release_finish(struct release *r, struct appstore *s) {
	int ret = 0;
	if (!r->reclaim) {
		/* Replacements have already retired their own predecessors. Only
		 * explicit retirements and different-ID migrations remain. */
		for (unsigned i = 0; i < r->count; i++)
			if (r->items[i].install && r->items[i].old >= 0)
				r->remove[r->items[i].old] = false;
		for (unsigned i = 0; i < s->n && !ret; i++)
			if (r->remove[i])
				ret = release_remove(s, i);
	}
	if (!ret)
		ret = appstore_relink(s);
	return ret;
}

unsigned release_bundles(const struct appstore *s, char (*out)[APPSTORE_NAME_MAX + 1]) {
	unsigned n = 0;
	for (unsigned i = 0; i < s->n; i++) {
		unsigned k = 0;
		if (!s->live[i])
			continue;
		while (k < n && strcmp(out[k], s->rec[i].bundle))
			k++;
		if (k == n)
			strcpy(out[n++], s->rec[i].bundle);
	}
	return n;
}

unsigned release_gone(const struct appstore *s, char (*bundles)[APPSTORE_NAME_MAX + 1], unsigned n) {
	unsigned gone = 0;
	for (unsigned k = 0; k < n; k++) {
		bool left = false;
		for (unsigned i = 0; i < s->n && !left; i++)
			left = s->live[i] && !strcmp(s->rec[i].bundle, bundles[k]);
		if (!left)
			memmove(bundles[gone++], bundles[k], sizeof(*bundles));
	}
	return gone;
}
