/* SPDX-License-Identifier: MIT */
#pragma once

#include "audiod/feed.h"

/* Take a reference only while the client still owns this call. */
struct audiod_feed *audiod_claim_feed(uint64_t id);
