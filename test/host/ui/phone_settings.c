/* SPDX-License-Identifier: MIT */
/* The settings walk has no persistent /data, audiod, mediad or powerd.
 * Keep the UI side effects of the real setters and model those services in memory. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/fs.h>
#include <fw89/settings.h>

int __real_fw89_sys_set(int id, int32_t value);
int __real_fw89_sys_get(int id, int32_t *value);
int __wrap_ui_theme_store(const char *variant);
int __wrap_ui_icons_store(int group, const char *id);
int __wrap_ui_icons_store(int group, const char *id) {
	(void)group;
	(void)id;
	return 0;
}

static bool written[FW89_SYS_SLIDER_SOUNDS + 1];
static int32_t values[FW89_SYS_SLIDER_SOUNDS + 1];

int __wrap_fw89_sys_set(int id, int32_t value) {
	if (id <= 0 || id > FW89_SYS_SLIDER_SOUNDS)
		return -EINVAL;
	if (getenv("FW89_TEST_SETTINGS_FULL"))
		return -ENOSPC;
	int ret = __real_fw89_sys_set(id, value);
	if (ret == -ERANGE || ret == -EINVAL)
		return ret;
	values[id] = value;
	written[id] = true;
	return 0;
}

int __wrap_fw89_sys_get(int id, int32_t *value) {
	if (id <= 0 || id > FW89_SYS_SLIDER_SOUNDS || !written[id])
		return __real_fw89_sys_get(id, value);
	*value = values[id];
	return 0;
}

int __wrap_ui_theme_store(const char *variant) {
	(void)variant;
	return getenv("FW89_TEST_SETTINGS_FULL") ? -ENOSPC : 0;
}

int __real_fw89_sys_reset(void);

int __wrap_fw89_sys_reset(void) {
	memset(written, 0, sizeof(written));
	return __real_fw89_sys_reset();
}

/* test/ui/live-rows.walk has a memory card. */
bool __real_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);
bool __wrap_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit);

bool __wrap_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	if (!getenv("FW89_TEST_CARD") || strcmp(dir, FW89_DIR_CARD))
		return __real_fw89_fs_space(dir, avail, total, unit);
	*avail = 1536ull << 20;
	*total = 2048ull << 20;
	if (unit)
		*unit = 4096;
	return true;
}
