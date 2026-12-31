/* SPDX-License-Identifier: MIT */
/*
 * An app's settings (fw89/settings.h) on lib/settings: each app table is turned into a
 * lib/settings namespace "app-<name>" (SETTINGS_NS_UI) while open. The last close releases all
 * pointers into the app before its module can be unloaded.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <settings/settings.h>

#include <fw89/settings.h>

#include "sdk_port.h"

#define NS_MAX       16
#define NAME_MAX_LEN 20

static pthread_mutex_t conv_lock = PTHREAD_MUTEX_INITIALIZER;

static struct conv {
	unsigned refs;
	const struct fw89_settings_definition *def;
	struct settings_ns ns;
	struct settings_key *keys;
	char name[NAME_MAX_LEN + 5];
} convs[NS_MAX];

static bool name_ok(const char *n) {
	size_t len = n ? strlen(n) : 0;
	if (!len || len > NAME_MAX_LEN)
		return false;
	for (; *n; n++)
		if (!((*n >= 'a' && *n <= 'z') || (*n >= 'A' && *n <= 'Z') || (*n >= '0' && *n <= '9') ||
		            *n == '_' || *n == '-'))
			return false;
	return true;
}

static struct conv *convert(const struct fw89_settings_definition *def) {
	struct conv *free_slot = NULL;
	for (unsigned i = 0; i < NS_MAX; i++) {
		if (convs[i].def == def)
			return &convs[i];
		if (!convs[i].def && !free_slot)
			free_slot = &convs[i];
	}
	if (!free_slot || !name_ok(def->name) || !def->count || !def->settings) {
		errno = free_slot ? EINVAL : ENOMEM;
		return NULL;
	}
	struct settings_key *keys = calloc(def->count, sizeof(*keys));
	if (!keys) {
		errno = ENOMEM;
		return NULL;
	}
	for (unsigned i = 0; i < def->count; i++) {
		const struct fw89_setting *k = &def->settings[i];
		keys[i].id = k->id;
		keys[i].name = k->name;
		switch (k->type) {
			case FW89_SETTING_INT:
				keys[i].type = SETTINGS_INT;
				keys[i].min = k->min;
				keys[i].max = k->max;
				keys[i].def = k->default_value;
				break;
			case FW89_SETTING_BOOL:
				keys[i].type = SETTINGS_BOOL;
				keys[i].max = 1;
				keys[i].def = !!k->default_value;
				break;
			case FW89_SETTING_STRING:
				if (!k->string_size || k->string_size > 256) {
					free(keys);
					errno = EINVAL;
					return NULL;
				}
				keys[i].type = SETTINGS_STR;
				keys[i].max = k->string_size;
				keys[i].def_ptr = k->default_string ? k->default_string : "";
				break;
			default:
				free(keys);
				errno = EINVAL;
				return NULL;
		}
	}
	free_slot->def = def;
	free_slot->keys = keys;
	snprintf(free_slot->name, sizeof(free_slot->name), "app-%s", def->name);
	free_slot->ns = (struct settings_ns){.name = free_slot->name,
	        .id = SETTINGS_NS_UI,
	        .version = def->version,
	        .keys = keys,
	        .n_keys = def->count};
	return free_slot;
}

struct fw89_settings {
	struct conv *table;
	struct settings *handle;
};

static void release(struct conv *table) {
	pthread_mutex_lock(&conv_lock);
	if (!--table->refs) {
		free(table->keys);
		memset(table, 0, sizeof(*table));
	}
	pthread_mutex_unlock(&conv_lock);
}

static fw89_settings *open_settings(const struct fw89_settings_definition *def) {
	if (!def) {
		errno = EINVAL;
		return NULL;
	}
	fw89_settings *st = malloc(sizeof(*st));
	if (!st)
		return NULL;
	pthread_mutex_lock(&conv_lock);
	st->table = convert(def);
	if (st->table)
		st->table->refs++;
	pthread_mutex_unlock(&conv_lock);
	if (!st->table) {
		free(st);
		return NULL;
	}
	st->handle = settings_open(&st->table->ns, sdk_port_settings_dir(), sdk_port_bus());
	if (!st->handle) {
		release(st->table);
		free(st);
		return NULL;
	}
	return st;
}

int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	if (!out)
		return -EINVAL;
	*out = open_settings(def);
	return *out ? 0 : errno ? -errno : -ENOMEM;
}

void fw89_settings_close(fw89_settings *st) {
	if (st) {
		settings_close(st->handle);
		release(st->table);
		free(st);
	}
}

static int check_key(fw89_settings *st, uint16_t id, unsigned type) {
	if (!st)
		return -EINVAL;
	const struct fw89_settings_definition *def = st->table->def;
	for (unsigned i = 0; i < def->count; i++)
		if (def->settings[i].id == id)
			return def->settings[i].type == type ? 0 : -EINVAL;
	return -ENOENT;
}

int fw89_settings_get_int(fw89_settings *st, uint16_t id, int32_t *out) {
	int err = out ? check_key(st, id, FW89_SETTING_INT) : -EINVAL;
	if (!err)
		*out = settings_get_int(st->handle, id);
	return err;
}

int fw89_settings_get_bool(fw89_settings *st, uint16_t id, bool *out) {
	int err = out ? check_key(st, id, FW89_SETTING_BOOL) : -EINVAL;
	if (!err)
		*out = settings_get_bool(st->handle, id);
	return err;
}

int fw89_settings_get_string(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	return settings_read_string(st ? st->handle : NULL, id, buf, len);
}

int fw89_settings_set_int(fw89_settings *st, uint16_t id, int32_t value) {
	return settings_set_int(st ? st->handle : NULL, id, value);
}

int fw89_settings_set_bool(fw89_settings *st, uint16_t id, bool value) {
	return settings_set_bool(st ? st->handle : NULL, id, value);
}

int fw89_settings_set_string(fw89_settings *st, uint16_t id, const char *value) {
	return settings_set_str(st ? st->handle : NULL, id, value);
}

int fw89_settings_reset(fw89_settings *st) {
	return settings_reset(st ? st->handle : NULL);
}
