/* SPDX-License-Identifier: MIT */
/*
 * The start of the SGOLD phones' controller, Infineon's PMB8761 BlueMoon, as their stocks do it
 * (doc/hw/bluetooth-stock.md, "BlueMoon start").
 */
#pragma once

#include <stdbool.h>

#include <platform/bluetooth.h>

struct bluemoon {
	unsigned version; /* the ROM's, 0x700 and up; 0 until it is configured */
	unsigned baud;
};

/*
 * On the port platform_bt_open() has just opened: waits for the controller's greeting and gives it
 * the phone's configuration, address included. Returns 0 with the controller running at out->baud, or
 * -errno: then close the port, open it and try again. stop: polled, true ends it with -ECANCELED.
 */
int bluemoon_start(const struct platform_bluemoon *config, bool (*stop)(void), struct bluemoon *out);

/* After the first HCI Reset: the stock's settings for this phone and the controller's version. */
int bluemoon_tune(const struct platform_bluemoon *config, bool (*stop)(void));
