/* SPDX-License-Identifier: MIT */
package com.nokia.mid.ui;

import fw89.midp.Native;

/* Nokia UI API 1.1: the backlight and the vibrator (doc/java-vendor-api.md). */
public class DeviceControl {
	private DeviceControl() {
	}

	public static void setLights(int num, int level) {
		if (level < 0 || level > 100)
			throw new IllegalArgumentException();
		if (num == 0 && level > 0)
			Native.backlight(0);
	}

	public static void flashLights(long duration) {
		if (duration < 0)
			throw new IllegalArgumentException();
		Native.backlight((int)Math.min(duration, Integer.MAX_VALUE));
	}

	public static void startVibra(int freq, long duration) {
		if (freq < 0 || freq > 100 || duration < 0)
			throw new IllegalArgumentException();
		Native.vibrate((int)Math.min(duration, Integer.MAX_VALUE), freq);
	}

	public static void stopVibra() {
		Native.vibrate(0, 0);
	}
}
