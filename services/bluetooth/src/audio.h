/* SPDX-License-Identifier: MIT */
#pragma once
#include "avrcp.h"
#include <stdbool.h>

int avdtp_command(const uint8_t *in, size_t n, uint8_t out[20], bool media);
/* A refusal (Bad State) of the command p, of at least two bytes: its size in out. */
int avdtp_refuse(const uint8_t *p, uint8_t *out);
bool avdtp_open(void);
int avdtp_packet(uint8_t *out, size_t mtu);
/* The time in ms until avdtp_packet() has something to work on, or UINT_MAX. */
unsigned avdtp_wait(void);
/* The controller had no buffer for a packet during this time. */
void avdtp_starved(unsigned us);
/* All controller buffers were available until the next media packet. */
void avdtp_idle(unsigned us);
void avdtp_reset(void);

/* What the sink takes, in supported. High only where it differs from plain SBC. */
enum { SINK_SBC = 1, SINK_AAC = 2, SINK_SBC_HIGH = 4 };
enum { BITPOOL = 47, BITPOOL_HIGH = 53 };

/* The UI and the decoder run while the link's thread waits for the UART or for credits. An encoder
 * that leaves them too little of that gives way for a moment, which lasts 10 to 20 ms. BEHIND, with a
 * full queue, it does so less often: after a gap in the radio it needs that time to catch up. */
enum audio_turn { TURN_KEEP, TURN_NEW, TURN_GIVE };

static inline enum audio_turn audio_turn(uint32_t busy_ms, uint32_t idle_us, bool behind) {
	if (busy_ms < (behind ? 150 : 50))
		return TURN_KEEP;
	return idle_us / 1000 * (behind ? 20 : 5) < busy_ms ? TURN_GIVE : TURN_NEW;
}

struct avdtp_client {
	unsigned source_rate, source_bitrate;
	uint8_t seid[62], count, next, transaction, expected;
	uint8_t aac[12], sbc[10], aac_id, sbc_id, remote, preferred, supported;
};

int avdtp_discover(struct avdtp_client *client, uint8_t *out);
int avdtp_start(struct avdtp_client *client, uint8_t *out);
/* A zero-length response means open media if requested, otherwise streaming. */
int avdtp_response(struct avdtp_client *client, const uint8_t *p, size_t n, uint8_t *out);

/* Of the stream that plays; leaves them alone without one. kbps: what goes out now, 0 unknown. */
void avdtp_format(unsigned *rate, bool *aac, unsigned *kbps);

/* The largest packet the sink takes, before its first command. */
void avrcp_room(size_t mtu);
/* What the phone has to say to the sink, up to AVRCP_REPLY bytes. */
int avrcp_poll(uint8_t *out);
void avrcp_closed(void);
int avrcp_command(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY]);
