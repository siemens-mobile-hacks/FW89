/* SPDX-License-Identifier: MIT */
/* The settings walk has no persistent /data, audiod, mediad or powerd.
 * Keep the UI side effects of the real setters and model those services in memory. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/fs.h>
#include <fw89/settings.h>
#include <settings/settings.h>

#include "ui/core.h"

int __real_fw89_system_setting_set(enum fw89_system_setting id, int32_t value);
int __real_fw89_system_setting_get(enum fw89_system_setting id, int32_t *value);
int __wrap_ui_theme_store(const char *variant);
int __wrap_ui_icons_store(int group, const char *id);
int __wrap_ui_icons_store(int group, const char *id) {
	(void)group;
	(void)id;
	return 0;
}

/* The phone's own settings (sdk_ui.c) have no file here: what is set counts as stored, unless the
   disk is full. */
static const struct settings *phone;
struct settings *__real_settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus);
struct settings *__wrap_settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus);
int __real_settings_set_int(struct settings *s, uint16_t key, int32_t value);
int __wrap_settings_set_int(struct settings *s, uint16_t key, int32_t value);
int __real_settings_set_bool(struct settings *s, uint16_t key, bool value);
int __wrap_settings_set_bool(struct settings *s, uint16_t key, bool value);

struct settings *__wrap_settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus) {
	struct settings *s = __real_settings_open(ns, dir, bus);
	if (ns->id == SETTINGS_NS_SYSTEM)
		phone = s;
	return s;
}

static int stored(const struct settings *s, int ret) {
	return getenv("FW89_TEST_SETTINGS_FULL") ? -ENOSPC : s == phone ? 0 : ret;
}

int __wrap_settings_set_int(struct settings *s, uint16_t key, int32_t value) {
	return stored(s, __real_settings_set_int(s, key, value));
}

int __wrap_settings_set_bool(struct settings *s, uint16_t key, bool value) {
	return stored(s, __real_settings_set_bool(s, key, value));
}

bool __wrap_fw89_system_speed_held(void);
bool __wrap_fw89_system_speed_held(void) {
	return getenv("FW89_TEST_SETTINGS_FULL");
}

static bool written[FW89_SYSTEM_SETTING_SWITCHER_LIST + 1];
static int32_t values[FW89_SYSTEM_SETTING_SWITCHER_LIST + 1];

int __wrap_fw89_system_setting_set(enum fw89_system_setting id, int32_t value) {
	if (id <= 0 || id > FW89_SYSTEM_SETTING_SWITCHER_LIST)
		return -EINVAL;
	if (getenv("FW89_TEST_SETTINGS_FULL")) {
		int ret = __real_fw89_system_setting_set(id, value);
		return ret >= 0 || ret == -ENOSYS ? -ENOSPC : ret; /* audiod and powerd are full too */
	}
	if (id == FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES || id == FW89_SYSTEM_SETTING_TIME_REGION) {
		bool region = id == FW89_SYSTEM_SETTING_TIME_REGION;
		ui_status.zone =
		        (struct ui_zone){.min = (int16_t)(region ? ui_zone_offset(ui_utc_min()) : value),
		                .region = (uint8_t)(region ? value : 0)};
		ui_zone_tick();
		ui_setting_event(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES);
		ui_setting_event(FW89_SYSTEM_SETTING_TIME_REGION);
		return 0;
	}
	int ret = __real_fw89_system_setting_set(id, value);
	if (ret == -ERANGE || ret == -EINVAL)
		return ret;
	values[id] = value;
	written[id] = true;
	return 0;
}

int __wrap_fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	if (id == FW89_SYSTEM_SETTING_CPU_MAX_MHZ && __wrap_fw89_system_speed_held()) {
		*value = 104;
		return 0;
	}
	if (id <= 0 || id > FW89_SYSTEM_SETTING_SWITCHER_LIST || !written[id])
		return __real_fw89_system_setting_get(id, value);
	*value = values[id];
	return 0;
}

int __wrap_ui_theme_store(const char *variant) {
	(void)variant;
	return getenv("FW89_TEST_SETTINGS_FULL") ? -ENOSPC : 0;
}

int __real_fw89_wallpaper_set(const char *path);
int __wrap_fw89_wallpaper_set(const char *path) {
	return getenv("FW89_TEST_SETTINGS_FULL") ? -EROFS : __real_fw89_wallpaper_set(path);
}

int __real_fw89_system_setting_reset_all(void);

int __wrap_fw89_system_setting_reset_all(void) {
	memset(written, 0, sizeof(written));
	return __real_fw89_system_setting_reset_all();
}

/* test/ui/live-rows.walk has a memory card. */
bool __real_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);
bool __wrap_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);

bool __wrap_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	if (!getenv("FW89_TEST_CARD") || strcmp(dir, FW89_FOLDER_CARD))
		return __real_fw89_fs_space(dir, avail, total, unit);
	*avail = 1536ull << 20;
	*total = 2048ull << 20;
	if (unit)
		*unit = 4096;
	return true;
}
