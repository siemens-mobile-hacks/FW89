/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.Native;

/* The Siemens API's vibrator: FW89 has no vibrator driver yet, so Native.vibrate does nothing. */
public class Vibrator {
	public static void triggerVibrator(int duration) {
		Native.vibrate(duration);
	}

	public static void startVibrator() {
		Native.vibrate(-1);
	}

	public static void stopVibrator() {
		Native.vibrate(0);
	}
}
