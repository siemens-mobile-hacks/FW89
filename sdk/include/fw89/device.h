/* SPDX-License-Identifier: MIT */
/*
 * The phone and the firmware: what About shows (doc/ui/README.md, "about").
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 0.106: a call for each, in place of fw89_device_info(). The strings stay valid. */
const char *fw89_device_model(void);       /* "EL71", "S75" */
const char *fw89_device_chip(void);        /* the baseband: "PMB8876" */
unsigned fw89_device_hardware_id(void);    /* the one the phone's model has (boards/<board>.toml) */
bool fw89_device_slider(void);             /* a slider over the number keys (FW89_SYS_SLIDER_LOCK) */
const char *fw89_build_version(void);      /* FW89's version: "0.1.0-dev" */
const char *fw89_build_commit(void);       /* its git commit: "aea5a04", "aea5a04+" with changes */
const char *fw89_build_date(void);         /* "2026-12-07" */
/* The phone's IMEI, 15 digits, into buf; "" unknown. */
void fw89_device_imei(char *buf, size_t len);

/* 0.66: where fw89_device_imei() has it from, into buf: "otp", "eeprom 76", "eeprom 5009", or "". */
void fw89_device_imei_source(char *buf, size_t len);

/* 0.66. Of no use since 0.79 (always -1): fw89_status_get() has the SIM and the network on every
 * phone. */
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
