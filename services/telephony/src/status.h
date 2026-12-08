/* SPDX-License-Identifier: MIT */
/* The registration thread (status.c): publishes telephony_status() on the bus when it changes.
 * Returns 0 or a negative errno. */
int telephony_status_start(void);
