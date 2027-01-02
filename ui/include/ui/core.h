/* SPDX-License-Identifier: MIT */
/*
 * The UI's internals, shared by ui/'s modules (not by apps, which see only sdk/include/fw89).
 *
 * Model (doc/ui/README.md, "Running apps and the switcher"; D20):
 * - A screen (struct fw89_screen) is a descriptor: its def, the app's context, and what the UI
 *   keeps across rebuilds (list focus and scroll, overlay). Only the screen in front exists as
 *   LVGL objects; going back builds the screen below again from its def. So a language or theme
 *   change is a rebuild, and running apps cost no LVGL memory except their thumbnails.
 * - Each running app has its own stack of screens. The foreground is an app's top screen, the
 *   main menu or the home (idle) screen; the switcher is a system screen shown over them.
 * - Overlays of a screen (options sheet, dialog, progress, symbol table) belong to the screen.
 *   System overlays (battery dialogs, errors, the keypad-lock card, the volume HUD, toasts)
 *   are on LVGL's top layer.
 */
#pragma once

#ifdef FW89_SGOLD_SHELL
#define UI_SHELL_ONLY 1
#else
#define UI_SHELL_ONLY 0
#endif
/* The SGOLD phones have no GSM and no restart from a RAM boot (FW89_NO_PHONE is CMakeLists.txt's). */
#ifdef FW89_NO_PHONE
#define UI_HAS_GSM 0
#else
#define UI_HAS_GSM 1
#endif
#if defined(FW89_SGOLD_SHELL) || (defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT))
#define UI_HAS_RESTART 0
#else
#define UI_HAS_RESTART 1
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#include <fw89/app.h>
#include <fw89/bus.h>
#include <fw89/input.h>
#include <fw89/system/icon_packs.h>
#include <fw89/ui.h>

#include "platform/paths.h"
#include "ui/lock.h"
#include "ui/multitap.h"
#include "ui/size.h"
#include "ui_fonts.h"
#include "ui_strings.h"
#include "ui_tokens.h"
#include "ui/zone.h"

/* --- Theme (ui/theme) ----------------------------------------------------------------------- */

enum ui_type {
	UI_T_CAPTION,
	UI_T_CAPTION_STRONG,
	UI_T_BODY,
	UI_T_BODY_STRONG,
	UI_T_TITLE,
	UI_T_HEADLINE,
	UI_T_DISPLAY,
	UI_T_SMALL, /* logs: smaller than the caption, which has the characters it lacks */
	UI_T_MONO, /* the caption in cells of one width (fw89/ui.h FW89_TEXT_MONOSPACE) */
	UI_T_COUNT,
};

enum ui_icon_size {
	UI_IS_STATUS,
	UI_IS_INLINE,
	UI_IS_LIST,
	UI_IS_MENU,
	UI_IS_HERO,
	UI_IS_COUNT
};

/* The colour scheme in use (ui/theme/schemes.c; the choice is in fw89/system/theme.h): 0xAARRGGBB.
 */
uint32_t ui_color_argb(enum ui_color c);
/* Changes with the palette, for what is drawn from it once and kept. */
unsigned ui_theme_serial(void);
/* The scheme in use is a plain one (ui/scheme.h). */
bool ui_theme_plain(void);
/* A variant: "ID/dark" or "ID/light". ui_theme_show() takes its palette, without building the
   screens again or keeping the choice; ui_theme_load() is it for the start, which logs an error and
   leaves the default; ui_theme_store() keeps the choice (ui/sdk/sdk_ui.c). 0 or -errno. */
#define UI_THEME_VARIANT_MAX 56
int ui_theme_show(const char *variant);
void ui_theme_load(const char *variant);
int ui_theme_store(const char *variant);
/* The envelope in the status bar, kept over a restart (ui/sdk/sdk_ui.c). */
void ui_message_new(bool on);
lv_color_t ui_color(enum ui_color c);
lv_opa_t ui_color_opa(enum ui_color c);
const lv_font_t *ui_builtin_font(enum ui_type t);
void ui_fonts_start(void);
const lv_font_t *ui_font(enum ui_type t);
int32_t ui_line(enum ui_type t);
const lv_font_t *ui_icon_font(enum ui_icon_size size);
int32_t ui_icon_px(enum ui_icon_size size);
/* Opacity of secondary text on the focus bar (doc/ui/README.md, "Focus": 78 %). */
#define UI_OPA_SECONDARY 199

/* Object helpers: a plain box (no style, not scrollable), a label, an icon. */
lv_obj_t *ui_box(lv_obj_t *parent);
/* lv_obj_move_to_index() without redrawing the parent: for an object made in place of another
   (its own area is redrawn), so that what lies over it stays over it. */
void ui_obj_move_to_index_quiet(lv_obj_t *o, int32_t index);
/* A one-line label (ellipsis when too long). */
lv_obj_t *ui_label(lv_obj_t *parent, enum ui_type t, enum ui_color c, const char *text);
/* Makes it wrap, to at most max_lines lines (ellipsis), 0 for any number. Set the width first. */
void ui_label_wrap(lv_obj_t *label, int max_lines);
lv_obj_t *ui_icon(lv_obj_t *parent, uint16_t icon, enum ui_icon_size size, enum ui_color c);
/* FW89's own, whatever pack is in use. */
lv_obj_t *ui_icon_own(lv_obj_t *parent, uint16_t icon, enum ui_icon_size size, enum ui_color c);
void ui_label_update(lv_obj_t *label, const char *text);
void ui_icon_set(lv_obj_t *label, uint16_t icon);
/* Icon packs (ui/theme/icons.c). ui_icon() and ui_icon_set() draw a pack's pictures by themselves:
   ui_icon_art_add() prepares a new icon's label, ui_icon_art_set() is false when no pack has the
   icon. */
void ui_icon_art_add(lv_obj_t *label, enum ui_icon_size size);
/* The pixels an icon takes: more than ui_icon_px() where the smallest drawing is larger. */
int32_t ui_icon_art_px(enum ui_icon_size size);
bool ui_icon_art_set(lv_obj_t *label, unsigned icon);
/* Shows a hero-size icon that the image lacks, from the icons package. False when it isn't there or
   can't be read now. */
bool ui_icon_large_set(lv_obj_t *label, unsigned icon);
#ifdef FW89_HOST
extern char ui_icon_lost[64]; /* the last such icon that was drawn, "" for none */
#endif
/* Whether ui_icon() would draw a pack's picture for it. */
bool ui_icon_in_pack(unsigned icon, enum ui_icon_size size);
/* An app's picture from the pack, else FW89's own, up to max pixels in a box of max a side, or NULL
   without one: the caller draws the app's icon. app is an app's or module's id, UI_ICON_MENU_OTHER, or a Java
   program's target id: its own icon, once it is read. A single-colour picture has the object's text
   colour. */
