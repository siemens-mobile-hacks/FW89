/* SPDX-License-Identifier: MIT */
/* More of the SDK for the apps that show a file of a folder (Video, Pictures). */
#pragma once

#include "sdk_stand_in.h"

#include <time.h>

void fw89_app_set_label(fw89_app *a, const char *label) {
	(void)a;
	(void)label;
}

int fw89_collate(const char *a, const char *b) {
	return strcmp(a, b);
}

const char *fw89_path_name(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

size_t fw89_path_parent_len(const char *path) {
	const char *slash = strrchr(path, '/');
	return !slash ? 0 : slash == path ? 1 : (size_t)(slash - path);
}

uint32_t fw89_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

int fw89_ui_size(int size) {
	return size == FW89_SIZE_SCREEN_W ? 240 : size == FW89_SIZE_SCREEN_H ? 320 : 24;
}

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}

void fw89_screen_style(fw89_screen *s, unsigned flags) {
	(void)s;
	(void)flags;
}

fw89_el fw89_panel(fw89_screen *s, int gap) {
	(void)s;
	(void)gap;
	return 0;
}

fw89_el fw89_el_image(fw89_screen *s, fw89_el parent, unsigned flags, const uint16_t *px, int w,
        int h, int stride) {
	(void)s;
	(void)parent;
	(void)flags;
	(void)px;
	(void)w;
	(void)h;
	(void)stride;
	return 1;
}

void fw89_el_refresh(fw89_screen *s, fw89_el el) {
	(void)s;
	(void)el;
}
