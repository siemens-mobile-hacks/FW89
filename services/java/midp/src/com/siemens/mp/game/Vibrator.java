/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.Native;

/* Siemens uses a separate start/stop pair for continuous vibration. */
public class Vibrator {
	public static void triggerVibrator(int duration) {
		if (duration >= 0)
			Native.vibrate(duration, 100);
	}

	public static void startVibrator() {
		Native.vibrate(-1, 100);
	}

	public static void stopVibrator() {
		Native.vibrate(0, 0);
	}
}