#define UI_ICON_MENU_OTHER "menu.extras"
lv_obj_t *ui_app_icon(lv_obj_t *parent, const char *app, unsigned max, enum ui_color c);
/* Plays its animation once, if it has one; stop returns to the still picture. */
void ui_app_icon_play(lv_obj_t *obj, const char *app);
void ui_app_icon_stop(lv_obj_t *obj);
/* A picture that objects and others hold; the last one frees it. px: w x h RGB565, then alpha. */
struct ui_image;
struct ui_image *ui_image_new(const uint16_t *px, unsigned w, unsigned h);
void ui_image_hold(struct ui_image *im);
void ui_image_release(struct ui_image *im);
/* A Java program's own icon in at most max x max, held for the caller, or NULL (java_icons.c): then
   it is being read, and the screen in front is built again when it is there. */
struct ui_image *ui_java_icon(const char *path, unsigned max);
/* The strip of fw89_icon_pack_preview(), all without effect on a screen that has none: its height,
   making it in the body, following the list's focus, and freeing it with the screen. */
int32_t ui_icon_preview_height(const fw89_screen *s);
void ui_icon_preview_build(fw89_screen *s);
void ui_icon_preview_follow(fw89_screen *s);
void ui_icon_preview_free(fw89_screen *s);
/* For the start: the pack in use, FW89's icons if it can't be read. ui_icons_store() keeps the
   choice (ui/sdk/sdk_ui.c). */
void ui_icons_load(enum fw89_icon_group group, const char *id);
int ui_icons_store(enum fw89_icon_group group, const char *id);
/* The icons package (FW89_ICONS_PACKAGE): start once the store is mounted, before the first screen,
   then follow in each round of the UI's loop. */
void ui_icons_start(void);
void ui_icons_follow(void);
void ui_set_text_color(lv_obj_t *obj, enum ui_color c, lv_opa_t opa);
void ui_set_bg(lv_obj_t *obj, enum ui_color c, lv_opa_t opa);
/* The background of a part of the screen, if it isn't the screen's. */
void ui_set_area(lv_obj_t *obj, enum ui_color c);
/* A horizontal row or vertical column (flex), items centred across. */
lv_obj_t *ui_row(lv_obj_t *parent, int32_t gap);
lv_obj_t *ui_col(lv_obj_t *parent, int32_t gap);
/* Long data text: ellipsis, or sideways scrolling (marquee) when focused and animations on. */
void ui_label_data(lv_obj_t *label, bool focused);

/* --- i18n (ui/i18n) ------------------------------------------------------------------------- */

void ui_lang_set(enum ui_lang lang);
enum ui_lang ui_lang_get(void);
const char *ui_tr(const char *key);
const char *ui_trn(const char *key, long n, char *buf, size_t len);
/* "Sun, 6 Dec" */
void ui_date_short(char *buf, size_t len, int wday, int mday, int mon);

/* --- Test configuration and status (ui/appmgr/state.c) -------------------------------------- */

struct ui_test_cfg {
	bool trace;          /* print "ui: key ..." and "ui: shown ..." lines */
	bool noanim;         /* no marquee, no blinking cursor, no transitions */
	bool hold;           /* toasts, the HUD, the lock hint and multi-tap letters stay until a key */
	int clock_min;       /* fixed clock, minutes after midnight; -1 for the real one */
	int year, mon, mday; /* fixed date; year 0 for the real one */
	bool build_fixed;    /* a fixed commit and build date */
	bool free_fixed;     /* fw89_fs_space gives half of a volume as free */
};
extern struct ui_test_cfg ui_test;
/* "fw89 sys [reset]" (ui/sdk). */
int ui_sys_command(int argc, char *argv[]);

/* Why a camp has no registration (ui_status.limit, telephony_limit's values). */
enum ui_limit {
	UI_LIMIT_NONE,
	UI_LIMIT_REGISTERING,
	UI_LIMIT_FAILED,      /* limited service: emergency calls only */
	UI_LIMIT_NO_TRANSMIT, /* GSM transmit is off */
};

struct ui_status {
	uint8_t battery; /* percent */
	bool charging;
	bool card;
	bool usb;       /* a PC uses the phone as a drive (ui/sdk/usb.c) */
	int8_t playing; /* -1 nothing queued, 0 paused, 1 playing */
	bool locked;
	bool h24;
	bool gsm;             /* this build has GSM: its state has come */
	uint8_t registration; /* enum fw89_registration (fw89/bus.h) */
	uint8_t signal;       /* 0 to 4 */
	char operator[17];    /* "" when the stack is off */
	char network[73];     /* operator, whole, and the SIM's provider below it (fw89_network_name) */
	char provider[73];
	bool voicemail;       /* a mailbox of the network has something (fw89_sms_get_mailbox_counts) */
	uint8_t limit;        /* enum ui_limit, while FW89_REG_UNREGISTERED */
	char msisdn[31];      /* the SIM's own number; "" when none or not read yet */
	struct ui_zone zone;
	bool cpu;             /* the CPU widget is on (FW89_SYSTEM_SETTING_CPU_WIDGET) */
	bool ram;             /* free RAM in the status bar (FW89_SYSTEM_SETTING_MEMORY_WIDGET) */
	uint8_t battery_percent; /* enum fw89_battery_percent_place (fw89/settings.h) */
	bool message;         /* one came since Messages was last in front */
	bool message_full;    /* one waits for room in the mailbox (fw89_sms_is_waiting_for_space) */
};
extern struct ui_status ui_status;

/* Applies "KEY=VALUE" settings; returns 0, or -1 for a bad one (named in *bad). */
int ui_test_set(int argc, char *argv[], const char **bad);
int ui_status_set(int argc, char *argv[], const char **bad);
/* The time shown by the UI. */
void ui_now(int *hour, int *min, int *wday, int *mday, int *mon, int *year);
/* Local time less UTC in minutes, at this UTC minute (minutes since 1970). */
int ui_zone_offset(int64_t utc_min);
/* Now, or noon of the test date. */
int64_t ui_utc_min(void);
/* A local time (minutes since 1970) in UTC: one that summer time skips is moved on, of one that
   comes twice it is the first. */
int64_t ui_zone_utc(int64_t local_min);
/* Tells everyone when summer time began or ended. */
void ui_zone_tick(void);
/* FW89_EVENT_SYSTEM_SETTING for the apps. */
void ui_setting_event(int id);
/* Until the wall clock's next minute (the clock shown changes), UI_TICK_NONE for a test's
   fixed clock. */
