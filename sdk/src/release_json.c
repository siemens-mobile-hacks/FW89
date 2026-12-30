/* SPDX-License-Identifier: MIT */
/* The SDK owns the response buffers. Decoded strings live until the update ends. */
#if defined(__NuttX__) || defined(FW89_RELEASE_TEST)
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <text/json.h>
#include "release.h"

enum {
	ROOT = 1,
	CORE,
	PACKAGES,
	PACKAGE,
	PARTS,
	PART,
	REQUIRES,
	RULES,
	RULE,
	TABLE,
	STRUCTS,
	PUBLIC,
	PRIVATE,
	ROW
};

struct parser {
	struct release *r;
	unsigned first, columns, part_fields, package_fields, core_fields, root_fields;
	char *bundle, *root, *index, *row[4];
	unsigned bytes, versions[2], table;
	struct release_item part;
	bool bad;
};

static bool hex(const char *s, size_t n) {
	return s && strlen(s) == n && strspn(s, "0123456789abcdef") == n;
}

static bool id(const char *s) {
	return s && *s && strlen(s) <= APPSTORE_NAME_MAX &&
	       strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789._-") == strlen(s);
}

static char *string(const struct json_value *v) {
	return v->type == J_STRING && v->str.len && strlen(v->str.s) == v->str.len ? (char *)v->str.s
	                                                                           : NULL;
}

static int enter(void *ctx, int where, const struct json_string *key) {
	(void)ctx;
	if (where == ROOT) {
		if (json_is(key, "firmware"))
			return CORE;
		if (json_is(key, "packages"))
			return PACKAGES;
		if (json_is(key, "migrations"))
			return RULES;
	}
	if (where == PACKAGE && json_is(key, "parts"))
		return PARTS;
	if (where == PART && json_is(key, "requires"))
		return REQUIRES;
	if (where == TABLE) {
		if (json_is(key, "structures"))
			return STRUCTS;
		if (json_is(key, "exports"))
			return PUBLIC;
		if (json_is(key, "internalExports"))
			return PRIVATE;
	}
	return 0;
}

static int item(void *ctx, int where) {
	struct parser *p = ctx;
	if (p->bad)
		return 0;
	switch (where) {
		case PACKAGES:
			p->first = p->r->count;
			p->bundle = NULL;
			p->package_fields = 0;
			return PACKAGE;
		case PARTS:
			p->part = (struct release_item){.deps = "-"};
			p->part_fields = 0;
			return PART;
		case RULES:
		case STRUCTS:
		case PUBLIC:
		case PRIVATE:
			p->columns = 0;
			p->table = (unsigned)where;
			return where == RULES ? RULE : ROW;
		case REQUIRES:
		case RULE:
		case ROW:
			return 0;
		default:
			p->bad = true;
			return 0;
	}
}

static void member(
        void *ctx, int where, const struct json_string *key, const struct json_value *v) {
	struct parser *p = ctx;
	if (p->bad)
		return;
	struct release *r = p->r;
	char *s = string(v);
	bool num = v->type == J_INTEGER && v->integer >= 0;
	unsigned x = num ? (unsigned)v->integer : 0;
	int child = enter(ctx, where, key);
	if (where == ROOT || where == TABLE) {
		p->root_fields++;
		if (child && v->type == (child == CORE ? J_OBJECT : J_ARRAY))
			return;
		if (where == TABLE || !s) {
			p->bad = true;
			return;
		}
		if (json_is(key, "format"))
			p->bad = strcmp(s, "FW89/2") != 0;
		else if (json_is(key, "platform"))
			r->platform = s;
		else if (json_is(key, "channel"))
			r->channel = s;
		else if (json_is(key, "commit") && strlen(s) >= 7 && strlen(s) < 16 && hex(s, strlen(s)))
			r->commit = s;
		else if (json_is(key, "sdk"))
			r->sdk = s;
		else
			p->bad = true;
	} else if (where == CORE) {
		p->core_fields++;
		if (json_is(key, "bytes") && x && x <= 64u * 1024 * 1024)
			r->core_bytes = x;
		else if (json_is(key, "sha256") && hex(s, 64))
			r->core = s;
		else if (json_is(key, "exportsSha256") && hex(s, 64))
			r->export_hash = s;
		else
			p->bad = true;
	} else if (where == PACKAGE) {
		p->package_fields++;
		if (child == PARTS && v->type == J_ARRAY)
			return;
		if (json_is(key, "id") && id(s))
			p->bundle = s;
		else if (json_is(key, "bytes") && x && x <= 8u * 1024 * 1024)
			p->bytes = x;
		else if (json_is(key, "sha256") && hex(s, 64))
			p->root = s;
		else if (json_is(key, "indexSha256") && hex(s, 64))
			p->index = s;
		else
			p->bad = true;
	} else if (where == PART) {
		struct appstore_part *a = &p->part.part;
		p->part_fields++;
		if (child == REQUIRES && v->type == J_ARRAY)
			return;
		if (json_is(key, "name") && id(s))
			strcpy(a->name, s);
		else if (json_is(key, "version") && s && strlen(s) < sizeof(a->version))
			strcpy(a->version, s);
		else if (json_is(key, "kind") && x >= 1 && x <= 4)
			a->kind = x;
		else if (json_is(key, "flash") && x && x <= 32u * 1024 * 1024 && !(x % APPSTORE_PAGE))
			a->size = x;
		else if (json_is(key, "hot") && num)
			a->hot = x;
		else if (json_is(key, "data") && num)
			a->data = x;
		else if (json_is(key, "metadata") && x && !(x % APPSTORE_PAGE))
			a->meta = x;
		else if (json_is(key, "sdkMin") && s)
			p->part.low = s;
		else if (json_is(key, "sdkMax") && (s || v->type == J_NULL))
			p->part.high = s ? s : "-";
		else if (json_is(key, "receipt") && hex(s, 32)) {
			for (unsigned j = 0; j < 16; j++)
				a->receipt[j] =
				        (uint8_t)(json_hex_digit(s[2 * j]) * 16 + json_hex_digit(s[2 * j + 1]));
		} else
			p->bad = true;
	} else
		p->bad = true;
}

