/* SPDX-License-Identifier: MIT */
package com.samsung.util;

import fw89.midp.Native;

/* Samsung's vibrator: a duration in seconds and a strength 1-5. */
public final class Vibration {
	public static boolean isSupported() {
		return true;
	}

	public static boolean isSupportedbyDevice() {
		return true;
	}

	public static void start(int duration, int strength) {
		if (duration < 0 || strength < 1 || strength > 5)
			throw new IllegalArgumentException();
		Native.vibrate((int)Math.min(duration * 1000L, Integer.MAX_VALUE), strength * 20);
	}

	public static void stop() {
		Native.vibrate(0, 0);
	}
}
