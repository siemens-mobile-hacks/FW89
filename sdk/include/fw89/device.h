/* SPDX-License-Identifier: MIT */
/*
 * The phone and the firmware: what About shows (doc/ui/README.md, "about").
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 2 (0.66): the layout of 0.28 to 0.48 again, without the imei_from that 0.49 appended at version
   1, so a package of any of them is safe. */
#define FW89_STRUCT_MIN_DEVICE 1
#define FW89_STRUCT_V_DEVICE 2
struct fw89_device {
	char model[8];        /* "EL71", "S75" */
	char chip[12];        /* the baseband: "PMB8876" */
	uint16_t hardware_id; /* the hardware ID the phone's model has (boards/<board>.toml) */
	bool slider;          /* a slider over the number keys (FW89_SYS_SLIDER_LOCK) */
	char version[24];     /* FW89's version: "0.1.0-dev" */
	char commit[16];      /* the git commit it was built from: "aea5a04", "aea5a04+" with changes */
	char built[12];       /* the build date: "2026-12-07" */
	char imei[16];        /* 0.28: the phone's IMEI, 15 digits, from its flash's OTP; "" unknown */
};

void fw89_device_info(struct fw89_device *out);

/* 0.66: where fw89_device.imei came from, into buf: "otp", "eeprom 76", "eeprom 5009", or "". */
void fw89_device_imei_source(char *buf, size_t len);

/* 0.66. Core apps only, on phones whose SIM is read without telephony (the CX70): 1 with the operator
   name, 0 no card, -1 not read or another phone. */
int fw89_sim_name(char *buf, size_t len);

/* True if the phone has a memory card slot, even when no card is inserted. */
bool fw89_has_card_slot(void);

/* 0.45: the system log's newest lines as text (the RAM ring behind dmesg.log, also while /data is
   not mounted), whole lines, oldest first, NUL-terminated in buf. Returns their length; 0 when
   there is none or the image keeps no log. */
size_t fw89_system_log(char *buf, size_t cap);

/* 0.75: the phone's log of turn-offs and crashes, the stock firmware's records included: the ids of
   up to max of them, newest first. Their count, or a negative errno: -ENOSYS in a RAM boot, -ENODEV
   when the phone's flash has none. */
int fw89_exit_log(uint32_t *ids, unsigned max);
/* 0.75: one of them: its time (Unix, 0 unknown), its name ("Shutdown_By_Register") and all of it as
   text; NULL for what isn't wanted. 1 for a crash, 0 for a turn-off, or a negative errno. */
int fw89_exit_log_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size);

/* 0.46: how many internal drives are read-only because their last format was interrupted, for
   example by a power loss (D125). fw89_app_start("storage-format", NULL) from Settings asks the
   user, drive by drive, whether to format them. */
unsigned fw89_interrupted_drives(void);
