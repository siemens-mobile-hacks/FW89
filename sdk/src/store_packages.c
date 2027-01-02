/* SPDX-License-Identifier: MIT */
/*
 * The installed packages as a user sees them (fw89/system/store.h): the store's modules and files put
 * together by package. Only over the calls of that header, so host tests run it on a store of theirs
 * (test/host/sdk/test_store_packages.c, test/host/ui/apps_model.c).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/app.h>
#include <fw89/system/program.h>
#include <fw89/system/store.h>

struct model {
	int n;
	struct fw89_store_item *it;
	uint8_t *shared; /* a library that a module of another package uses */
	uint8_t *of;     /* the package an item is in */
};

static const char *bundle_of(const struct fw89_store_item *it) {
	return it->kind == FW89_STORE_FILES ? it->name : it->bundle;
}

static bool runs(const struct fw89_store_item *it) {
	return it->kind == FW89_MODULE_UI || it->kind == FW89_MODULE_CONSOLE;
}

static int library_named(const struct model *m, const char *name) {
	for (int i = 0; i < m->n; i++)
		if (m->it[i].kind == FW89_MODULE_LIBRARY && !strcmp(m->it[i].name, name))
			return i;
	return -1;
}

static bool has_app(const struct model *m, const char *bundle) {
	for (int i = 0; i < m->n; i++)
		if (runs(&m->it[i]) && !strcmp(m->it[i].bundle, bundle))
			return true;
	return false;
}

/* Whether A stands for the package rather than B: an app of the menu, a hidden one, a program, then
   the library with the package's name. */
static bool stands_before(const struct fw89_store_item *a, const struct fw89_store_item *b) {
	static const uint8_t rank[] = {
	        [FW89_MODULE_UI] = 0, [FW89_MODULE_CONSOLE] = 2, [FW89_MODULE_LIBRARY] = 3, [FW89_STORE_FILES] = 5};
	int ra = rank[a->kind] + (a->kind == FW89_MODULE_UI && a->hidden) +
	         (a->kind == FW89_MODULE_LIBRARY && strcmp(a->name, a->bundle));
	int rb = rank[b->kind] + (b->kind == FW89_MODULE_UI && b->hidden) +
	         (b->kind == FW89_MODULE_LIBRARY && strcmp(b->name, b->bundle));
	return ra < rb;
}

static void join(char *list, size_t len, const char *name) {
	size_t at = strlen(list);
	snprintf(list + at, len - at, "%s%s", at ? ", " : "", name);
}

/* What item I adds to its package P; MAIN: it stands for it. */
static void add_part(struct fw89_store_package *p, const struct fw89_store_item *it, int i, bool main) {
	if (main) {
		p->kind = it->kind;
		p->icon = it->icon;
		snprintf(p->app, sizeof(p->app), "%s", runs(it) ? it->name : "");
		snprintf(p->version, sizeof(p->version), "%s",
		        it->kind == FW89_STORE_FILES || !it->version ? "" : it->version);
		snprintf(p->title, sizeof(p->title), "%s", it->title && *it->title ? it->title : p->name);
	}
	if (p->state == FW89_STORE_READY && it->state != FW89_STORE_READY) {
		p->state = it->state;
		snprintf(p->missing, sizeof(p->missing), "%s", it->missing ? it->missing : "");
	}
	p->size += it->size;
	p->system |= it->system;
	p->open |= it->open;
	p->memory |= it->memory;
	p->flasher_only |= it->flasher_only;
	if (p->parts < FW89_STORE_PARTS)
		p->part[p->parts] = (uint8_t)i;
	p->parts++;
}

/* A shared library in an app's bundle gets its own .so target. Settings only
   needs the count, so group by target without building the package details. */
static int group(struct model *m, struct fw89_store_package *p) {
	int n = 0;
	for (int i = 0; i < m->n; i++) {
		const struct fw89_store_item *it = &m->it[i];
		const char *bundle = bundle_of(it);
		const bool alone = m->shared[i] && has_app(m, bundle);
		const char *name = alone ? it->name : bundle;
		m->shared[i] = alone;
		int k = n;
		for (int j = 0; j < i; j++)
			if (alone == m->shared[j] &&
			        !strcmp(name, alone ? m->it[j].name : bundle_of(&m->it[j]))) {
				k = m->of[j];
				break;
			}
		m->of[i] = (uint8_t)k;
		if (k == n)
			n++;
		if (!p)
			continue;
		if (!p[k].target[0]) {
			snprintf(p[k].name, sizeof(p[k].name), "%s", name);
			snprintf(p[k].target, sizeof(p[k].target), "%s%s", name, alone ? ".so" : ".pkg89");
			p[k].icon = FW89_ICON_NONE;
		}
		bool main = true;
		for (int j = 0; j < i; j++)
			if (m->of[j] == k && !stands_before(it, &m->it[j]))
				main = false;
		add_part(&p[k], it, i, main);
	}
	return n;
}

