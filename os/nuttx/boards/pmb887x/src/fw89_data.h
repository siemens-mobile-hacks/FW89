/* SPDX-License-Identifier: MIT */
#pragma once

/* Registers /dev/data and mounts littlefs at /data, formatting it if the mount fails. */
int fw89_data_mount(void);
