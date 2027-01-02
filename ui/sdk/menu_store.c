/* SPDX-License-Identifier: MIT */
/*
 * Only the places the user changed are in the file, FW89_FOLDER_APPS/mainmenu/layout, so an update
 * that gives a place a new default reaches everyone who left it alone. Firmware that doesn't know
 * the idle screen's keys skips them.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/system/fs.h>
#include <fw89/input.h>
#include <platform/board.h>

#include "menu_store.h"
#include "target_file.h"

#ifdef FW89_SGOLD_SHELL
#define NO_FILES 1
#else
#define NO_FILES 0
#endif

static const char *const defaults[FW89_PLACES] = {
        "app:contacts", "app:developer", "app:agave",
        "app:camera", "app:messages", "app:market",
        "app:apps", "app:music", "app:gallery",
        "", "app:files", "app:settings",
        [FW89_PLACE_SOFT_LEFT] = "app:music", [FW89_PLACE_SOFT_RIGHT] = "app:files",
        [FW89_PLACE_CENTER] = FW89_TARGET_MENU, [FW89_PLACE_UP] = "",
        [FW89_PLACE_DOWN] = FW89_TARGET_ACTION "now-playing",
        [FW89_PLACE_LEFT] = FW89_TARGET_ACTION "previous",
        [FW89_PLACE_RIGHT] = FW89_TARGET_ACTION "next",
#ifdef FW89_NO_PHONE
        [FW89_PLACE_SEND] = "",
#else
        [FW89_PLACE_SEND] = FW89_TARGET_ACTION "call-list",
#endif
        [FW89_PLACE_DIGITS] = FW89_TARGET_DIAL "1", FW89_TARGET_DIAL "2", FW89_TARGET_DIAL "3",
        FW89_TARGET_DIAL "4", FW89_TARGET_DIAL "5", FW89_TARGET_DIAL "6",
        FW89_TARGET_DIAL "7", FW89_TARGET_DIAL "8", FW89_TARGET_DIAL "9",
        FW89_TARGET_DIAL "*", FW89_TARGET_DIAL "0", FW89_TARGET_DIAL "#",
};

/* A phone whose END opens the switcher has the Phone menu there: END doesn't lead to it. */
static const char *default_of(unsigned place) {
	bool unset;
	if (place == FW89_PLACE_SOFT_RIGHT && !platform_board_key(FW89_KEY_ROLE_APP_SWITCHER, &unset))
		return "app:phonemenu";
	return defaults[place];
}

/* id NULL: the default. */
struct place {
	char *id, *name;
};
static struct place places[FW89_PLACES];
static bool loaded;
static int unread; /* a file that is there but couldn't be read is not written over */

static void clear(struct place *p) {
	for (unsigned i = 0; i < FW89_PLACES; i++) {
		free(p[i].id);
		free(p[i].name);
		p[i] = (struct place){0};
	}
}

static bool put(struct place *p, const char *id, const char *name) {
	char *i = strdup(id), *n = strdup(name);
	if (!i || !n) {
		free(i);
		free(n);
		return false;
	}
	free(p->id);
	free(p->name);
	*p = (struct place){i, n};
	return true;
}

static void loaded_one(const struct target_record *r, void *ctx) {
	if (r->place < FW89_PLACES && r->place != FW89_MENU_OTHER &&
	        !put(&places[r->place], r->target.id, r->target.name))
		*(int *)ctx = -ENOMEM;
}

static int file(char path[128]) {
	return fw89_app_get_file_path("mainmenu", "layout", path, 128);
}

static void load(void) {
	char path[128];
	if (loaded || NO_FILES)
		return;
	loaded = true;
	unread = 0;
	int no_memory = 0, err = fw89_app_path_to_read_of("mainmenu", "layout", path, sizeof(path));
	if (!err)
		err = target_file_read(path, loaded_one, &no_memory);
	if (!err)
		err = no_memory;
	if (err && err != -ENOENT)
		printf("ui: the main menu's layout can't be read: %d\n", err);
	if (err && err != -ENOENT && err != -EBADMSG)
		unread = err;
}

void menu_store_forget(void) {
	clear(places);
	loaded = false;
}

void menu_store_get(unsigned place, const char **id, const char **name, bool *own) {
	load();
	*own = place < FW89_PLACES && places[place].id;
	*id = *own ? places[place].id : place < FW89_PLACES ? default_of(place) : "";
	*name = *own ? places[place].name : "";
}

static int save(const struct place *p) {
	char path[128];
	struct target_writer w = {0};
	int err = file(path);
	if (err)
		return err;
	for (unsigned i = 0; i < FW89_PLACES; i++)
		if (p[i].id)
			target_file_add(&w, (uint8_t)i, p[i].id, p[i].name);
	return target_file_commit(&w, path);
}

int menu_store_set(const struct menu_change *c, unsigned n) {
	struct place next[FW89_PLACES] = {0};
	if (NO_FILES)
		return -ENOSYS;
	load();
	if (unread)
		return unread;
	for (unsigned i = 0; i < n; i++)
		if (c[i].place >= FW89_PLACES || c[i].place == FW89_MENU_OTHER ||
		        fw89_target_is(c[i].id, FW89_TARGET_NUMBER) ||
		        (c[i].place < FW89_MENU_PLACES && fw89_target_is(c[i].id, FW89_TARGET_ACTION)))
			return -EINVAL;
	int err = 0;
	for (unsigned i = 0; i < FW89_PLACES; i++)
		if (places[i].id && !put(&next[i], places[i].id, places[i].name))
			err = -ENOMEM;
	for (unsigned i = 0; i < n; i++) {
		struct place *p = &next[c[i].place];
		if (!strcmp(c[i].id, default_of(c[i].place))) {
			free(p->id);
			free(p->name);
			*p = (struct place){0};
		} else if (!put(p, c[i].id, c[i].name)) {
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
	clear(places);
	memcpy(places, next, sizeof(places));
	return 0;
}

int menu_store_reset(unsigned first, unsigned n) {
	struct menu_change c[FW89_PLACES];
	char path[128];
	unsigned changes = 0;
	bool any = false, others = false;
	if (NO_FILES)
		return 0;
	load();
	for (unsigned i = 0; i < FW89_PLACES; i++) {
		bool in = i >= first && i < first + n;
		if (!places[i].id)
			continue;
		any |= in;
		others |= !in;
		if (in)
			c[changes++] = (struct menu_change){i, default_of(i), ""};
	}
	if (!any && !unread)
		return 0;
	if (others)
		return menu_store_set(c, changes);
	int err = file(path);
	if (!err && unlink(path) && errno != ENOENT)
		err = -errno;
	if (err && err != -EROFS)
		return err;
	clear(places);
	unread = 0;
	return 0;
}
