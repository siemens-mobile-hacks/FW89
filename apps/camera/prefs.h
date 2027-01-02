/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/fw89.h>
#include <fw89/system/camera.h>

#define CAMERA_LOCATION_SIZE 256

/* The Camera's settings (namespace "camera"). */
struct camera_prefs {
	unsigned size;         /* fw89_camera_size index */
	unsigned quality;      /* JPEG quality, 1..100 */
	unsigned format;       /* enum fw89_camera_format */
	unsigned video_size;   /* fw89_camera_video_size index */
	unsigned video_format; /* 0 MPEG-4 in MP4, 1 Motion JPEG in AVI (FW89_RECORD_AVI) */
	unsigned video_preview; /* while recording, every how many pictures one is shown */
	bool video;            /* the viewfinder records video */
	int exposure;          /* fw89_camera_exposure's level */
	enum fw89_camera_flash flash;
	/* Where photos and videos go, "" for the default (Pictures and Videos on the card while it
	   is in, else on the phone). */
	char location[CAMERA_LOCATION_SIZE];
};

fw89_settings *camera_prefs_open(void);
void camera_prefs_get(fw89_settings *st, struct camera_prefs *p);
void camera_prefs_set_video(fw89_settings *st, bool video);
void camera_prefs_set_exposure(fw89_settings *st, int level);
void camera_prefs_set_flash(fw89_settings *st, enum fw89_camera_flash flash);
/* The settings of photos, or of videos, with Help below them. flash: the phone has one.
   pressed(ctx) at every key there, closed(ctx) when the screen goes away. */
void camera_prefs_push(fw89_app *app, fw89_settings *st, bool video, bool flash,
        void (*pressed)(void *ctx), void (*closed)(void *ctx), void *ctx);
/* The key callback of the settings' screens: passes every key on. */
bool camera_prefs_key(fw89_screen *s, const struct fw89_key *k);
