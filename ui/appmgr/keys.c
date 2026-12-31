/* SPDX-License-Identifier: MIT */
/*
 * The keys of Settings, Keys: their names and defaults on this phone, and what the user chose. Only
 * the changed ones are in the file, FW89_FOLDER_APPS/keys.layout, a record's place being the role
 * times two, plus one for a hold.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <platform/board.h>

#include "ui/core.h"
#include "ui/keys.h"
#include "../sdk/target_file.h"
#include "sdk_port.h"

#ifdef FW89_SGOLD_SHELL
#define NO_FILES 1
#else
#define NO_FILES 0
#endif

#define SMALL(name) (UI_DENSITY_COMPACT ? name "_short" : name)

static const struct fw89_key_action actions[UI_ACT_COUNT] = {
        [UI_ACT_SWITCHER] = {FW89_TARGET_ACTION "switcher", SMALL("keys.act.switcher")},
        [UI_ACT_IDLE_MENU] = {FW89_TARGET_ACTION "idle-menu", SMALL("keys.act.idle_menu")},
        [UI_ACT_IDLE] = {FW89_TARGET_ACTION "idle", "ui.idle_screen"},
        [UI_ACT_BACK] = {FW89_TARGET_ACTION "back", "ui.back"},
        [UI_ACT_STOP] = {FW89_TARGET_ACTION "stop", SMALL("keys.act.stop")},
        [UI_ACT_SCREEN_OFF] = {FW89_TARGET_ACTION "screen-off", "keys.act.screen_off"},
        [UI_ACT_BACK_OFF] = {FW89_TARGET_ACTION "back-off", SMALL("keys.act.back_off")},
        [UI_ACT_LOCK] = {FW89_TARGET_ACTION "lock", SMALL("keys.act.lock")},
        [UI_ACT_NOW_PLAYING] = {FW89_TARGET_ACTION "now-playing", "music.now_playing"},
        [UI_ACT_PLAY_PAUSE] = {FW89_TARGET_ACTION "play-pause", "keys.key.play_pause"},
        [UI_ACT_NEXT] = {FW89_TARGET_ACTION "next", "keys.act.next"},
        [UI_ACT_PREV] = {FW89_TARGET_ACTION "previous", "keys.act.previous"},
        [UI_ACT_VOLUME_UP] = {FW89_TARGET_ACTION "volume-up", "keys.key.volume_up"},
        [UI_ACT_VOLUME_DOWN] = {FW89_TARGET_ACTION "volume-down", "keys.key.volume_down"},
        [UI_ACT_CAMERA] = {FW89_TARGET_ACTION "camera", "keys.act.camera"},
        [UI_ACT_APP] = {FW89_TARGET_APP, SMALL("keys.act.app")},
        [UI_ACT_PAGE] = {FW89_TARGET_PAGE, SMALL("keys.act.page")},
        [UI_ACT_CALL] = {FW89_TARGET_NUMBER, SMALL("keys.act.call")},
        [UI_ACT_NOTHING] = {FW89_TARGET_ACTION "nothing", "keys.act.nothing"},
};

/* --- This phone's keys ------------------------------------------------------------------------ */

static bool softkey(int role) {
	return role == FW89_KEY_ROLE_SOFT_LEFT || role == FW89_KEY_ROLE_SOFT_RIGHT;
}

static const char *board_name(int role) {
	bool unset;
	return role > 0 ? platform_board_key((unsigned)role, &unset) : NULL;
}

bool ui_keys_has(int role) {
	return softkey(role) || board_name(role);
}

int fw89_keys_at(unsigned index) {
	static const uint8_t order[] = {FW89_KEY_ROLE_END, FW89_KEY_ROLE_APP_SWITCHER, FW89_KEY_ROLE_MUSIC,
	        FW89_KEY_ROLE_PLAY_PAUSE, FW89_KEY_ROLE_MUSIC, FW89_KEY_ROLE_CAMERA, FW89_KEY_ROLE_VOLUME_UP,
	        FW89_KEY_ROLE_VOLUME_DOWN, FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_ROLE_SOFT_RIGHT};
	const char *music = board_name(FW89_KEY_ROLE_MUSIC);
	/* A key named Music comes before Play/pause, one named Voice memo after it. */
	unsigned skipped = music && !strcmp(music, "music") ? 4 : 2;
	for (unsigned i = 0; i < sizeof(order); i++)
		if (i != skipped && ui_keys_has(order[i]) && index-- == 0)
			return order[i];
	return FW89_KEY_ROLE_NONE;
}

