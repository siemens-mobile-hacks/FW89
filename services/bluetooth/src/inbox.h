/* SPDX-License-Identifier: MIT */
/* The receiving end of Object Push: OBEX packets in, answers out, files into "Bluetooth" on the
 * memory card, or on the phone without one. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct inbox;

struct inbox *inbox_open(void);
/* Drops a file that isn't whole. */
void inbox_close(struct inbox *b);
/* A link that ended or started again: the same, and ready for the next CONNECT. */
void inbox_reset(struct inbox *b);
/* Answers the whole packet IN; the answer's length. */
size_t inbox_request(struct inbox *b, const uint8_t *in, size_t len, uint8_t *out,
                     unsigned max_packet);

/* The link has a moment: a file the user cancelled goes at once, not with the peer's next packet. */
void inbox_poll(struct inbox *b);

/* For the UI's snapshot (service.c). A file starts, LENGTH 0 if the peer didn't say; it has GOT
 * bytes; it ended: WHY 0 with its path, or a BT_INBOX_* with its name. */
void bt_inbox_start(const char *name, uint32_t length);
void bt_inbox_got(uint32_t got);
void bt_inbox_end(const char *path, int why);
/* Whether the user cancelled since the last call. */
bool bt_inbox_cancelled(void);