/* Marks the libraries that other packages use, or with P adds the titles of those packages. */
static void find_users(struct model *m, struct fw89_store_package *p) {
	char name[32];
	for (int i = 0; i < m->n; i++)
		for (unsigned k = 0; fw89_store_library(i, k, name, sizeof(name)); k++) {
			int l = library_named(m, name);
			if (l < 0 || (p ? m->of[l] == m->of[i] : !strcmp(m->it[l].bundle, bundle_of(&m->it[i]))))
				continue;
			m->shared[l] = 1;
			if (!p)
				continue;
			/* Each user once: an earlier module or library may have named it. */
			const char *title = p[m->of[i]].title;
			char *list = p[m->of[l]].users;
			const char *at = strstr(list, title);
			const size_t len = strlen(title);
			while (at && !((at == list || at[-1] == ' ') && (!at[len] || at[len] == ',')))
				at = strstr(at + 1, title);
			if (!at)
				join(list, sizeof(p->users), title);
		}
}

static int by_title(const void *a, const void *b) {
	const struct fw89_store_package *x = a, *y = b;
	if (!x->app[0] != !y->app[0])
		return x->app[0] ? -1 : 1;
	int d = fw89_name_compare(x->title, y->title);
	return d ? d : strcmp(x->target, y->target);
}

int fw89_store_packages(struct fw89_store_package **out) {
	struct model m = {.n = fw89_store_count()};
	struct fw89_store_package *p = NULL;
	int count = 0;
	if (out)
		*out = NULL;
	if (m.n <= 0)
		return 0;
	if (m.n > UINT8_MAX)
		m.n = UINT8_MAX;
	m.it = calloc((size_t)m.n, sizeof(*m.it));
	m.shared = calloc((size_t)m.n, 2);
	if (out)
		p = calloc((size_t)m.n, sizeof(*p));
	if (!m.it || !m.shared || (out && !p)) {
		count = -ENOMEM;
	} else {
		m.of = m.shared + m.n;
		int n = 0;
		while (n < m.n && fw89_store_item(n, &m.it[n]) == 0)
			n++;
		m.n = n; /* 0: a job has just started */
		find_users(&m, NULL);
		count = group(&m, p);
		if (p) {
			find_users(&m, p);
			qsort(p, (size_t)count, sizeof(*p), by_title);
		}
	}
	free(m.it);
	free(m.shared);
	if (out && count > 0)
		*out = p;
	else
		free(p);
	return count;
}

int fw89_store_package(const char *name, struct fw89_store_package *out) {
	struct fw89_store_package *p;
	int n = fw89_store_packages(&p), ret = n < 0 ? n : -ENOENT;
	const int module = fw89_store_find(name);
	for (int pass = 0; pass < 2 && ret == -ENOENT; pass++)
		for (int i = 0; i < n && ret == -ENOENT; i++) {
			bool found = pass == 0 && !strcmp(p[i].name, name);
			for (int k = 0; pass == 1 && module >= 0 && k < p[i].parts && k < FW89_STORE_PARTS; k++)
				found |= p[i].part[k] == module;
			if (found) {
				*out = p[i];
				ret = 0;
			}
		}
	free(p);
	return ret;
}

const char *fw89_store_titled(
        const char *title, const char *target, const char *why, char *out, size_t len) {
	size_t n = strcspn(target, ".");
	if (!strncmp(why, title, strlen(title)) || strncmp(why, target, n) ||
	        (why[n] && why[n] != ' ' && why[n] != '.'))
		snprintf(out, len, "%s", why);
	else
		snprintf(out, len, "%s%s", title, why + n + strcspn(why + n, " "));
	return out;
}

bool fw89_store_unused(const struct fw89_store_package *p) {
	return !p->app[0] && p->kind == FW89_MODULE_LIBRARY && !p->system && !p->users[0];
}
