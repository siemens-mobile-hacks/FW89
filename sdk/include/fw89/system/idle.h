/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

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

const char *fw89_idle_widget_name(enum fw89_idle_widget widget);
enum fw89_idle_widget fw89_idle_get(bool top);
int fw89_idle_set(bool top, enum fw89_idle_widget widget);
