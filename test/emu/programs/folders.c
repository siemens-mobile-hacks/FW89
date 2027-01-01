/* SPDX-License-Identifier: MIT */
/* An app that writes into its own folder from the UI thread and from a thread of its own, and
   prints each path (fw89_app_get_path), with a large file's (fw89_app_get_large_path) and what
   the file "moved" has. With LIBRARY, its library too. */
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/package.h>

#ifdef LIBRARY
#define NAME "folders2"
int folderlib_path(const char *name, char *buf, size_t len);
FW89_REQUIRES("folderlib", "1.0");
#else
#define NAME "folders"
#endif

static void keep(const char *who, const char *name, bool large) {
	char path[128], back[8] = "";
	int err = large ? fw89_app_get_large_path(name, path, sizeof(path))
	                : fw89_app_get_path(name, path, sizeof(path));
	if (!err)
		err = fw89_file_replace(path, "kept", 4);
	if (!err)
		err = fw89_file_read_all(path, back, sizeof(back));
	printf("folders: %s %s %s %d\n", who, path, back, err);
}

static void *thread(void *arg) {
	(void)arg;
	keep("thread", "a/b/thread", false);
	return NULL;
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, "Folders");
}

static const struct fw89_screen_definition main_def = {.id = "main", .build = build};

static int create(fw89_app *app) {
	pthread_t t;
	pthread_attr_t attr;
	char moved[128], text[8] = "";
	int found = fw89_app_get_path("moved", moved, sizeof(moved));
	if (!found)
		found = fw89_file_read_all(moved, text, sizeof(text));
	printf("folders: moved %s %s %d\n", moved, text, found);
	keep("ui", "state", false);
	keep("large", "cache/picture", true);
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16384); /* writing a file takes more than the default 4 KiB */
	if (!pthread_create(&t, &attr, thread, NULL))
		pthread_join(t, NULL);
	pthread_attr_destroy(&attr);
#ifdef LIBRARY
	char path[128];
	int err = folderlib_path("lib/", path, sizeof(path));
	printf("folders: library %s %d\n", path, err);
#endif
	return fw89_screen_push(app, &main_def, NULL) ? 0 : -1;
}

const struct fw89_app_definition folders_app = {
        .id = NAME, .name = "Folders", .icon = FW89_ICON_FOLDER_SIMPLE, .create = create};
FW89_APP(NAME, "1.0", folders_app);
