/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* The RFCOMM channels of the servers; SDP tells them (sdp.c). */
enum { FILES_CHANNEL = 1, INBOX_CHANNEL = 7 };

struct rfcomm;
unsigned rfcomm_get_percent(void);
/* A server: Object Push, and with FILES the file browser too, WRITABLE or not. */
struct rfcomm *rfcomm_open(bool files, bool writable);
void rfcomm_close(struct rfcomm *r);
int rfcomm_receive(struct rfcomm *r, const uint8_t *data, size_t len);
int rfcomm_next(struct rfcomm *r, uint8_t *out, size_t mtu);

int rfcomm_push(struct rfcomm **out, unsigned channel, const char *path);
int rfcomm_progress(const struct rfcomm *r);
