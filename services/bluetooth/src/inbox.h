/* SPDX-License-Identifier: MIT */
/* The receiving end of Object Push: OBEX packets in, answers out, files into "Bluetooth" on the
 * memory card, or on the phone without one. */
#pragma once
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

/* For the worker's snapshot (service.c): a file started, PERCENT 100: it is there, -1: it was
 * dropped, or BT_INBOX_NO_SPACE. PATH is the file's, or just its name. */
void bt_inbox_update(const char *path, int percent);
