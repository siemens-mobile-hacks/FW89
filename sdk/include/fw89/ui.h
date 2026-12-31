/* SPDX-License-Identifier: MIT */
/*
 * Screen content and overlays (doc/ui/README.md; sdk/README.md).
 *
 * On square panels the status bar is only on the idle screen. Between the visible bars:
 * an optional header (fw89_title) and one body: a list, a text view, an empty state, an editor,
 * a terminal (scrolling output over a command line) or a panel (a free layout of elements, for
 * Now playing, the idle widget, field editors).
 * Strings passed in are copied; they need to live only for the call. Colours, sizes and spacing
 * are named (enum fw89_color, fw89_gap, fw89_size); the values come from the theme
 * (doc/ui/tokens.json), so apps never hard-code them.
 *
 * Keys a screen's own key function doesn't use are handled by its body (lists: Up and Down wrap
 * around, digits 1-9 choose rows when fw89_list_digits is set, Centre activates), then by the
 * conventions: the right softkey and a held END go back one screen (a held END comes as an END
 * press). A short END never reaches an app: it goes to the idle screen, the app kept as it is (an
 * open overlay is cancelled first).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/app.h>

/* --- Theme ------------------------------------------------------------------------------- */

enum fw89_color {
	FW89_C_TEXT,
	FW89_C_TEXT2, /* secondary */
	FW89_C_TEXT3, /* hints */
	FW89_C_ACCENT,
	FW89_C_ON_ACCENT,
	FW89_C_OK,
	FW89_C_WARN,
	FW89_C_DANGER,
	FW89_C_BG,
	FW89_C_SURFACE, /* cards, the idle widget */
	FW89_C_RAISED,
	FW89_C_LINE,
	FW89_C_COUNT,
};

enum fw89_gap {
	FW89_GAP_0,
	FW89_GAP_XS,
	FW89_GAP_S,
	FW89_GAP_M,
	FW89_GAP_L,
	FW89_GAP_XL
};

enum fw89_size {
	FW89_SIZE_SCREEN_W,
	FW89_SIZE_SCREEN_H,
	FW89_SIZE_STATUS_BAR,
	FW89_SIZE_HEADER,
	FW89_SIZE_SOFTKEY_BAR,
	FW89_SIZE_PAD,          /* the screen's side padding */
	FW89_SIZE_COVER_THUMB,  /* cover art in lists */
	FW89_SIZE_COVER_WIDGET, /* in the idle widget */
	FW89_SIZE_COVER_PLAYER, /* on Now playing */
	FW89_SIZE_ICON_HERO,
	FW89_SIZE_ROW_IMAGE, /* a picture in a one-line row (SDK 0.73) */
	FW89_SIZE_ICON_SMALL, /* a FW89_ICONSIZE_SMALL icon (SDK 0.93) */
	FW89_SIZE_COUNT,
};

/* Pixels on the active panel. FW89_SIZE_STATUS_BAR is the space reserved in apps (0 on
   square panels). */
int fw89_ui_size(int size);
/* Whether the panel is square (130x130): a page has about half the height it has elsewhere. */
static inline bool fw89_ui_square(void) {
	return fw89_ui_size(FW89_SIZE_SCREEN_H) == fw89_ui_size(FW89_SIZE_SCREEN_W);
}
/* Pixels of a gap (enum fw89_gap). A FW89_EL_CARD box has FW89_GAP_M of padding all around.
   (SDK 0.68) */
int fw89_ui_gap(int gap);

/* --- Chrome ------------------------------------------------------------------------------- */

/* Screen styles (fw89_screen_style). */
#define FW89_SCREEN_WALLPAPER 0x01 /* the idle wallpaper behind the body */
#define FW89_SCREEN_NO_CLOCK  0x02 /* no clock in the status bar (the screen shows a big one) */
#define FW89_SCREEN_FULLSCREEN 0x04 /* no status bar, no title, no softkeys: the body is the screen (a
                                       MIDlet's pixels, fw89/java.h); a held END still goes back */
