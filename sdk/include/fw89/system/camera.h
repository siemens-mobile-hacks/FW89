/* SPDX-License-Identifier: MIT */
/* FW89's own Camera package only (D131). One worker drives the session; fw89_camera_abort may
 * come from any thread. Always close after open succeeds. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The viewfinder is at most this wide. */
#define FW89_CAMERA_VIEW_MAX 320

enum fw89_camera_format {
	FW89_CAMERA_JPEG,
	FW89_CAMERA_BMP, /* bottom-up 24-bit, for debugging */
};

enum fw89_camera_flash {
	FW89_CAMERA_FLASH_OFF,
	FW89_CAMERA_FLASH_ON,
	FW89_CAMERA_FLASH_AUTO, /* only when the last viewfinder frame was dark */
};

int fw89_camera_open(void);
int fw89_camera_close(void);
/* The still sizes in order, largest first; -EINVAL past the last. */
int fw89_camera_size(unsigned index, unsigned *width, unsigned *height);
/* What the next viewfinder frame shows: exactly what a still of that size, or a recording of that
   fw89_camera_video_size, takes at the zoom step. Its shape is the picture's. During a recording a
   new zoom step counts from one of the next pictures on; the size must stay. */
int fw89_camera_aim(bool video, unsigned size, unsigned zoom);
/* The zoom steps in order, from 0: how many tenths of the whole picture's (10: all of it);
   -EINVAL past the last. */
int fw89_camera_zoom(unsigned step);
/* The next viewfinder frame, width x height of RGB565, top row first. */
int fw89_camera_view(uint16_t *rgb, unsigned width, unsigned height);
/* How bright the pictures are, -FW89_CAMERA_EXPOSURE_MAX..FW89_CAMERA_EXPOSURE_MAX, 0 at first;
   the exposure follows within a few frames. -ENOTSUP if the sensor has no such setting. */
#define FW89_CAMERA_EXPOSURE_MAX 3
int fw89_camera_exposure(int level);
/* Whether the phone has a light for the flash modes; without one they do nothing. */
bool fw89_camera_has_flash(void);
/* One still of size index at the zoom step into fd (left open). quality 1..100 for JPEG. -ENOTSUP
   for a format this phone's camera can't make, with fd -1 too, which otherwise is -EBADF. */
int fw89_camera_shoot(unsigned index, unsigned zoom, enum fw89_camera_flash flash,
        enum fw89_camera_format format, unsigned quality, int fd);
/* Ends the frame or still in progress with -ECANCELED, and later ones until the close. */
void fw89_camera_abort(void);
/* A raw frame of size index's CIF mode with the register state (siecamera SCAMRAW1); index 4:
   the stock's recording row, 176x144 in the CIF's format 4 (layout unknown). */
int fw89_camera_dump(unsigned index, int fd);

/*
 * Video recording (D140): MPEG-4 Part 2 pictures of what fw89_camera_aim shows and, when the
 * microphone is free, AAC-LC sound (16 kHz mono, 64 kbit/s), in fragmented MP4 written to fd (left
 * open) as it goes: a key frame and a complete fragment every FW89_RECORD_KEY_MS, synced to the
 * card, so a recording cut short plays up to its last fragment. Each picture keeps its own
 * duration (the frame rate follows what the phone manages, up to FW89_RECORD_FPS). One
 * recording at a time, inside a camera session (FW89_RECORD_TEST needs none: a moving test
 * pattern instead of the camera, for tests).
 */
#define FW89_RECORD_FPS    15
#define FW89_RECORD_KEY_MS 2000
#define FW89_RECORD_TEST   1u /* flags: the test pattern */
/* flags: Motion JPEG pictures and IMA ADPCM sound (16 kHz mono) in AVI at a constant
   FW89_RECORD_FPS, with empty frames between the pictures, the header and index rewritten at
   every FW89_RECORD_KEY_MS (D140). fd must be seekable. */
#define FW89_RECORD_AVI    2u
/* The video sizes in order: 0 176x144 (the default), 1 320x240, on SGOLD 128x96; -EINVAL past the
   last. */
int fw89_camera_video_size(unsigned index, unsigned *width, unsigned *height);
int fw89_camera_record_start(unsigned size, int fd, unsigned flags);
/* Waits for the next picture's time, takes it, codes it with the sound since the last one and
   writes what is complete. rgb (as fw89_camera_view's, may be NULL) gets the same picture. 0, or
   the error that ends the recording (-ENOSPC: the card is full, -ECANCELED: aborted); stop then. */
int fw89_camera_record_view(uint16_t *rgb, unsigned width, unsigned height);
/* 0 while sound is recorded, -ENODEV without it (no microphone or it was busy), -EINTR once a
   call took it, -ESHUTDOWN when the phone is being switched off, another negative errno when the microphone failed. */
int fw89_camera_record_sound(void);
/* The recording's length so far and the bytes written. */
void fw89_camera_record_progress(uint32_t *ms, uint64_t *bytes, uint32_t *pictures);
/* Writes the rest and ends the recording; the file is complete when it returns 0. -ENODATA: the
   card went before any of it was safe, and nothing is left. */
int fw89_camera_record_stop(void);
