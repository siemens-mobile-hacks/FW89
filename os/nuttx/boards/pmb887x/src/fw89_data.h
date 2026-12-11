/* SPDX-License-Identifier: MIT */
#pragma once

/* Registers /dev/data and mounts sieffs on /data (and, in a RAM-boot image, /cache and /config):
 * fw89_data.c. */
int fw89_data_mount(void);