uint32_t ui_next_minute_ms(void);
uint32_t ui_ms(void);
/* The UI's ticks (ui_core_tick() and the ones below it) return the milliseconds until they need
   to run again: UI_TICK_NONE when only an event (a key, a message, a command) changes what they
   show, UI_TICK_ACTIVE while something on the screen polls or moves. An idle screen doesn't
   tick (doc/power-wakeups.md). */
#define UI_TICK_NONE   UINT32_MAX
#define UI_TICK_ACTIVE 50u
static inline uint32_t ui_tick_min(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}
/* Until ui_ms() reaches at: 0 once it has; UI_TICK_NONE while ui_test.hold stops timeouts. */
uint32_t ui_tick_until(uint32_t at);
/* Microseconds, for ui-bench (ui/port). */
uint32_t ui_port_us(void);
/* Has powerd switch the phone off (it syncs the files), or does it itself without powerd; the
   UI stops drawing (ui/port). */
void ui_port_switch_off(void);
/* The RTC's alarm, which starts the phone, at this time in seconds UTC; -1: none. */
void ui_port_alarm(int64_t utc);
/* The time of the one that started it, or fired during a restart; 0: none did. */
int64_t ui_port_alarm_started(void);
/* rtc_stock_zone() */
int ui_port_stock_zone(uint8_t *region, int8_t *quarters);
/* The same for a restart (ui_restart). */
void ui_port_restart(void);
/* The UI stops drawing: the phone is switching off and powerd puts the panel to sleep. */
void ui_port_freeze(void);
/* After the first frame: lights the screen through powerd, or itself without powerd (ui/port). */
void ui_port_lit(void);

/* --- Screens and apps (ui/appmgr) ----------------------------------------------------------- */

enum ui_body {
	UI_BODY_NONE,
	UI_BODY_LIST,
	UI_BODY_TEXT,
	UI_BODY_EMPTY,
	UI_BODY_EDITOR,
	UI_BODY_CUSTOM,
	UI_BODY_PANEL,
	UI_BODY_TERMINAL,
};
enum ui_overlay {
	UI_OV_NONE,
	UI_OV_SHEET,
	UI_OV_DIALOG,
	UI_OV_PROGRESS,
	UI_OV_SYMBOLS
};

#define UI_SHEET_MAX 24

struct ui_list_state {
	unsigned count;
	int kind;
	fw89_row_callback row;
	unsigned focus;
	int32_t scroll;
	bool digits;
	bool has_state; /* focus and scroll survive a rebuild */
};

/* What a sheet's row shows beside its label: an icon, and for a row that switches something its
   state now and the one after choosing it ("On → Off"). */
struct ui_sheet_mark {
	uint16_t icon; /* enum fw89_icon, or FW89_ICON_NONE */
	bool switches, on;
};

/* FW89_ROW_TAIL_*'s place for a row that switches something: "On → Off" from r->on, before its keys. */
#define UI_TAIL_SWITCH 0x81

struct ui_sheet {
	int ids[UI_SHEET_MAX];
	void (*closed)(fw89_screen *s);
	bool by_id;
	char *title;
	char *items[UI_SHEET_MAX];
	struct ui_sheet_mark marks[UI_SHEET_MAX];
	unsigned count, focus;
	void (*chosen)(fw89_screen *s, int index);
	/* Built: the rows' box and its first item, so a move remakes only what changed. */
	lv_obj_t *rows;
	unsigned first;
};

struct ui_dialog_state {
	struct fw89_dialog d; /* strings owned (copies) */
	/* A text too long for the screen: Up and Down move it in its box. */
	lv_obj_t *text_l, *thumb;
	int32_t scroll, scroll_max;
};

struct ui_progress_state {
	uint16_t icon;
	char *title, *item, *counts, *bytes;
	unsigned percent;
	void (*cancelled)(fw89_screen *s);
	/* In the built dialog (with s->ovobj): what an update changes in place. */
	lv_obj_t *item_l, *fill, *counts_l, *pct_l, *bytes_l;
};

struct ui_editor; /* ui/widgets/editor.c */

/*
 * A multi-tap field (ui/widgets/mtline.c): the label with the text, the pending letter and the
 * cursor, while the screen that holds it is built. draw() shows a struct mt with an optional
 * coloured prefix (a prompt).
 */
struct ui_mtfield {
	lv_obj_t *inner, *label, *hl, *ul, *cursor;
	lv_timer_t *blink;
	int32_t scroll;
	unsigned lines;
	char raw[MT_TEXT_MAX * 2 + 64]; /* the recolour-escaped text on screen */
};

/* The field's objects inside box, which sizes and styles it. */
void ui_mtfield_init(struct ui_mtfield *f, lv_obj_t *box, unsigned lines);
void ui_mtfield_draw(
        struct ui_mtfield *f, const struct mt *m, const char *prefix, enum ui_color prefix_color);
/* On every tick of the UI: the cursor doesn't blink on a dark screen. */
void ui_mtfield_tick(struct ui_mtfield *f);
/* The strip under an input: the pending key's letters, or the key hints. */
lv_obj_t *ui_mtstrip_create(lv_obj_t *parent);
void ui_mtstrip_letters(lv_obj_t *strip, const struct mt *m);
/* mode: the one that is on, beside #. brief: without the keys 0 and 1, to leave room for a line
   above. */
void ui_mtstrip_hints(lv_obj_t *strip, const struct mt *m, const char *mode, bool brief);

/* A panel element (fw89/ui.h, ui/widgets/panel.c); element 0 is the panel's root column. */
enum ui_el_kind {
	UI_EL_BOX,
	UI_EL_TEXT,
	UI_EL_ICON,
	UI_EL_IMAGE,
	UI_EL_BAR
};

struct sdk_frame_src; /* sdk/src/sdk_port.h */

struct ui_el {
	uint8_t kind; /* enum ui_el_kind */
	uint8_t style, color, size, gap;
	uint16_t flags;
	uint16_t icon;
	int16_t parent;
	int16_t w, h, stride, width;
	bool placed; /* fw89_element_place_at */
	lv_area_t place; /* x1, y1 and, in x2 and y2, the width and the height */
	uint32_t value, max; /* a bar's; a wrapped text's most lines in max */
	char *text;
	const uint16_t *px;
	/* A frame (sdk_ui_frame): XRGB8888 pixels another thread writes, and their owner's calls. */
	const uint32_t *px32;
	const struct sdk_frame_src *src;
	lv_obj_t *obj, *fill; /* while built; fill: the bar's indicator */
	lv_image_dsc_t dsc;
};

