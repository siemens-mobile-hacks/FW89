/* SPDX-License-Identifier: MIT */
#pragma once

/* Starts the telephony stack in its own thread (FW89_TELEPHONY builds only). Returns 0 or a
 * negative errno. */
int telephony_start(void);
