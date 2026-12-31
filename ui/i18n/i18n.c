/* SPDX-License-Identifier: MIT */
/*
 * Translations: the tables tools/i18n/gen_strings.py compiles from assets/strings/. A key
 * missing in the current language falls back to English, then to the key itself.
 */
#include <fw89/system/app.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <fw89/text.h>
#include <string.h>

#include "ui/core.h"

static enum ui_lang lang = UI_LANG_EN;

void ui_lang_set(enum ui_lang l) {
	lang = l;
}

enum ui_lang ui_lang_get(void) {
	return lang;
}

static const char *lookup(const char *key) {
	/* Each catalog table has its own sorted rows, so an insertion only shifts that table. */
	int lo = 0, hi = UI_STR_TABLES - 1;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		const struct ui_str_table *table = &ui_str_tables[mid];
		if (strcmp(table->rows[table->count - 1].key, key) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	const struct ui_str_table *table = &ui_str_tables[lo];
	lo = 0;
	hi = table->count - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		const struct ui_str_row *row = &table->rows[mid];
		int c = strcmp(row->key, key);
		if (c == 0)
			return row->values[lang] ? row->values[lang] : row->values[UI_LANG_EN];
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

const char *ui_tr(const char *key) {
	const char *s = lookup(key);
	return s ? s : key;
}

/* CLDR plural categories of the catalog languages (tools/i18n/gen_strings.py FORMS). */
static const char *plural(long n) {
	unsigned long a = n < 0 ? 0UL - (unsigned long)n : (unsigned long)n;
	if (lang == UI_LANG_RU) {
		if (a % 10 == 1 && a % 100 != 11)
			return "one";
		if (a % 10 >= 2 && a % 10 <= 4 && (a % 100 < 12 || a % 100 > 14))
			return "few";
		return "many";
	}
	return a == 1 ? "one" : "other";
}

static int subst(char *buf, size_t len, const char *fmt, const char *name, const char *value) {
	size_t o = 0, nl = strlen(name);
	const char *p = fmt;
	if (!buf || !len)
		return -EINVAL;
	for (; *p && o + 1 < len; p++) {
		if (p[0] == '{' && strncmp(p + 1, name, nl) == 0 && p[1 + nl] == '}') {
			if (strlen(value) >= len - o) {
				buf[o] = 0;
				return -ENOSPC;
			}
			for (const char *q = value; *q; q++)
				buf[o++] = *q;
			p += nl + 1;
		} else {
			buf[o++] = *p;
		}
	}
	buf[o] = '\0';
	return *p ? -ENOSPC : 0;
}

const char *ui_trn(const char *key, long n, char *buf, size_t len) {
	char k[96];
	snprintf(k, sizeof(k), "%s.%s", key, plural(n));
	const char *fmt = lookup(k);
	if (!fmt) {
		snprintf(k, sizeof(k), "%s.other", key);
		fmt = lookup(k);
	}
	if (!fmt)
		fmt = ui_tr(key);
	char num[24];
	snprintf(num, sizeof(num), "%ld", n);
	subst(buf, len, fmt, "n", num);
	return buf;
}

void ui_date_short(char *buf, size_t len, int wday, int mday, int mon) {
	char kw[24], km[24];
	snprintf(kw, sizeof(kw), "ui.weekdays.%d", wday);
	snprintf(km, sizeof(km), "ui.months.%d", mon);
	snprintf(buf, len, "%s, %d %s", ui_tr(kw), mday, ui_tr(km));
}

/* The mockup's size(): bytes, whole KB, then MB and GB with one decimal. */
void ui_size_text(char *buf, size_t len, uint64_t bytes) {
	static const uint64_t unit[] = {1, 1024, 1024 * 1024, 1024 * 1024 * 1024};
	char k[32];
	int u = 3;
	while (u > 0 && bytes < unit[u])
		u--;
	snprintf(k, sizeof(k), "ui.size_units.%d", u);
	if (u == 0) {
		snprintf(buf, len, "%u %s", (unsigned)bytes, ui_tr(k));
	} else if (u == 1) {
		uint64_t kb = (bytes + 512) / 1024;
		snprintf(buf, len, "%u %s", (unsigned)(kb ? kb : 1), ui_tr(k));
	} else {
		uint64_t tenths = (bytes * 10 + unit[u] / 2) / unit[u];
		snprintf(buf, len, "%u%s%u %s", (unsigned)(tenths / 10), ui_tr("ui.decimal"),
		        (unsigned)(tenths % 10), ui_tr(k));
	}
}

void ui_free_text(char *buf, size_t len, uint64_t bytes) {
	char size[48];
	ui_size_text(size, sizeof(size), bytes);
	subst(buf, len, ui_tr("ui.free"), "size", size);
}

const char *fw89_tr(const char *key) {
	return ui_tr(key);
}

const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	return ui_trn(key, n, buf, len);
}

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	ui_size_text(buf, len, bytes);
}

