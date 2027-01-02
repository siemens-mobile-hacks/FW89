/* SPDX-License-Identifier: MIT */
/*
 * Between sdk/src and the UI that hosts it (ui/sdk, ui/port); not for apps. The UI opens the bus
 * endpoint every SDK request goes through (BUS_EP_UI) and hands it over at start.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct bus;
typedef struct fw89_screen fw89_screen;
typedef int fw89_element;

/*
 * The UI's direct path (ui/widgets/panel.c) for the part x, y, w, h of an image element, from
 * RGB565 pixels or words 0x00YYUUVV that the DIF converts. Sends them and returns 0 when
 * nothing is drawn over that part, else -EPERM without sending. With px NULL only the check.
 * -ENOTSUP outside the phones. UI thread.
 */
enum sdk_video_path { SDK_VIDEO_DEFAULT, SDK_VIDEO_YUV, SDK_VIDEO_RGB };
int sdk_ui_direct_video(fw89_screen *s, fw89_element el, int x, int y, int w, int h, const void *px,
        bool vuy, enum sdk_video_path path);

/*
 * A frame (D88): pixels another thread writes, shown where they are by an image element of a
 * panel, without a copy. The pixels are XRGB8888 words (0xAARRGGBB, the alpha byte not used).
 * hold() keeps them still until release() (the writer waits), around every read of the UI
 * thread: an LVGL refresh that draws them, a send to the panel. close() is called once when
 * the element goes (its view, opened by whoever got px, ends).
 */
struct sdk_frame_src {
	void (*hold)(void);
	void (*release)(void);
	void (*close)(void);
};
/* The element (ui/widgets/panel.c), w x h pixels at px, w a row; -1 (src closed) if parent isn't
   a box. */
fw89_element sdk_ui_frame(fw89_screen *s, fw89_element parent, unsigned flags, const uint32_t *px, int w,
        int h, const struct sdk_frame_src *src);
/* The part x, y, w, h of it changed: its rows go straight to the panel, converted by the DIF,
   when nothing covers them (1), else LVGL draws that part at its next refresh, under what covers
   it (0); -EINVAL. UI thread. */
int sdk_ui_frame_refresh(fw89_screen *s, fw89_element el, int x, int y, int w, int h);

/* An event of javad's has come off the bus, before the apps hear of it. UI thread. */
void sdk_java_event(uint16_t type);
/* Whether the user sees the Java app: the MIDlet's canvas hears of it. UI thread. */
void sdk_java_front(bool front);

struct fw89_birthday;
/* Calls each for every contact with a birthday that is to be reminded of; the year is always 0. 0,
   or the error of the store. UI thread. */
int sdk_birthdays(void (*each)(uint32_t id, const struct fw89_birthday *b, void *ctx), void *ctx);

/* Closes the running UI app whose code is module NAME (from a file or the apps area), its screens
   and all, as the switcher's close does; its code goes at the UI's next tick. UI thread. */
void sdk_ui_close_module(const char *name);

/* Whether the editors start with Russian letters. */
bool sdk_ui_russian_input(void);

/* Message ID was queued by an app: the UI tells when it fails, however soon. UI thread. */
void sdk_ui_sms_queued(uint32_t id);

/* Takes packages in memory that nothing runs of out of it, for Java or a video, until enough()
   says so or none is left, and tells the user. Package KEEP stays; may be NULL. UI thread. */
void sdk_store_make_room(const char *keep, bool (*enough)(void *ctx), void *ctx);

/* Erase drives with a smaller apps area (D154): starts the store job that closes what is installed
   and runs, and packs everything installed below LIMIT. 0: follow it with fw89_store_job_get() and
   fw89_store_job_end(), which says -ENOSPC when it doesn't fit (nothing is lost then); 1: nothing
   to do; or a negative errno. UI thread. */
int sdk_store_evacuate(uint32_t limit);

/* S is going away: what a store job has there is dropped. An update goes on with BELOW, the screen
   of the same app under S; without one it is given up if its packages wait for the firmware. */
void sdk_store_screen_closed(fw89_screen *s, fw89_screen *below);
/* The phone goes off: a running update stops as on Cancel, without the rest of its downloads. Any
   other job ends. */
void sdk_store_going_off(void);
/* The user hid the progress on S. */
void sdk_store_progress_hidden(fw89_screen *s);
/* Whether the store has an approved update: 1, 2 if its packages were to be downloaded to a drive
   first, 0, or a negative errno when that can't be told, such as -EBUSY during a store job. UI
   thread. */
int sdk_release_approved(void);

/* At start, on the UI thread; bus may be NULL (host tests). */
void sdk_port_init(struct bus *bus);
struct bus *sdk_port_bus(void);

