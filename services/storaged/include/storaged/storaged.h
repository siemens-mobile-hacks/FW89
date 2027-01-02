/* SPDX-License-Identifier: MIT */
/*
 * storaged: the memory card at /card (D8, D25). It probes the card at start and after every
 * card-detect edge (platform/sd.h), mounts vfat from the block driver at STORAGED_MOUNTPOINT when
 * a card answers and unmounts (forced: open files fail from then on) when the card stops
 * answering.
 *
 * Bus: endpoint BUS_EP_STORAGED answers STORAGED_REQ_STATUS with a struct storaged_card;
 * STORAGED_EVT_INSERTED, _MOUNTED, _REMOVED and _FAILED are published on BUS_TOPIC_STORAGE
 * with the same payload. STORAGED_EVT_LEAVING comes before the card goes to a PC: whoever has files
 * or folders open on it closes them. _MOUNTED follows if it stays after all.
 *
 * STORAGED_EVT_USB on the same topic has the USB drive's struct storaged_usb_status: at every
 * change of the phase, and a few times a second while its numbers change. STORAGED_REQ_USB answers
 * with it, for a receiver that lost an event. STORAGED_REQ_USB_ACTION asks for a storaged_usb_action.
 * STORAGED_EVT_FILES follows an ADB or Bluetooth write or the return of a disk the PC wrote to.
 *
 * Console lines (test/emu/card_test.py):
 *   storaged: no card answered (cd <high|low>)
 *   storaged: card <blocks> blocks <MiB> MiB <sdsc|sdhc|mmc|mmchc> clock <Hz> cid <mid> <oid> <pnm>
 *             (cd ..)
 *   storaged: mounted /card
 *   storaged: card unusable <errno> (cd ..)       storaged: mount failed <errno>
 *   storaged: formatting FAT<bits>, <n> clusters of <n> KiB
 *   storaged: formatted <ms> ms                   storaged: format failed <errno>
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
	STORAGED_FORMAT,  /* it gets a new file system */
};

struct storaged_card {
	uint8_t state;         /* enum storaged_state */
	uint8_t high_capacity; /* block addressing: SDHC, or MMC in sector mode */
	int16_t error;         /* STORAGED_FAILED: the negative errno */
	uint32_t blocks;       /* 512-byte blocks */
	uint32_t generation;   /* changes with every card inserted */
	uint32_t clock_hz;
	uint32_t id; /* of the card itself: the same whenever this one is in */
	uint8_t mmc; /* an MMC, RS-MMC or MMCmobile card */
};

static_assert(sizeof(struct storaged_card) <= BUS_PAYLOAD_MAX, "storaged payload");

/* The format STORAGED_REQ_FORMAT began. _LEAVING and _REMOVED come before it, _MOUNTED or _FAILED
 * after it. */
struct storaged_format {
	bool busy;
	uint8_t percent;
	int16_t error; /* of the last one, once it isn't busy: 0 or a negative errno */
};

static_assert(sizeof(struct storaged_format) <= BUS_PAYLOAD_MAX, "storaged format payload");

/* The room on /data. Asked of storaged, because the question waits for a write that is under way. */
struct storaged_space {
	uint32_t free_kib; /* file data that still fits */
	bool read_only;
};

static_assert(sizeof(struct storaged_space) <= BUS_PAYLOAD_MAX, "storaged space payload");

enum storaged_usb_phase {
	STORAGED_USB_OFF,          /* no cable, or no PC at its other end */
	STORAGED_USB_LISTING,      /* the files are being listed for the PC */
	STORAGED_USB_CONNECTED,
	STORAGED_USB_FINISHING,    /* told to disconnect: the PC is still writing */
	STORAGED_USB_SAVING,       /* what the PC wrote goes into the phone's files */
	STORAGED_USB_RECONNECTING, /* synced: waiting for the PC to see the disks again */
	STORAGED_USB_DISCONNECTED, /* cable present, both functions off */
	STORAGED_USB_ADB, /* ADB only */
};

struct storaged_usb_status {
	bool has_adb, adb, disks;
	uint8_t phase;     /* enum storaged_usb_phase */
	uint8_t percent;   /* LISTING, SAVING */
	bool writes;       /* SAVING: there are files to write */
	uint16_t failures; /* saves that lost something, since the start */
	uint16_t busy;     /* times the PC got the card read-only as a file on it was open */
	uint16_t twice;    /* files changed on both sides, or protected and changed by the PC, kept as two, since the start */
	uint32_t files;    /* listed */
	uint32_t read_kib, written_kib; /* by the PC, since the cable went in */
	uint32_t unsaved_kib;
};

static_assert(sizeof(struct storaged_usb_status) <= BUS_PAYLOAD_MAX, "storaged USB payload");

/* STORAGED_REQ_USB_UNSAVED answers with the names of the files that the last save with a failure
 * left out, a line feed before each, "…" at the end if there are more. Empty when it lost something
 * else. */
#define STORAGED_USB_NAMES BUS_PAYLOAD_MAX

enum storaged_usb_action {
	STORAGED_USB_DISCONNECT = 1, /* also stops the listing */
	STORAGED_USB_ADB_ON, STORAGED_USB_ADB_OFF, STORAGED_USB_DISKS_ON,
	STORAGED_USB_SYNC,           /* saves and connects again: the PC sees the files as they are now */
};

/*
 * Opens the endpoint, probes the card and mounts it (before returning, so the boot log is in
 * order), then starts the detect and request threads. The block driver (os/nuttx board code)
 * must be registered. 0 or a negative errno.
 */
int storaged_start(void);

/* The current state, for the debug commands. */
void storaged_get(struct storaged_card *card);
/*
 * Begins to format the card: FAT12, FAT16 or FAT32 by its size (cardfat/cardfat.h). Everything on it
 * is lost, also of a card that doesn't mount. 0, -ENODEV without a card, -EBUSY while a PC has it, a
 * file on it is open (after waiting for those that close it) or paging needs it, -EROFS for a
 * write-protected one.
 */
int storaged_format(void);
void storaged_format_get(struct storaged_format *out);
/* Whether the services or an app have a file on the card open. */
bool storaged_card_in_use(void);

/* Notify Files and the media index of a change made outside the UI. */
void storaged_files_changed(void);

/* Called by powerd with the settled USB supply state, also at startup. */
void storaged_usb(bool attached);

/* USB waits for this: its host takes the internal files away from everything still starting. */
void storaged_usb_start(void);

void storaged_usb_get(struct storaged_usb_status *status);
void storaged_usb_unsaved(char names[STORAGED_USB_NAMES]);
/* 0, or -EAGAIN when there is nothing to disconnect. */
int storaged_usb_action(enum storaged_usb_action action);

/* Before a switch-off: disconnects for good. True once everything is saved; call it until then. */
bool storaged_usb_finish(void);

#ifdef FW89_DIAGNOSTICS
void storaged_usb_debug(bool (*handler)(bool active));
#endif

#endif
