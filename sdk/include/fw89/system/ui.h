/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/ui.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Watch the active program's output on the UI thread. Pass -1 to disarm. */
bool fw89_terminal_watch_output(int fd, int listener);

/* Queue a debug console line. Output arrives on this terminal. Returns 0 or negative errno
   (including -EBUSY for a pending request and -ENOSYS without a debug console). */
int fw89_terminal_run_console_command(fw89_screen *s, const char *line);

/* Serial command name by zero-based index, or NULL at the end or without a console. */
const char *fw89_console_command_name(unsigned index);

/* The volume overlay above the softkey bar: level of max segments (Up/Down on Now playing). */
void fw89_volume_overlay_show(unsigned level, unsigned max);

/* The same screen to choose a file: files come after the folders, Centre or Right on one chooses
   it, and done gets its path. select, reset and new_folder aren't used. (SDK 0.68) */
fw89_screen *fw89_file_pick(fw89_app *app, const struct fw89_folder_picker *def, void *ctx);
/* The same with only the pictures among the files. */
fw89_screen *fw89_picture_pick(fw89_app *app, const struct fw89_folder_picker *def, void *ctx);

/* "Memory card/Pictures" for "/card/Pictures": a path as the picker and Files show it. */
void fw89_folder_display(char *buf, size_t len, const char *path);

/* For the phone's own apps, added to a kind of fw89_editor_push(). */
enum {
	FW89_EDITOR_ACCOUNT = 0x40, /* a user or access point: Latin letters, none a capital by itself */
	FW89_EDITOR_OPTIONAL = 0x80 /* an empty field is an answer too: Done, not Cancel */
};

/* Like fw89_editor_push for a person's name: every word starts with a capital. (SDK 0.85) */
fw89_screen *fw89_name_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx);

/* Like fw89_editor_push for a phone number: digits, "+", "*" and "#" only, and a held 0 at the
   start is "+", as in the dialler. In a field of FW89_PHONE_NUMBER_MAX characters or more a held 0 further on
   is "p", a pause before tones (fw89_phone_number_dialed_length(); SDK 0.88). (SDK 0.73) */
fw89_screen *fw89_number_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx);

/* item: the file being worked on; counts: "2 of 3"; bytes: "15.2 MB / 34.9 MB". */
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes);

/* Like fw89_editor_push, with optional prediction and learning for ordinary prose.
   Never use for secrets. Numeric fields, extensions and FAT names always use multi-tap. */
fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx);
/* END takes the progress or question just opened on S for no answer: it goes to the idle screen, and
   the app has them open when it comes back. */
void fw89_overlay_stay(fw89_screen *s);
/* The cursor of an editor that was just pushed stands before its text, not after it. */
void fw89_editor_go_to_start(fw89_screen *s);

/* Like fw89_editor_push for a password: it shows stars, except for the letter being chosen.
   (SDK 0.68) */
fw89_screen *fw89_secret_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx);

/* An options sheet at the bottom; chosen gets the index, or -1 when closed.
 * A tab separates a command label from its key legends ("Name\t4\t~5" for
 * press 4 or hold 5). * and # choose the item that has them in its legend (SDK 0.105).
 * A row can supply the same tab-prefixed legend in num. */
void fw89_sheet(fw89_screen *s, const char *title, const char *const *items, unsigned count,
        unsigned focus, void (*chosen)(fw89_screen *s, int index));

/* Scrolling text (licence texts): Up and Down scroll three lines, 3 and 9 a page up and down. */
void fw89_textview(fw89_screen *s, const char *text);

/* Long technical text: the log's font, opened at its start. (SDK 0.81) A line that begins with
   FW89_TEXT_VIEW_HEADING is a heading. (SDK 0.95) */
void fw89_textview_dense(fw89_screen *s, const char *text);

/* The same for a log: a smaller font, and it opens at its end. (SDK 0.65) */
void fw89_textview_log(fw89_screen *s, const char *text);

/* A title that is data (a folder name): ends in an ellipsis when too long. */
void fw89_title_data(fw89_screen *s, const char *title);

#ifdef __cplusplus
}
#endif