struct ui_panel {
	struct ui_el *els;
	unsigned n, cap;
};

struct fw89_screen {
	const struct fw89_screen_definition *def;
	void *ctx;
	struct fw89_app *app; /* NULL for the system screens */
	struct fw89_screen *below;
	struct fw89_app *ret; /* backing out of it returns to this app (fw89_app_start) */
	bool page; /* opened by itself (ui_app_launch): backing out of it closes its app */
	/* What build() set, kept for the chrome. */
	char *title, *pill;
	bool tabs, second_tab;
	const struct fw89_gallery *gallery;
	bool title_data;
	uint8_t title_lang; /* enum ui_lang: the language title was set in */
	char *sk_left, *sk_right;
	uint16_t sk_icon;
	enum ui_body body;
	struct ui_list_state list;
	char *list_path; /* the path line above the list (fw89_list_set_path_line) */
	struct ui_icon_preview *preview; /* the strip under the list (fw89_icon_pack_preview) */
	char *text; /* text view; empty state line */
	char *hint; /* empty state hint */
	uint16_t empty_icon;
	int32_t text_scroll, text_hscroll;
	bool text_nowrap; /* fw89_text_view_set_line_wrap */
	bool text_small;  /* text view: UI_T_SMALL (fw89_textview_log, fw89_textview_dense) */
	bool text_log;    /* text view: built scrolled to its end (fw89_textview_log) */
	struct ui_editor *editor;
	struct ui_term *term;
	struct ui_panel panel;
	/* System screens draw their own body (home, menu, switcher). */
	void (*custom)(fw89_screen *s, lv_obj_t *body);
	bool home, wall, noclock, full, nopad;
	bool building; /* inside def->build: SDK calls record, nothing is drawn */
	uint32_t built_frames; /* ui_port_frame()'s count when show_front() built it */
	/* Overlay */
	unsigned press; /* ui_appmgr_presses() at its last key press */
	enum ui_overlay ov;
	bool ov_stays; /* END leaves it open (fw89_overlay_stay) */
	struct ui_sheet sheet;
	struct ui_dialog_state dialog;
	struct ui_progress_state progress;
	unsigned sym_focus;
	bool sym_emoji; /* the symbol sheet shows its emoji */
	/* LVGL objects while in front */
	lv_obj_t *obj, *status, *header, *counter, *bodyobj, *softkeys, *ovobj;
	void *widget; /* the body widget's state (list, text view) */
	uint8_t drive_mask, drive_index;
	lv_obj_t *drive_strip;
	uint16_t title_done; /* fw89_screen_set_title_progress(): thousandths + 1; 0: the plain line */
	lv_obj_t *title_bar; /* its track, with the filled part in it */
};

struct module;

void ui_translations_clear(fw89_app *app);

struct fw89_app {
	struct app_translations *translations;
	const struct fw89_app_definition *def; /* NULL: a free slot (apps from files come and go) */
	struct module *module;          /* an app from a file (fw89_app_start_from_file), or NULL */
	const struct fw89_app_definition *stub; /* a packaged app's stub while its package runs (D131) */
	bool unload;                    /* closed: its module goes at the next tick */
	void *data;
	bool running, keep, closing;
	bool pinned; /* ui_app_pin */
	struct fw89_app *ret; /* where backing out of it returns, if still running */
	struct fw89_screen *top;
	uint32_t used;   /* order of use, for the switcher */
	char label[FW89_APP_SWITCHER_NAME_MAX + 1]; /* fw89_app_set_switcher_name's; "" for the def's name */
	uint16_t *thumb; /* RGB565 snapshot of its screen when it left the front */
	lv_image_dsc_t thumb_dsc;
};

/* The places for the image's own apps, the flashlight and the Phone menu included, and for apps from files running
   at the same time. */
enum { UI_APPS_BUILTIN = 40, UI_APPS_FILES = 8 };
/* The static app table (generated from apps/ at build time). Its NULL has the flashlight's place, and the
   Phone menu needs one more. */
#define UI_APP_TABLE_FITS \
	_Static_assert(sizeof(fw89_app_table) / sizeof(fw89_app_table[0]) <= UI_APPS_BUILTIN - 1, \
	        "raise UI_APPS_BUILTIN")
extern const struct fw89_app_definition *const fw89_app_table[];
/* A packaged app's stub (ui/appmgr/packaged.c) has these as create and, if the app has a console
   command, command. */
int ui_package_create(fw89_app *app);
int ui_package_command(fw89_app *app, int argc, char *argv[]);
/* The start-time benchmark (ui/appmgr/appmgr.c): ROUNDS (0: 3) of every app's start. */
int ui_start_bench(unsigned rounds);
/* "fw89 app-relink": what the first start of a new image does, with its progress over the home
   screen; the next start relinks once more. The modules to relink, or a negative errno. */
int ui_relink_test(void);

/* App ID of the image, as its package's definition while that runs, or NULL. */
const struct fw89_app_definition *ui_image_app(const char *id);
/* Its package isn't there: the menus grey it out. */
bool ui_app_missing(const struct fw89_app_definition *def);
/* The page that app ID has become, or NULL. */
const struct fw89_settings_page *ui_moved_app(const char *id);
/* Does what the action ID ("act:NAME") of a key of the idle screen says; false for an unknown one. */
bool ui_idle_action(const char *id);
/* NULL past the last. */
const struct fw89_app_definition *ui_image_app_at(unsigned index);
/* Opens an app as the main menu does: Back returns to what is in front now. PAGE: what the app
   opens for ARG stands by itself, without the app's first screen under it (a page of Settings), and
   takes the place of what the app showed. */
int ui_app_launch(const char *id, const char *arg, bool page);
/* The same for an installed app that isn't the image's (fw89_app_start_from_file). */
int ui_file_launch(const char *path, char *why, size_t len);

void ui_appmgr_init(void);
/* One key event from platform/input. */
void ui_appmgr_key(const struct fw89_key *k);
/* The wired headset's button, let go or (hold) held down. */
void ui_appmgr_headset_button(bool hold);
/* Where the slider is (doc/ui/README.md, "Keypad lock"): the light, the lock and the sound. start:
   as the phone starts, when only the light follows it. */
void ui_appmgr_slider(enum ui_slider at, bool start);
/* Whether the keypad lock leaves this key alone: always while the keypad isn't locked. */
bool ui_appmgr_lock_passes(const struct fw89_key *k);
/* Key events went elsewhere: the keys held now act only from their next press. */
void ui_appmgr_keys_lost(void);
/* Changes with every press of a key, whatever takes it: a held key acts only where its press
   went. */
