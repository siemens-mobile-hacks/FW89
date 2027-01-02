/* SPDX-License-Identifier: MIT */
/* Settings only. All operations run on the UI thread. Slot zero means the built-in face. */
#pragma once
#include <stdint.h>

enum {
	FW89_FONT_SLOTS = 8,
	FW89_FONT_NAME = 64
};
enum fw89_font_role {
	FW89_FONT_NORMAL,
	FW89_FONT_BOLD,
	FW89_FONT_CLOCK,
	FW89_FONT_ROLES
};
struct fw89_font_job;
/* -ENODATA: the font has none of the letters that FW89 converts. */
int fw89_font_open(const char *path, struct fw89_font_job **out);
int fw89_font_step(struct fw89_font_job *job); /* 0..1000 or negative errno */
void fw89_font_close(struct fw89_font_job *job);
void fw89_font_preview(struct fw89_font_job *job, uint16_t *pixels, int width, int height,
        uint16_t fg, uint16_t bg);
int fw89_font_install(struct fw89_font_job *job);
int fw89_font_name(unsigned slot, char name[FW89_FONT_NAME]);
unsigned fw89_font_selected(enum fw89_font_role role);
int fw89_font_select(enum fw89_font_role role, unsigned slot);
int fw89_font_remove(unsigned slot);
int fw89_font_reset(void);
