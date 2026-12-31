/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/bus.h>

#define FW89_STRUCT_V_STATUS 1
struct fw89_status {
	uint8_t battery; /* percent, or FW89_BATTERY_UNKNOWN */
	bool charging;
	uint8_t card;        /* enum fw89_card_state; mounted at FW89_FOLDER_CARD (fw89/fs.h) */
	bool locked;         /* the keypad */
	bool playing;        /* something is playing (the status bar's play icon) */
	bool queued;         /* something is queued, playing or paused */
	uint16_t battery_mv; /* the battery's voltage, 0 when unknown */
	uint8_t registration; /* enum fw89_registration */
	uint8_t signal;       /* 0 to 4, the status bar's bars from the serving cell's level; 0 when nothing is served */
	char operator_name[17];    /* the network's name or MCC-MNC; "" when the stack is off */
	char msisdn[31];      /* the SIM's own number ("+" or "0" and digits, as EF-MSISDN keeps 30 of
	                           * them); "" when the SIM has none or it is not read yet */
};

#define FW89_STRUCT_V_TRANSMIT 1
struct fw89_transmit {
	bool setting;    /* kept: transmit from the next start */
	bool on;         /* this session transmits */
	uint8_t refused; /* enum fw89_transmit_refusal: why on was refused at this start */
};

#ifdef __cplusplus
extern "C" {
#endif

int fw89_network_name(char name[FW89_NETWORK_NAME], char provider[FW89_NETWORK_NAME]);

/* The state now. */
void fw89_status_get(struct fw89_status *out);

/* What this session does. 0, or -ENOSYS without a telephony build. */
int fw89_telephony_transmit_get(struct fw89_transmit *out);

/* Nothing switches it off any more (SDK 0.65): -ENOTSUP, or -ENOSYS without a telephony build. */
int fw89_telephony_transmit_set(bool on, struct fw89_transmit *out);

#ifdef __cplusplus
}
#endif
