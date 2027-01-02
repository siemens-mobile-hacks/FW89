/* SPDX-License-Identifier: MIT */
/*
 * The phone and the firmware: what About shows (doc/ui/README.md, "about").
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


/* 0.106: a call for each, in place of fw89_device_info(). The strings stay valid. */
const char *fw89_device_model(void);       /* "EL71", "S75" */
const char *fw89_device_chip(void);        /* the baseband: "PMB8876" */
unsigned fw89_device_hardware_id(void);    /* the one the phone's model has (boards/<board>.toml) */
bool fw89_device_has_slider(void);             /* a slider over the number keys (FW89_SYSTEM_SETTING_SLIDER_LOCK) */
const char *fw89_build_version(void);      /* what names the build to the user: its commit */
const char *fw89_build_commit(void);       /* its git commit: "aea5a04", "aea5a04+" with changes */
const char *fw89_build_date(void);         /* "2026-12-07" */


#define FW89_BATTERY_PERCENT_UNKNOWN (-1)
int fw89_battery_percent(void);
bool fw89_battery_is_charging(void);
unsigned fw89_battery_millivolts(void);
bool fw89_keypad_is_locked(void);

/* True if the phone has a memory card slot, even when no card is inserted. */
bool fw89_device_has_card_slot(void);




#ifdef __cplusplus
}
#endif