/* Host tests: where fw89/settings.h and fw89/fs.h keep their files (default FW89_VAR_SETTINGS and
   FW89_FOLDER_APPS). The strings must stay valid. */
void sdk_port_set_dirs(const char *settings_dir, const char *apps_dir);
/* The apps' folder on the card, which sdk_port_set_dirs turns off. */
void sdk_port_set_card_dir(const char *root, const char *apps_dir);
/* NULL without a mounted card. */
const char *sdk_port_card_apps_dir(void);
/* Asked before a folder is made there: the state above lags behind a card that is pulled, and a
   folder on an unmounted /card would be in the way of the next mount (D101). */
bool sdk_port_card_is_mounted(void);
const char *sdk_port_settings_dir(void);
const char *sdk_port_apps_dir(void);
/* The commit this image was built from, and the day in *DATE (ui/sdk/build.c). */
const char *sdk_port_build(const char **date);

/* mediad announced a new library: the index is opened again before its next use (media.c). */
void sdk_media_library_changed(void);
/* Release both reader handles before unmounting storage. UI thread only. */
void sdk_media_close_index(void);
/* Host tests: where mediad keeps library.idx and thumbs.pack (default MEDIAD_CACHE_DIR). */
void sdk_media_set_dir(const char *dir);

struct audiod_status;
struct fw89_playback;
/* audiod's state as the SDK reports it (audio.c), for the UI's playback events. */
void sdk_audio_from_status(const struct audiod_status *st, struct fw89_playback *out);
/* An error event of audiod's for the file played or the output, and the error to report while its
   status is at TRACK: 0 once a later track opened. */
void sdk_audio_error_heard(uint32_t track, int32_t error);
int32_t sdk_audio_error_at(uint32_t track);
/* What the phone's player does, for the status bar: p's state while audiod's track is the queue's
   (queue: mediad's enum fw89_playback_state) or fw89_audio_play_file()'s, else FW89_PLAYBACK_STOPPED: a MIDlet's
   sound is not the user's music. */
uint8_t sdk_audio_player_state(const struct fw89_playback *p, uint8_t queue);
/* The player of the phone that uses this one as its Bluetooth speaker: 1 it plays, 0 it doesn't, -1 the
   phone's own player is the one that keys go to. p and queue as for sdk_audio_player_state(). */
int sdk_sender_state(const struct fw89_playback *p, uint8_t queue);
/* audiod's volume level (0-20) as an SDK step. */
unsigned sdk_audio_volume_from(unsigned level);
/* And back. */
unsigned sdk_audio_volume_to(unsigned step);
/* How many of the stock's tones audiod can play (AUDIOD_STOCK_TONE). */
unsigned sdk_audio_stock_tones(void);
/* A request to powerd and its answer, in req (ui/sdk/sdk_ui.c). 0 or -errno. */
struct powerd_req;
int sdk_powerd_call(uint16_t type, struct powerd_req *req);
/* The volume audiod reported in an event, so fw89_audio_volume() needs no call. True if it was
 * another one before. */
bool sdk_audio_volume_heard(unsigned level);
/* A side key must not wait for the service to save the volume. */
unsigned sdk_audio_volume_step(int delta);
/* The calls' own level: the new one, and in *levels how many this phone has. */
unsigned sdk_audio_call_volume_step(int delta, unsigned *levels);
int sdk_audio_call_volume_reset(void);
/* Switches the call's loudspeaker and microphone, and gives them as they then are. 0, or a negative
   errno (-ENOTCONN: audiod knows of no call). */
int sdk_audio_call_set(bool *speaker, bool *muted);
/* A request to audiod: 0, a negative errno, or -ENOSYS without audiod. */
struct audiod_msg;
int sdk_audio_call(uint16_t type, const struct audiod_msg *m, size_t len, struct audiod_status *st);
/* The key tones level (FW89_SYSTEM_SETTING_KEY_TONE_VOLUME) fw89_audio_play_system_sound plays at; 0 is silent. */
void sdk_audio_set_tones(unsigned level);
/* A key click at that level, without waiting for audiod: audiod plays it on the phone's own key-click
 * generator where the stock firmware has one (doc/hw/pmic.md fact 42), else as the key beep. */
void sdk_audio_click(void);
/* The slider's tone, at the key tones' level. */
void sdk_audio_slider(bool closed);

/* A request to mediad: 0, a negative errno, or -ENOSYS without mediad. */
struct mediad_msg;
int sdk_media_call(uint16_t type, const struct mediad_msg *req, struct mediad_msg *reply);
/* What fw89_media_get_now_playing() answers, from an event or a reply with u.now (sdk_ui.c). */
void sdk_media_now_heard(const struct mediad_msg *m);