unsigned ui_appmgr_presses(void);
/* Called every loop round: timers of overlays and the clock. */
uint32_t ui_appmgr_tick(void);
void ui_history_tick(void);
/* The screen in front (system or app). */
fw89_screen *ui_front(void);
#ifdef FW89_ERASE_DRIVES
void ui_format_prompt(void);
/* Settings > Storage > Drive sizes: the same screen, and the files stay (D155). */
void ui_resize_prompt(void);
/* D125: Settings > Storage asks again about the drives whose format was cut. */
void ui_cut_prompt(void);
#endif
/* "files/folder+sheet", "home", "menu", "switcher+dialog". */
void ui_front_path(char *buf, size_t len);
/* Rebuild everything (language, theme, status). */
void ui_rebuild_all(void);
void ui_status_changed(void);
/* Only the bars changed (the signal, the network, a registration other than PIN_REQUIRED): the
   status bar is drawn again, not the idle screen or menu under it. */
void ui_status_bar_changed(void);
/* The card's answer to the PIN screen's fw89_sim_enter_pin() (ui/appmgr). */
void ui_pin_result(uint8_t result, uint8_t tries);
/* Builds the screen in front (after a system screen opened or closed). */
void ui_show_front(void);

struct ui_call_details {
	uint8_t state, dir, cause;
	char number[FW89_PHONE_NUMBER_MAX + 1];
};

/* Calls (ui/appmgr/call.c, doc/ui/README.md "Calls"): the dialler and the call screen. The
 * stack's report is ui_call_state()'s; the screens are system screens: ui_call_screen() is in
 * front of any app while ui_call_shown, ui_dial_screen() over the home screen while
 * ui_dial_shown. */
struct ui_call {
	struct ui_call_details st;
	bool connected;      /* it was connected: its time is shown after it ended too */
	bool frozen;         /* "ui-status callms=": the time stands still at frozen_ms */
	uint32_t active_ms;  /* ui_ms() when it connected */
	uint32_t duration_ms;
	uint32_t frozen_ms;
	bool handled;        /* the user answered or rejected it: not a missed call */
	bool waiting;        /* dialled here, and the stack has not reported the call yet */
	uint32_t dialled_ms; /* ui_ms() when it was dialled */
	bool speaker, muted; /* on the loudspeaker; the microphone off */
};
extern struct ui_call ui_call;
extern bool ui_call_shown, ui_dial_shown;
void ui_call_init(void);
void ui_call_state(const struct ui_call_details *c);
/* The call changed: tells the apps, then ui_call_state(). */
void ui_call_event(const struct ui_call_details *c);
/* The idle screen's digit, or the Send key (NULL): the dialler. */
void ui_call_open_dialler(const char *digit);
/* The idle screen's Send key: the dialled calls, or the dialler without the Calls app. */
void ui_call_open_list(void);
/* As the digit KEY (1 to 9) held when it has just opened the dialler from the idle screen. */
void ui_call_speed_dial(unsigned key);
void ui_call_close_dialler(void);
fw89_screen *ui_call_screen(void);
fw89_screen *ui_dial_screen(void);
/* The call screen takes its keys with the keypad locked too: ui_call_takes_keys() says so, and
 * ui_call_key() passes them. */
/* The dialler's place for a session of the network's, without its number. */
void ui_call_show_ussd(void);
bool ui_call_takes_keys(void);
bool ui_call_ringing(void); /* an incoming call waits for an answer */
void ui_call_volume(int step);
bool ui_call_connected(void); /* one runs or is held, wherever it is shown */
bool ui_call_live(void);    /* on the screen or left for a second number, and not over */
void ui_call_return(void);  /* the call screen in front again when what it was left for is gone */
bool ui_call_dial_in_front(void); /* the dialler, over any app: for a second number */
void ui_call_key(const struct fw89_key *k);
void ui_call_audio(bool speaker, bool muted); /* audiod switched them */
uint32_t ui_call_tick(void);
/* The codes for the SIM's PINs, **04*…# and the like (ui/appmgr/simcode.c). ui_sim_code(): it holds
 * a PIN, complete or not, and is neither dialled nor sent. _send() tells the user what is wrong with
 * it; 0: the SIM has it, and the answer is told when it comes. */
bool ui_sim_code(const char *text);
bool ui_sim_code_complete(const char *text);
int ui_sim_code_send(const char *text);
void ui_sim_code_result(uint8_t op, uint8_t result, uint8_t tries);
void ui_sim_code_puk_result(uint8_t result, uint8_t tries);
/* TELEPHONY_EVT_NETWORK (ui/appmgr/network.c) */
void ui_network_event(void);
/* app: the one in front, which the answer is shown over, or NULL from the dialler. */
void ui_ussd_start(const char *code, fw89_app *app);
bool ui_ussd_over(const fw89_app *app);
void ui_ussd_close(void);
fw89_screen *ui_ussd_screen(void);
void ui_ussd_changed(uint32_t id);
/* The network waits for the user's answer to a session that it opened. */
bool ui_ussd_asked(void);
/* s is the reply's editor, which this closes. */
bool ui_ussd_editor_back(const fw89_screen *s);
/* ui/appmgr: brings a session of the network's to the front, over the app returned or, for NULL,
 * in the dialler's place; and frees a system screen, in front or not. */
fw89_app *ui_ussd_place(void);
void ui_screen_drop(fw89_screen *s);
uint32_t ui_ussd_tick(void);
#ifdef FW89_UI_BLUETOOTH
fw89_screen *ui_bt_screen(void);
void ui_bt_start(void);
uint32_t ui_bt_tick(void);
/* The files a device sends (ui/appmgr/bt_receive.c). */
uint32_t ui_receive_tick(void);
#endif
/* "ui-status call= number= cause= callms=". */
int ui_call_status_set(const char *k, const char *v);
/* The string key for a refused dial (fw89_call_start()'s -errno) in the status's words: not
 * registered, transmit off, no network. */
const char *ui_call_refusal(int err);
/* "ui-bench": render a full screen of list rows n times. */
void ui_bench(void);
/* The app's timers and event subscriptions go when it closes (ui/sdk). */
void ui_launchable_close_app(fw89_app *app);
void ui_sdk_notify(uint32_t events);
void ui_sdk_timer_front(fw89_app *app);
void ui_sdk_events_tick(void);
extern int ui_terminal_fd, ui_terminal_listener;
void ui_sdk_app_closed(fw89_app *app);
/* Drops the timers and event subscriptions whose callbacks are in [start, end): an app from a
   file is unloaded (fw89_app_start_from_file). */
