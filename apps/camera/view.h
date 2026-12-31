/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/fw89.h>
#include <fw89/system/camera.h>

/* The viewfinder screen (doc/camera.md, "The screen"). */

/* Where the picture goes: as large as the body allows in its own shape. */
struct camera_layout {
	int x, y, w, h;
	int band;   /* the height of the Photo/Video line at the top */
	bool glass; /* that line lies over the picture */
	int strip;  /* the height of the values at the bottom, 0: they lie over the picture */
	int body_w, body_h;
};

/* For a picture of pic_w x pic_h pixels. */
void camera_layout(struct camera_layout *l, unsigned pic_w, unsigned pic_h);

struct camera_look {
	bool video, recording, muted;
	bool flash; /* the phone has one */
	enum fw89_camera_flash flash_mode;
	unsigned zoom; /* tenths */
	int exposure;
	uint32_t seconds;       /* recorded */
	const char *format;     /* recording: what is recorded */
	const char *message;    /* over the picture's lower edge, or NULL */
	const uint16_t *pixels; /* w x h of the layout */
};

struct camera_view {
	fw89_element image;
	fw89_element time; /* while recording */
};

void camera_view_build(fw89_screen *s, const struct camera_layout *l,
        const struct camera_look *look, struct camera_view *v);
void camera_view_time(fw89_screen *s, const struct camera_view *v, uint32_t seconds);

#define CAMERA_VALUE_SIZE 8
/* "1.3×", "+1". */
const char *camera_zoom_name(unsigned tenths, char *buf, size_t len);
const char *camera_exposure_name(int level, char *buf, size_t len);
/* What the keys do. */
void camera_help_push(fw89_app *app, bool flash);
