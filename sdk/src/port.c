/* SPDX-License-Identifier: MIT */
/*
 * sdk/src's state: the UI's bus endpoint and the directories of fw89/settings.h and fw89/fs.h.
 */
#include <stddef.h>

#include <platform/paths.h>
#include <fw89/program.h>
#ifdef __NuttX__
#include <platform/cache.h>
#endif

#include <fw89/fs.h>
#include <fw89/version.h>

#include "sdk_port.h"

static struct bus *ui_bus;
static const char *settings_dir = FW89_VAR_SETTINGS;
static const char *apps_dir = FW89_DIR_APPS;

void sdk_port_init(struct bus *bus) {
	ui_bus = bus;
}

struct bus *sdk_port_bus(void) {
	return ui_bus;
}

void sdk_port_set_dirs(const char *settings, const char *apps) {
	settings_dir = settings;
	apps_dir = apps;
}

const char *sdk_port_settings_dir(void) {
	return settings_dir;
}

const char *sdk_port_apps_dir(void) {
	return apps_dir;
}

unsigned fw89_api_version(void) {
	return FW89_API_VERSION;
}

void fw89_code_sync(const void *address, size_t bytes) {
	if (!bytes)
		return;
#ifdef __NuttX__
	cache_code_sync(address, bytes);
#else
	__builtin___clear_cache((char *)address, (char *)address + bytes);
#endif
}
