/* SPDX-License-Identifier: MIT */
#pragma once

#include <bluetooth/service.h>
#include <stddef.h>
#include <stdint.h>

struct bt_request {
	uint8_t local[6], remote[6];
	char pin[17];
	uint8_t key[16];
	bool bonded, incoming, unsolicited, encrypted, served, established, peer_closed;
	bool push_only; /* files may only be sent to the phone; mode is BT_BROWSE */
	bool may_sleep; /* the controller's own sleep is on between links */
	bool kept_awake; /* and off now, for audio */
	uint8_t repetition; /* page scan mode; without a clock offset it isn't known */
	uint16_t clock; /* offset with bit 15 set, 0: not known */
	unsigned acl_size, acl_packets; /* the controller's buffers, 0: not known */
	unsigned mode, profiles, preferred, codecs;
	char path[512];
	bool calling; /* a speaker calls its sender first, then waits for it */
	bool paged; /* outgoing service on a link the peer opened */
};

/* Synchronous, only on the controller worker. */
int bt_link_run(struct bt_request *request);
void bt_prompt_start(void);
bool bt_prompt_take(void);
bool bt_link_cancelled(void);
bool bt_name_missing(void);
bool bt_begin_probe(void);
bool bt_defer_page(const uint8_t *addr);
void bt_name_received(const uint8_t *name, size_t len);
void bt_link_update(enum bt_link link, const char *ip);
bool bt_pad_next(uint8_t report[3]);
void bt_pad_current(uint8_t report[3]);
void bt_push_progress(int progress);

void bt_pin_start(void);
void bt_network_info(const char *peer, const char *gateway);
