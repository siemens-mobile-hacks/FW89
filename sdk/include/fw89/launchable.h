/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/ui.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_LAUNCHABLE_PHONE_NUMBER  "tel:"
#define FW89_LAUNCHABLE_APP           "app:"
#define FW89_LAUNCHABLE_JAVA_PROGRAM  "java:"
#define FW89_LAUNCHABLE_SETTINGS_PAGE "set:"
#define FW89_LAUNCHABLE_ID_SIZE       261
#define FW89_LAUNCHABLE_NAME_SIZE     97
#define FW89_STRUCT_V_LAUNCHABLE      1
struct fw89_launchable {
	char id[FW89_LAUNCHABLE_ID_SIZE];
	char name[FW89_LAUNCHABLE_NAME_SIZE]; /* fallback at selection */
};
#define FW89_STRUCT_V_LAUNCHABLE_INFO 1
struct fw89_launchable_info {
	char name[FW89_LAUNCHABLE_NAME_SIZE]; /* current display name */
	uint16_t icon;
	bool name_scrolls, is_missing;
	const char *app_id; /* optional, borrowed from the input */
};
typedef struct fw89_launchable_list fw89_launchable_list;

enum fw89_launchable_kind {
	FW89_LAUNCHABLE_KIND_APP = 1u << 0,
	FW89_LAUNCHABLE_KIND_JAVA = 1u << 1,
	FW89_LAUNCHABLE_KIND_SETTINGS_PAGE = 1u << 2,
	FW89_LAUNCHABLE_KIND_PHONE_NUMBER = 1u << 3
};
#define FW89_STRUCT_V_LAUNCHABLE_PICKER 1
struct fw89_launchable_picker {
	const char *title;
	uint32_t kinds;
	const char *initial_number; /* optional */
	bool (*chosen)(fw89_screen *screen, const struct fw89_launchable *value, void *context);
};

bool fw89_name_matches_typed_digits(const char *name, const char *digits);

/* Resolves from cache. A missing item uses the saved label and sets is_missing. app_id borrows the
 * input ID. Reject invalid prefixes, paths and malformed UTF-8 with -EINVAL. */
int fw89_launchable_get_info(
        const struct fw89_launchable *launchable, struct fw89_launchable_info *out);

/* Releases the retained cache and sorted index. Close each successful open. NULL is safe. App close
 * reclaims remaining snapshots. */
void fw89_launchable_list_close(fw89_launchable_list *list);

/* Number of entries in this snapshot, unchanged until close. Zero is a valid empty result. */
unsigned fw89_launchable_list_count(const fw89_launchable_list *list);

/* Copies a single result in constant time. Returns -ENOENT past the last index. The copied entry
 * remains valid after list close. */
int fw89_launchable_list_get(
        const fw89_launchable_list *list, unsigned index, struct fw89_launchable *out);

/* Opens a cached snapshot sorted by localized name then ID. Choose APP, JAVA or both. NULL or empty
 * digits shows all. -EAGAIN while loading. No disk scan in the UI. */
int fw89_launchable_list_open(
        fw89_app *app, uint32_t kinds, const char *digits, fw89_launchable_list **out);

/* Revalidates the ID and opens through the system UI. A number requires confirmation. Returns
 * status without displaying a second error. Caller presents failures. */
int fw89_launchable_open(const struct fw89_launchable *launchable);

/* Pushes a searchable picker for a nonempty kinds mask. chosen borrows a validated, NUL-terminated
 * value for the callback. True dismisses. False keeps the picker open. */
fw89_screen *fw89_launchable_picker_push(
        fw89_app *app, const struct fw89_launchable_picker *definition, void *context);

/* Opens the built-in menu above the current app. Back restores the caller. Available even when a
 * custom launcher handles Center. */
void fw89_main_menu_open(void);

/* Copies the icon key immediately. Uses a cached pack or Java icon, then a built-in fallback. Never
 * decodes a JAR in the UI. */
fw89_element fw89_panel_add_launchable_icon(fw89_screen *screen, fw89_element parent,
        uint32_t flags, const struct fw89_launchable_info *info, enum fw89_icon_size size,
        enum fw89_color color);

#ifdef __cplusplus
}
#endif
