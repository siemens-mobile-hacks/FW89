/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/system/idle.h>
#include <fw89/app.h>
void ui_idle_line(char *out, size_t cap, const char *text);
void ui_idle_closed(fw89_app *app);
void ui_idle_redraw(void);
bool ui_idle_changed(void);
bool ui_idle_network(void);
const char *ui_idle_text(const char *key, bool second);
enum fw89_idle_widget ui_idle_kind(const char *key);
