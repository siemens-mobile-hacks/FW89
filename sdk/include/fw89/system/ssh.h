/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/bluetooth.h>

#ifdef __cplusplus
extern "C" {
#endif

int fw89_bluetooth_ssh_control(unsigned action, char out[20]);

#ifdef __cplusplus
}
#endif
