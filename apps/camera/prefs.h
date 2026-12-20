/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/fw89.h>

/* The Camera's settings (namespace "camera"). */
struct camera_prefs {
	unsigned size;    /* fw89_camera_size index */
	unsigned quality; /* JPEG quality, 1..100 */
	unsigned format;  /* enum fw89_camera_format */
	unsigned video_size; /* fw89_camera_video_size index */
	bool video;          /* the viewfinder records video */
};

fw89_settings *camera_prefs_open(void);
void camera_prefs_get(fw89_settings *st, struct camera_prefs *p);
void camera_prefs_set_video(fw89_settings *st, bool video);
/* The Settings screen: resolution, quality, file format and video size. */
void camera_prefs_push(fw89_app *app, fw89_settings *st);
