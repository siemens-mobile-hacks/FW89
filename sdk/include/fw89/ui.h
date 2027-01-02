/* SPDX-License-Identifier: MIT */
/*
 * Screen content and overlays (doc/ui/README.md; sdk/README.md).
 *
 * On square panels the status bar is only on the idle screen. Between the visible bars:
 * an optional header (fw89_screen_set_title) and one body: a list, a text view, an empty state, an editor,
 * a terminal (scrolling output over a command line) or a panel (a free layout of elements, for
 * Now playing, the idle widget, field editors).
 * Strings passed in are copied; they need to live only for the call. Colours, sizes and spacing
 * are named (enum fw89_color, fw89_gap, fw89_size); the values come from the theme
 * (doc/ui/tokens.json), so apps never hard-code them.
 *
 * Keys a screen's own key function doesn't use are handled by its body (lists: Up and Down wrap
 * around, digits 1-9 choose rows when fw89_list_enable_digit_shortcuts is set, Centre activates), then by the
 * conventions: the right softkey and a held END go back one screen (a held END comes as an END
 * press). A short END never reaches an app: it goes to the idle screen, the app kept as it is (an
 * open overlay is cancelled first).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/app.h>
#include <fw89/theme.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- Theme ------------------------------------------------------------------------------- */

int fw89_display_width(void);
int fw89_display_height(void);
/* Whether the panel is square (130x130): a page has about half the height it has elsewhere. */
static inline bool fw89_display_is_square(void) {
	return fw89_theme_size(FW89_SIZE_SCREEN_H) == fw89_theme_size(FW89_SIZE_SCREEN_W);
}
/* Pixels of a gap (enum fw89_gap). A FW89_ELEMENT_CARD box has FW89_GAP_M of padding all around.
   (SDK 0.68) */


/* --- Chrome ------------------------------------------------------------------------------- */

enum fw89_screen_layout {
	FW89_SCREEN_LAYOUT_NORMAL,
	FW89_SCREEN_LAYOUT_NO_PADDING,
	FW89_SCREEN_LAYOUT_FULL_SCREEN
};

/* Called from build. */
void fw89_screen_set_wallpaper_visible(fw89_screen *s, bool visible);
void fw89_screen_set_status_bar_clock_visible(fw89_screen *s, bool visible);
void fw89_screen_set_layout(fw89_screen *s, enum fw89_screen_layout flags);

/*
 * Sets the wallpaper to a picture (on /card or /data; any format of fw89/picture.h), or back to
 * the theme's with NULL. The picture is fitted to the screen (centre-cropped, scaled) now and
 * kept in /data, so it may be removed afterwards; this takes a moment for a large picture. 0, or
 * -ENOENT, -EINVAL (not a picture it can decode), -EFBIG (past fw89/picture.h's limits),
 * -ENOMEM, -EIO, or the error of the save.
 */
int fw89_wallpaper_set(const char *path);

/* The header's title; a screen without one has no header. */
void fw89_screen_set_title(fw89_screen *s, const char *title);

/* A pill on the right of the header (the editor's input mode). Outside build it changes a pill
   the screen shows in place (SDK 0.29); a screen built without one needs fw89_screen_rebuild. */
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill);
/* The line under the title shows how far something is, in thousandths; negative: the plain line.
   At any time, build included (SDK 0.105). */
void fw89_screen_set_title_progress(fw89_screen *s, int permille);
/* Softkey labels and the centre icon (FW89_ICON_NONE for none); NULL for an empty label. */
void fw89_screen_set_softkeys(fw89_screen *s, const char *left, uint16_t centre, const char *right);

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
	FW89_ROW_MIXED,
};

enum fw89_row_tail {
	FW89_ROW_TAIL_NONE,
	FW89_ROW_TAIL_VALUE,  /* value text on the right */
	FW89_ROW_TAIL_RADIO,  /* on: chosen */
	FW89_ROW_TAIL_TOGGLE, /* on: switched on */
	FW89_ROW_TAIL_ARROW,   /* a caret: opens a sub-screen */
};

#define FW89_STRUCT_V_KEY_HINT 1
struct fw89_key_hint { /* shown next to a row or menu item that has a key */
	const char *key;   /* "4", "OK", "Send" */
	bool hold;         /* the key is held, not pressed */
};