#define FW89_SCREEN_NO_PAD 0x08 /* the bars stay, the body has no padding: an image of the
                                   screen's width and the height between the bars fills it */

/* Called from build. */
void fw89_screen_style(fw89_screen *s, unsigned flags);

/*
 * Sets the wallpaper to a picture (on /card or /data; any format of fw89/picture.h), or back to
 * the theme's with NULL. The picture is fitted to the screen (centre-cropped, scaled) now and
 * kept in /data, so it may be removed afterwards; this takes a moment for a large picture. 0, or
 * -ENOENT, -EINVAL (not a picture it can decode), -EFBIG (past fw89/picture.h's limits),
 * -ENOMEM, -EIO, or the error of the save.
 */
int fw89_wallpaper_set(const char *path);

/* The header's title; a screen without one has no header. */
void fw89_title(fw89_screen *s, const char *title);
/* A title that is data (a folder name): ends in an ellipsis when too long. */
void fw89_title_data(fw89_screen *s, const char *title);
/* A pill on the right of the header (the editor's input mode). Outside build it changes a pill
   the screen shows in place (SDK 0.29); a screen built without one needs fw89_screen_rebuild. */
void fw89_title_pill(fw89_screen *s, const char *pill);
/* The line under the title shows how far something is, in thousandths; negative: the plain line.
   At any time, build included (SDK 0.105). */
void fw89_title_progress(fw89_screen *s, int permille);
/* Softkey labels and the centre icon (FW89_ICON_NONE for none); NULL for an empty label. */
void fw89_softkeys(fw89_screen *s, const char *left, uint16_t centre, const char *right);

/* --- Lists -------------------------------------------------------------------------------- */

enum fw89_row_kind {
	FW89_ROW_SINGLE,  /* one line */
	FW89_ROW_DOUBLE,  /* label and a secondary line */
	FW89_ROW_MENU,    /* the main menu: icon tile, label, status line */
	FW89_ROW_SECTION, /* a caption above a group; never focused */
	FW89_ROW_SLIDER,  /* label, value and a segment bar */
	FW89_ROW_DENSE,   /* one line in the caption font, for long technical lists (SDK 0.81) */
	FW89_ROW_KEY,     /* a key: label, then what a press (sub, or NULL: no such line) and a hold
	                     (value) do, each after its glyph; kinds -1 only (SDK 0.99) */
	FW89_ROW_NOTE,    /* a caption (label) as tall as its text; never focused; kinds -1 only (SDK 0.99) */
};

enum fw89_row_tail {
	FW89_TAIL_NONE,
	FW89_TAIL_VALUE,  /* value text on the right */
	FW89_TAIL_RADIO,  /* on: chosen */
	FW89_TAIL_TOGGLE, /* on: switched on */
	FW89_TAIL_NEXT,   /* a caret: opens a sub-screen */
};

/* Row flags. */
#define FW89_ROW_DATA   0x01 /* the label is data: ellipsis, scrolls sideways when focused */
#define FW89_ROW_DATA2  0x02 /* the secondary line is data */
#define FW89_ROW_DIM    0x04 /* greyed out */
#define FW89_ROW_KV     0x08 /* label/value pair: the label small, the secondary line large */
#define FW89_ROW_ACCENT 0x10 /* the leading icon in the accent colour (folders) */
#define FW89_ROW_IMAGE  0x20 /* the leading icon centred in a picture's square (row.image), so
                                rows with and without one line up */
#define FW89_ROW_DIM2   0x40 /* the secondary line greyed out (SDK 0.99) */
#define FW89_ROW_DIM3   0x80 /* the KEY's hold line greyed out (SDK 0.99) */

