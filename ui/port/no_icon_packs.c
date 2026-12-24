/* SPDX-License-Identifier: MIT */
/* ui/theme/icon_pack.c for the SGOLD shell, which has no PNG decoder: no file is an icon pack. */
#include "ui/icon_pack.h"

#include <errno.h>

int ui_pack_open(const char *path, struct ui_pack **out) {
	(void)path;
	*out = NULL;
	return -ENOTSUP;
}

void ui_pack_close(struct ui_pack *p) {
	(void)p;
}

int ui_pack_hold(struct ui_pack *p) {
	(void)p;
	return -ENOTSUP;
}

size_t ui_pack_bytes(const struct ui_pack *p, const struct ui_pack_item *it) {
	(void)p;
	(void)it;
	return 0;
}

int ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out) {
	(void)p;
	(void)it;
	(void)out;
	return -ENOTSUP;
}

const struct ui_pack_item *ui_pack_find(const struct ui_pack *p, const char *key, unsigned max) {
	(void)p;
	(void)key;
	(void)max;
	return NULL;
}

const struct ui_pack_item *ui_pack_find_frames(
        const struct ui_pack *p, const char *key, unsigned max) {
	(void)p;
	(void)key;
	(void)max;
	return NULL;
}

bool ui_pack_builtin(const char *id) {
	(void)id;
	return false;
}
