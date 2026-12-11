/* SPDX-License-Identifier: MIT */
package com.motorola.multimedia;

import fw89.midp.Native;

/* Motorola's backlight: on lights the screen (powerd's timeout turns it off). */
public class Lighting {
	public static void backlightOn() {
		Native.backlight(0);
	}

	public static void backlightOff() {
	}
}
