/* SPDX-License-Identifier: MIT */
package com.motorola.funlight;

/* Motorola's coloured lights: FW89's phones have none; every region keeps its colour and
   shows nothing. */
public class FunLight {
	public static final int SUCCESS = 0;
	public static final int QUEUED = 1;
	public static final int IGNORED = 2;
	public static final int BLANK = 0;
	public static final int OFF = 0;
	public static final int ON = 0xffffff;
	public static final int WHITE = 0xffffff;
	private static final Region[] REGIONS = {new Region(1), new Region(2), new Region(3),
	        new Region(4)};

	private FunLight() {
	}

	public static Region getRegion(int id) {
		return id >= 1 && id <= REGIONS.length ? REGIONS[id - 1] : null;
	}

	public static Region[] getRegions() {
		Region[] r = new Region[REGIONS.length];
		System.arraycopy(REGIONS, 0, r, 0, r.length);
		return r;
	}

	public static int getControl() {
		return SUCCESS;
	}

	public static void releaseControl() {
	}

	public static int setColor(int color) {
		return SUCCESS;
	}
}