/* The firmware's own, cleared for each row: version 2 only added a field. */
#define FW89_STRUCT_MIN_ROW 1
#define FW89_STRUCT_V_ROW 2
struct fw89_row {
	uint8_t kind;    /* enum fw89_row_kind */
	uint8_t tail;    /* enum fw89_row_tail */
	uint8_t flags;   /* FW89_ROW_* */
	uint16_t icon;   /* leading icon, enum fw89_icon (| FW89_ICON_FILL), or FW89_ICON_NONE */
	const char *num; /* a leading number ("3"), or NULL; before the icon if there is one (SDK 0.84) */
	const char *label;
	const char *sub;   /* secondary line (DOUBLE, MENU), or NULL */
	const char *value; /* FW89_TAIL_VALUE text, or the SLIDER's value */
	bool on;           /* RADIO, TOGGLE */
	uint8_t level;     /* SLIDER: lit segments */
	uint8_t max;       /* SLIDER: segments */
	int16_t usage;     /* a usage bar under the text, per mille; -1 for none */
	/* A leading picture instead of the icon (a game's own icon): image_w x image_h RGB565, at
	   most fw89_ui_size(FW89_SIZE_COVER_THUMB) a side (in a FW89_ROW_SINGLE row FW89_SIZE_ROW_IMAGE),
	   centred on a FW89_C_RAISED square of that size. The pixels must stay until the list is built
	   or refreshed again. NULL for none. */
	const uint16_t *image;
	uint16_t image_w, image_h;
	/* The id of the app the row stands for, or NULL: an icon pack's picture of it is shown in place
	   of icon. (SDK 0.73) */
	const char *app;
};

/* Fills row i; called only for the rows on screen. The row is zeroed with icon = FW89_ICON_NONE
   and usage = -1 first. */
typedef void (*fw89_row_fn)(fw89_screen *s, unsigned i, struct fw89_row *row);

/*
 * A list body of count rows. kind is the kind of every row, or -1 when rows differ (then row is
 * also called for every row to measure the list). Lists wrap around at both ends, scroll by whole
 * rows, and show a scroll bar and a position counter in the header when longer than the screen.
 */
void fw89_list(fw89_screen *s, unsigned count, int kind, fw89_row_fn row, unsigned focus);
/* Digits 1-9 choose rows directly (main menu, Library, Settings). */
void fw89_list_digits(fw89_screen *s, bool on);
unsigned fw89_list_focus(fw89_screen *s);
void fw89_list_set_focus(fw89_screen *s, unsigned focus);
/* For a list of equal rows that changed: the focused one is number row now, and stays where it is
   on the screen, as far as the list allows (SDK 0.81). */
void fw89_list_follow(fw89_screen *s, unsigned row);
/* Makes the rows on screen again (row is called for them), without building the screen: for a
   row whose content arrived later, such as a picture decoded in the background. */
void fw89_list_refresh(fw89_screen *s);
/* A path line above the list (the destination picker's): an open-folder icon and the path, which
   is data (ends in an ellipsis when too long). NULL for none. */
void fw89_list_path(fw89_screen *s, const char *path);

/* --- Other bodies ------------------------------------------------------------------------- */

/* Scrolling text (licence texts): Up and Down scroll three lines, 3 and 9 a page up and down. */
void fw89_textview(fw89_screen *s, const char *text);
/* The same for a log: a smaller font, and it opens at its end. (SDK 0.65) */
void fw89_textview_log(fw89_screen *s, const char *text);
/* Long technical text: the log's font, opened at its start. (SDK 0.81) A line that begins with
   FW89_TEXT_HEADING is a heading. (SDK 0.95) */
void fw89_textview_dense(fw89_screen *s, const char *text);
#define FW89_TEXT_HEADING "\x02"
/* Whether the text view's lines wrap. They do after each of these calls; off,
   Left and Right scroll sideways. In build, after one of them; or later, keeping the place. (SDK
   0.67) */
void fw89_textview_wrap(fw89_screen *s, bool on);
/* An empty state: a large icon, a line and a hint. */
void fw89_empty(fw89_screen *s, uint16_t icon, const char *line, const char *hint);

