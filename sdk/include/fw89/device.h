/* SPDX-License-Identifier: MIT */
/*
 * The phone and the firmware: what About shows (doc/ui/README.md, "about").
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FW89_STRUCT_V_DEVICE 1
struct fw89_device {
	char model[8];        /* "EL71", "S75" */
	char chip[12];        /* the baseband: "PMB8876" */
	uint16_t hardware_id; /* the hardware ID the phone's model has (boards/<board>.toml) */
	bool slider;          /* the phone has a slider (FW89_SYS_SLIDER_LOCK) */
	char version[24];     /* FW89's version: "0.1.0-dev" */
	char commit[16];      /* the git commit it was built from: "aea5a04", "aea5a04+" with changes */
	char built[12];       /* the build date: "2026-12-07" */
	char imei[16];        /* 0.28: the phone's IMEI, 15 digits, from its flash's OTP; "" unknown */
};

void fw89_device_info(struct fw89_device *out);

/* True if the phone has a memory card slot, even when no card is inserted. */
bool fw89_has_card_slot(void);
