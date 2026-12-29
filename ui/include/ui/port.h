/* SPDX-License-Identifier: MIT */
/*
 * Between the UI's core (ui/appmgr/core.c) and its ports: ui/port/port_nuttx.c on the phones,
 * test/host/ui on the host. A port sets up LVGL's display, tick and buffers, then calls
 * ui_core_init() and, from its loop, lv_timer_handler(), ui_core_key() for every key,
 * ui_core_tick() and ui_core_trace().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/input.h>

void ui_core_init(void);
void ui_core_key(const struct fw89_key *k);
/* The milliseconds until it needs to run again, UI_TICK_NONE (ui/core.h) for none: the port
   waits for that, LVGL's next timer, a key, a message or a command. */
uint32_t ui_core_tick(void);
/* Another thread wants the UI thread to run its loop now (a command, a font change). */
void ui_port_wake(void);
/* Whether the UI thread has worked for more than ms without a pause. Any thread. */
bool ui_port_busy(uint32_t ms);
void ui_core_trace(void);
/* A port whose services start after the UI sets ui_power.starting before ui_core_init() and
   calls this once they have started: the boot screen can close. */
void ui_core_started(void);
/* One console command (ui/ui.h, ui_command), run on the UI thread. */
int ui_core_command(int argc, char *argv[]);
/* Applies a test configuration file, if it exists. */
void ui_core_read_cfg(const char *path);
/* After "ui-pause" the port neither draws nor takes keys until "ui-resume" (other debug commands
   use the display and the keys). */
bool ui_core_paused(void);
/* Another screen came to the front since the last call: the port draws it at once, before the
   services the key started (a track opening) take the CPU (doc/ui/README.md, "Opening a song"). */
bool ui_core_new_front(void);
/* Phones: takes the messages waiting on the UI's bus endpoint; without services only powerd's
   screen state is used, the rest is dropped. For a question that keeps the UI thread. */
void ui_port_bus_in(bool services);
/* Phones: waits for LVGL's last flush, then puts
   the contiguous RGB565 pixels of x1..x2, y1..y2 on the panel at once. 0 or a negative errno. */
int ui_port_direct(int x1, int y1, int x2, int y2, const uint16_t *px);
/* The same from words 0x00YYUUVV, converted by the DIF (prototype "yuv"). */
int ui_port_direct_vuy(int x1, int y1, int x2, int y2, const uint32_t *px);
/* The same from words 0xAARRGGBB, converted by the DIF's bit map: the MIDlet's frame (D88), in
   every phone image. */
int ui_port_direct_argb(int x1, int y1, int x2, int y2, const uint32_t *px);
bool ui_port_record(bool active, unsigned indicator, bool paused, unsigned seconds);
/* The panel's picture as last sent (RGB565, UI_SCREEN_W wide), and in *frames the number of
   whole frames flushed so far; NULL in a port that keeps no copy, while a direct YUV or ARGB
   picture is on the panel, or while LVGL has changes not drawn yet. The switcher's thumbnails
   are shrunk from it. */
const uint16_t *ui_port_frame(uint32_t *frames);