/* --- Panels: a free layout ---------------------------------------------------------------- */

/*
 * A panel body is a tree of elements: boxes (a row or a column of elements) and leaves (text,
 * icon, image, bar). fw89_panel() makes the body a padded column, element 0; build() then adds
 * elements to it, each to a box it added before. An element is a number (fw89_el) that stays the
 * same as long as build() adds the same elements in the same order, so an app keeps the numbers
 * it got from build() and changes elements later with the fw89_el_set_* calls (a running time, a
 * new title) without building the screen again.
 */
typedef int fw89_el;
#define FW89_EL_ROOT 0

enum fw89_text_style {
	FW89_TEXT_CAPTION,
	FW89_TEXT_CAPTION_STRONG,
	FW89_TEXT_BODY,
	FW89_TEXT_BODY_STRONG,
	FW89_TEXT_TITLE,
	FW89_TEXT_HEADLINE,
	FW89_TEXT_CLOCK, /* the idle clock: digits, ':', AM and PM only */
	/* The caption's font with every character one cell wide, the width of its '0' (SDK 0.29):
	   columns of digits and ASCII (a hex dump). Wider letters overlap their neighbours a little;
	   other scripts don't belong in it. */
	FW89_TEXT_MONO,
};

/* One built-in glyph (SDK 0.76). The pixels live in firmware, packed across rows,
   high bits first, 1 or 4 bits each, 0 transparent to all ones opaque. Place the top left at (pen + x,
   baseline + y), then move the pen by advance pixels. Ascent is the baseline
   offset from the line top. No kerning or optional font packages. */
#define FW89_STRUCT_V_GLYPH 1
struct fw89_glyph {
	const uint8_t *pixels;
	int16_t x, y;
	uint16_t w, h, advance, ascent, line, bpp;
};

/* Caption, body and their strong styles. Safe on a worker. False for an unknown
   style or missing character. Spaces can have an advance without any pixels. */
bool fw89_text_glyph(int style, uint32_t codepoint, struct fw89_glyph *out);

/* Pixels that len bytes of UTF-8 text take on one line in a style (enum fw89_text_style), as a
   text element draws it (SDK 0.29). */
int fw89_text_width(int style, const char *text, size_t len);
/* The height of a line of a style: a text element's height (SDK 0.29). */
int fw89_text_line(int style);
/* The lines that text takes when a FW89_EL_WRAP element width pixels wide draws it; the widest of
   them in *widest if not NULL. No text is no lines. (SDK 0.68) */
int fw89_text_lines(int style, const char *text, int width, int *widest);

enum fw89_icon_size {
	FW89_ICONSIZE_SMALL,
	FW89_ICONSIZE_INLINE,
	FW89_ICONSIZE_LIST,
	FW89_ICONSIZE_MENU,
	FW89_ICONSIZE_HERO,
};

/*
 * Element flags:
 *   ROW     boxes: a row instead of a column
 *   CARD    boxes: the surface colour, rounded corners, padding
 *   GROW    takes the free space along its box
 *   FILL    the full width of a column (height of a row)
 *   CENTER  boxes: their elements centred (across; rows: along too); text: the full width of its
 *           column, centred
 *   END     boxes: their elements at the end across (right in a column); text: the full width,
 *           right-aligned
 *   DATA    text: data (ellipsis, scrolls sideways when the panel is in front)
 *   WRAP    text: wraps (up to three lines, or fw89_el_set_lines, then an ellipsis)
 *   HIDDEN  takes no space until shown (fw89_el_set_hidden)
 */
#define FW89_EL_ROW    0x001
#define FW89_EL_CARD   0x002
#define FW89_EL_GROW   0x004
#define FW89_EL_FILL   0x008
#define FW89_EL_CENTER 0x010
#define FW89_EL_END    0x020
#define FW89_EL_DATA   0x040
#define FW89_EL_WRAP   0x080
#define FW89_EL_HIDDEN 0x100
#define FW89_EL_ACTIVE 0x200 /* accent background on a selected card */
/* Small keypad and calendar cells. Compact text gets an accent background with FW89_C_ON_ACCENT. */
#define FW89_EL_COMPACT 0x400
#define FW89_EL_FIELD   0x800 /* boxes: focused input surface with an accent outline */
/* Boxes: the screen's background, see-through, for a box placed over a picture; with
   FW89_EL_CARD, a card of it. (SDK 0.93) */
