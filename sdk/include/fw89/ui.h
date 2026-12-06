/* SPDX-License-Identifier: MIT */
/*
 * Screen content and overlays (doc/ui/README.md). Provisional, like fw89/app.h: the set T4.2's
 * demo app uses; T4.4 completes it.
 *
 * Every screen has the status bar at the top and the softkey bar at the bottom. Between them:
 * an optional header (fw89_title) and one body: a list, a text view, an empty state or an editor.
 * Strings passed in are copied; they need to live only for the call.
 *
 * Keys a screen's own key function doesn't use are handled by its body (lists: Up and Down wrap
 * around, digits 1-9 choose rows when fw89_list_digits is set, Centre activates), then by the
 * conventions: the right softkey and a short END go back one screen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/app.h>

/* --- Chrome ------------------------------------------------------------------------------- */

/* The header's title; a screen without one has no header. */
void fw89_title(fw89_screen *s, const char *title);
/* A title that is data (a folder name): ends in an ellipsis when too long. */
void fw89_title_data(fw89_screen *s, const char *title);
/* A pill on the right of the header (the editor's input mode). */
void fw89_title_pill(fw89_screen *s, const char *pill);
/* Softkey labels and the centre icon (FW89_ICON_NONE for none); NULL for an empty label. */
void fw89_softkeys(fw89_screen *s, const char *left, uint16_t centre, const char *right);

/* --- Lists -------------------------------------------------------------------------------- */

enum fw89_row_kind {
	FW89_ROW_SINGLE,  /* one line */
	FW89_ROW_DOUBLE,  /* label and a secondary line */
	FW89_ROW_MENU,    /* the main menu: icon tile, label, status line */
	FW89_ROW_SECTION, /* a caption above a group; never focused */
	FW89_ROW_SLIDER,  /* label, value and a segment bar */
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

struct fw89_row {
	uint8_t kind;      /* enum fw89_row_kind */
	uint8_t tail;      /* enum fw89_row_tail */
	uint8_t flags;     /* FW89_ROW_* */
	uint16_t icon;     /* leading icon, enum fw89_icon (| FW89_ICON_FILL), or FW89_ICON_NONE */
	const char *num;   /* a leading number instead of the icon ("3"), or NULL */
	const char *label;
	const char *sub;   /* secondary line (DOUBLE, MENU), or NULL */
	const char *value; /* FW89_TAIL_VALUE text, or the SLIDER's value */
	bool on;           /* RADIO, TOGGLE */
	uint8_t level;     /* SLIDER: lit segments */
	uint8_t max;       /* SLIDER: segments */
	int16_t usage;     /* a usage bar under the text, per mille; -1 for none */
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

/* --- Other bodies ------------------------------------------------------------------------- */

/* Scrolling text (licence texts): Up and Down scroll three lines. */
void fw89_textview(fw89_screen *s, const char *text);
/* An empty state: a large icon, a line and a hint. */
void fw89_empty(fw89_screen *s, uint16_t icon, const char *line, const char *hint);

/* --- Text input --------------------------------------------------------------------------- */

struct fw89_editor_def {
	const char *title;
	const char *text; /* initial text */
	const char *ext;  /* kept and shown dimmed after the text ("" for none); not editable */
	unsigned max;     /* characters, extension included (255 for FAT long names) */
	bool fat_name;    /* leave out \ / : * ? " < > | */
	/* Left softkey or Centre, with the text and the extension. Return true to close the editor,
	   false to stay (a name that is taken); it then shows the message passed back in *why. */
	bool (*done)(fw89_screen *s, const char *text, const char **why);
};

/* The multi-tap editor as a screen of its own (doc/ui/README.md, "Multi-tap editor"). */
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx);

/* --- Overlays ----------------------------------------------------------------------------- */

/* An options sheet at the bottom; chosen gets the index, or -1 when closed. */
void fw89_sheet(fw89_screen *s, const char *title, const char *const *items, unsigned count,
        unsigned focus, void (*chosen)(fw89_screen *s, int index));

enum fw89_tone { FW89_TONE_ACCENT, FW89_TONE_DANGER, FW89_TONE_WARN };

struct fw89_dialog {
	uint16_t icon;     /* fill weight */
	uint8_t tone;      /* enum fw89_tone: the icon's colour */
	const char *title; /* up to two lines */
	const char *name;  /* data: a file name, two lines at most; or NULL */
	const char *meta;  /* small line under the name ("7.3 MB"); or NULL */
	const char *text;  /* the message; or NULL */
	const char *left, *right; /* softkeys; NULL for none */
	/* left: true for the left softkey, false for the right one or END. May be NULL. */
	void (*done)(fw89_screen *s, bool left);
};
void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d);

/* A progress dialog with a Cancel softkey; cancelled is called if the user cancels. */
void fw89_progress_show(fw89_screen *s, uint16_t icon, const char *title,
        void (*cancelled)(fw89_screen *s));
/* item: the file being worked on; counts: "2 of 3"; bytes: "15.2 MB / 34.9 MB". */
void fw89_progress_update(fw89_screen *s, const char *item, const char *counts, unsigned percent,
        const char *bytes);
void fw89_progress_close(fw89_screen *s);

/* A toast above the softkey bar (fill icon, accent). */
void fw89_toast(const char *text, uint16_t icon);
