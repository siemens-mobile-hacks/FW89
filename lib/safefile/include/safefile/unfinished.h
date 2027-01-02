/* SPDX-License-Identifier: MIT */
/*
 * Work on files that the phone's own switch-off must not cut (doc/powerd.md, "Switch-off"): Files'
 * operations, the SDK's background work, a change to the installed apps. Who does it says so, and
 * powerd waits for its end before the sync. Any thread.
 */
#ifndef FW89_SAFEFILE_UNFINISHED_H
#define FW89_SAFEFILE_UNFINISHED_H

#include <stdbool.h>

/* False once the phone is going off: the work must not begin, and unfinished_end() isn't called. */
bool unfinished_begin(void);
void unfinished_end(void);
bool unfinished_any(void);

/* The phone goes off: nothing begins from here on. True once all has ended. */
bool unfinished_finish(void);

#endif
