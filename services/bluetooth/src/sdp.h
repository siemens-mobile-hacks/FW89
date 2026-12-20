/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

int bt_sdp(const uint8_t *request, size_t size, uint8_t *response, size_t mtu, int nap);