#define FW89_EL_GLASS   0x1000

/* Makes the body a panel: a column with the screen's padding and gap (enum fw89_gap) between its
   elements, which start at the left. Returns FW89_EL_ROOT. */
fw89_el fw89_panel(fw89_screen *s, int gap);
/* The width and height inside a panel's padding on s, as build() has set it up so far (the
   title and fw89_screen_style count; call it after them). SDK 0.29. */
void fw89_panel_area(fw89_screen *s, int *w, int *h);
/* A box of elements; gap: enum fw89_gap. */
fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap);
fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text);
/* icon: enum fw89_icon (| FW89_ICON_FILL); size: enum fw89_icon_size. */
fw89_el fw89_el_icon(
        fw89_screen *s, fw89_el parent, unsigned flags, uint16_t icon, int size, int color);
/* RGB565 pixels (a cover, a fw89/canvas.h surface), w x h with stride pixels per line. Not
   copied: they must stay valid while the screen exists. NULL pixels draw a placeholder. */
fw89_el fw89_el_image(fw89_screen *s, fw89_el parent, unsigned flags, const uint16_t *px, int w,
        int h, int stride);
/* A progress bar, value of max; width: pixels, or 0 for FW89_EL_FILL / FW89_EL_GROW. */
fw89_el fw89_el_bar(
        fw89_screen *s, fw89_el parent, unsigned flags, int width, unsigned value, unsigned max);

/* A box's width in pixels, its padding included; 0 for as wide as its elements. (SDK 0.68) */
void fw89_el_set_width(fw89_screen *s, fw89_el el, int width);
/* In build, after adding el: takes it out of its box's layout and puts it at x, y inside the box,
   w x h pixels (0: as large as what it holds). What is added after it is drawn over it. (SDK
   0.93) */
void fw89_el_place(fw89_screen *s, fw89_el el, int x, int y, int w, int h);
/* The most lines of a FW89_EL_WRAP text; 0 for as many as it takes. (SDK 0.68) */
void fw89_el_set_lines(fw89_screen *s, fw89_el el, unsigned lines);

/* Changes an element in place (and on screen if it is in front). */
void fw89_el_set_text(fw89_screen *s, fw89_el el, const char *text);
void fw89_el_set_color(fw89_screen *s, fw89_el el, int color);
void fw89_el_set_icon(fw89_screen *s, fw89_el el, uint16_t icon);
void fw89_el_set_value(fw89_screen *s, fw89_el el, unsigned value);
void fw89_el_set_hidden(fw89_screen *s, fw89_el el, bool hidden);
/* The pixels of an image changed: draws them again. */
void fw89_el_refresh(fw89_screen *s, fw89_el el);
/* The same when only the image's pixels x, y, w x h changed (w <= 0: all of them). */
void fw89_el_refresh_area(fw89_screen *s, fw89_el el, int x, int y, int w, int h);

/* --- Text input --------------------------------------------------------------------------- */

#define FW89_STRUCT_V_EDITOR_DEF 1
struct fw89_editor_def {
	const char *title;
	const char *text; /* initial text */
	const char *ext;  /* a file name's end, editable too: the cursor starts before it; "" for none */
	unsigned max;     /* characters, extension included (255 for FAT long names) */
	bool fat_name;    /* leave out \ / : * ? " < > | */
	/* Left softkey or Centre, with the text and the extension. Return true to close the editor,
	   false to stay (a name that is taken); it then shows the message passed back in *why. */
	bool (*done)(fw89_screen *s, const char *text, const char **why);
	bool digits; /* start in numeric mode */
	/* Optional display counter. Return 0 or -E2BIG with both counts set. */
	int (*count)(const char *text, unsigned *used, unsigned *limit);
};

