/* SPDX-License-Identifier: MIT */
/* NuttX's FAT interface returns negative errno directly. */
#include <nuttx/config.h>
#include <errno.h>
#include <stdint.h>
#include <nuttx/fs/fat.h>

int os_card_attributes(const char *path, unsigned set, unsigned clear);
int os_card_attributes(const char *path, unsigned set, unsigned clear) {
#ifdef CONFIG_FS_FAT
	fat_attrib_t value = 0;
	int err = set || clear ? fat_setattrib(path, set, clear) : fat_getattrib(path, &value);
	return err < 0 ? err : value;
#else
	(void)path;
	(void)set;
	(void)clear;
	return -ENOTSUP;
#endif
}