const char *fw89_keys_name(int role) {
	char key[40];
	if (softkey(role))
		return ui_tr(role == FW89_KEY_ROLE_SOFT_LEFT ? "shortcuts.left" : "shortcuts.right");
	const char *name = board_name(role);
	snprintf(key, sizeof(key), "keys.key.%s", name ? name : "end");
	return ui_tr(key);
}

bool fw89_keys_has_press(int role) {
	return !softkey(role);
}

static enum ui_act default_act(int role, bool hold) {
	bool unset;
	if (role == FW89_KEY_ROLE_END)
		/* A phone without a key for it opens the switcher with END. */
		return hold                                  ? UI_ACT_BACK
		       : board_name(FW89_KEY_ROLE_APP_SWITCHER) ? UI_ACT_IDLE_MENU
		                                            : UI_ACT_SWITCHER;
	if (role == FW89_KEY_ROLE_APP_SWITCHER)
		return hold ? UI_ACT_STOP : UI_ACT_SWITCHER;
	if (hold || softkey(role) || !platform_board_key((unsigned)role, &unset) || unset)
		return UI_ACT_NOTHING;
	switch (role) {
		case FW89_KEY_ROLE_MUSIC:
			return UI_ACT_NOW_PLAYING;
		case FW89_KEY_ROLE_PLAY_PAUSE:
			return UI_ACT_PLAY_PAUSE;
		case FW89_KEY_ROLE_CAMERA:
			return UI_ACT_CAMERA;
		case FW89_KEY_ROLE_VOLUME_UP:
			return UI_ACT_VOLUME_UP;
		case FW89_KEY_ROLE_VOLUME_DOWN:
			return UI_ACT_VOLUME_DOWN;
		default:
			return UI_ACT_NOTHING;
	}
}

/* --- What the user chose ---------------------------------------------------------------------- */

#define PLACES (FW89_KEY_ROLE_COUNT * 2)

/* id NULL: the default. */
struct choice {
	char *id, *name;
};
static struct choice choices[PLACES];
static bool loaded;
static int unread; /* a file that is there but couldn't be read is not written over */

static void clear(struct choice *c) {
	for (unsigned i = 0; i < PLACES; i++) {
		free(c[i].id);
		free(c[i].name);
		c[i] = (struct choice){0};
	}
}

static bool put(struct choice *c, const char *id, const char *name) {
	char *i = strdup(id), *n = strdup(name);
	if (!i || !n) {
		free(i);
		free(n);
		return false;
	}
	free(c->id);
	free(c->name);
	*c = (struct choice){i, n};
	return true;
}

static unsigned place(int role, bool hold) {
	return (unsigned)role * 2 + hold;
}

/* The action of a choice's id; UI_ACT_COUNT for one of a later version. */
static enum ui_act act_of(const char *id) {
	for (unsigned a = 0; a < UI_ACT_COUNT; a++) {
		size_t n = strlen(actions[a].id);
		/* Those that ask what to open are a kind of target. */
		bool kind = actions[a].id[n - 1] == ':';
		if (kind ? !strncmp(id, actions[a].id, n) && id[n] : !strcmp(id, actions[a].id))
			return (enum ui_act)a;
	}
	return UI_ACT_COUNT;
}

static void loaded_one(const struct target_record *r, void *ctx) {
	if (r->place < PLACES && !put(&choices[r->place], r->target.id, r->target.name))
		*(int *)ctx = -ENOMEM;
}

static void load(void) {
	char path[128];
	if (loaded || NO_FILES)
		return;
	loaded = true;
	unread = 0;
	/* As menu_store.c: fw89_app_get_file_path() would make the folder. */
	snprintf(path, sizeof(path), "%s/keys.layout", sdk_port_apps_dir());
	int no_memory = 0, err = target_file_read(path, loaded_one, &no_memory);
	if (!err)
		err = no_memory;
	if (err && err != -ENOENT)
		printf("ui: the keys' choices can't be read: %d\n", err);
	if (err && err != -ENOENT && err != -EBADMSG)
		unread = err;
}

void ui_keys_forget(void) {
	clear(choices);
	loaded = false;
}

