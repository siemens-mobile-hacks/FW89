/* SPDX-License-Identifier: MIT */
/*
 * lib/settings: a typed key-value store in namespaces.
 *
 * - A namespace is a compiled table of keys (struct settings_ns) with their types and defaults,
 *   stored as one file, <dir>/<name> (the firmware's dir is FW89_VAR_SETTINGS, platform/paths.h).
 * - A key that is not in the file has its default. A file that is missing or damaged gives the
 *   defaults; nothing is written until a value changes. A file that is there but can't be read (no
 *   memory, an I/O error) gives the defaults too, and is never written: setting a value fails.
 * - Every change rewrites the file through lib/safefile: <name>.tmp is written and fsynced, then
 *   renamed over the old one. Opening a namespace finishes a rename that a cut interrupted (only
 *   a whole <name>.tmp is left), so a power cut leaves the old values or the new ones.
 * - Each namespace has a version. A file with an older version is passed to the namespace's
 *   migration hook when it is opened, then saved with the current version.
 * - Opening a namespace that is already open (same table, same directory) shares its values, so
 *   every user sees every change at once. Each handle has its own bus endpoint, through which
 *   its changes are published as SETTINGS_EVT_CHANGED on BUS_TOPIC_SETTINGS.
 * - Thread-safe. Errors are negative errno values.
 */
#ifndef FW89_SETTINGS_SETTINGS_H
#define FW89_SETTINGS_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus/bus.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SETTINGS_VALUE_MAX 256 /* bytes of a blob, or of a string with its NUL */
#define SETTINGS_KEY_ALL   0xFFFFu

/* Namespace ids, for change notifications. Append-only. */
enum settings_ns_id {
	SETTINGS_NS_SYSTEM = 1, /* language, time zone */
	SETTINGS_NS_POWER = 2,  /* powerd: backlight, brightness, keypad lock */
	SETTINGS_NS_AUDIO = 3,  /* audiod: volume, EQ, resume position */
	SETTINGS_NS_MEDIA = 4,  /* mediad: legacy encoding, shuffle and repeat defaults */
	SETTINGS_NS_UI = 5,     /* the shell and apps */
	SETTINGS_NS_TELEPHONY = 6, /* services/telephony: GSM on or off */
	SETTINGS_NS_BATTERY = 7,   /* powerd: the gauge's state for the next start */
	SETTINGS_NS_USB = 8,       /* storaged: preferred USB functions */
	SETTINGS_NS_TEST = 0xF000,
};

enum settings_type {
	SETTINGS_INT = 1,
	SETTINGS_BOOL,
	SETTINGS_STR,
	SETTINGS_BLOB,
};

struct settings_key {
	uint16_t id; /* stored in the file: never reuse an id for another meaning */
	uint8_t type;
	const char *name;
	int32_t min, max;    /* INT: range; STR: capacity with the NUL; BLOB: capacity */
	int32_t def;         /* INT, BOOL */
	const void *def_ptr; /* STR: a string; BLOB: bytes */
	uint16_t def_len;    /* BLOB */
};

/* clang-format off */
#define SETTINGS_KEY_INT(id_, name_, def_, min_, max_) \
	{.id = (id_), .type = SETTINGS_INT, .name = (name_), .min = (min_), .max = (max_), \
	 .def = (def_)}
#define SETTINGS_KEY_BOOL(id_, name_, def_) \
	{.id = (id_), .type = SETTINGS_BOOL, .name = (name_), .min = 0, .max = 1, .def = (def_)}
#define SETTINGS_KEY_STR(id_, name_, def_, cap_) \
	{.id = (id_), .type = SETTINGS_STR, .name = (name_), .max = (cap_), .def_ptr = (def_)}
#define SETTINGS_KEY_BLOB(id_, name_, def_, def_len_, cap_) \
	{.id = (id_), .type = SETTINGS_BLOB, .name = (name_), .max = (cap_), .def_ptr = (def_), \
	 .def_len = (def_len_)}
/* clang-format on */

struct settings;
struct settings_old;

struct settings_ns {
	const char *name; /* the file name: letters, digits, '_', '-' */
	uint16_t id;      /* enum settings_ns_id */
	uint16_t version;
	const struct settings_key *keys;
	size_t n_keys;
	/*
	 * Called by settings_open() for a file older than version. s holds the file's values for
	 * keys whose id and type still match and defaults for the rest; old gives every record of
	 * the file. Changes made with settings_set_*() are saved once, after the hook. A negative
	 * return discards the file's values (defaults).
	 */
	int (*migrate)(struct settings *s, uint16_t from_version, const struct settings_old *old);
};

struct settings_changed {
	uint16_t ns;  /* enum settings_ns_id */
	uint16_t key; /* SETTINGS_KEY_ALL after settings_reset() */
};

struct settings_info {
	bool from_file;        /* values were read from a file */
	bool damaged;          /* a file was there but unreadable; defaults are in use */
	uint16_t file_version; /* of the file read, 0 without one */
	bool migrated;
};

/*
 * Opens namespace ns in dir, made with its parents if missing. bus may be NULL: changes through
 * this handle are then not published. NULL with errno set on failure (EINVAL for a broken table
 * or a NULL dir).
 */
struct settings *settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus);
void settings_close(struct settings *s);

/* Getters of a missing key or of the wrong type give 0, false or an empty value. */
int32_t settings_get_int(struct settings *s, uint16_t key);
bool settings_get_bool(struct settings *s, uint16_t key);
/* Copies the string into buf (cut on a code-point boundary to fit cap); returns its length. */
int settings_read_string(struct settings *s, uint16_t key, char *buf, size_t cap);
size_t settings_get_str(struct settings *s, uint16_t key, char *buf, size_t cap);
/* Copies up to cap bytes; returns the blob's full length. */
size_t settings_get_blob(struct settings *s, uint16_t key, void *buf, size_t cap);

/*
 * Setters save and publish when the value changes. -ENOENT for an unknown key, -EINVAL for the
 * wrong type, -ERANGE outside the key's range, -E2BIG over its capacity, -EILSEQ for a string
 * that isn't UTF-8, or the error of the save (the old value then stays). A save refused with
 * -EROFS (a read-only /data) isn't an error: the new value holds, unsaved, until the next start.
 */
int settings_set_int(struct settings *s, uint16_t key, int32_t value);
int settings_set_bool(struct settings *s, uint16_t key, bool value);
int settings_set_str(struct settings *s, uint16_t key, const char *value);
int settings_set_blob(struct settings *s, uint16_t key, const void *data, size_t len);

/* Back to the defaults: the file is removed, and SETTINGS_KEY_ALL is published. */
int settings_reset(struct settings *s);

void settings_get_info(struct settings *s, struct settings_info *out);

/* For migration hooks: a record of the old file. False if it has none with this id. */
bool settings_old_get(
        const struct settings_old *old, uint16_t id, uint8_t *type, const void **data, size_t *len);
/* The value of an old SETTINGS_INT or SETTINGS_BOOL record. */
bool settings_old_int(const struct settings_old *old, uint16_t id, int32_t *value);

#ifdef __cplusplus
}
#endif

#endif
