/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/tls.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Makes the phone trust one more root certificate until restart. */
int fw89_tls_add_trusted_root(const uint8_t *certificate, size_t size);

#ifdef __cplusplus
}
#endif