void ui_sdk_forget_code(uintptr_t start, uintptr_t end);
/* The running app's handle (for a console command of its own), NULL when it doesn't run. */
fw89_app *ui_app_running(const char *id);
/* Starts an app behind what is in front: the switcher opens on it. 0 or a negative errno. */
int ui_app_background(const char *id);
/* Pinned, an app can be left but not closed by the user. */
void ui_app_pin(fw89_app *app, bool on);
/* Closes an app that has nothing more to show; in front, the one before it comes back. */
void ui_app_end(fw89_app *app);

/* The USB drive (ui/sdk/usb.c): STORAGED_EVT_USB, and what a lost one leaves to do. */
struct bus_msg;
void ui_usb_in(const struct bus_msg *m);
uint32_t ui_usb_tick(void);
/* The room on /data (sdk/space.c). */
void ui_space_in(const struct bus_msg *m);
uint32_t ui_space_tick(void);
/* Whether /data is low and the user was told; kept over a restart. */
bool ui_space_low(void);
void ui_space_low_set(bool low);

/* The wallpaper (ui/appmgr/wallpaper.c): the user's picture if one is set, else the theme's;
   NULL when there is no memory for it. */
#define UI_WALLPAPER_FILE FW89_VAR_SETTINGS "/wallpaper"
const lv_image_dsc_t *ui_wallpaper(void);
bool ui_wallpaper_custom(void);
/* Outlines the texts under o that are straight on the user's picture, whatever its colours. */
void ui_wallpaper_outline(lv_obj_t *o);
/* Reads the stored picture (at start). */
void ui_wallpaper_load(void);
/* Fits the picture at path to the screen and stores it; NULL for the theme's. 0 or -errno. */
int ui_wallpaper_set(const char *path);

/* The LVGL screen everything is drawn on. */
lv_obj_t *ui_root(void);
/* Something visible changed (for the "ui: shown" trace). */
void ui_changed(void);
/* Back one screen from s (right softkey, short END): pops it, or leaves the system screen. */
void ui_back(fw89_screen *s);

/* Screen building (ui/appmgr/screen.c) */
void ui_screen_build(fw89_screen *s);
void ui_screen_unbuild(fw89_screen *s);
void ui_screen_free(fw89_screen *s);
void ui_screen_refresh_softkeys(fw89_screen *s);
int32_t ui_body_top(const fw89_screen *s);
int32_t ui_body_height(const fw89_screen *s);
bool ui_screen_key(fw89_screen *s, const struct fw89_key *k);
void ui_screen_overlay_close(fw89_screen *s);
char *ui_strdup(const char *s);
void ui_strset(char **dst, const char *s);

/* --- Chrome and widgets (ui/chrome, ui/widgets) --------------------------------------------- */

lv_obj_t *ui_statusbar_create(fw89_screen *s);
void ui_statusbar_update(lv_obj_t *bar);
size_t ui_heap_free(void);
/* Sample the enabled status bar widgets at most once a second while the screen is lit. */
uint32_t ui_stats_tick(void);
lv_obj_t *ui_header_create(fw89_screen *s);
/* Draws title_done, or changes what is drawn. */
void ui_header_progress(fw89_screen *s);
lv_obj_t *ui_softkeys_create(lv_obj_t *parent, const char *left, uint16_t icon, const char *right);
/* A key in a box, as the editor's hints show it; hold underlines it (a held key). */
lv_obj_t *ui_keycap(lv_obj_t *parent, const char *text, bool hold);
void ui_softkeys_set(lv_obj_t *bar, const char *left, uint16_t icon, const char *right);

bool ui_static_launcher(const fw89_screen *s);
/* The frame of the menu's focus, if the scheme has one. */
void ui_menu_border(lv_obj_t *o, bool focused);
bool ui_menu_recolor(lv_obj_t *row, bool focused);
lv_obj_t *ui_row_create(lv_obj_t *parent, const struct fw89_row *r, bool focused, bool sheet);
/* The row as ui_row_create() would make it with focused, recoloured in place; false for a row it
   can't recolour (a section, or not made by ui_row_create). */
bool ui_row_refocus(lv_obj_t *row, bool focused);
/* ui_row_create() at x, y of its parent, redrawing only there (a row made and then moved would
   also redraw its height at the parent's top). */
lv_obj_t *ui_row_create_at(lv_obj_t *parent, const struct fw89_row *r, bool focused, bool sheet,
        int32_t x, int32_t y);
int32_t ui_row_height(int kind);
/* The row's own: a KEY has two or three lines, a NOTE as many as its text. */
int32_t ui_row_height_of(const struct fw89_row *r);

void ui_list_path(fw89_screen *s);
void ui_list_build(fw89_screen *s);
bool ui_list_key(fw89_screen *s, const struct fw89_key *k);
void ui_list_redraw(fw89_screen *s);

void ui_rgb565(lv_obj_t *tile, const uint16_t *pixels, unsigned width, unsigned height);
void ui_textview_build(fw89_screen *s, const char *text);
bool ui_textview_key(fw89_screen *s, const struct fw89_key *k);
/* Lays the text on the screen out again after text_nowrap changed. */
void ui_textview_rewrap(fw89_screen *s);
void ui_empty_build(lv_obj_t *parent, uint16_t icon, const char *line, const char *hint);

/* An editor of the system's own, without an app, for Latin text: ui/appmgr/ussd.c. Send is Done,
 * too. */
fw89_screen *ui_editor_system(const struct fw89_editor_definition *def);
void ui_editor_build(fw89_screen *s);
bool ui_editor_key(fw89_screen *s, const struct fw89_key *k);
void ui_editor_tick(fw89_screen *s);
void ui_editor_free(fw89_screen *s);
/* Saves the words T9 has learned: s leaves the display (or the phone switches off). */
void ui_editor_keep_words(fw89_screen *s);
bool ui_editor_insert(fw89_screen *s, const char *sym);
/* The editor's text state (NULL on another screen). */
const struct mt *ui_editor_mt(fw89_screen *s);
const struct mt *ui_term_mt(fw89_screen *s);
void ui_symbols_open(fw89_screen *s);
bool ui_editor_secret(fw89_screen *s);
/* Whether s is a prose editor. */
bool ui_editor_prose(fw89_screen *s);
/* The terminal body (ui/widgets/terminal.c). */
struct ui_term;
void ui_term_build(fw89_screen *s);
bool ui_term_key(fw89_screen *s, const struct fw89_key *k);
void ui_term_tick(fw89_screen *s);
/* Only queried on the UI thread while routing debug console output. */
bool ui_in_command(void);
void ui_term_insert(fw89_screen *s, const char *sym);
void ui_term_free(fw89_screen *s);
/* Pushes a screen whose editor state is ed (fw89_editor_push). */
fw89_screen *ui_screen_push_with(
        fw89_app *app, const struct fw89_screen_definition *def, void *ctx, struct ui_editor *ed);

