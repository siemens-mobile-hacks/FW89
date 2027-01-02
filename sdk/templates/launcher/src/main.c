/* SPDX-License-Identifier: MIT */
/* Left/Right select. Center opens. Down edits. Up searches. Star opens the system menu. */
#include <fw89/fw89.h>
#include <fw89/package.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifndef FW89_APP_NAME
#define FW89_APP_NAME "sample_launcher"
#define FW89_APP_VERSION "1.0"
#define FW89_APP_TITLE "Sample launcher"
#endif
#define APP_ID FW89_APP_NAME
#define FAVORITES 4u
#define APPS (FW89_LAUNCHABLE_KIND_APP | FW89_LAUNCHABLE_KIND_JAVA)

/* FW89 runs one instance per app ID. Reset all state on create, even on a warm restart. */
static struct launcher {
    fw89_screen *home, *search;
    fw89_launchable_list *list;
    struct fw89_launchable favorites[FAVORITES];
    fw89_element cards[FAVORITES], label;
    unsigned selected;
    char digits[16];
    /* The list copies row text and artwork keys before the next fill callback. */
    struct fw89_launchable item;
    struct fw89_launchable_info info;
} state;

static const char *text(fw89_screen *screen, const char *key) {
    return fw89_app_translate(fw89_screen_app(screen), key);
}

/* Per slot, store a version byte, 261 ID bytes and 97 label bytes, both NUL-terminated. */
enum { ID_SIZE = 261, NAME_SIZE = 97, RECORD_SIZE = 1 + ID_SIZE + NAME_SIZE };
_Static_assert(FW89_LAUNCHABLE_ID_SIZE == ID_SIZE, "Migrate IDs first");
_Static_assert(FW89_LAUNCHABLE_NAME_SIZE == NAME_SIZE, "Migrate labels first");

static int favorite_path(unsigned index, char *path, size_t size) {
    static const char *const names[FAVORITES] = {"slot1", "slot2", "slot3", "slot4"};
    return fw89_app_get_path(names[index], path, size);
}

static int load_favorite(unsigned index) {
    char path[128], record[RECORD_SIZE];
    int result = favorite_path(index, path, sizeof(path));
    if (result < 0)
        return result;
    result = fw89_file_read_all(path, record, sizeof(record));
    if (result < 0)
        return result;
    const char *id = record + 1, *name = id + ID_SIZE;
    if (result != RECORD_SIZE || record[0] != 1 || !memchr(id, 0, ID_SIZE) ||
        !memchr(name, 0, NAME_SIZE) || !id[0])
        return -EBADMSG;
    struct fw89_launchable item = {0};
    struct fw89_launchable_info info;
    memcpy(item.id, id, ID_SIZE);
    memcpy(item.name, name, NAME_SIZE);
    result = fw89_launchable_get_info(&item, &info);
    if (result == 0)
        state.favorites[index] = item; /* missing targets keep their saved label */
    return result;
}

static bool chosen(fw89_screen *screen, const struct fw89_launchable *item, void *context) {
    struct launcher *s = context;
    char path[128], record[RECORD_SIZE] = {1};
    /* Picker results have validated, NUL-terminated fields. */
    memcpy(record + 1, item->id, strlen(item->id) + 1);
    memcpy(record + 1 + ID_SIZE, item->name, strlen(item->name) + 1);
    if (favorite_path(s->selected, path, sizeof(path)) < 0 ||
        fw89_file_replace(path, record, sizeof(record)) < 0) {
        fw89_error_show(text(screen, "Could not save favorite"));
        return false;
    }
    s->favorites[s->selected] = *item;
    return true; /* revealing home rebuilds it */
}

static void open_item(fw89_screen *screen, const struct fw89_launchable *item) {
    if (fw89_launchable_open(item) < 0)
        fw89_error_show(text(screen, "Cannot open this item"));
}

/* The SDK sorts cached names and filters by keypad digits. Keep one list at a time. */
static void refresh(fw89_app *app) {
    fw89_launchable_list_close(state.list);
    state.list = NULL;
    int result = fw89_launchable_list_open(app, APPS, state.digits, &state.list);
    if (result < 0 && result != -EAGAIN)
        fw89_error_show(fw89_app_translate(app, "Could not load apps"));
}

static void fill_row(fw89_screen *screen, unsigned index, struct fw89_row *row) {
    if (!state.list || fw89_launchable_list_get(state.list, index, &state.item) < 0 ||
        fw89_launchable_get_info(&state.item, &state.info) < 0) {
        row->label = text(screen, "Unavailable");
        row->dimmed = true;
        return;
    }
    row->label = state.info.name;
    row->label_scrolls = state.info.name_scrolls;
    row->icon = state.info.icon;
    row->app_id = state.info.app_id;
    row->dimmed = state.info.is_missing;
}

