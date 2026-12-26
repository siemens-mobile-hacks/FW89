/* SPDX-License-Identifier: MIT */
/* The Settings app's parts: settings.c, datetime.c, themes.c, icon_packs.c and bluetooth.c. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <fw89/fw89.h>
#include <fw89/system/icon_packs.h>

/* The phone's settings as last read or set (fw89_sys_get): the screens draw from these, so a
   service that doesn't answer leaves the default rather than an empty row. */
int32_t st_get(int id);
/* Sets a setting and keeps the value; 0 or the error of fw89_sys_set. */
int st_set(int id, int32_t value);

/* The text of key with "{v}" replaced by v, into buf. */
const char *st_subst(char *buf, size_t len, const char *key, const char *v);
/* "30 s", "1 min". */
const char *st_duration(char *buf, size_t len, int32_t seconds);
/* "12.5 MB". */
const char *st_size(char *buf, size_t len, uint64_t bytes);
/* The free and total bytes of the file system at dir; false if it isn't there. */
bool st_space(const char *dir, uint64_t *avail, uint64_t *total);
/* "12.5 MB free", or "No memory card" for a card that isn't there. */
const char *st_free_text(char *buf, size_t len, const char *dir);

/* Date and time (datetime.c). */
void datetime_push(fw89_app *app);
/* The editor of the date or the time. */
void datetime_edit_push(fw89_app *app, bool date);
void datetime_zone_push(fw89_app *app);
void datetime_changed(void);
/* "07.12.2026 · 05:24" */
const char *datetime_now_text(char *buf, size_t len);

/* The sound profiles (profiles.c), and the one in use ("Meeting, 1:20 left"). */
void profiles_push(fw89_app *app);
void profile_edit_push(fw89_app *app, int id);
const char *profile_summary(void);

/* Bluetooth (bluetooth.c). */
void bt_push(fw89_app *app);
/* Bluetooth and, while it is on, "My phone". */
void bt_phone_push(fw89_app *app);
void bt_pause(fw89_app *app);
void bt_resume(fw89_app *app);
void bt_summary(char *out, size_t size);

void bt_open(fw89_app *app, const char *arg);

/* The colour schemes (themes.c). */
void themes_push(fw89_app *app);
const char *themes_summary(void);
/* Asks to install the scheme in a .7cscheme file. */
void themes_import(fw89_app *app, const char *path);

/* The icon packs (icon_packs.c). */
void icon_packs_push(fw89_app *app);
void icon_packs_group_push(fw89_app *app, enum fw89_icon_group group);
/* Asks to install a .7cicons file. */
void icon_packs_import(fw89_app *app, const char *path);

/* Adds a line to buf, "NAME: text" with the string key's name; nothing for an empty text. */
void st_line(char *buf, size_t len, const char *key, const char *text);
