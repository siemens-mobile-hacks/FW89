/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/app.h>
#include <fw89/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Restarts the phone as the Phone menu's Restart does: the shutdown screen, audio stopped, files
   synced, then powerd's reset. Returns at once; the phone goes on until then. (SDK 0.48) */
void fw89_device_restart(void);

/* The phone's IMEI, 15 digits, into buf; "" unknown. */
void fw89_device_get_imei(char *buf, size_t len);

/* 0.66: where fw89_device_get_imei() has it from, into buf: "otp", "eeprom 76", "eeprom 5009", or "". */
void fw89_device_get_imei_source(char *buf, size_t len);

/* 0.45: the system log's newest lines as text (the RAM ring behind dmesg.log, also while /data is
   not mounted), whole lines, oldest first, NUL-terminated in buf. Returns their length; 0 when
   there is none or the image keeps no log. */
size_t fw89_system_log_read(char *buf, size_t cap);

/* 0.75: the phone's log of turn-offs and crashes, the stock firmware's records included: the ids of
   up to max of them, newest first. Their count, or a negative errno: -ENOSYS in a RAM boot, -ENODEV
   when the phone's flash has none. */
int fw89_exit_log_get_ids(uint32_t *ids, unsigned max);

/* 0.75: one of them: its time (Unix, 0 unknown), its name ("Shutdown_By_Register") and all of it as
   text; NULL for what isn't wanted. 1 for a crash, 0 for a turn-off, or a negative errno. */
int fw89_exit_log_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size);

#ifdef __cplusplus
}
#endif