static void build_search(fw89_screen *screen) {
    unsigned count = state.list ? fw89_launchable_list_count(state.list) : 0;
    fw89_screen_set_title(screen, *state.digits ? state.digits : text(screen, "All apps"));
    if (count)
        fw89_screen_set_list(screen, count, FW89_ROW_SINGLE, fill_row, 0);
    else
        fw89_screen_set_empty_message(screen, FW89_ICON_NONE,
            text(screen, state.list ? "No matches" : "List unavailable"), NULL);
    fw89_screen_set_softkeys(screen, NULL, FW89_ICON_NONE, text(screen, "Back"));
}

static void open_row(fw89_screen *screen, unsigned index) {
    struct fw89_launchable item;
    if (state.list && fw89_launchable_list_get(state.list, index, &item) == 0)
        open_item(screen, &item);
}

static bool search_key(fw89_screen *screen, const struct fw89_key *key) {
    if (key->type != FW89_KEY_PRESS)
        return false;
    size_t length = strlen(state.digits);
    int digit = fw89_key_digit(key);
    if (digit >= 0 && length + 1 < sizeof(state.digits)) {
        state.digits[length] = (char)('0' + digit);
        state.digits[length + 1] = 0;
    } else if (key->code == FW89_KEY_CODE_STAR && length) {
        state.digits[length - 1] = 0;
    } else {
        return false;
    }
    refresh(fw89_screen_app(screen));
    fw89_screen_rebuild(screen);
    return true;
}

static void search_closed(fw89_screen *screen) {
    (void)screen;
    state.search = NULL;
    fw89_launchable_list_close(state.list);
    state.list = NULL;
    state.digits[0] = 0;
}

static const struct fw89_screen_definition search_screen = {
    .id = "search", .build = build_search, .key = search_key,
    .row_chosen = open_row, .destroy = search_closed
};

static void caption(fw89_screen *screen, fw89_element root, const char *label) {
    fw89_panel_add_text(screen, root, FW89_ELEMENT_SCROLLS,
                        FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, label);
}

static void update_label(fw89_screen *screen) {
    struct fw89_launchable_info info;
    const struct fw89_launchable *item = &state.favorites[state.selected];
    const char *label = text(screen, "Choose favorite");
    if (item->id[0] && fw89_launchable_get_info(item, &info) == 0)
        label = info.name;
    fw89_element_set_text(screen, state.label, label);
}

static void build_home(fw89_screen *screen) {
    state.label = FW89_ELEMENT_INVALID;
    for (unsigned i = 0; i < FAVORITES; ++i)
        state.cards[i] = FW89_ELEMENT_INVALID;
    char buffer[FW89_REMINDER_TEXT_SIZE + 40];
    fw89_screen_set_wallpaper_visible(screen, true);
    fw89_element root = fw89_screen_set_panel(screen, FW89_GAP_S);
    if (root == FW89_ELEMENT_INVALID)
        return;
    if (fw89_format_current_time(buffer, sizeof(buffer)) == 0) {
        fw89_screen_set_status_bar_clock_visible(screen, false);
        fw89_panel_add_text(screen, root, 0, FW89_TEXT_CLOCK, FW89_COLOR_TEXT, buffer);
    }
    fw89_element grid = fw89_panel_add_box(screen, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_S);
    for (unsigned i = 0; i < FAVORITES; ++i) {
        struct fw89_launchable_info info;
        fw89_element cell = fw89_panel_add_box(screen, grid,
            FW89_ELEMENT_CARD | FW89_ELEMENT_GROW, FW89_GAP_0);
        state.cards[i] = cell;
        fw89_element_set_selected(screen, cell, state.selected == i);
        if (state.favorites[i].id[0] &&
            fw89_launchable_get_info(&state.favorites[i], &info) == 0)
            fw89_panel_add_launchable_icon(screen, cell, 0, &info,
                FW89_ICON_SIZE_SMALL, FW89_COLOR_TEXT);
        else
            caption(screen, cell, "+");
    }
    state.label = fw89_panel_add_text(screen, root, FW89_ELEMENT_SCROLLS,
        FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, "");
    update_label(screen);
    if (fw89_display_is_square())
        return;
    if (fw89_format_current_date(buffer, sizeof(buffer)) == 0)
        caption(screen, root, buffer);
    unsigned unread = fw89_sms_unread_count();
    if (unread) {
        snprintf(buffer, sizeof(buffer), "%s %u", text(screen, "Unread"), unread);
        caption(screen, root, buffer);
    }
    struct fw89_next_alarm alarm;
    struct fw89_next_reminder reminder;
    char when[40];
    if (fw89_alarm_get_next(&alarm) == 0 &&
        fw89_format_date_time_short(alarm.unix_time, when, sizeof(when)) == 0) {
        snprintf(buffer, sizeof(buffer), "%s %s", text(screen, "Alarm"), when);
        caption(screen, root, buffer);
    }
    if (fw89_reminder_get_next(&reminder) == 0 &&
        fw89_format_date_time_short(reminder.unix_time, when, sizeof(when)) == 0) {
        snprintf(buffer, sizeof(buffer), "%s %s", when, reminder.text);
        caption(screen, root, buffer);
    }
}

