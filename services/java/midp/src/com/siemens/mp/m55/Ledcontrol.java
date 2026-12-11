/* SPDX-License-Identifier: MIT */
package com.siemens.mp.m55;

/* The M55's coloured LEDs: the EL71 and the S75 have none, so nothing lights. */
public class Ledcontrol {
	public static final int LED_TOP = 0, LED_BOTTOM = 1;
	public static final int P_SPEED = 0, P_LIGHTHOUSE = 1, P_WAVE = 2, P_BEAT = 3, P_RUNWAY = 4,
	        P_TRANCE = 5, P_ETERNITY = 6, P_STROBO = 7, P_LIMELIGHT = 8, P_NORMAL_BLINKING = 9,
	        P_PULSATING = 10, P_CONSTANLY_LITEUP = 11, P_IDLE = 12;

	public static void switchON(int led) {
	}

	public static void switchOFF(int led) {
	}

	public static void playPattern(int pattern) {
	}

	public static void stopPattern() {
	}
}