/* The multi-tap editor as a screen of its own (doc/ui/README.md, "Multi-tap editor"). */
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);

/* Copy UTF-8 text to the volatile prose clipboard. */
int fw89_copy_text(const char *text);

/* Like fw89_editor_push, with optional prediction and learning for ordinary prose.
   Never use for secrets. Numeric fields, extensions and FAT names always use multi-tap. */
fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);
/* Like fw89_editor_push for a password: it shows stars, except for the letter being chosen.
   (SDK 0.68) */
fw89_screen *fw89_secret_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);
/* Like fw89_editor_push for a phone number: digits, "+", "*" and "#" only, and a held 0 at the
   start is "+", as in the dialler. In a field of FW89_NUMBER_MAX characters or more a held 0 further on
   is "p", a pause before tones (fw89_number_dialled(); SDK 0.88). (SDK 0.73) */
fw89_screen *fw89_number_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);
/* Like fw89_editor_push for a person's name: every word starts with a capital. (SDK 0.85) */
fw89_screen *fw89_name_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);
/* What is typed so far in one of these editors, for keeping it when the app goes to the
   background; the word being typed ends. -ENOSPC when buf is too small. (SDK 0.73) */
int fw89_editor_text(fw89_screen *s, char *buf, size_t len);

/* --- Folder and file picker (SDK 0.55) ---------------------------------------------------- */

/*
 * A screen that chooses a folder (doc/ui/README.md, "Folder picker"): the drives (the phone, and
 * the card while it is in), then folders. Centre or Right opens a folder, Left or "Up one level"
 * goes up, the left softkey chooses the folder shown, the right softkey cancels. A folder has a
 * "New folder" row when new_folder is set (the multi-tap editor; the new folder opens).
 */
#define FW89_STRUCT_V_FOLDER_PICK 1
struct fw89_folder_pick {
	const char *title;  /* the header */
	const char *start;  /* the folder shown first (a missing one: its drive); NULL: the drives */
	const char *select; /* the left softkey in a folder; NULL for "Select" */
	/* A first row above the drives ("Default"); NULL for none. Its value line is reset_sub. */
	const char *reset, *reset_sub;
	bool new_folder;
	/* The folder chosen, or NULL for the reset row. Return true to close the picker, false to
	   stay (after an error or dialog of the app's). */
	bool (*done)(fw89_screen *s, const char *path, void *ctx);
};

/* Pushes the picker onto app; ctx goes to done. NULL when out of memory. */
fw89_screen *fw89_folder_pick(fw89_app *app, const struct fw89_folder_pick *def, void *ctx);
/* The same screen to choose a file: files come after the folders, Centre or Right on one chooses
   it, and done gets its path. select, reset and new_folder aren't used. (SDK 0.68) */
fw89_screen *fw89_file_pick(fw89_app *app, const struct fw89_folder_pick *def, void *ctx);
/* "Memory card/Pictures" for "/card/Pictures": a path as the picker and Files show it. */
void fw89_folder_display(char *buf, size_t len, const char *path);

/* --- Terminal ----------------------------------------------------------------------------- */

/*
 * A console (apps/terminal): scrolling output over one command line typed with the editor's
 * multi-tap keys (doc/ui/README.md, "Multi-tap editor"), in lower case to begin with. Keys: 2-9
 * letters (hold: the digit), 0 and 1 punctuation and space, # the input mode (hold: the other
 * alphabet), * the symbol table (hold: complete, below), Left and Right the cursor, Up and Down
 * scroll the output, Centre runs the line, the left softkey shows the last commands (choosing
 * one puts it on the line) and the right softkey erases, or goes back when the line is empty.
 */