/* enum fw89_color to the theme's colour for text, icons and bars. */
enum ui_color ui_sdk_color(int c);
void ui_panel_build(fw89_screen *s);
void ui_panel_free(fw89_screen *s);
/* Ends a frame's hold that a draw outside a refresh took (a snapshot); the port's loop calls it
   after each pass (ui/widgets/panel.c, D88). */
void ui_panel_frame_unhold(void);
void ui_panel_unbuilt(fw89_screen *s);

void ui_overlay_build(fw89_screen *s);
bool ui_overlay_key(fw89_screen *s, const struct fw89_key *k);
void ui_overlay_softkeys(const fw89_screen *s, const char **l, uint16_t *icon, const char **r);

/* Dialog card in an overlay area (shared with the system dialogs). */
lv_obj_t *ui_dialog_card(lv_obj_t *area, uint16_t icon, enum ui_color tone, const char *title);
/* The full overlay area above the softkey bar, with the scrim; returns it. */
lv_obj_t *ui_overlay_area(lv_obj_t *parent, bool scrim, lv_flex_align_t place);

/* The system layer (ui/chrome/layer.c) */
enum ui_sysmodal {
	UI_SYS_NONE,
	UI_SYS_LOW_BATTERY,
	UI_SYS_BATTERY_EMPTY,
	/* The SIM asks for its PIN (doc/ui/README.md, "SIM PIN"). */
	UI_SYS_PIN,
	/* Full screens (doc/ui/README.md, "Power"). */
	UI_SYS_BOOT,
	UI_SYS_SHUTDOWN,
	UI_SYS_CHARGING,
	/* The charging diagnostics (doc/ui/README.md, "Charging diagnostics"): from the charging
	   screen's centre key, or the dialler's *#2427#. */
	UI_SYS_CHARGE_DIAG,
	/* An alarm rings (ui/sdk/alarm.c). */
	UI_SYS_ALARM,
	/* It was stopped in a phone that it or the charger started: switch on? */
	UI_SYS_ALARM_ASK,
};
/* The status bar's clock text (24 h or 12 h with AM/PM, as set). */
void ui_clock_text(char *buf, size_t len);
void ui_time_text(char *buf, size_t len, int hour, int min);
/* The boot screen stays until the start is done (ui_core_started), and at least this long unless
   test-cfg noanim=1. */
#define UI_BOOT_MS 1500
/* The shutdown screen's step, ui_sysmodal_show()'s value for UI_SYS_SHUTDOWN. */
enum {
	UI_SHUTDOWN_FILES,
	UI_SHUTDOWN_AUDIO,
};
/* "Stopping audio" shows at least this long before "Saving files". */
#define UI_SHUTDOWN_AUDIO_MS 500
/*
 * Shows the shutdown screen and stops audiod if something is playing or paused; a second later
 * the port has powerd sync the files and switch the phone off (ui_port_switch_off). With
 * test-cfg hold=1 the phone stays on the screen.
 */
void ui_switch_off(void);
/* The same steps with "Restarting…", then the port has powerd restart the phone. */
void ui_restart(void);
/* The shutdown screen, a restart's or a switch-off's, at a step (UI_SHUTDOWN_*). */
void ui_shutdown_show(bool restart, int step);
/* The charger went in or out: closes the battery warnings and says so in a toast. */
void ui_charger_changed(void);
/* powerd stopped charging for a fault: an error, to unplug the charger. */
void ui_charge_fault(void);
void ui_toast_show(const char *text, uint16_t icon);
/* An error over every screen until OK (fw89_error_show; doc/ui/README.md, "Errors"). */
void ui_error_show(const char *text);
/* The phone switches off: the app in front saves what it would when it leaves. */
void ui_app_pause_front(void);
/* The phone switches off: apps that still work on files are closed, which cancels it and removes what
   is half done. powerd waits for the end of that (safefile/unfinished.h). */
void ui_apps_stop_work(void);
/* The same as an error for what isn't a failure. TITLE is a translation: not copied. */
void ui_notice_show(const char *title, const char *text);
/* The same, after a call, and in place of the one still unread with this title (a ui_tr() text). */
void ui_notice_replace(const char *title, const char *text);
void ui_notice_close(const char *title);
/* One the caller keeps until the user closes it, when read() runs, before run(): shown once more
   with the same read() it takes the new text. After a call. LABEL is the left softkey's, or NULL; it
   and TITLE are translations; TITLE NULL: an error. False: no room now. */
bool ui_notice_keep(const char *title, const char *text, const char *label, void (*run)(void),
        void (*read)(void));
bool ui_error_shown(void);
void ui_error_close(void);
void ui_error_key(const struct fw89_key *k);
void ui_hud_show(unsigned level, unsigned max);
/* The card that says how to unlock. */
enum ui_lock_card {
	UI_LOCK_CARD_NONE,
	UI_LOCK_CARD_HOLD,    /* hold # */
	UI_LOCK_CARD_HOLDING, /* # is down: the bar fills */
	UI_LOCK_CARD_CLOSED,  /* under a closed slider: END, or open it */
	UI_LOCK_CARD_ASK,     /* "Press OK to unlock", with OK on the left softkey */
};
void ui_lock_card_show(enum ui_lock_card card);
enum ui_lock_card ui_lock_card(void);
void ui_lock_card_close(void);
void ui_sysmodal_show(enum ui_sysmodal m, int value);
void ui_sysmodal_close(void);
enum ui_sysmodal ui_sysmodal_get(void);
/* A call has the keys, whatever dialog is up: false for the screens no call comes over (start,
 * switching off, charging while off). */
bool ui_sysmodal_under_call(void);
/* The call came, changed or went: the dialog hides behind it or shows again. */
void ui_layer_call(void);
/* SIM PIN (ui/chrome/layer.c): the dialog comes up while the registration is PIN_REQUIRED and
 * goes when it stops; ui_pin_key takes its keys; ui_pin_result is the card's answer,
 * ui_puk_result its answer to a PUK. ui_pin_blocked: the SIM needs its PUK.
 * ui_pin_wanted: the string key of what it needs before a call. */
