/* SPDX-License-Identifier: MIT */
/*
 * The graphics path's cost by stage (application builds on the phones; doc/display-path.md):
 * each stage adds its STM time and pixels to a counter, and "fw89 gfx-stats" prints the counters
 * since the last reset, one line per stage that ran:
 *
 *   gfx-stats: window 2000 ms frames 12 (6.0/s)
 *   gfx-stats: render n 12 total 182000 avg 15166 max 21000 us px 0 load 91 permille
 *
 * The same module holds the switches of the drawing paths ("fw89 gfx-proto NAME on|off"); only
 * "yuv" is on by default, in the EL71's and E71's image. Timing macros compile away on the host and
 * in release images; the display's own counters (GFX_DIF) are kept in every phone image.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum gfx_stage {
	GFX_REFRESH,    /* an LVGL refresh that sent areas: its start to its last area's hand-over */
	GFX_RENDER,     /* LVGL's drawing in it: the refresh without the waits for the DMA */
	GFX_FLUSH_WAIT, /* the UI thread waiting for an area's DMA (LVGL's flush_wait) */
	GFX_DIF,        /* an area to the panel: window set-up and DMA, start to completion */
	GFX_IMG_COPY,   /* LVGL copying an opaque RGB565 image into its draw buffer (CPU) */
	GFX_IMG_DMA,    /* the same by hal/dma (prototype "dma2d"), wait included */
	GFX_FILL_DMA,   /* an opaque fill by hal/dma (prototype "dma2d"), wait included */
	GFX_JAVA_WRITE, /* a MIDlet's flush: its ARGB8888 rows copied into javad's frame (D88) */
	GFX_JAVA_WAIT,  /* that flush waiting while the UI holds the frame (a refresh, a send) */
	GFX_VIDEO_CONV, /* a video frame: YUV to RGB565 with scaling, into the engine's buffer */
	GFX_VIDEO_COPY, /* the engine's frame into the app's picture */
	GFX_DIRECT,     /* an image straight to the panel (prototype "direct"), wait included */
	GFX_JAVA_DIRECT, /* the MIDlet's frame straight to the panel as ARGB8888, converted by the
	                    DIF's bit map (D88): LVGL's last flush and the DMA waited for */
	GFX_IMG_ARGB,   /* LVGL converting an XRGB8888 image (the MIDlet's frame) into its buffer */
	GFX_STAGES
};

enum gfx_proto {
	GFX_P_DMA2D,  /* LVGL's opaque RGB565 image copies and fills above a size by hal/dma */
	GFX_P_DIRECT, /* an unobscured image goes to the panel without LVGL */
	GFX_P_AREA,   /* limit RGB565 image refreshes to the changed area */
	GFX_P_YUV,    /* video frames as VUY words, straight to the panel, converted by the DIF */
	GFX_P_JAVALVGL, /* the MIDlet's frame always drawn by LVGL, never straight (to compare) */
	GFX_PROTOS
};

uint32_t gfx_now(void);
void gfx_stat_add(enum gfx_stage stage, uint32_t us, uint32_t pixels);
void gfx_stats_reset(void);
void gfx_stats_print(void);
bool gfx_proto_on(enum gfx_proto p);
/* By name ("dma2d", "direct", "area", "yuv", "javalvgl"); -1 for an unknown name. */
int gfx_proto_set(const char *name, bool on);
void gfx_proto_print(void);

#if defined(__NuttX__) && defined(FW89_DIAGNOSTICS)
#define GFX_NOW()                   gfx_now()
#define GFX_ADD(stage, t0, pixels)  gfx_stat_add(stage, gfx_now() - (t0), pixels)
#define GFX_ADD_US(stage, us, px)   gfx_stat_add(stage, us, px)
#define GFX_PROTO(p)                gfx_proto_on(p)
#else
#define GFX_NOW()                   0u
#define GFX_ADD(stage, t0, pixels)  ((void)(stage), (void)(t0), (void)(pixels))
#define GFX_ADD_US(stage, us, px)   ((void)(stage), (void)(us), (void)(px))
#define GFX_PROTO(p)                ((void)(p), false)
#endif
