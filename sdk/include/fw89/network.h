/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_network_registration {
	FW89_NETWORK_OFF, /* no usable SIM, or no telephony */
	FW89_NETWORK_SEARCHING,
	FW89_NETWORK_NOT_REGISTERED,
	FW89_NETWORK_REGISTERED,
	FW89_NETWORK_ROAMING,
	FW89_NETWORK_SIM_PIN_REQUIRED,
	FW89_NETWORK_RADIO_OFF
};

#define FW89_NETWORK_NAME_SIZE 73 /* bytes, with the NUL */

/* The network's full name. */
int fw89_network_get_name(char *buffer, size_t size);

/* The name of the SIM's provider. */
int fw89_network_get_provider_name(char *buffer, size_t size);

/* Whether the phone is connected to a network, searching, or waiting for the PIN. */
enum fw89_network_registration fw89_network_get_registration(void);

/* Signal strength, 0 to 4 bars. */
unsigned fw89_network_signal_bars(void);

#ifdef __cplusplus
}
#endif
