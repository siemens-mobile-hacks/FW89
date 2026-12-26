/* SPDX-License-Identifier: MIT */
/* The channels of the networks used last (siegsm/l23/osmo_l23_channels.h) in 1.ba, beside the
 * stack's configuration. */
#pragma once

#define TELEPHONY_CHANNELS FW89_VAR_TELEPHONY "/1.ba"

/* Before the stack starts, which reads the file. */
void telephony_channels_recover(const char *path);
/* Writes the file if the list isn't in it already. Not on the stack's or layer 1's thread: 1 written,
 * 0 nothing to do, or a negative errno. */
int telephony_channels_save(const char *path);
