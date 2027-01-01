/* SPDX-License-Identifier: MIT */
/*
 * sdk/src's state: the UI's bus endpoint and the directories of fw89/settings.h and fw89/fs.h.
 */
#include <stddef.h>

#include <platform/paths.h>
#include <fw89/runtime.h>
#ifdef __NuttX__
#include <platform/cache.h>
#endif

#include <sys/statfs.h>

#include <fw89/fs.h>
#include <fw89/version.h>

#include "sdk_port.h"

static struct bus *ui_bus;
static const char *settings_dir = FW89_VAR_SETTINGS;
static const char *apps_dir = FW89_FOLDER_APPS;
static const char *card_root = FW89_FOLDER_CARD;
static const char *card_apps_dir = FW89_CARD_APPS;

void sdk_port_init(struct bus *bus) {
	ui_bus = bus;
}

struct bus *sdk_port_bus(void) {
	return ui_bus;
}

void sdk_port_set_dirs(const char *settings, const char *apps) {
	settings_dir = settings;
	apps_dir = apps;
	card_apps_dir = NULL;
}

void sdk_port_set_card_dir(const char *root, const char *apps) {
	card_root = root;
	card_apps_dir = apps;
}

const char *sdk_port_card_apps_dir(void) {
	return fw89_card_get_state() == FW89_CARD_MOUNTED ? card_apps_dir : NULL;
}

bool sdk_port_card_is_mounted(void) {
	struct statfs st;
	return !statfs(card_root, &st) && st.f_blocks;
}

const char *sdk_port_settings_dir(void) {
	return settings_dir;
}

const char *sdk_port_apps_dir(void) {
	return apps_dir;
}

uint32_t fw89_sdk_version(void) {
	return FW89_SDK_VERSION;
}

void fw89_instruction_cache_sync(const void *address, size_t bytes) {
	if (!bytes)
		return;
#ifdef __NuttX__
	cache_code_sync(address, bytes);
#else
	__builtin___clear_cache((char *)address, (char *)address + bytes);
#endif
}
