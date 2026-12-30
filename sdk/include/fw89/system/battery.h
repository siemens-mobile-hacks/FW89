/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Internal to Settings and the UI. A share of observed percentage drops,
 * not a measurement of current used by each component. */
enum battery_activity {
	BATTERY_SCREEN,
	BATTERY_CALL,
	BATTERY_AUDIO,
	BATTERY_BACKGROUND,
	BATTERY_MIXED,
	BATTERY_ACTIVITIES
};
/* One sample per five minutes plus the current endpoint. High bit means
 * external power. 0xff marks an interval without a reading. */
enum {
	BATTERY_POINTS = 24 * 12 + 1,
	BATTERY_EXTERNAL = 128,
	BATTERY_GAP = 255
};
struct battery_history {
	uint8_t level[BATTERY_POINTS];
	uint16_t head, count;
	uint64_t idle_seconds, active_seconds, remaining_seconds;
	uint32_t drain[BATTERY_ACTIVITIES];
	bool valid, external;
	uint8_t percent;
	uint16_t mv;
};

/* What an idle phone waited for instead of sleeping (platform/cpu.h's enum cpu_awake). */
enum battery_awake {
	BATTERY_AWAKE_DSP,
	BATTERY_AWAKE_CHARGE,
	BATTERY_AWAKE_SCREEN, /* 208 MHz, which SGOLD phones have only while the screen is lit */
	BATTERY_AWAKE_FLASH,
	BATTERY_AWAKE_CARD,
	BATTERY_AWAKE_MOTOR,
	BATTERY_AWAKE_KEYS,
	BATTERY_AWAKE_RADIO,
	BATTERY_AWAKE_APPS, /* sound, Java, the camera or a PC wants quick waits */
	BATTERY_AWAKE_TIMER,
	BATTERY_AWAKE_WATCHDOG,
	BATTERY_AWAKE_SERIAL,
	BATTERY_AWAKE_BLUETOOTH,
	BATTERY_AWAKE_USB,
	BATTERY_AWAKE_CABLE,
	BATTERY_AWAKE_OTHER,
	BATTERY_AWAKES
};
/* The deep sleep since the start. */
struct battery_sleep {
	bool known; /* this image has a deep sleep */
	bool off;   /* it went wrong: none until the next start */
	bool usb, cable; /* what forbids it now */
	uint8_t percent; /* of the time */
	uint32_t seconds;
	uint32_t awake[BATTERY_AWAKES]; /* seconds */
};
void fw89_battery_sleep(struct battery_sleep *out);

/* UI thread only. The snapshot is borrowed until the next UI tick. */
const struct battery_history *fw89_battery_history(void);
