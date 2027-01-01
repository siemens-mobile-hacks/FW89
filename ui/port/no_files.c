/* SPDX-License-Identifier: MIT */
/* Files, contacts, settings, mediad and Java programs for the SGOLD shell, which has none of them:
 * what would be kept lasts until the restart. */
#include <fw89/system/fs.h>
#include <errno.h>

#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/system/jars.h>
#include <platform/cpu.h>
#include <safefile/safefile.h>
#include <settings/settings.h>

#include "sdk_port.h"
#include "ui/core.h"

int fw89_app_get_file_path(const char *app_id, const char *name, char *buf, size_t len) {
	(void)app_id;
	(void)name;
	(void)buf;
	(void)len;
	return -ENOSYS;
}

int fw89_file_replace(const char *path, const void *data, size_t len) {
	(void)path;
	(void)data;
	(void)len;
	return -ENOSYS;
}

int fw89_file_open_legacy(const char *path, bool (*valid)(const char *tmp, void *ctx), void *ctx) {
	(void)path;
	(void)valid;
	(void)ctx;
	return -ENOSYS;
}

uint32_t fw89_contact_generation(void) {
	return 0;
}

int fw89_contact_get(uint32_t id, struct fw89_contact *out) {
	(void)id;
	(void)out;
	return -ENOENT;
}

int fw89_contact_search_by_birthday(unsigned month, unsigned day, uint32_t *ids, unsigned max) {
	(void)month;
	(void)day;
	(void)ids;
	(void)max;
	return 0;
}

int sdk_birthdays(void (*each)(uint32_t id, const struct fw89_birthday *b, void *ctx), void *ctx) {
	(void)each;
	(void)ctx;
	return 0;
}

struct settings *settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus) {
	(void)ns;
	(void)dir;
	(void)bus;
	errno = ENOSYS;
	return NULL;
}

int32_t settings_get_int(struct settings *s, uint16_t key) {
	(void)s;
	(void)key;
	return 0;
}

bool settings_get_bool(struct settings *s, uint16_t key) {
	(void)s;
	(void)key;
	return false;
}

int sdk_media_call(uint16_t type, const struct mediad_msg *req, struct mediad_msg *reply) {
	(void)type;
	(void)req;
	(void)reply;
	return -ENOSYS;
}

/* The shell sets no cap. */
enum cpu_level cpu_max(void) {
	return CPU_LEVEL_104M;
}

int safefile_recover(const char *path, bool (*valid)(const char *path, void *ctx), void *ctx) {
	(void)path;
	(void)valid;
	(void)ctx;
	return -ENOSYS;
}

struct ui_image *ui_java_icon(const char *path, unsigned max) {
	(void)path;
	(void)max;
	return NULL;
}

bool jars_get(struct jars *l) {
	(void)l;
	return false;
}

void jars_put(struct jars *l) {
	(void)l;
}

const char *jars_path(const struct jars *l, unsigned i) {
	(void)l;
	(void)i;
	return "";
}

const char *jars_title(const struct jars *l, unsigned i, char name[FW89_JAVA_NAME_MAX + 1]) {
	(void)l;
	(void)i;
	(void)name;
	return "";
}

int fw89_file_read_all(const char *path, void *buffer, size_t capacity) {
	(void)path;
	(void)buffer;
	(void)capacity;
	return -ENOENT;
}
