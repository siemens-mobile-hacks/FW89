/* SPDX-License-Identifier: MIT */
/*
 * Icon packs, .7cicons files (doc/ui/icon-packs.md), for FW89's own apps. A pack replaces the icons
 * of one group; without one, and for icons it lacks, FW89's own are drawn. Call from the UI thread.
 * Errors are negative errno values.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include <fw89/app.h>

enum fw89_icon_group {
	FW89_ICONS_APPS,
	FW89_ICONS_SYSTEM, /* lists, softkeys, dialogs */
	FW89_ICONS_STATUS, /* the status bar */
	FW89_ICON_GROUPS
};

#define FW89_ICON_PACK_ID_MAX 64
#define FW89_ICON_PACK_MAX    32 /* installed packs */

struct fw89_icon_pack_info {
	char id[FW89_ICON_PACK_ID_MAX];
	char name[96], version[32], author[96], licence[64];
	char fallback[FW89_ICON_PACK_ID_MAX]; /* where icons it lacks come from */
	enum fw89_icon_group group;
	unsigned images, animations;
};

/* The packs of a group, the image's own and then the installed ones, each by id; an index past the
   end gives NULL. */
unsigned fw89_icon_pack_count(enum fw89_icon_group group);
const char *fw89_icon_pack_id(enum fw89_icon_group group, unsigned index);
const char *fw89_icon_pack_name(enum fw89_icon_group group, unsigned index);
int fw89_icon_pack_info(const char *id, struct fw89_icon_pack_info *info);
/* The pack is part of the image: it can't be deleted or replaced. */
bool fw89_icon_pack_in_image(const char *id);

/* The id of the group's pack in use, "" for FW89's own icons. */
const char *fw89_icon_pack_selected(enum fw89_icon_group group);
/* Every screen is built again. */
int fw89_icon_pack_select(enum fw89_icon_group group, const char *id);
/* FW89's own icons in every group. */
int fw89_icon_pack_reset(void);

/* In build, after fw89_screen_set_list() with rows of one kind: a strip under the list with some of the group's
   icons, as they would be with the focused row's pack. pack gives the id of a row's, "" for FW89's
   own icons. */
typedef const char *(*fw89_icon_pack_row_fn)(fw89_screen *s, unsigned row);
void fw89_icon_pack_preview(
        fw89_screen *s, enum fw89_icon_group group, fw89_icon_pack_row_fn pack);

/* Reads a .7cicons file's description: -EBADMSG if it isn't a valid one, -EPROTONOSUPPORT for
   another version of the format, -EFBIG over its limits. */
int fw89_icon_pack_file_info(const char *path, struct fw89_icon_pack_info *info);

/* Installing decodes every icon of the file first and takes seconds, so it goes in steps: call
   step until it returns 1000 (installed) or an error, then close; closing before gives up. A pack
   with its id is replaced (-EEXIST if that one is of another group, -EPERM if it is part of the
   image). -ENOENT without its fallback
   pack, -ELOOP if that falls back on it, -ENOSPC with FW89_ICON_PACK_MAX installed. */
struct fw89_icon_install;
int fw89_icon_install_open(const char *path, struct fw89_icon_install **out);
int fw89_icon_install_step(struct fw89_icon_install *in);
void fw89_icon_install_close(struct fw89_icon_install *in);

/* As fw89_theme_export() and fw89_theme_delete() (fw89/system/theme.h). -EPERM deleting a pack that
   is part of the image. */
int fw89_icon_pack_export(const char *id, const char *folder, char *path, size_t len);
int fw89_icon_pack_delete(const char *id);
