/* SPDX-License-Identifier: MIT */
/*
 * Between sdk/src and the UI that hosts it (ui/sdk, ui/port); not for apps. The UI opens the bus
 * endpoint every SDK request goes through (BUS_EP_UI) and hands it over at start.
 */
#pragma once

struct bus;

/* At start, on the UI thread; bus may be NULL (host tests). */
void sdk_port_init(struct bus *bus);
struct bus *sdk_port_bus(void);

/* Host tests: where fw89/settings.h and fw89/fs.h keep their files (default /data/settings and
   /data/apps). The strings must stay valid. */
void sdk_port_set_dirs(const char *settings_dir, const char *apps_dir);
const char *sdk_port_settings_dir(void);
const char *sdk_port_apps_dir(void);

/* mediad announced a new library: the index is opened again before its next use (media.c). */
void sdk_media_library_changed(void);
/* Host tests: where mediad keeps library.idx and thumbs.pack (default MEDIAD_CACHE_DIR). */
void sdk_media_set_dir(const char *dir);

struct audiod_status;
struct fw89_playback;
/* audiod's state as the SDK reports it (audio.c), for the UI's playback events. */
void sdk_audio_from_status(const struct audiod_status *st, struct fw89_playback *out);
/* audiod's volume level (0-20) as an SDK step. */
unsigned sdk_audio_volume_from(unsigned level);
/* The volume audiod reported in an event, so fw89_audio_volume() needs no call. */
void sdk_audio_volume_heard(unsigned level);
