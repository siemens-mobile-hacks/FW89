/* SPDX-License-Identifier: MIT */
/*
 * The files a Bluetooth device sends to the phone, for FW89's own app about them
 * (apps/btreceive). Not part of the SDK's table of exports, like the other headers here.
 */
#pragma once

#include <stdint.h>

struct fw89_receiving {
	char name[124];        /* the file that arrives, or the last one between two */
	uint32_t got, length;  /* its bytes; length 0: the sender didn't say */
	unsigned files;        /* that arrived before it, in this batch */
};

void fw89_receiving_get(struct fw89_receiving *out);
/* Refuses the file and what the sender has after it. */
void fw89_receiving_cancel(void);
