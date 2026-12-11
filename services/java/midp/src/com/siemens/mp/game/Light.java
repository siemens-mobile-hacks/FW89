/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.Native;

/* The Siemens API's backlight (doc/java-siemens-api.md): on lights the screen as a key would;
   off does nothing, the backlight goes off at powerd's timeout. */
public class Light {
	public static void setLightOn() {
		Native.backlight(1);
	}

	public static void setLightOff() {
	}
}