enum ui_act ui_keys_act(int role, bool hold, struct fw89_target *t) {
	if (!ui_keys_has(role) || (!hold && softkey(role)))
		return UI_ACT_NOTHING;
	load();
	const struct choice *c = &choices[place(role, hold)];
	enum ui_act a = c->id ? act_of(c->id) : UI_ACT_COUNT;
	if (a == UI_ACT_COUNT)
		return default_act(role, hold);
	if (t) {
		snprintf(t->id, sizeof(t->id), "%s", c->id);
		snprintf(t->name, sizeof(t->name), "%s", c->name);
	}
	return a;
}

static int save(const struct choice *c) {
	char path[128];
	struct target_writer w = {0};
	bool any = false;
	int err = fw89_app_get_file_path("keys", "layout", path, sizeof(path));
	if (err)
		return err;
	for (unsigned i = 0; i < PLACES; i++) {
		if (!c[i].id)
			continue;
		any = true;
		target_file_add(&w, (uint8_t)i, c[i].id, c[i].name);
	}
	if (any)
		return target_file_commit(&w, path);
	return unlink(path) && errno != ENOENT ? -errno : 0;
}

int fw89_keys_set(int role, bool hold, const struct fw89_target *t) {
	struct choice next[PLACES] = {0};
	enum ui_act a = act_of(t->id);
	int err = 0;
	if (!ui_keys_has(role) || (!hold && softkey(role)) || a == UI_ACT_COUNT)
		return -EINVAL;
	if (NO_FILES)
		return -ENOSYS;
	load();
	if (unread)
		return unread;
	for (unsigned i = 0; i < PLACES; i++) {
		if (i == place(role, hold)) {
			struct fw89_target_look look = {0};
			bool asks = a == UI_ACT_APP || a == UI_ACT_PAGE;
			if (asks && !t->name[0])
				fw89_target_look(t, &look);
			if (a != default_act(role, hold) &&
			        !put(&next[i], t->id, look.name[0] ? look.name : t->name))
				err = -ENOMEM;
		} else if (choices[i].id && !put(&next[i], choices[i].id, choices[i].name)) {
			err = -ENOMEM;
		}
	}
	if (!err)
		err = save(next);
	/* As lib/settings: on a read-only /data the choice holds until the restart. */
	if (err && err != -EROFS) {
		clear(next);
		return err;
	}
	clear(choices);
	memcpy(choices, next, sizeof(choices));
	return 0;
}

int fw89_keys_reset(void) {
	static const struct choice none[PLACES];
	bool any = false;
	if (NO_FILES)
		return 0;
	load();
	for (unsigned i = 0; i < PLACES; i++)
		any |= choices[i].id != NULL;
	if (!any && !unread)
		return 0;
	int err = save(none);
	if (err && err != -EROFS)
		return err;
	clear(choices);
	unread = 0;
	return 0;
}

/* --- For Settings ----------------------------------------------------------------------------- */

static bool here(enum ui_act a) {
	return a == UI_ACT_CAMERA ? ui_image_app("camera") != NULL
	       : a == UI_ACT_CALL ? UI_HAS_GSM
	                          : true;
}

const struct fw89_key_action *fw89_keys_action_at(unsigned index) {
	static struct fw89_key_action out;
	for (unsigned a = 0; a < UI_ACT_COUNT; a++)
		if (here((enum ui_act)a) && index-- == 0) {
			out = (struct fw89_key_action){actions[a].id, ui_tr(actions[a].name)};
			return &out;
		}
	return NULL;
}

unsigned fw89_keys_action(int role, bool hold) {
	enum ui_act act = ui_keys_act(role, hold, NULL);
	unsigned index = 0;
	for (unsigned a = 0; a < act; a++)
		index += here((enum ui_act)a);
	return index;
}

bool fw89_keys_text(int role, bool hold, char *buf, size_t len) {
	static struct fw89_target t;
	struct fw89_target_look look;
	enum ui_act a = ui_keys_act(role, hold, &t);
	if (a == UI_ACT_APP || a == UI_ACT_PAGE || a == UI_ACT_CALL) {
		fw89_target_look(&t, &look);
		snprintf(buf, len, "%s", look.name);
		return !look.missing;
	}
	snprintf(buf, len, "%s", ui_tr(actions[a].name));
	return a != UI_ACT_NOTHING;
}
