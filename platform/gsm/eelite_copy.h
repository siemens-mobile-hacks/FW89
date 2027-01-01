/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

#include "eelite.h"

/*
 * eelite_find() in the board's EELITE region, with the data in RAM for good: layer 1 looks its
 * transmit tables up in every burst, and on SGOLD layouts B the region shares a read-while-write
 * partition with the disk and the apps area (doc/hw/sgold-flash.md fact 9), so that a read during
 * a write gets the chip's status and disturbs the driver's own status reads. The first look for a
 * block takes the flash's lock. As eelite_find(), -ENOMEM, or -EAGAIN (eeprom_release()). One
 * thread.
 */
int eelite_copy(uint32_t id, struct eelite_block *block);
