/* SPDX-License-Identifier: MIT */
#ifndef FW89_LOGS_H
#define FW89_LOGS_H

/* The panic notifier and the writer thread (fw89_logs.c); after /data's mount. */
void fw89_logs_initialize(void);
/* SGOLD, where the logs start before the storage: the volumes were tried. */
void fw89_logs_mounts_done(void);
/* A key was used: the writer lets the user's next steps have /data first. */
void fw89_logs_key(void);

#endif