#define FW89_STRUCT_V_ROW 1
struct fw89_row {
	uint8_t kind;       /* enum fw89_row_kind */
	uint8_t tail;       /* enum fw89_row_tail */
	uint16_t icon;      /* enum fw89_icon, or FW89_ICON_NONE */
	const char *number; /* before the label, or NULL */
	const char *label;
	const char *second_line;               /* or NULL */
	const char *value;                     /* at the right end, or the slider's */
	const struct fw89_key_hint *key_hints; /* or NULL */
	uint8_t key_hint_count;
	bool label_scrolls; /* a name that may be too long: scrolls when focused */
	bool second_line_scrolls;
	bool dimmed;
	bool second_line_dimmed;
	bool hold_line_dimmed;  /* FW89_ROW_KEY */
	bool second_line_large; /* the label is only its caption */
	bool accent_icon;
	bool icon_as_wide_as_image; /* lines up with rows that have an image */
	bool on;                    /* RADIO, TOGGLE */
	uint8_t slider_level, slider_max;
	int16_t usage_per_mille; /* a bar under the text; -1: none */
	const uint16_t *image;   /* RGB565, instead of the icon; or NULL */
	uint16_t image_width, image_height;
	const char *app_id; /* the app it stands for, for icon packs; or NULL */
};

/* Fills row i; called only for the rows on screen. The row is zeroed with icon = FW89_ICON_NONE
   and usage = -1 first. */
typedef void (*fw89_row_callback)(fw89_screen *s, unsigned i, struct fw89_row *row);

/*
 * A list body of count rows. kind is the kind of every row, or -1 when rows differ (then row is
 * also called for every row to measure the list). Lists wrap around at both ends, scroll by whole
 * rows, and show a scroll bar and a position counter in the header when longer than the screen.
 */
void fw89_screen_set_list(fw89_screen *s, unsigned count, enum fw89_row_kind kind, fw89_row_callback row, unsigned focus);
/* Digits 1-9 choose rows directly (main menu, Library, Settings). */
void fw89_list_enable_digit_shortcuts(fw89_screen *s);
unsigned fw89_list_focused_row(fw89_screen *s);
void fw89_list_set_focused_row(fw89_screen *s, unsigned focus);
/* For a list of equal rows that changed: the focused one is number row now, and stays where it is
   on the screen, as far as the list allows (SDK 0.81). */
void fw89_list_keep_focus_on_row(fw89_screen *s, unsigned row);
/* Makes the rows on screen again (row is called for them), without building the screen: for a
   row whose content arrived later, such as a picture decoded in the background. */
void fw89_list_refresh_visible_rows(fw89_screen *s);
/* A path line above the list (the destination picker's): an open-folder icon and the path, which
   is data (ends in an ellipsis when too long). NULL for none. */
void fw89_list_set_path_line(fw89_screen *s, const char *path);

/* --- Other bodies ------------------------------------------------------------------------- */

#define FW89_TEXT_VIEW_HEADING "\x02"
/* Whether the text view's lines wrap. They do after each of these calls; off,
   Left and Right scroll sideways. In build, after one of them; or later, keeping the place. (SDK
   0.67) */
void fw89_text_view_set_line_wrap(fw89_screen *s, bool on);
/* An empty state: a large icon, a line and a hint. */
void fw89_screen_set_empty_message(fw89_screen *s, uint16_t icon, const char *line, const char *hint);

/* --- Panels: a free layout ---------------------------------------------------------------- */

/*
 * A panel body is a tree of elements: boxes (a row or a column of elements) and leaves (text,
 * icon, image, bar). fw89_screen_set_panel() makes the body a padded column, element 0; build() then adds
 * elements to it, each to a box it added before. An element is a number (fw89_element) that stays the
 * same as long as build() adds the same elements in the same order, so an app keeps the numbers
 * it got from build() and changes elements later with the fw89_el_set_* calls (a running time, a
 * new title) without building the screen again.
 */
typedef int fw89_element;
#define FW89_ELEMENT_ROOT 0
#define FW89_ELEMENT_INVALID (-1)
#define FW89_PROGRESS_HIDDEN (-1)
void fw89_element_set_selected(fw89_screen *s, fw89_element el, bool selected);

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
	FW89_TEXT_MONOSPACE,
};

/* One built-in glyph (SDK 0.76). The pixels live in firmware, packed across rows,
   high bits first, 1 or 4 bits each, 0 transparent to all ones opaque. Place the top left at (pen + x,
   baseline + y), then move the pen by advance pixels. Ascent is the baseline
   offset from the line top. No kerning or optional font packages. */
#define FW89_STRUCT_V_GLYPH 1
struct fw89_glyph {
	const uint8_t *pixels;
	int16_t x, y;
	uint16_t width, height, advance, ascent, line_height, bits_per_pixel;
};

/* Caption, body and their strong styles. Safe on a worker. False for an unknown
   style or missing character. Spaces can have an advance without any pixels. */