static bool number(const char *s, uint64_t max, uint64_t *value) {
	if (!s || *s < '0' || *s > '9')
		return false;
	char *end;
	errno = 0;
	*value = strtoull(s, &end, 0);
	return !errno && !*end && *value <= max;
}

static bool row(struct parser *p) {
	struct release *r = p->r;
	if (p->table == STRUCTS) {
		if (p->columns != 3 || r->nabi >= 64)
			return false;
		r->abi[r->nabi++] =
		        (struct elfload_abi){p->row[0], (uint16_t)p->versions[0], (uint16_t)p->versions[1]};
		return true;
	}
	uint64_t addr, mask, console = 0;
	if (r->nexports >= sizeof(r->exports) / sizeof(*r->exports) || p->columns < 3 ||
	        !number(p->row[1], UINT32_MAX, &addr) || !number(p->row[2], UINT64_MAX, &mask) ||
	        (p->columns == 4 && !number(p->row[3], UINT32_MAX, &console)))
		return false;
	unsigned i = r->nexports++;
	r->exports[i].name = p->row[0];
	r->exports[i].internal = p->table == PRIVATE;
	r->exports[i].addr = (uint32_t)addr;
	r->exports[i].mask = mask;
	r->exports[i].console = (uint32_t)console;
	return true;
}

static void element(void *ctx, int where, const struct json_value *v) {
	struct parser *p = ctx;
	struct release *r = p->r;
	if (p->bad)
		return;
	char *s = string(v);
	if (where == REQUIRES) {
		if (!s || strchr(s, ',') || !strcmp(s, "-")) {
			p->bad = true;
			return;
		}
		/* Compact the decoded array in place for the dependency walker. */
		if (!strcmp(p->part.deps, "-"))
			p->part.deps = s;
		else {
			char *end = p->part.deps + strlen(p->part.deps);
			*end++ = ',';
			memmove(end, s, strlen(s) + 1);
		}
		p->bad = strlen(p->part.deps) >= 768;
	} else if (where == PARTS) {
		struct appstore_part *a = &p->part.part;
		if (v->type != J_OBJECT || p->part_fields != 11 || r->count >= APPSTORE_MAX ||
		        a->meta > a->size) {
			p->bad = true;
			return;
		}
		for (unsigned i = 0; i < r->count; i++) {
			struct appstore_part *b = &r->items[i].part;
			if (!strcmp(a->name, b->name) &&
			        (a->kind == APPSTORE_RESOURCES) == (b->kind == APPSTORE_RESOURCES)) {
				p->bad = true;
				return;
			}
		}
		a->managed = true;
		r->items[r->count++] = p->part;
	} else if (where == PACKAGES) {
		if (v->type != J_OBJECT || p->package_fields != 5 || !p->bundle || p->first == r->count) {
			p->bad = true;
			return;
		}
		for (unsigned i = 0; i < p->first; i++)
			if (!strcmp(r->items[i].part.bundle, p->bundle)) {
				p->bad = true;
				return;
			}
		for (unsigned i = p->first; i < r->count; i++) {
			struct release_item *a = &r->items[i];
			strcpy(a->part.bundle, p->bundle);
			a->root = p->root;
			a->index = p->index;
			a->bytes = p->bytes;
		}
	} else if (where == RULE) {
		if (p->columns == 1 && v->type == J_NULL)
			s = "-";
		if (p->columns >= 2 || !id(s))
			p->bad = true;
		else
			p->row[p->columns++] = s;
	} else if (where == RULES) {
		if (v->type != J_ARRAY || p->columns != 2 || r->nrules >= APPSTORE_MAX) {
			p->bad = true;
			return;
		}
		r->rules[r->nrules].from = p->row[0];
		r->rules[r->nrules++].to = p->row[1];
	} else if (where == ROW) {
		unsigned col = p->columns++;
		if (p->table == STRUCTS && col > 0) {
			if (col > 2 || v->type != J_INTEGER || v->integer < 0 || v->integer > 65535)
				p->bad = true;
			else
				p->versions[col - 1] = (unsigned)v->integer;
		} else if (col >= 4 || !s)
			p->bad = true;
		else
			p->row[col] = s;
	} else if (where == STRUCTS || where == PUBLIC || where == PRIVATE)
		p->bad = v->type != J_ARRAY || !row(p);
	else
		p->bad = true;
}

int sdk_release_parse(struct release *r, char *body, size_t len, bool exports) {
	struct parser p = {.r = r};
	struct json j = {.ctx = &p, .enter = enter, .member = member, .item = item, .element = element};
	struct json_value v;
	int ret = json_read(&j, body, len, exports ? TABLE : ROOT, &v);
	if (ret)
		return ret;
	if (j.bad_names || p.bad || v.type != J_OBJECT)
		return -EBADMSG;
	if (exports)
		return p.root_fields == 3 && r->nexports ? 0 : -EBADMSG;
	return p.root_fields == 8 && p.core_fields == 3 && r->count &&
	                       (!strcmp(r->channel, "stable") || !strcmp(r->channel, "testing"))
	               ? 0
	               : -EBADMSG;
}
#endif