#define FW89_STRUCT_V_TERM_DEF 1
struct fw89_term_def {
	const char *prompt; /* before the line, e.g. "> "; "" or NULL for none */
	/* Centre, with a pending letter committed first: the line is echoed with the prompt and
	   cleared, then this is called with it. It runs on the UI thread, so a command returns at
	   once; the app may close its screen in it. */
	void (*submit)(fw89_screen *s, const char *line);
	/* Hold *: completes the word at the cursor. The app reads the line with fw89_term_line and
	   replaces it with fw89_term_set_line. May be NULL. */
	void (*complete)(fw89_screen *s);
};

/* Without a title, the terminal fills the screen above the softkeys, hiding the status bar.
   Output, the line and the last commands survive screen rebuilds. */
void fw89_terminal(fw89_screen *s, const struct fw89_term_def *def);
/* Appends text to the output, which scrolls to its end: '\n' ends a line, other control
   characters are dropped except tabs, which become spaces. Keeps up to 8 KiB. */
void fw89_term_print(fw89_screen *s, const char *text);
void fw89_term_clear(fw89_screen *s);
/* The command line (UTF-8) and the cursor's position in characters. */
void fw89_term_line(fw89_screen *s, char *buf, size_t len, unsigned *cursor);
/* Replaces the command line; a cursor past its end is put at the end. */
void fw89_term_set_line(fw89_screen *s, const char *text, unsigned cursor);
/* Queue a debug console line. Output arrives on this terminal. Returns 0 or negative errno
   (including -EBUSY for a pending request and -ENOSYS without a debug console). */
int fw89_term_command(fw89_screen *s, const char *line);
/* Serial command name by zero-based index, or NULL at the end or without a console. */
const char *fw89_console_at(unsigned index);

/* --- Overlays ----------------------------------------------------------------------------- */

/* An options sheet at the bottom; chosen gets the index, or -1 when closed.
 * A tab separates a command label from its key legends ("Name\t4\t~5" for
 * press 4 or hold 5). * and # choose the item that has them in its legend (SDK 0.105).
 * A row can supply the same tab-prefixed legend in num. */
void fw89_sheet(fw89_screen *s, const char *title, const char *const *items, unsigned count,
        unsigned focus, void (*chosen)(fw89_screen *s, int index));

enum fw89_tone {
	FW89_TONE_ACCENT,
	FW89_TONE_DANGER,
	FW89_TONE_WARN
};

#define FW89_STRUCT_V_DIALOG 1
struct fw89_dialog {
	uint16_t icon;            /* fill weight */
	uint8_t tone;             /* enum fw89_tone: the icon's colour */
	const char *title;        /* up to two lines */
	const char *name;         /* data: a file name, two lines at most; or NULL */
	const char *meta;         /* small line under the name ("7.3 MB"); or NULL */
	const char *text;         /* the message, Up and Down scroll a long one; or NULL */
	const char *left, *right; /* softkeys; NULL for none; centre presses the only one */
	/* left: true for the left softkey, false for the right one or END. May be NULL. */
	void (*done)(fw89_screen *s, bool left);
};
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d);

/* A progress dialog with a Cancel softkey; cancelled is called if the user cancels. NULL for work
   that goes on: the softkey says Hide. */
void fw89_progress_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s));
/* item: the file being worked on; counts: "2 of 3"; bytes: "15.2 MB / 34.9 MB". */
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes);
void fw89_progress_close(fw89_screen *s);

/* A toast above the softkey bar (fill icon, accent), gone after 1.8 s: for what the user may miss.
   At most three lines. */
void fw89_toast(const char *text, uint16_t icon);
/* An error in a dialog over every screen until the user closes it (OK: centre or the right
   softkey), also when the screen or app it came from closes. TEXT is copied. For a failure the
   user has to know of; a passing one is a toast, and a question is a fw89_dialog. */
void fw89_error(const char *text);
/* The volume overlay above the softkey bar: level of max segments (Up/Down on Now playing). */
void fw89_hud(unsigned level, unsigned max);
