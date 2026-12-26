/* SPDX-License-Identifier: MIT */
/*
 * mediad as a service (doc/mediad.md, "The service"): a thread that owns the core (mediad.h),
 * answers struct mediad_msg requests on BUS_EP_MEDIAD, publishes MEDIAD_EVT_LIBRARY and
 * MEDIAD_EVT_NOW on BUS_TOPIC_MEDIA, plays the queue through audiod's bus API (BUS_EP_AUDIOD)
 * and follows audiod's BUS_TOPIC_PLAYBACK events (ends, pauses, positions) and storaged's
 * BUS_TOPIC_STORAGE events (a card in or out starts a new scan).
 *
 * It scans its roots at start (incrementally: unchanged files aren't opened again), then after
 * every card change, one file per step between requests.
 *
 * The legacy encoding (enum tags_legacy, Settings' "Tags without encoding") is mediad's setting,
 * kept in the settings namespace "media": MEDIAD_REQ_LEGACY with u.item.flag 0 or 1 sets it,
 * MEDIAD_LEGACY_GET only reads it; the reply's u.item.flag is the setting. A change reads every
 * file again in a new scan; if that scan is cut short, the next start does it again.
 * It prints only scans that fail: `fw89 media status` (services/init) asks it over the bus.
 */
#ifndef FW89_MEDIAD_DAEMON_H
#define FW89_MEDIAD_DAEMON_H

#include <stdbool.h>
#include <stdint.h>

#include "mediad/mediad.h"
#include "platform/paths.h"

#ifdef __cplusplus
extern "C" {
#endif

struct mediad_daemon_config {
	const char *roots[MEDIAD_MAX_ROOTS]; /* NULL-terminated */
	const char *cache_dir;
	const char *playlist_dir;
	uint16_t thumb_sizes[MDT_SIZES]; /* the theme's cover sizes (thumb, widget, player) */
	uint32_t thumb_bg;               /* 0xRRGGBB under transparent cover pixels */
	int priority;                    /* SCHED_FIFO priority of the thread; 0 inherits */
	const char *settings_dir;        /* NULL: FW89_VAR_SETTINGS */
	bool (*card_away)(void);         /* whether a PC has the card at the start; may be NULL */
	bool (*card_in_use)(void);       /* whether a file on the card is open; may be NULL */
	bool (*ui_busy)(void);           /* a scan waits while the UI is; may be NULL */
};

/* Starts the thread; returns once it serves requests. 0 or a negative errno. */
int mediad_start(const struct mediad_daemon_config *cfg);
/* Saves the queue and ends the thread. */
void mediad_stop(void);

/* The defaults of the firmware: /card, /data/music and the phone's own sound folder (/data is
 * its FFS, D68: the stock keeps music and ringtones in Sounds), the cache in FW89_VAR_CACHE
 * (D113). */
#ifndef MEDIAD_ROOT_CARD /* a host test has a folder for it */
#define MEDIAD_ROOT_CARD "/card"
#endif
#define MEDIAD_ROOT_DATA    "/data/music"
#define MEDIAD_ROOT_SOUNDS  "/data/Sounds"
#define MEDIAD_CACHE_DIR    FW89_VAR_CACHE "/mediad"
#define MEDIAD_PLAYLIST_DIR "/data/music"

#ifdef __cplusplus
}
#endif

#endif
