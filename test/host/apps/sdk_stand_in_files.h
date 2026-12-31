/* SPDX-License-Identifier: MIT */
/* More of the SDK for the apps that show a file of a folder (Video, Pictures). */
#pragma once

#include <fw89/system/app.h>
#include "sdk_stand_in.h"

#include <time.h>

void fw89_app_set_switcher_name(fw89_app *a, const char *label) {
	(void)a;
	(void)label;
}

int fw89_name_compare(const char *a, const char *b) {
	return strcmp(a, b);
}

const char *fw89_path_file_name(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

size_t fw89_path_parent_length(const char *path) {
	const char *slash = strrchr(path, '/');
	return !slash ? 0 : slash == path ? 1 : (size_t)(slash - path);
}

uint32_t fw89_uptime_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static int stand_in_w = 240, stand_in_h = 320;

int fw89_theme_size(enum fw89_size size) {
	return size == FW89_SIZE_SCREEN_W ? stand_in_w : size == FW89_SIZE_SCREEN_H ? stand_in_h : 24;
}

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}

fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s;
	(void)gap;
	return 0;
}

fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element parent, uint32_t flags, const uint16_t *px, int w,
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

void fw89_element_redraw_image(fw89_screen *s, fw89_element el) {
	(void)s;
	(void)el;
}