bool fw89_text_get_glyph(enum fw89_text_style style, uint32_t codepoint, struct fw89_glyph *out);

/* Pixels that len bytes of UTF-8 text take on one line in a style (enum fw89_text_style), as a
   text element draws it (SDK 0.29). */
int fw89_text_part_width(enum fw89_text_style style, const char *text, size_t len);
/* The height of a line of a style: a text element's height (SDK 0.29). */
int fw89_text_line_height(enum fw89_text_style style);
/* The lines that text takes when a FW89_ELEMENT_WRAP element width pixels wide draws it; the widest of
   them in *widest if not NULL. No text is no lines. (SDK 0.68) */
int fw89_text_count_wrapped_lines(enum fw89_text_style style, const char *text, int width, int *widest);

enum fw89_icon_size {
	FW89_ICON_SIZE_SMALL,
	FW89_ICON_SIZE_INLINE,
	FW89_ICON_SIZE_LIST,
	FW89_ICON_SIZE_MENU,
	FW89_ICON_SIZE_LARGE,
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
 *   WRAP    text: wraps (up to three lines, or fw89_element_set_max_lines, then an ellipsis)
 *   HIDDEN  takes no space until shown (fw89_element_set_hidden)
 */
enum fw89_element_flags {      /* to combine */
	FW89_ELEMENT_ROW = 0x0001, /* a box: side by side instead of one below the other */
	FW89_ELEMENT_CARD = 0x0002,
	FW89_ELEMENT_GROW = 0x0004, /* takes the free space */
	FW89_ELEMENT_FILL = 0x0008, /* as wide as its column, as high as its row */
	FW89_ELEMENT_ALIGN_CENTER = 0x0010,
	FW89_ELEMENT_ALIGN_END = 0x0020,
	FW89_ELEMENT_SCROLLS = 0x0040, /* a text that may be too long */
	FW89_ELEMENT_WRAP = 0x0080,
	FW89_ELEMENT_HIDDEN = 0x0100,
	FW89_ELEMENT_SELECTED = 0x0200, /* a card with the accent color */
	FW89_ELEMENT_COMPACT = 0x0400,
	FW89_ELEMENT_INPUT_FIELD = 0x0800,
	FW89_ELEMENT_SEE_THROUGH = 0x1000 /* for a box over a picture */
};


/* Makes the body a panel: a column with the screen's padding and gap (enum fw89_gap) between its
   elements, which start at the left. Returns FW89_ELEMENT_ROOT. */
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap);
/* The width and height inside a panel's padding on s, as build() has set it up so far (the
   title and fw89_screen_set_layout count; call it after them). SDK 0.29. */
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h);
/* A box of elements; gap: enum fw89_gap. */
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap);
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text);
/* icon: enum fw89_icon (| FW89_ICON_FILL); size: enum fw89_icon_size. */
fw89_element fw89_panel_add_icon(
        fw89_screen *s, fw89_element parent, uint32_t flags, uint16_t icon, enum fw89_icon_size size, enum fw89_color color);
/* RGB565 pixels (a cover, a fw89/canvas.h surface), w x h with stride pixels per line. Not
   copied: they must stay valid while the screen exists. NULL pixels draw a placeholder. */
fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element parent, uint32_t flags, const uint16_t *px, int w,
        int h, int stride);
/* A progress bar, value of max; width: pixels, or 0 for FW89_ELEMENT_FILL / FW89_ELEMENT_GROW. */
fw89_element fw89_panel_add_progress_bar(
        fw89_screen *s, fw89_element parent, uint32_t flags, int width, unsigned value, unsigned max);

/* A box's width in pixels, its padding included; 0 for as wide as its elements. (SDK 0.68) */
void fw89_element_set_width(fw89_screen *s, fw89_element el, int width);
/* In build, after adding el: takes it out of its box's layout and puts it at x, y inside the box,
   w x h pixels (0: as large as what it holds). What is added after it is drawn over it. (SDK
   0.93) */
void fw89_element_place_at(fw89_screen *s, fw89_element el, int x, int y, int w, int h);
/* The most lines of a FW89_ELEMENT_WRAP text; 0 for as many as it takes. (SDK 0.68) */
void fw89_element_set_max_lines(fw89_screen *s, fw89_element el, unsigned lines);