void ui_puk_result(uint8_t result, uint8_t tries);
bool ui_pin_blocked(void);
const char *ui_pin_wanted(void);
void ui_pin_required(bool required);
bool ui_pin_key(const struct fw89_key *k);
void ui_pin_result(uint8_t result, uint8_t tries);
uint32_t ui_layer_tick(void);
void ui_toast_dismiss(void);
void ui_layer_close_transient(void);
bool ui_layer_transient(void);
void ui_layer_rebuild(void);
/* The status changed: the charging screen's clock and level, in place. */
void ui_layer_status(void);
/* Appends "+shutdown" (or "+restart"), "+error", "+lock", "+hud", "+toast" for what the
 * layer shows. */
void ui_layer_path(char *buf, size_t len);

/* --- The SDK's state and events (ui/sdk) ---------------------------------------------------- */

/* powerd's state as the UI follows it (ui/sdk/sdk_ui.c; services/powerd). */
struct ui_power {
	bool dark;          /* the backlight is off: the next key press only lights it */
	bool charge_mode;   /* started by the charger: the charging screen until END is held */
	bool alarm_mode;    /* started by the RTC's alarm: it only rings, then the phone goes off */
	bool batt_override; /* "ui-status batt= / charging=" set: powerd's battery is ignored (tests) */
	bool mv_override;   /* "ui-status mv=" set: the same for its voltage */
	bool inhibit;       /* sent to powerd: no timeouts (test hold, ui-pause, an app's keep) */
	bool core_inhibit;  /* the core's own reason (ui_power_inhibit) */
	fw89_app *vibrator; /* last native app to request a pulse */
	fw89_app *keeper;   /* the app keeping the screen on (fw89_app_set_keep_screen_on) */
	bool swallow;       /* the rest of a key that woke the screen */
	uint8_t swallow_code;
	uint16_t mv;
	uint8_t charge;        /* enum powerd_charge_state */
	uint8_t charge_reason; /* enum powerd_charge_reason */
	bool starting;         /* the services are still starting (ui/port): the boot screen stays */
	int pending_alert;     /* enum powerd_alert_id that came before the boot screen closed, or 0 */
	int pending_value;
	uint8_t alert; /* enum powerd_alert_id: the level's state in powerd's last battery event */
};
extern struct ui_power ui_power;
/* A key: tells powerd, returns false if it only woke the screen. */
bool ui_power_key(const struct fw89_key *k);
/* The core's reason for no timeouts; an app's fw89_app_set_keep_screen_on adds to it. */
void ui_power_inhibit(bool on);
/* A call or an alarm rings: the screen is lit and stays so. */
void ui_power_ringing(bool on);
/* Charging screen, END held, or an alarm's yes: asks powerd for the normal start. */
void ui_power_switch_on(void);
/* In a phone that the charger or the alarm started: an alarm rings, or no longer does
   (POWERD_REQ_ALARM). */
void ui_power_alarm(bool rings);
/* powerd's charging diagnostics and its last state changes; 0 or a negative errno. */
struct powerd_charge_diag;
struct powerd_charge_history;
int ui_power_charge_diag(struct powerd_charge_diag *d, struct powerd_charge_history *h);
/* Opens the charging diagnostics over what is shown; closing goes back to it. */
void ui_charge_diag_open(void);
void ui_charge_diag_close(void);
/* Down by that many lines, up when negative. */
void ui_charge_diag_scroll(int lines);
/* Asks powerd to switch off; false if it can't be asked (no bus, powerd not running). */
bool ui_power_off(void);
/* The same for a restart. */
bool ui_power_restart(void);
/* POWERD_REQ_UPDATE: 0 if powerd starts it, or a negative errno. */
int ui_power_update(void);
struct ui_upload;
int ui_update_install_ram(struct ui_upload *upload, const char **why);
/* Asks powerd to turn the screen off now (END held on the idle screen). */
void ui_power_screen_off(uint32_t delay_ms); /* a key before then cancels it */
bool ui_has_slider(void);
/* Where the slider is, for the keypad's light; opening it lights the screen. */
void ui_power_slider(bool closed);
/* Whether the idle screen is in front with nothing over it; told to powerd when it changes. */
void ui_power_main_screen(bool front);
/* The first frame is drawn: powerd lights the screen; false without powerd. */
bool ui_power_lit(void);
/* After whatever may have started an animation: stops them while the screen is dark. */
void ui_power_rest(void);
/* powerd's events, handled by the app manager and the system layer. */
void ui_autolock(void);
/* fw89_sheet with a mark for each item (NULL: none). */
void ui_sheet_marked(fw89_screen *s, const char *title, const char *const *items,
        const struct ui_sheet_mark *marks, unsigned count, unsigned focus,
        void (*chosen)(fw89_screen *s, int index));
void ui_power_menu_close(void);
void ui_power_alert(int alert, int value);
/* powerd's battery is no longer empty (a charger, a recovered or faked voltage): the countdown
 * stops. */
void ui_power_empty_cleared(void);
void ui_power_switched_on(void);
void ui_power_shutdown_shown(bool restart);
/* Shows the alert kept while the boot screen was up. */
void ui_power_pending_alert(void);
/* Closes the boot screen and shows that alert. */
void ui_boot_done(void);

/* Status inputs changed (ui-status, storaged): sends the apps the events for what changed since
   the last call. */
void ui_sdk_status_events(void);
/* A message from the UI's bus endpoint (ui/port): storaged's events. */
struct bus;
struct bus_msg;
void ui_sdk_bus_in(const struct bus_msg *m);
/* At start (ui/port, after the bus is open): the card's state from storaged and the persisted
   phone settings (fw89_sys_*), before the test configuration and ui_core_init. */
void ui_sdk_start(struct bus *bus);
/* The services started after the UI (ui_core_started): the playback state and the queue again. */
void ui_sdk_started(void);
/* The card's state as storaged reported it (enum fw89_card_state). */
extern uint8_t ui_card_state;
/* Free bytes on the mounted card; false without one. */
bool ui_card_free(uint64_t *bytes);
/* The last playback state audiod reported, and the queue as mediad reported it. */
struct fw89_playback;
struct fw89_media_now_playing;
const struct fw89_playback *ui_play_now(void);
/* The state of the queue's song (enum fw89_playback_state), whatever else audiod plays. */
uint8_t ui_song_state(void);
const struct fw89_media_now_playing *ui_media_now(void);
/* The player of the phone that uses this one as its Bluetooth speaker, while it was the last to play:
   1 it plays, 0 it doesn't; else -1. */
int ui_sender_state(void);
/* A new playback state: the idle widget's time and bar follow it (ui/appmgr). */
void ui_home_playback(void);
int ui_idle_reset(void);
