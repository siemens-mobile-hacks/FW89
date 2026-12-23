/* SPDX-License-Identifier: MIT */
/*
 * storaged: the memory card at /card (D8, D25). It probes the card at start and after every
 * card-detect edge (platform/sd.h), mounts vfat from the block driver at STORAGED_MOUNTPOINT when
 * a card answers and unmounts (forced: open files fail from then on) when the card stops
 * answering.
 *
 * Bus: endpoint BUS_EP_STORAGED answers STORAGED_REQ_STATUS with a struct storaged_card;
 * STORAGED_EVT_INSERTED, _MOUNTED, _REMOVED and _FAILED are published on BUS_TOPIC_STORAGE
 * with the same payload.
 *
 * Console lines (test/emu/card_test.py):
 *   storaged: no card answered (cd <high|low>)
 *   storaged: card <blocks> blocks <MiB> MiB <sdsc|sdhc|mmc|mmchc> clock <Hz> cid <mid> <oid> <pnm>
 *             (cd ..)
 *   storaged: mounted /card
 *   storaged: card unusable <errno> (cd ..)       storaged: mount failed <errno>
 *   storaged: cd edge, level <high|low>           storaged: card still there
 *   storaged: card stopped answering (cd ..)      (platform/sd lost it during a transfer)
 *   storaged: probe again after the loss (<n>)    (at 1, 3 and 10 s while none answers)
 *   storaged: removed /card (<card gone after a cd edge|card stopped answering|probe again>)
 */
#ifndef FW89_STORAGED_STORAGED_H
#define FW89_STORAGED_STORAGED_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "bus/bus.h"

#define STORAGED_MOUNTPOINT "/card"
#define STORAGED_DEVICE     "/dev/mmcsd0"

enum storaged_state {
	STORAGED_NONE,    /* no card */
	STORAGED_MOUNTED, /* /card is there */
	STORAGED_FAILED,  /* a card is in, but unusable or not mountable */
	STORAGED_USB,     /* the host owns the card */
};

struct storaged_card {
	uint8_t state;         /* enum storaged_state */
	uint8_t high_capacity; /* block addressing: SDHC, or MMC in sector mode */
	int16_t error;         /* STORAGED_FAILED: the negative errno */
	uint32_t blocks;       /* 512-byte blocks */
	uint32_t generation;   /* changes with every card inserted */
	uint32_t clock_hz;
	uint8_t mmc; /* an MMC, RS-MMC or MMCmobile card */
};

static_assert(sizeof(struct storaged_card) <= BUS_PAYLOAD_MAX, "storaged payload");

/*
 * Opens the endpoint, probes the card and mounts it (before returning, so the boot log is in
 * order), then starts the detect and request threads. The block driver (os/nuttx board code)
 * must be registered. 0 or a negative errno.
 */
int storaged_start(void);

/* The current state, for the debug commands. */
void storaged_get(struct storaged_card *card);

/* Called by powerd with the settled USB supply state, also at startup. */
void storaged_usb(bool attached);

/* USB waits for this: its host takes the internal files away from everything still starting. */
void storaged_usb_start(void);

#endif
