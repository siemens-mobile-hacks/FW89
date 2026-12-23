/* SPDX-License-Identifier: MIT */
#pragma once
#include <bluetooth/audio.h>
#include <stdbool.h>

int avdtp_command(const uint8_t *in, size_t n, uint8_t out[20], bool media);
/* A refusal (Bad State) of the command p, of at least two bytes: its size in out. */
int avdtp_refuse(const uint8_t *p, uint8_t *out);
bool avdtp_open(void);
int avdtp_packet(uint8_t *out, size_t mtu);
/* Whether avdtp_packet() has something to work on. */
bool avdtp_pending(void);
void avdtp_reset(void);

struct avdtp_client {
	unsigned source_rate, source_bitrate;
	uint8_t seid[62], count, next, transaction, expected;
	uint8_t aac[12], sbc[10], aac_id, sbc_id, remote, preferred, supported;
};

int avdtp_discover(struct avdtp_client *client, uint8_t *out);
int avdtp_start(struct avdtp_client *client, uint8_t *out);
/* A zero-length response means open media if requested, otherwise streaming. */
int avdtp_response(struct avdtp_client *client, const uint8_t *p, size_t n, uint8_t *out);

void avdtp_format(unsigned *rate, bool *aac);

/* Up to 18 bytes for RegisterNotification. */
int avrcp_poll_volume(uint8_t *out);
void avrcp_closed(void);
int avrcp_command(const uint8_t *p, size_t n, uint8_t out[11]);
