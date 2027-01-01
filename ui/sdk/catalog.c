/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fw89/system/catalog.h>
#include <fw89/icons.h>
#include <text/json.h>

enum {
	ROOT = 1,
	LIST,
	ENTRY,
	MODELS,
	SHOTS,
	BUNDLE,
	CATEGORIES
};
struct reader {
	struct catalog *out;
	const char *platform, *model;
	struct catalog_item current;
	bool updates, schema, list, total, matches, build, bundle, bad;
	unsigned cap;
};

static int enter(void *ctx, int where, const struct json_string *key) {
	struct reader *r = ctx;
	if (where == ROOT && json_is(key, r->updates ? "updates" : "apps"))
		return LIST;
	if (where == ENTRY) {
		if (json_is(key, "models"))
			return MODELS;
		if (json_is(key, "screenshots"))
			return SHOTS;
		if (json_is(key, "categories"))
			return CATEGORIES;
		if (r->updates && json_is(key, "apps")) {
			r->bundle = true;
			return BUNDLE;
		}
	}
	return 0;
}

static int item(void *ctx, int where) {
	struct reader *r = ctx;
	if (where != LIST)
		return 0;
	r->current = (struct catalog_item){.icon = FW89_ICON_SQUARES_FOUR, .description = ""};
	r->matches = r->build = r->bundle = false;
	return ENTRY;
}

static void member(
        void *ctx, int where, const struct json_string *key, const struct json_value *v) {
	struct reader *r = ctx;
	struct catalog_item *i = &r->current;
	if (where == ROOT) {
		if (json_is(key, "schema"))
			r->schema = v->type == J_INTEGER && v->integer == 1;
		if (json_is(key, r->updates ? "updates" : "apps"))
			r->list = v->type == J_ARRAY;
		if (json_is(key, "total") && v->type == J_INTEGER && v->integer >= 0) {
			r->total = true;
			r->out->total = v->integer;
		}
		return;
	}
	if (where != ENTRY && where != BUNDLE)
		return;
	struct catalog_file *f = where == BUNDLE ? &i->bundle : &i->file;
	if (v->type == J_INTEGER && v->integer >= 0) {
		if (json_is(key, "size"))
			f->size = v->integer;
		if (where == ENTRY && json_is(key, "icon") && v->integer < FW89_ICON_COUNT)
			i->icon = v->integer;
	}
	if (v->type != J_STRING)
		return;
	const char *s = v->str.s;
	if (strlen(s) != v->str.len)
		r->bad = true;
	if (json_is(key, "name"))
		f->name = s;
	if (json_is(key, "title"))
		f->title = s;
	if (json_is(key, "version"))
		f->version = s;
	if (json_is(key, "url"))
		f->url = s;
	if (json_is(key, "sha256"))
		f->sha256 = s;
	if (where != ENTRY)
		return;
	if (json_is(key, "newer_sdk"))
		i->newer_sdk = s;
	if (json_is(key, "description"))
		i->description = s;
	if (r->updates && json_is(key, "filename") && *s)
		i->filename = s;
	if (json_is(key, "release"))
		i->release = s;
	if (json_is(key, "build"))
		r->build = !strcmp(s, r->platform);
}

static bool file_url(const char *s, const char *suffix) {
	return s && !strncmp(s, "/files/", 7) && strspn(s + 7, "0123456789abcdef") == 64 &&
	       !strcmp(s + 71, suffix);
}

static bool valid(const struct catalog_file *f, bool update) {
	return f->name && *f->name && f->version && *f->version && f->size && f->sha256 &&
	       file_url(f->url, update ? ".upd89" : ".pkg89") && strlen(f->sha256) == 64 &&
	       !memcmp(f->url + 7, f->sha256, 64);
}

static void element(void *ctx, int where, const struct json_value *v) {
	struct reader *r = ctx;
	struct catalog_item *i = &r->current;
	struct catalog *out = r->out;
	if (v->type == J_STRING && strlen(v->str.s) != v->str.len) {
		r->bad = true;
		return;
	}
	if (where == MODELS && v->type == J_STRING && !strcasecmp(v->str.s, r->model))
		r->matches = true;
	if (where == SHOTS && v->type == J_STRING && file_url(v->str.s, ".png") && i->nshots < 8)
		i->shots[i->nshots++] = v->str.s;
	if (where == CATEGORIES && v->type == J_STRING && json_is(&v->str, "Games"))
		i->game = true;
	if (where != LIST || r->bad)
		return;
	if (v->type != J_OBJECT || !valid(&i->file, r->updates) ||
	        (r->bundle && !valid(&i->bundle, false))) {
		r->bad = true;
		return;
	}
	if (r->updates && !(r->matches && r->build))
		return;
	if (!i->file.title)
		i->file.title = i->file.name;
	if (!i->release)
		i->release = "";
	if (out->count == r->cap) {
		r->cap += 10;
		void *p = realloc(out->items, r->cap * sizeof(*out->items));
		if (!p) {
			r->bad = true;
			return;
		}
		out->items = p;
	}
	out->items[out->count++] = *i;
}

int fw89_catalog_read(struct catalog *out, char *data, size_t len, const char *platform,
        const char *model, bool updates) {
	*out = (struct catalog){0};
	struct reader r = {.out = out, .model = model, .platform = platform, .updates = updates};
	struct json j = {.ctx = &r, .enter = enter, .item = item, .member = member, .element = element};
	struct json_value root;
	if (json_read(&j, data, len, ROOT, &root) || j.bad_names || r.bad || !r.schema || !r.list ||
	        (!updates && (!r.total || out->total < out->count))) {
		free(out->items);
		*out = (struct catalog){0};
		return -EBADMSG;
	}
	return 0;
}

struct channel_reader {
	const char *model;
	int mask;
	bool schema, found;
};

static int channel_enter(void *ctx, int where, const struct json_string *key) {
	struct channel_reader *r = ctx;
	if (where == ROOT && json_is(key, "channels"))
		return MODELS;
	return where == MODELS && !strcasecmp(key->s, r->model) ? LIST : 0;
}

static void channel_member(
        void *ctx, int where, const struct json_string *key, const struct json_value *v) {
	struct channel_reader *r = ctx;
	if (where == ROOT && json_is(key, "schema"))
		r->schema = v->type == J_INTEGER && v->integer == 1;
	if (where == MODELS && !strcasecmp(key->s, r->model))
		r->found = v->type == J_ARRAY;
}

static void channel_element(void *ctx, int where, const struct json_value *v) {
	struct channel_reader *r = ctx;
	if (where != LIST || v->type != J_STRING)
		return;
	static const char *const names[] = {
	        "stable", "testing", "one-offs", "stable-plan", "testing-plan"};
	for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++)
		if (json_is(&v->str, names[i]))
			r->mask |= 1 << i;
}

int fw89_catalog_channels(char *data, size_t len, const char *model) {
	struct channel_reader r = {.model = model};
	struct json j = {.ctx = &r,
	        .enter = channel_enter,
	        .member = channel_member,
	        .element = channel_element};
	struct json_value root;
	if (json_read(&j, data, len, ROOT, &root) || j.bad_names || !r.schema || !r.found)
		return -EBADMSG;
	return r.mask;
}
