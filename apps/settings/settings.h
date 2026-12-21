/* SPDX-License-Identifier: MIT */
/* The Settings app's parts: settings.c, datetime.c and bluetooth.c. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <fw89/fw89.h>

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
/* "07.12.2026 · 05:24" */
const char *datetime_now_text(char *buf, size_t len);

/* Bluetooth (bluetooth.c). */
struct fw89_bluetooth_status;
void bt_push(fw89_app *app);
void bt_pause(fw89_app *app);
const char *bt_summary(const struct fw89_bluetooth_status *st);

void bt_open(fw89_app *app, const char *arg);
