/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/event.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_system_event_type {
	FW89_SYSTEM_EVENT_JAVA = 1u << 0,
	FW89_SYSTEM_EVENT_SIM_PIN = 1u << 1,
	FW89_SYSTEM_EVENT_SIM_PUK = 1u << 2,
	FW89_SYSTEM_EVENT_SIM_CODE = 1u << 3
};
struct fw89_system_event {
	uint32_t type;
	uint8_t action, result, tries_left; /* SIM results only */
};
typedef void (*fw89_system_event_callback)(const struct fw89_system_event *event, void *context);

/* Subscribes to SIM or Java events on the UI thread. Release with fw89_event_unsubscribe. */
int fw89_system_event_subscribe(
        fw89_app *app, uint32_t mask, fw89_system_event_callback callback, void *context);

#ifdef __cplusplus
}
#endif
