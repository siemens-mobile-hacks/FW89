/* SPDX-License-Identifier: MIT */
#pragma once

#include "audiod/capture.h"
#include "audiod/feed.h"

/* The object of a FEED, CAPTURE or CAPTURE_STOP request by the id the client sent, with a
   reference; NULL when the client has given up the call. */
struct audiod_feed *audiod_claim_feed(uint64_t id);
struct audiod_capture *audiod_claim_capture(uint16_t type, uint64_t id);
