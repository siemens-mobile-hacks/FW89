/* SPDX-License-Identifier: MIT */
/* What rf.c (the channel plan, the HD155153NP) shares with rf_bright.c (the Bright 6PLA). */
#pragma once

#include <stdint.h>

#include <hal/rf.h>

/* The downlink in 100 kHz units in GSM 900 and GSM 850, 200 kHz in DCS 1800 and PCS 1900; 0 for
 * a channel outside the bands. */
uint32_t rf_downlink_units(uint8_t band, uint16_t arfcn);
/* Downlink minus uplink, in the same units. */
uint32_t rf_duplex_units(uint8_t band);

uint32_t rf_bright_receive(uint8_t band, uint16_t arfcn);
uint32_t rf_bright_transmit(uint8_t band, uint16_t arfcn);
uint32_t rf_bright_gain(unsigned int range, unsigned int step);
unsigned int rf_bright_init_telegrams(struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS],
        unsigned int subrange, const uint16_t (*pairs)[2]);

#define RF_BRIGHT_TRANSMIT_AUX 0x302804u /* R3, three bytes */
#define RF_BRIGHT_R6_ZERO      0x60u     /* one byte */
#define RF_BRIGHT_R4_ZERO      0x40u     /* one byte */
