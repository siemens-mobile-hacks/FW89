/* SPDX-License-Identifier: MIT */
package mmpp.media;

import fw89.midp.Native;

/* LG's backlight: on lights the screen (powerd's timeout turns it off). */
public class BackLight {
	public static void on(int ms) {
		Native.backlight(ms);
	}

	public static void off() {
	}
}
