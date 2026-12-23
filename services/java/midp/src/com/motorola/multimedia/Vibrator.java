/* SPDX-License-Identifier: MIT */
package com.motorola.multimedia;

import fw89.midp.Native;

/* Motorola's vibrator. */
public class Vibrator {
	public static final int VIBRATE_SHORT = 0;
	public static final int VIBRATE_LONG = 1;

	public static void vibrateFor(int ms) {
		if (ms >= 0)
			Native.vibrate(ms, 100);
	}

	public static void setVibrateTone(int tone) {
	}
}
