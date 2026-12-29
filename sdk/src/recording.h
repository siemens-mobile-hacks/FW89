/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
/* Camera and Screen recorder share PacketVideo's allocation hook. */
bool recording_claim(void);
void recording_release(void);