struct app_translations {
	struct app_translations *next;
	const struct fw89_translation *entries;
	unsigned count;
	char language[];
};

void ui_translations_clear(fw89_app *app) {
	while (app->translations) {
		struct app_translations *t = app->translations;
		app->translations = t->next;
		free(t);
	}
}

int fw89_app_add_translations(fw89_app *app, const char *code,
        const struct fw89_translation *entries, unsigned count) {
	if (!app || !code || !*code || !entries || !count)
		return -EINVAL;
	for (struct app_translations *t = app->translations; t; t = t->next)
		if (!strcmp(code, t->language))
			return -EEXIST;
	for (unsigned i = 0; i < count; i++) {
		if (!entries[i].key || !*entries[i].key || !entries[i].text)
			return -EINVAL;
		for (unsigned j = 0; j < i; j++)
			if (!strcmp(entries[i].key, entries[j].key))
				return -EEXIST;
	}
	size_t size = strlen(code) + 1;
	struct app_translations *t = malloc(sizeof(*t) + size);
	if (!t)
		return -ENOMEM;
	t->next = app->translations;
	t->entries = entries;
	t->count = count;
	memcpy(t->language, code, size);
	app->translations = t;
	return 0;
}

static const char *app_lookup(fw89_app *app, const char *key) {
	for (struct app_translations *t = app ? app->translations : NULL; t; t = t->next) {
		if (strcmp(t->language, ui_lang_codes[lang]))
			continue;
		for (unsigned i = 0; i < t->count; i++)
			if (!strcmp(t->entries[i].key, key))
				return t->entries[i].text;
	}
	return lookup(key);
}

const char *fw89_app_translate(fw89_app *app, const char *key) {
	if (!key)
		return "";
	const char *text = app_lookup(app, key);
	return text ? text : key;
}

int fw89_app_translate_plural(fw89_app *app, const char *key, long count, char *buf, size_t size) {
	char k[128], num[24];
	if (!key || !buf || !size)
		return -EINVAL;
	if (strlen(key) + sizeof(".other") > sizeof(k))
		return -ENAMETOOLONG;
	snprintf(k, sizeof(k), "%s.%s", key, plural(count));
	const char *fmt = app_lookup(app, k);
	if (!fmt) {
		snprintf(k, sizeof(k), "%s.other", key);
		fmt = app_lookup(app, k);
	}
	snprintf(num, sizeof(num), "%ld", count);
	return subst(buf, size, fmt ? fmt : fw89_app_translate(app, key), "n", num);
}

int fw89_format_file_size(uint64_t bytes, char *buf, size_t size) {
	if (!buf || !size)
		return -EINVAL;
	char text[64];
	ui_size_text(text, sizeof(text), bytes);
	return (size_t)snprintf(buf, size, "%s", text) >= size ? -ENOSPC : 0;
}