/* Changes an element in place (and on screen if it is in front). */
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text);
void fw89_element_set_color(fw89_screen *s, fw89_element el, enum fw89_color color);
void fw89_element_set_icon(fw89_screen *s, fw89_element el, uint16_t icon);
void fw89_element_set_progress(fw89_screen *s, fw89_element el, unsigned value);
void fw89_element_set_hidden(fw89_screen *s, fw89_element el, bool hidden);
/* The pixels of an image changed: draws them again. */
void fw89_element_redraw_image(fw89_screen *s, fw89_element el);
/* The same when only the image's pixels x, y, w x h changed (w <= 0: all of them). */
void fw89_element_redraw_image_part(fw89_screen *s, fw89_element el, int x, int y, int w, int h);

/* --- Text input --------------------------------------------------------------------------- */

enum fw89_editor_kind {
	FW89_EDITOR_TEXT,
	FW89_EDITOR_PROSE,        /* sentences, with T9 prediction */
	FW89_EDITOR_PASSWORD,     /* shows stars */
	FW89_EDITOR_PHONE_NUMBER, /* only digits, +, * and # */
	FW89_EDITOR_PERSON_NAME,  /* every word starts with a capital letter */
	FW89_EDITOR_FILE_NAME     /* leaves out the characters a file name can't have */
};
#define FW89_STRUCT_V_EDITOR_DEFINITION 1
struct fw89_editor_definition {
	uint8_t kind; /* enum fw89_editor_kind */
	bool start_with_digits;
	const char *title;
	const char *text;      /* to start with; or NULL */
	const char *extension; /* a file name's end, the cursor starts before it; or NULL */
	unsigned max_characters;
	/* true closes the editor. false keeps it open and shows *error_text. */
	bool (*done)(fw89_screen *screen, const char *text, const char **error_text, void *context);
	/* What the counter shows. 0, or -E2BIG when the text is too long. NULL: no counter. */
	int (*count)(const char *text, unsigned *used, unsigned *limit, void *context);
};

/* The multi-tap editor as a screen of its own (doc/ui/README.md, "Multi-tap editor"). */
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx);

/* Copy UTF-8 text to the volatile prose clipboard. */
int fw89_clipboard_set_text(const char *text);

/* What is typed so far in one of these editors, for keeping it when the app goes to the
   background; the word being typed ends. -ENOSPC when buf is too small. (SDK 0.73) */
int fw89_editor_get_text(fw89_screen *s, char *buf, size_t len);

/* --- Folder and file picker (SDK 0.55) ---------------------------------------------------- */

/*
 * A screen that chooses a folder (doc/ui/README.md, "Folder picker"): the drives (the phone, and
 * the card while it is in), then folders. Centre or Right opens a folder, Left or "Up one level"
 * goes up, the left softkey chooses the folder shown, the right softkey cancels. A folder has a
 * "New folder" row when new_folder is set (the multi-tap editor; the new folder opens).
 */
#define FW89_STRUCT_V_FOLDER_PICKER 1
struct fw89_folder_picker {
	const char *title;  /* the header */
	const char *start_folder;  /* the folder shown first (a missing one: its drive); NULL: the drives */
	const char *choose_label; /* the left softkey in a folder; NULL for "Save here" */
	/* A first row above the drives ("Default"); NULL for none. Its value line is default_subtitle. */
	const char *default_label, *default_subtitle;
	bool can_create_folder;
	/* The folder chosen, or NULL for the default_label row. Return true to close the picker, false to
	   stay (after an error or dialog of the app's). */
	bool (*chosen)(fw89_screen *s, const char *path, void *ctx);
};

/* Pushes the picker onto app; ctx goes to done. NULL when out of memory. */
fw89_screen *fw89_folder_picker_push(fw89_app *app, const struct fw89_folder_picker *def, void *ctx);

/* --- Terminal ----------------------------------------------------------------------------- */

/*
 * A console (apps/terminal): scrolling output over one command line typed with the editor's
 * multi-tap keys (doc/ui/README.md, "Multi-tap editor"), in lower case to begin with. Keys: 2-9
 * letters (hold: the digit), 0 and 1 punctuation and space, # the input mode (hold: the other
 * alphabet), * the symbol table (hold: complete, below), Left and Right the cursor, Up and Down
 * scroll the output, Centre runs the line, the left softkey shows the last commands (choosing
 * one puts it on the line) and the right softkey erases, or goes back when the line is empty.
 */
#define FW89_STRUCT_V_TERMINAL_DEFINITION 1
struct fw89_terminal_definition {
	const char *prompt; /* before the line, e.g. "> "; "" or NULL for none */
	/* Centre, with a pending letter committed first: the line is echoed with the prompt and
	   cleared, then this is called with it. It runs on the UI thread, so a command returns at
	   once; the app may close its screen in it. */
	void (*line_entered)(fw89_screen *s, const char *line);
	/* Hold *: completes the word at the cursor. The app reads the line with fw89_terminal_get_input and
	   replaces it with fw89_terminal_set_input. May be NULL. */
	void (*complete_word)(fw89_screen *s);
};

