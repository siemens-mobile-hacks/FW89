/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/bus.h>

#ifdef __cplusplus
extern "C" {
#endif

/* GSM on or off, as the user chooses it (kept over restarts, like flight mode): off stops the
   radio and the search, the registration becomes FW89_REG_RADIO_OFF and calls are refused; on
   starts the search again. Returns 0 once kept, -ENOSYS without a telephony build, -ENETDOWN
   (on) when the radio can't start. (SDK 0.20) */
int fw89_network_set_radio_enabled(bool on);

#ifdef __cplusplus
}
#endif
