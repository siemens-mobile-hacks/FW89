/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

int bt_sdp(const uint8_t *request, size_t size, uint8_t *response, size_t mtu, int nap);

/* ServiceSearchAttribute for the service class list of every public record. */
int bt_sdp_query(uint8_t out[36], const uint8_t *continuation, unsigned len);
int bt_sdp_profiles(const uint8_t *attributes, unsigned len);

int bt_sdp_push_channel(const uint8_t *attributes, unsigned len);
