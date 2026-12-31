/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>
#include <fw89/audio.h>
#include <fw89/bus.h>
#include <fw89/media.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_event_type {
	FW89_EVENT_BATTERY = 1u << 0,
	FW89_EVENT_CARD = 1u << 1,
	FW89_EVENT_PLAYBACK = 1u << 2,
	FW89_EVENT_SYSTEM_SETTING = 1u << 3,
	FW89_EVENT_MEDIA = 1u << 4,
	FW89_EVENT_NETWORK = 1u << 5,
	FW89_EVENT_CALL = 1u << 6,
	FW89_EVENT_BLUETOOTH = 1u << 7,
	FW89_EVENT_BLUETOOTH_SOURCE = 1u << 8,
	FW89_EVENT_SMS = 1u << 9,
	FW89_EVENT_CLOCK = 1u << 10,
	FW89_EVENT_LAUNCHABLES = 1u << 11,
	FW89_EVENT_SCHEDULE = 1u << 12
};

#define FW89_STRUCT_V_EVENT 1
struct fw89_event {
	uint32_t type; /* exactly one public bit */
	union {
		struct {
			int percent;
			bool charging;
		} battery;
		struct {
			uint8_t state;
			uint32_t generation;
		} card;
		struct fw89_playback playback;
		struct {
			uint16_t id;
		} system_setting;
		struct {
			bool library_changed;
			struct fw89_media_now_playing now;
		} media;
		struct {
			uint8_t registration;
			uint8_t signal_bars;
		} network;
		struct fw89_call_status call;
		struct {
			uint32_t id;
		} sms; /* 0 means refresh mailbox */
	} data;
};

typedef void (*fw89_event_callback)(const struct fw89_event *event, void *context);

/* Returns a positive ID or negative errno. Reject empty and unknown masks. Deliver on the UI thread
 * after state updates. No inline delivery during subscribe or a screen build. */
int fw89_event_subscribe(fw89_app *app, uint32_t mask, fw89_event_callback callback, void *context);

/* Stops future deliveries immediately, including queued ones. Safe in its own callback. The current
 * invocation finishes. Stale IDs are ignored. */
void fw89_event_unsubscribe(int subscription_id);

#ifdef __cplusplus
}
#endif
