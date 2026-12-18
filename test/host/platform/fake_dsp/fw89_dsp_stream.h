/* SPDX-License-Identifier: MIT */
/* test_dsp's stand-in for the build's bundled stream (tools/dsp_bundle.py), defined by the test. */
#pragma once

#include <stddef.h>
#include <stdint.h>

const uint8_t *dsp_bundled_stream(size_t *size, uint16_t *mask, uint32_t *from);
