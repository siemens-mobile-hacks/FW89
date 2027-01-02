/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <fw89/package.h>

/* Stored values. The first five also occur in the original single-widget file. */
enum fw89_idle_widget {
	FW89_IDLE_PLAYER,
	FW89_IDLE_ALARM,
	FW89_IDLE_REMINDER,
	FW89_IDLE_PINNED,
	FW89_IDLE_MISSED,
	FW89_IDLE_CLOCK,
	FW89_IDLE_NONE,
	FW89_IDLE_COUNT
};

bool fw89_idle_contains(enum fw89_idle_widget widget);
enum fw89_idle_widget fw89_idle_get(bool top);
#ifndef __NuttX__
int fw89_idle_set(bool top, enum fw89_idle_widget widget);
#endif

/* Image apps also have statically linked builds, with no package store. */
#ifdef FW89_WIDGET_PACKAGE
#define FW89_IMAGE_WIDGET(owner, id, size, title) FW89_WIDGET(id, size, title)
#else
#define FW89_IMAGE_WIDGET(owner, id, size, title) \
	const char fw89_widget_##owner[] = FW89_WIDGET_RECORD(id, size, title)
#endif

#define FW89_IDLE_ROWS 6
#define FW89_IDLE_MAX  32
struct fw89_idle_entry {
	char key[48]; /* owner:id */
	uint8_t size; /* 1, 2; zero marks the second row of a large widget */
};
struct fw89_idle_layout {
	struct fw89_idle_entry row[FW89_IDLE_ROWS];
};
struct fw89_idle_info {
	char key[48], title[48];
	uint16_t icon;
	uint8_t sizes;
};
unsigned fw89_idle_capacity(void);
void fw89_idle_read(struct fw89_idle_layout *out);
int fw89_idle_save(const struct fw89_idle_layout *layout);
const struct fw89_idle_info *fw89_idle_info(unsigned index);
const struct fw89_idle_info *fw89_idle_find(const char *key);
const char *fw89_idle_title(const struct fw89_idle_info *info);