/* Without a title, the terminal fills the screen above the softkeys, hiding the status bar.
   Output, the line and the last commands survive screen rebuilds. */
void fw89_screen_set_terminal(fw89_screen *s, const struct fw89_terminal_definition *def);
/* Appends text to the output, which scrolls to its end: '\n' ends a line, other control
   characters are dropped except tabs, which become spaces. Keeps up to 8 KiB. */
void fw89_terminal_print(fw89_screen *s, const char *text);
void fw89_terminal_clear(fw89_screen *s);
/* The command line (UTF-8) and the cursor's position in characters. */
int fw89_terminal_get_input(fw89_screen *s, unsigned *cursor, char *buf, size_t len);
/* Replaces the command line; a cursor past its end is put at the end. */
void fw89_terminal_set_input(fw89_screen *s, const char *text, unsigned cursor);

/* --- Overlays ----------------------------------------------------------------------------- */

enum fw89_dialog_tone {
	FW89_DIALOG_NORMAL,
	FW89_DIALOG_DANGER,
	FW89_DIALOG_WARNING
};

#define FW89_STRUCT_V_DIALOG 1
struct fw89_dialog {
	uint16_t icon;            /* fill weight */
	uint8_t tone;             /* enum fw89_dialog_tone: the icon's colour */
	const char *title;        /* up to two lines */
	const char *subject;         /* data: a file subject, two lines at most; or NULL */
	const char *subject_info;         /* small line under the subject ("7.3 MB"); or NULL */
	const char *text;         /* the message, Up and Down scroll a long one; or NULL */
	const char *accept_label, *dismiss_label; /* softkeys; NULL for none; centre presses the only one */
	/* accept_label: true for the accept_label softkey, false for the dismiss_label one or END. May be NULL. */
	void (*answered)(fw89_screen *s, bool accept_label);
};
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d);

/* A progress dialog with a Cancel softkey; cancelled is called if the user cancels. NULL for work
   that goes on: the softkey says Hide. */
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, fw89_screen_callback cancelled);

void fw89_progress_dialog_close(fw89_screen *s);

/* A toast above the softkey bar (fill icon, accent), gone after 1.8 s: for what the user may miss.
   At most three lines. */
void fw89_toast_show(const char *text, uint16_t icon);
/* An error in a dialog over every screen until the user closes it (OK: centre or the right
   softkey), also when the screen or app it came from closes. TEXT is copied. For a failure the
   user has to know of; a passing one is a toast, and a question is a fw89_dialog. */
void fw89_error_show(const char *text);

#define FW89_STRUCT_V_MENU_ITEM 1
struct fw89_menu_item {
	int id; /* what chosen() gets */
	const char *label;
	const struct fw89_key_hint *key_hints; /* or NULL */
	uint8_t key_hint_count;
};
#define FW89_STRUCT_V_OPTIONS_MENU 1
struct fw89_options_menu {
	const char *title;
	const struct fw89_menu_item *items;
	unsigned item_count;
	int focused_id;
	void (*chosen)(fw89_screen *screen, int id);
	void (*closed)(fw89_screen *screen); /* closed without a choice; or NULL */
};
#define FW89_STRUCT_V_PROGRESS 1
struct fw89_progress {
	unsigned percent;
	const char *item;  /* what is worked on, such as a file's name; or NULL */
	const char *count; /* "2 of 3"; or NULL */
	const char *bytes; /* "15.2 MB / 34.9 MB"; or NULL */
};
#define FW89_STRUCT_V_FILE_PICKER 1
struct fw89_file_picker {
	const char *title;
	const char *start_folder; /* NULL: the list of drives */
	bool (*chosen)(fw89_screen *screen, const char *path, void *context); /* true closes it */
};

void fw89_options_menu_show(fw89_screen *screen, const struct fw89_options_menu *menu);
void fw89_progress_dialog_update(fw89_screen *screen, const struct fw89_progress *progress);
fw89_screen *fw89_file_picker_push(
        fw89_app *app, const struct fw89_file_picker *definition, void *context);
enum fw89_text_view_style {
	FW89_TEXT_VIEW_NORMAL,
	FW89_TEXT_VIEW_LOG,      /* small font, opens at its end */
	FW89_TEXT_VIEW_TECHNICAL /* small font, opens at its start */
};

void fw89_screen_set_text_view(fw89_screen *screen, const char *text, enum fw89_text_view_style style);

int fw89_text_width(enum fw89_text_style style, const char *text);

#ifdef __cplusplus
}
#endif
