/* SPDX-License-Identifier: MIT */
/*
 * Whether the Bluetooth headset that went away while it played comes back because the user asked
 * for it: another codec needs a new connection (doc/audiod.md "Bluetooth headset"). What
 * bluetooth_status() tells isn't enough, as a headset that comes back into range may take the place
 * of its own old link at once.
 */
#ifndef FW89_AUDIOD_HEADSET_H
#define FW89_AUDIOD_HEADSET_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The user has the service connect address again in place of session (struct bluetooth_details).
 * Told before the request; session 0: nothing was asked for, or the user ended the link. */
void audiod_headset_asked(const char *address, unsigned session);

/* struct audiod_config.sink_returns */
bool audiod_headset_returns(bool started);

#ifdef __cplusplus
}
#endif

#endif