static bool home_key(fw89_screen *screen, const struct fw89_key *key) {
    if (key->type != FW89_KEY_PRESS)
        return false;
    fw89_app *app = fw89_screen_app(screen);
    unsigned role = key->role;
    if (role == FW89_KEY_ROLE_LEFT || role == FW89_KEY_ROLE_RIGHT) {
        unsigned step = role == FW89_KEY_ROLE_RIGHT ? 1 : FAVORITES - 1;
        fw89_element_set_selected(screen, state.cards[state.selected], false);
        state.selected = (state.selected + step) % FAVORITES;
        fw89_element_set_selected(screen, state.cards[state.selected], true);
        update_label(screen);
    } else if (role == FW89_KEY_ROLE_DOWN ||
               (role == FW89_KEY_ROLE_CENTER && !state.favorites[state.selected].id[0])) {
        static const struct fw89_launchable_picker picker = {
            .title = "Favorite", .chosen = chosen,
            .kinds = APPS | FW89_LAUNCHABLE_KIND_SETTINGS_PAGE |
                     FW89_LAUNCHABLE_KIND_PHONE_NUMBER
        };
        if (!fw89_launchable_picker_push(app, &picker, &state))
            fw89_error_show(text(screen, "Cannot open picker"));
    } else if (role == FW89_KEY_ROLE_CENTER) {
        open_item(screen, &state.favorites[state.selected]);
    } else if (role == FW89_KEY_ROLE_UP) {
        refresh(app);
        state.search = fw89_screen_push(app, &search_screen, NULL);
        if (!state.search) {
            search_closed(NULL);
            fw89_error_show(text(screen, "Cannot open list"));
        }
    } else if (key->code == FW89_KEY_CODE_STAR) {
        fw89_main_menu_open();
    } else {
        return false; /* system idle shortcuts, including digits and Send */
    }
    return true;
}

static void home_closed(fw89_screen *screen) {
    (void)screen;
    state.home = NULL;
}

static const struct fw89_screen_definition home_screen = {
    .id = "home", .build = build_home, .key = home_key, .destroy = home_closed
};

static void update(fw89_app *app, bool catalog_changed) {
    if (state.search && catalog_changed) {
        refresh(app);
        fw89_screen_rebuild(state.search);
    }
    if (state.home)
        fw89_screen_rebuild(state.home);
}

static void changed(const struct fw89_event *event, void *context) {
    update(context, (event->type & (FW89_EVENT_LAUNCHABLES | FW89_EVENT_SYSTEM_SETTING |
                                  FW89_EVENT_CARD)) != 0);
}

static int create(fw89_app *app) {
    memset(&state, 0, sizeof(state));
    bool warning = false;
    for (unsigned i = 0; i < FAVORITES; ++i) {
        int status = load_favorite(i);
        if (status < 0 && status != -ENOENT)
            warning = true;
    }
    state.home = fw89_screen_push(app, &home_screen, NULL);
    if (!state.home)
        return -ENOMEM;
    int id = fw89_event_subscribe(app, FW89_EVENT_CLOCK | FW89_EVENT_SMS |
        FW89_EVENT_LAUNCHABLES | FW89_EVENT_SCHEDULE | FW89_EVENT_CARD |
        FW89_EVENT_SYSTEM_SETTING, changed, app);
    if (id < 0)
        return id;
    if (warning)
        fw89_error_show(fw89_app_translate(app, "Some favorites could not be read"));
    return 0;
}

static void resume(fw89_app *app) {
    update(app, true);
}

/* The shell stops subscriptions before the screen destroy hooks run. */
const struct fw89_app_definition sample_launcher = {
    .id = APP_ID, .name = FW89_APP_TITLE, .create = create, .resume = resume
};
FW89_APP(APP_ID, FW89_APP_VERSION, sample_launcher);
FW89_TITLE(FW89_APP_TITLE);
FW89_LAUNCHER;
