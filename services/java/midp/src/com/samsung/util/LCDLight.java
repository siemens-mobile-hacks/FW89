/* SPDX-License-Identifier: MIT */
package com.samsung.util;

import fw89.midp.Native;

/* Samsung's backlight: on lights the screen (powerd's timeout turns it off). */
public final class LCDLight {
	public static boolean isSupported() {
		return true;
	}

	public static void on(int duration) {
		if (duration < 0)
			throw new IllegalArgumentException();
		Native.backlight(duration);
	}

	public static void off() {
	}
}
