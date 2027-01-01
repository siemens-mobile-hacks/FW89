/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/ui.h>

/* What Gallery, Pictures and Video do with the file they show: the last of their options. Music
   has the sending alone. */
enum file_action { FILE_SEND, FILE_SHOW, FILE_DELETE, FILE_ACTIONS };

const char *file_action_label(enum file_action a);
/* Whether it can be offered: sending needs Bluetooth. */
bool file_action_offered(enum file_action a);

/* Files has the list of devices and the transfer. */
void file_send(const char *path);
/* Files with the focus on it. */
void file_show(const char *path);
/* Asks first. yes gets the path of the question, whatever is shown by then: it closes the file and
   calls file_delete. */
void file_ask_delete(
        fw89_screen *s, const char *path, void (*yes)(fw89_screen *s, const char *path));
/* Says how it went; true when the file is gone. */
bool file_delete(const char *path);
